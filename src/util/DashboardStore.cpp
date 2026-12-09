#include "DashboardStore.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <HalClock.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <StreamingJsonParser.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>

namespace dashboard {
namespace {

constexpr size_t MAX_CONFIG_FILE_BYTES = 4096u;
constexpr size_t MAX_STATE_FILE_BYTES = 8192u;
constexpr size_t MAX_REGIONS_FILE_BYTES = 24576u;
constexpr size_t MAX_TITLE_LEN = 64u;
constexpr size_t WAKE_LOG_TAIL_READ_BYTES = 2048u;

Config gConfig;
bool gConfigLoaded = false;
char gLastWakeCause[24] = "unknown";

bool parseUint64(const char* s, const size_t len, uint64_t& out) {
  if (!s || len == 0u || len > 20u) return false;
  char buf[24];
  std::memcpy(buf, s, len);
  buf[len] = '\0';
  for (size_t i = 0; i < len; ++i) {
    if (buf[i] < '0' || buf[i] > '9') return false;
  }
  char* end = nullptr;
  out = std::strtoull(buf, &end, 10);
  return end == buf + len;
}

bool parseIntChecked(const char* s, const size_t len, int& out) {
  if (!s || len == 0u || len > 12u) return false;
  char buf[16];
  std::memcpy(buf, s, len);
  buf[len] = '\0';
  char* end = nullptr;
  const long v = std::strtol(buf, &end, 10);
  if (end != buf + len) return false;
  out = static_cast<int>(v);
  return true;
}

void appendJsonString(std::string& dst, const std::string& val) {
  dst.push_back('"');
  for (const char c : val) {
    switch (c) {
      case '"':
        dst.append("\\\"");
        break;
      case '\\':
        dst.append("\\\\");
        break;
      case '\b':
        dst.append("\\b");
        break;
      case '\f':
        dst.append("\\f");
        break;
      case '\n':
        dst.append("\\n");
        break;
      case '\r':
        dst.append("\\r");
        break;
      case '\t':
        dst.append("\\t");
        break;
      default: {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20u) {
          char esc[8];
          std::snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(uc));
          dst.append(esc);
        } else {
          dst.push_back(c);
        }
        break;
      }
    }
  }
  dst.push_back('"');
}

bool atomicWriteFile(const char* dirPath, const char* tmpPath, const char* destPath, const std::string& content) {
  if (!Storage.ensureDirectoryExists(dirPath)) {
    LOG_ERR("DASH", "Failed to create directory %s", dirPath);
    return false;
  }

  HalFile f;
  if (!Storage.openFileForWrite("DASH", tmpPath, f)) {
    LOG_ERR("DASH", "Failed to open %s for write", tmpPath);
    return false;
  }

  const size_t written = f.write(reinterpret_cast<const uint8_t*>(content.data()), content.size());
  f.close();
  if (written != content.size()) {
    Storage.remove(tmpPath);
    LOG_ERR("DASH", "Short write to %s (%zu/%zu)", tmpPath, written, content.size());
    return false;
  }

  if (!Storage.replaceFile(tmpPath, destPath)) {
    Storage.remove(tmpPath);
    LOG_ERR("DASH", "Failed to replace %s", destPath);
    return false;
  }
  return true;
}

struct ConfigParseCtx {
  Config* cfg = nullptr;
  int objectDepth = 0;
  int arrayDepth = 0;
  std::string key;
};

bool loadConfigFromDisk(Config& out) {
  if (!Storage.exists(CONFIG_PATH)) {
    out = Config{};
    return false;
  }

  std::string raw;
  if (!Storage.readFileToString("DASH", CONFIG_PATH, MAX_CONFIG_FILE_BYTES, raw)) {
    return false;
  }

  Config parsed;
  ConfigParseCtx ctx;
  ctx.cfg = &parsed;

  const JsonCallbacks cb{
      &ctx,
      [](void* c, const char* k, const size_t len) {
        auto* p = static_cast<ConfigParseCtx*>(c);
        if (p->objectDepth == 1 && p->arrayDepth == 0) {
          p->key.assign(k, len);
        }
      },
      [](void* c, const char* v, const size_t len) {
        auto* p = static_cast<ConfigParseCtx*>(c);
        if (p->objectDepth != 1 || p->arrayDepth != 0) return;
        const std::string_view sv(v, len);
        if (p->key == "baseUrl" || p->key == "base_url") {
          p->cfg->baseUrl = sanitizeHeaderValue(sv, MAX_URL_LEN);
        } else if (p->key == "token") {
          p->cfg->token = sanitizeHeaderValue(sv, MAX_TOKEN_LEN);
        } else if (p->key == "orientation") {
          p->cfg->orientation = parseOrientation(sv, Orientation::Auto);
        }
      },
      [](void* c, const char* v, const size_t len) {
        auto* p = static_cast<ConfigParseCtx*>(c);
        if (p->objectDepth != 1 || p->arrayDepth != 0) return;
        if (p->key == "intervalSeconds" || p->key == "interval_seconds") {
          uint64_t val = 0;
          if (parseUint64(v, len, val)) {
            p->cfg->intervalSeconds = clampIntervalSeconds(val);
          }
        } else if (p->key == "minBatteryPercent" || p->key == "min_battery_percent") {
          int val = DEFAULT_MIN_BATTERY_PERCENT;
          if (parseIntChecked(v, len, val)) {
            p->cfg->minBatteryPercent = clampMinBatteryPercent(val);
          }
        } else if (p->key == "fullRefreshEvery" || p->key == "full_refresh_every") {
          int val = DEFAULT_FULL_REFRESH_EVERY;
          if (parseIntChecked(v, len, val)) {
            p->cfg->fullRefreshEvery = clampFullRefreshEvery(val);
          }
        }
      },
      [](void* c, const bool val) {
        auto* p = static_cast<ConfigParseCtx*>(c);
        if (p->objectDepth == 1 && p->arrayDepth == 0 && p->key == "enabled") {
          p->cfg->enabled = val;
        }
      },
      [](void*) {},
      [](void* c) { ++static_cast<ConfigParseCtx*>(c)->objectDepth; },
      [](void* c) {
        auto* p = static_cast<ConfigParseCtx*>(c);
        if (p->objectDepth > 0) --p->objectDepth;
      },
      [](void* c) { ++static_cast<ConfigParseCtx*>(c)->arrayDepth; },
      [](void* c) {
        auto* p = static_cast<ConfigParseCtx*>(c);
        if (p->arrayDepth > 0) --p->arrayDepth;
      },
  };

  auto parser = makeUniqueNoThrow<StreamingJsonParser>(cb);
  if (!parser) {
    LOG_ERR("DASH", "OOM allocating JSON parser for %s", CONFIG_PATH);
    return false;
  }
  parser->feed(raw.data(), raw.size());
  if (parser->hasError() || ctx.objectDepth != 0 || ctx.arrayDepth != 0) {
    LOG_ERR("DASH", "Failed to parse %s", CONFIG_PATH);
    return false;
  }
  out = std::move(parsed);
  return true;
}

void ensureConfigLoaded() {
  if (!gConfigLoaded) {
    loadConfigFromDisk(gConfig);
    gConfigLoaded = true;
  }
}

struct StateParseCtx {
  BoardState* state = nullptr;
  int rawShow = 1;
  int rawLast = -1;
  int objectDepth = 0;
  int arrayDepth = 0;
  std::string key;
  bool inEtagsArray = false;
  bool inTitlesArray = false;
  bool inSwipeArray = false;
  size_t arrayIdx = 0;
};

struct RegionsParseCtx {
  BoardRegions* regions = nullptr;
  int objectDepth = 0;
  int arrayDepth = 0;
  std::string key;
  bool inPagesArray = false;
  bool inRegionObj = false;
  size_t nextPageIdx = 0;
  size_t currentPageIdx = 0;
  InteractiveRegion currentRegion;
};

}  // namespace

const Config& getConfig() {
  ensureConfigLoaded();
  return gConfig;
}

bool reloadConfig() {
  gConfigLoaded = true;
  return loadConfigFromDisk(gConfig);
}

bool saveConfig(const Config& cfg) {
  std::string json;
  json.reserve(192u + cfg.baseUrl.size() + cfg.token.size());
  json.append("{\"enabled\":");
  json.append(cfg.enabled ? "true" : "false");
  json.append(",\"baseUrl\":");
  appendJsonString(json, cfg.baseUrl);
  json.append(",\"token\":");
  appendJsonString(json, cfg.token);
  if (cfg.intervalSeconds != DEFAULT_INTERVAL_SECONDS) {
    char numBuf[24];
    std::snprintf(numBuf, sizeof(numBuf), "%lu", static_cast<unsigned long>(cfg.intervalSeconds));
    json.append(",\"intervalSeconds\":");
    json.append(numBuf);
  }
  if (cfg.minBatteryPercent != DEFAULT_MIN_BATTERY_PERCENT) {
    char numBuf[12];
    std::snprintf(numBuf, sizeof(numBuf), "%u", static_cast<unsigned>(cfg.minBatteryPercent));
    json.append(",\"minBatteryPercent\":");
    json.append(numBuf);
  }
  if (cfg.orientation != Orientation::Auto) {
    json.append(",\"orientation\":");
    appendJsonString(json, orientationToString(cfg.orientation));
  }
  if (cfg.fullRefreshEvery != DEFAULT_FULL_REFRESH_EVERY) {
    char numBuf[12];
    std::snprintf(numBuf, sizeof(numBuf), "%u", static_cast<unsigned>(clampFullRefreshEvery(cfg.fullRefreshEvery)));
    json.append(",\"fullRefreshEvery\":");
    json.append(numBuf);
  }
  json.push_back('}');

  if (!atomicWriteFile(CONFIG_DIR, CONFIG_TMP_PATH, CONFIG_PATH, json)) {
    return false;
  }
  gConfig = cfg;
  gConfigLoaded = true;
  return true;
}

bool isEnabled() {
  ensureConfigLoaded();
  return gConfig.enabled;
}

bool setEnabled(const bool enabled) {
  ensureConfigLoaded();
  Config next = gConfig;
  next.enabled = enabled;
  return saveConfig(next);
}

bool setOrientation(const Orientation orientation) {
  ensureConfigLoaded();
  Config next = gConfig;
  next.orientation = orientation;
  return saveConfig(next);
}

bool setFullRefreshEvery(const uint8_t fullRefreshEvery) {
  ensureConfigLoaded();
  Config next = gConfig;
  next.fullRefreshEvery = clampFullRefreshEvery(fullRefreshEvery);
  return saveConfig(next);
}

bool loadBoardState(BoardState& out) {
  out = BoardState{};
  std::string raw;
  if (!Storage.readFileToString("DASH", BOARD_STATE_PATH, MAX_STATE_FILE_BYTES, raw)) {
    return false;
  }

  StateParseCtx ctx;
  ctx.state = &out;

  const JsonCallbacks cb{
      &ctx,
      [](void* c, const char* k, const size_t len) {
        auto* p = static_cast<StateParseCtx*>(c);
        if (p->objectDepth == 1 && p->arrayDepth == 0) {
          p->key.assign(k, len);
        }
      },
      [](void* c, const char* v, const size_t len) {
        auto* p = static_cast<StateParseCtx*>(c);
        if (p->objectDepth == 1 && p->arrayDepth == 1 && (p->inEtagsArray || p->inTitlesArray)) {
          if (p->inEtagsArray && p->arrayIdx < p->state->etags.size()) {
            p->state->etags[p->arrayIdx] = sanitizeHeaderValue(std::string_view(v, len), MAX_ETAG_LEN);
          } else if (p->inTitlesArray && p->arrayIdx < p->state->titles.size()) {
            p->state->titles[p->arrayIdx] = sanitizeHeaderValue(std::string_view(v, len), MAX_TITLE_LEN);
          }
          ++p->arrayIdx;
          return;
        }
        if (p->objectDepth == 1 && p->arrayDepth == 0) {
          const std::string_view sv(v, len);
          if (p->key == "lastSyncTime" || p->key == "last_sync_time") {
            p->state->lastSyncTime = sanitizeHeaderValue(sv, 64u);
          } else if (p->key == "nextPageAt" || p->key == "next_page_at") {
            p->state->nextPageAt = sanitizeHeaderValue(sv, 64u);
          } else if (p->key == "orientation") {
            p->state->orientation = parseOrientation(sv, Orientation::Portrait);
          } else if (p->key == "lastWakeCause" || p->key == "last_wake_cause") {
            p->state->lastWakeCause = sanitizeHeaderValue(sv, 24u);
          }
        }
      },
      [](void* c, const char* v, const size_t len) {
        auto* p = static_cast<StateParseCtx*>(c);
        if (p->objectDepth == 1 && p->arrayDepth == 1 && p->inSwipeArray) {
          int page = 0;
          if (parseIntChecked(v, len, page) && page >= 1 && page <= static_cast<int>(MAX_PAGES) &&
              p->arrayIdx < p->state->swipePages.size()) {
            p->state->swipePages[p->arrayIdx] = static_cast<uint8_t>(page);
          }
          ++p->arrayIdx;
          return;
        }
        if (p->objectDepth != 1 || p->arrayDepth != 0) return;
        if (p->key == "pageCount" || p->key == "page_count") {
          int count = 0;
          if (parseIntChecked(v, len, count)) {
            if (count < 0) count = 0;
            if (count > static_cast<int>(MAX_PAGES)) count = static_cast<int>(MAX_PAGES);
            p->state->pageCount = static_cast<uint8_t>(count);
          }
        } else if (p->key == "pageTotal" || p->key == "page_total") {
          int count = 0;
          if (parseIntChecked(v, len, count)) {
            if (count < 0) count = 0;
            if (count > static_cast<int>(MAX_PAGES)) count = static_cast<int>(MAX_PAGES);
            p->state->pageTotal = static_cast<uint8_t>(count);
          }
        } else if (p->key == "showPage" || p->key == "show_page") {
          parseIntChecked(v, len, p->rawShow);
        } else if (p->key == "lastDisplayedPage" || p->key == "last_displayed_page") {
          parseIntChecked(v, len, p->rawLast);
        } else if (p->key == "nextWakeSeconds" || p->key == "next_wake_seconds") {
          uint64_t val = 0;
          if (parseUint64(v, len, val) && val > 0) {
            p->state->nextWakeSeconds = clampIntervalSeconds(val);
          }
        } else if (p->key == "lastSyncEpoch" || p->key == "last_sync_epoch") {
          parseUint64(v, len, p->state->lastSyncEpoch);
        } else if (p->key == "lastWifiRssi" || p->key == "last_wifi_rssi") {
          int rssi = 0;
          if (parseIntChecked(v, len, rssi) && rssi >= -127 && rssi <= 0) {
            p->state->lastWifiRssi = static_cast<int16_t>(rssi);
          }
        }
      },
      [](void*, bool) {},
      [](void*) {},
      [](void* c) { ++static_cast<StateParseCtx*>(c)->objectDepth; },
      [](void* c) {
        auto* p = static_cast<StateParseCtx*>(c);
        if (p->objectDepth > 0) --p->objectDepth;
      },
      [](void* c) {
        auto* p = static_cast<StateParseCtx*>(c);
        ++p->arrayDepth;
        if (p->objectDepth == 1 && p->arrayDepth == 1) {
          p->inEtagsArray = (p->key == "etags");
          p->inTitlesArray = (p->key == "titles");
          p->inSwipeArray = (p->key == "swipePages" || p->key == "swipe_pages");
          p->arrayIdx = 0;
        }
      },
      [](void* c) {
        auto* p = static_cast<StateParseCtx*>(c);
        if (p->arrayDepth == 1) {
          p->inEtagsArray = false;
          p->inTitlesArray = false;
          p->inSwipeArray = false;
        }
        if (p->arrayDepth > 0) --p->arrayDepth;
      },
  };

  auto parser = makeUniqueNoThrow<StreamingJsonParser>(cb);
  if (!parser) {
    LOG_ERR("DASH", "OOM allocating JSON parser for %s", BOARD_STATE_PATH);
    return false;
  }
  parser->feed(raw.data(), raw.size());
  if (parser->hasError() || ctx.objectDepth != 0 || ctx.arrayDepth != 0) {
    LOG_ERR("DASH", "Failed to parse %s", BOARD_STATE_PATH);
    out = BoardState{};
    return false;
  }

  if (out.pageTotal < out.pageCount) out.pageTotal = out.pageCount;
  out.showPage = clampPage(ctx.rawShow, out.pageTotal);
  out.lastDisplayedPage = clampPage((ctx.rawLast > 0) ? ctx.rawLast : static_cast<int>(out.showPage), out.pageTotal);
  out.swipeCount = (out.pageCount <= MAX_PAGES) ? out.pageCount : MAX_PAGES;
  // cppcheck-suppress knownConditionTrueFalse -- pageCount comes from the JSON file
  if (out.swipeCount > 0u) {
    const bool anySwipe = std::any_of(out.swipePages.begin(), out.swipePages.begin() + out.swipeCount,
                                      [](const uint8_t page) { return page >= 1u; });
    if (!anySwipe) {
      for (uint8_t i = 0; i < out.swipeCount; ++i) out.swipePages[i] = static_cast<uint8_t>(i + 1u);
    }
  }
  return true;
}

bool saveBoardState(const BoardState& state) {
  const uint8_t count = std::min(state.pageCount, MAX_PAGES);
  const uint8_t total = std::min(std::max(state.pageTotal, count), MAX_PAGES);
  const uint8_t show = clampPage(state.showPage, total);
  const uint8_t last = clampPage(state.lastDisplayedPage, total);

  std::string json;
  json.reserve(720u + static_cast<size_t>(total) * 128u);
  char hdrBuf[192];
  std::snprintf(hdrBuf, sizeof(hdrBuf),
                "{\"pageCount\":%u,\"pageTotal\":%u,\"showPage\":%u,\"lastDisplayedPage\":%u,\"nextWakeSeconds\":%lu,"
                "\"lastSyncEpoch\":%llu,\"lastWifiRssi\":%d,\"nextPageAt\":",
                static_cast<unsigned>(count), static_cast<unsigned>(total), static_cast<unsigned>(show),
                static_cast<unsigned>(last), static_cast<unsigned long>(state.nextWakeSeconds),
                static_cast<unsigned long long>(state.lastSyncEpoch), static_cast<int>(state.lastWifiRssi));
  json.append(hdrBuf);
  appendJsonString(json, state.nextPageAt);
  json.append(",\"lastSyncTime\":");
  appendJsonString(json, state.lastSyncTime);
  json.append(",\"orientation\":");
  appendJsonString(json, orientationToString(resolveCanvasOrientation(state.orientation, Orientation::Auto)));
  if (!state.lastWakeCause.empty()) {
    json.append(",\"lastWakeCause\":");
    appendJsonString(json, state.lastWakeCause);
  }

  json.append(",\"swipePages\":[");
  for (size_t i = 0; i < count; ++i) {
    if (i > 0u) json.push_back(',');
    const uint8_t page = state.swipePages[i];
    char numBuf[8];
    std::snprintf(numBuf, sizeof(numBuf), "%u", static_cast<unsigned>(page >= 1u ? page : (i + 1u)));
    json.append(numBuf);
  }
  json.append("],\"etags\":[");
  for (size_t i = 0; i < total; ++i) {
    if (i > 0u) json.push_back(',');
    appendJsonString(json, state.etags[i]);
  }
  json.append("],\"titles\":[");
  for (size_t i = 0; i < total; ++i) {
    if (i > 0u) json.push_back(',');
    appendJsonString(json, state.titles[i]);
  }
  json.append("]}");

  return atomicWriteFile(BOARD_DIR, BOARD_STATE_TMP_PATH, BOARD_STATE_PATH, json);
}

bool loadBoardRegions(BoardRegions& out) {
  out = BoardRegions{};
  std::string raw;
  if (!Storage.readFileToString("DASH", BOARD_REGIONS_PATH, MAX_REGIONS_FILE_BYTES, raw)) {
    return false;
  }

  RegionsParseCtx ctx;
  ctx.regions = &out;

  const JsonCallbacks cb{
      &ctx,
      [](void* c, const char* k, const size_t len) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        if ((p->objectDepth == 1 && p->arrayDepth == 0) ||
            (p->inRegionObj && p->objectDepth == 2 && p->arrayDepth == 2)) {
          p->key.assign(k, len);
        }
      },
      [](void* c, const char* v, const size_t len) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        if (!p->inRegionObj || p->objectDepth != 2 || p->arrayDepth != 2) return;
        const std::string_view sv(v, len);
        if (p->key == "action") {
          p->currentRegion.action = parseRegionAction(sv);
        } else if (p->key == "label") {
          p->currentRegion.label = sanitizeHeaderValue(sv, MAX_REGION_LABEL_LEN);
        } else if (p->key == "confirmTitle" || p->key == "confirm_title") {
          p->currentRegion.confirmTitle = sanitizeHeaderValue(sv, MAX_REGION_TITLE_LEN);
        } else if (p->key == "page") {
          p->currentRegion.pageTarget = sanitizeHeaderValue(sv, MAX_NAV_TARGET_LEN);
        }
      },
      [](void* c, const char* v, const size_t len) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        if (!p->inRegionObj || p->objectDepth != 2 || p->arrayDepth != 2) return;
        int val = 0;
        if (!parseIntChecked(v, len, val)) return;
        if (p->key == "x") {
          p->currentRegion.x = static_cast<int16_t>(std::clamp(val, -32768, 32767));
        } else if (p->key == "y") {
          p->currentRegion.y = static_cast<int16_t>(std::clamp(val, -32768, 32767));
        } else if (p->key == "w") {
          p->currentRegion.w = static_cast<int16_t>(std::clamp(val, -32768, 32767));
        } else if (p->key == "h") {
          p->currentRegion.h = static_cast<int16_t>(std::clamp(val, -32768, 32767));
        } else if (p->key == "reminderId" || p->key == "reminder_id") {
          p->currentRegion.reminderId = static_cast<int32_t>(val);
        } else if (p->key == "occurrenceId" || p->key == "occurrence_id") {
          p->currentRegion.occurrenceId = static_cast<int32_t>(val);
        }
      },
      [](void*, bool) {},
      [](void*) {},
      [](void* c) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        ++p->objectDepth;
        if (p->inPagesArray && p->arrayDepth == 2 && p->objectDepth == 2) {
          p->currentRegion = InteractiveRegion{};
          p->inRegionObj = true;
          p->key.clear();
        }
      },
      [](void* c) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        if (p->inRegionObj && p->objectDepth == 2 && p->arrayDepth == 2) {
          if (p->currentPageIdx < MAX_PAGES && p->regions->pages[p->currentPageIdx].size() < MAX_PAGE_REGIONS &&
              isValidRegion(p->currentRegion)) {
            p->regions->pages[p->currentPageIdx].push_back(std::move(p->currentRegion));
          }
          p->inRegionObj = false;
          p->key.clear();
        }
        if (p->objectDepth > 0) --p->objectDepth;
      },
      [](void* c) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        ++p->arrayDepth;
        if (p->objectDepth == 1 && p->arrayDepth == 1) {
          p->inPagesArray = (p->key == "pages");
          p->nextPageIdx = 0;
        } else if (p->inPagesArray && p->objectDepth == 1 && p->arrayDepth == 2) {
          p->currentPageIdx = p->nextPageIdx++;
        }
      },
      [](void* c) {
        auto* p = static_cast<RegionsParseCtx*>(c);
        if (p->arrayDepth == 1) {
          p->inPagesArray = false;
        }
        if (p->arrayDepth > 0) --p->arrayDepth;
      },
  };

  auto parser = makeUniqueNoThrow<StreamingJsonParser>(cb);
  if (!parser) {
    LOG_ERR("DASH", "OOM allocating JSON parser for %s", BOARD_REGIONS_PATH);
    return false;
  }
  parser->feed(raw.data(), raw.size());
  if (parser->hasError() || ctx.objectDepth != 0 || ctx.arrayDepth != 0) {
    LOG_ERR("DASH", "Failed to parse %s", BOARD_REGIONS_PATH);
    out = BoardRegions{};
    return false;
  }
  return true;
}

bool saveBoardRegions(const BoardRegions& regions) {
  std::string json;
  json.reserve(512u);
  json.append("{\"pages\":[");
  for (size_t p = 0; p < MAX_PAGES; ++p) {
    if (p > 0u) json.push_back(',');
    json.push_back('[');
    bool first = true;
    const auto& list = regions.pages[p];
    const size_t limit = std::min(list.size(), MAX_PAGE_REGIONS);
    for (size_t i = 0; i < limit; ++i) {
      const InteractiveRegion& r = list[i];
      if (!isValidRegion(r)) continue;
      if (!first) json.push_back(',');
      first = false;
      char numBuf[160];
      std::snprintf(numBuf, sizeof(numBuf), "{\"action\":");
      json.append(numBuf);
      appendJsonString(json, regionActionToString(r.action));
      std::snprintf(numBuf, sizeof(numBuf), ",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d", static_cast<int>(r.x),
                    static_cast<int>(r.y), static_cast<int>(r.w), static_cast<int>(r.h));
      json.append(numBuf);
      if (r.reminderId > 0) {
        std::snprintf(numBuf, sizeof(numBuf), ",\"reminder_id\":%ld", static_cast<long>(r.reminderId));
        json.append(numBuf);
      }
      if (r.occurrenceId > 0) {
        std::snprintf(numBuf, sizeof(numBuf), ",\"occurrence_id\":%ld", static_cast<long>(r.occurrenceId));
        json.append(numBuf);
      }
      if (!r.label.empty()) {
        json.append(",\"label\":");
        appendJsonString(json, r.label);
      }
      if (!r.confirmTitle.empty()) {
        json.append(",\"confirm_title\":");
        appendJsonString(json, r.confirmTitle);
      }
      if (!r.pageTarget.empty()) {
        json.append(",\"page\":");
        appendJsonString(json, r.pageTarget);
      }
      json.push_back('}');
    }
    json.push_back(']');
  }
  json.append("]}");

  return atomicWriteFile(BOARD_DIR, BOARD_REGIONS_TMP_PATH, BOARD_REGIONS_PATH, json);
}

bool updateLastDisplayedPage(const uint8_t page) {
  auto state = makeUniqueNoThrow<BoardState>();
  if (!state || !loadBoardState(*state) || displayPageCount(*state) == 0u) {
    return false;
  }
  const uint8_t clamped = clampPage(page, displayPageCount(*state));
  if (state->lastDisplayedPage == clamped) {
    return true;
  }
  state->lastDisplayedPage = clamped;
  return saveBoardState(*state);
}

bool hasValidCachedPage(const uint8_t pageNum, const Orientation expectedOrientation) {
  char path[48];
  if (!buildPageFilePath(pageNum, path, sizeof(path))) {
    return false;
  }
  HalFile file;
  if (!Storage.openFileForRead("DASH", path, file)) {
    return false;
  }
  const size_t fileSize = file.fileSize();
  uint8_t hdr[MIN_BMP_HEADER_BYTES] = {};
  const size_t n = file.read(hdr, sizeof(hdr));
  file.close();
  if (expectedOrientation == Orientation::Auto) {
    Orientation detected = Orientation::Portrait;
    return detectBmpOrientation(hdr, n, fileSize, detected) == BmpValidationError::Ok;
  }
  return validate1BitBmpHeader(hdr, n, fileSize, expectedOrientation) == BmpValidationError::Ok;
}

std::vector<std::string> readWakeLogTail(const size_t maxLines) {
  std::vector<std::string> result;
  if (maxLines == 0u) return result;

  HalFile file;
  if (!Storage.openFileForRead("DASH", WAKE_LOG_PATH, file)) {
    return result;
  }
  const size_t fileSize = file.fileSize();
  if (fileSize == 0u) {
    file.close();
    return result;
  }

  const size_t startOffset = (fileSize > WAKE_LOG_TAIL_READ_BYTES) ? (fileSize - WAKE_LOG_TAIL_READ_BYTES) : 0u;
  const size_t toRead = fileSize - startOffset;
  if (startOffset > 0u && !file.seek(startOffset)) {
    file.close();
    return result;
  }

  std::string buf(toRead, '\0');
  const int n = file.read(buf.data(), toRead);
  file.close();
  if (n <= 0) {
    return result;
  }
  buf.resize(static_cast<size_t>(n));

  std::string_view view(buf);
  if (startOffset > 0u) {
    const size_t firstNl = view.find('\n');
    if (firstNl == std::string_view::npos) {
      return result;
    }
    view.remove_prefix(firstNl + 1u);
  }
  return extractTailLines(view, maxLines);
}

void setLastWakeCause(const char* cause) {
  if (!cause || cause[0] == '\0') return;
  std::snprintf(gLastWakeCause, sizeof(gLastWakeCause), "%s", cause);
}

const char* getLastWakeCause() { return gLastWakeCause; }

uint64_t currentUtcEpoch() {
  struct tm tmLocal{};
  if (halClock.isAvailable() && halClock.localTime(tmLocal)) {
    const time_t rtcEpoch = std::mktime(&tmLocal);
    if (rtcEpoch > 0 && static_cast<uint64_t>(rtcEpoch) > MIN_VALID_EPOCH) {
      return static_cast<uint64_t>(rtcEpoch);
    }
  }
  const time_t sysNow = std::time(nullptr);
  if (sysNow > 0 && static_cast<uint64_t>(sysNow) > MIN_VALID_EPOCH) {
    return static_cast<uint64_t>(sysNow);
  }
  return 0ULL;
}

}  // namespace dashboard

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
