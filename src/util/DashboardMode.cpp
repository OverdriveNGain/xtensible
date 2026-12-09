#include "DashboardMode.h"

#if CROSSPOINT_DASHBOARD_ENABLED

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "DashboardCore.h"
#include "DashboardStore.h"
#include "activities/dashboard/DashboardActivity.h"
#include "network/WifiPowerSaveGuard.h"
#include "util/TaskWatchdog.h"

namespace dashboard {
namespace {

constexpr size_t MAX_META_BODY_BYTES = 24u * 1024u;
constexpr size_t MAX_ACTION_BODY_BYTES = 4u * 1024u;
constexpr size_t MAX_WAKE_LOG_BYTES = 256u * 1024u;
constexpr unsigned long SYNC_NETWORK_BUDGET_MS = 25000UL;
constexpr uint64_t HANG_WATCHDOG_US = 45ULL * 1000000ULL;

WifiJoinFn gInteractiveWifiJoiner = nullptr;

const char* wakeupReasonToString(const HalGPIO::WakeupReason reason) {
  switch (reason) {
    case HalGPIO::WakeupReason::Timer:
      return "timer";
    case HalGPIO::WakeupReason::PowerButton:
      return "power";
    case HalGPIO::WakeupReason::AfterUSBPower:
      return "usb";
    case HalGPIO::WakeupReason::AfterFlash:
      return "flash";
    case HalGPIO::WakeupReason::Other:
    default:
      return "other";
  }
}

const char* currentPowerSource(const HalGPIO& halGpio) { return halGpio.isUsbConnected() ? "usb" : "battery"; }

int16_t readWifiRssi() {
  const auto raw = WiFi.RSSI();
  // NOLINTNEXTLINE(bugprone-signed-char-misuse) -- ESP32 WiFi.RSSI() returns signed dBm in int8_t
  const int rssi = static_cast<int>(raw);
  return (rssi < -127 || rssi > 0) ? 0 : static_cast<int16_t>(rssi);
}

constexpr uint32_t DASHBOARD_RTC_MAGIC = 0x44415334u;  // 'DAS4'

struct DashboardRtcState {
  uint32_t magic;
  uint8_t armed;
  uint8_t wakeInProgress;
  int16_t lastBatteryPercent;
  uint32_t lastIntervalSeconds;
};

RTC_NOINIT_ATTR DashboardRtcState rtcState;

void initRtcStateIfInvalid() {
  if (rtcState.magic != DASHBOARD_RTC_MAGIC) {
    rtcState.magic = DASHBOARD_RTC_MAGIC;
    rtcState.armed = 0;
    rtcState.wakeInProgress = 0;
    rtcState.lastBatteryPercent = -1;
    rtcState.lastIntervalSeconds = DEFAULT_INTERVAL_SECONDS;
  } else {
    rtcState.lastIntervalSeconds = clampIntervalSeconds(rtcState.lastIntervalSeconds);
  }
}

uint32_t resolveSleepSeconds(const Config& cfg, const BoardState* state = nullptr) {
  if (state && state->nextWakeSeconds > 0u) {
    return clampIntervalSeconds(state->nextWakeSeconds);
  }
  auto loaded = makeUniqueNoThrow<BoardState>();
  if (loaded && loadBoardState(*loaded) && loaded->nextWakeSeconds > 0u) {
    return clampIntervalSeconds(loaded->nextWakeSeconds);
  }
  return clampIntervalSeconds(cfg.intervalSeconds);
}

void formatUtcTimestamp(char* buf, const size_t bufSize, uint64_t* outEpoch = nullptr) {
  if (outEpoch) *outEpoch = 0;
  const uint64_t epochU64 = currentUtcEpoch();
  if (epochU64 <= MIN_VALID_EPOCH) {
    std::snprintf(buf, bufSize, "-");
    return;
  }
  const time_t epoch = static_cast<time_t>(epochU64);
  struct tm tmUtc{};
  gmtime_r(&epoch, &tmUtc);
  std::snprintf(buf, bufSize, "%04d-%02d-%02dT%02d:%02d:%02dZ", tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday,
                tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec);
  if (outEpoch) {
    *outEpoch = epochU64;
  }
}

void appendWakeLogToSd(const char* line) {
  if (!Storage.ensureDirectoryExists(CONFIG_DIR) || !Storage.ensureDirectoryExists(CACHE_DIR)) {
    return;
  }

  if (Storage.exists(WAKE_LOG_PATH)) {
    HalFile check;
    if (Storage.openFileForRead("DASH", WAKE_LOG_PATH, check)) {
      const size_t sz = check.fileSize();
      check.close();
      if (sz >= MAX_WAKE_LOG_BYTES) {
        if (Storage.exists(WAKE_LOG_PREV_PATH)) {
          Storage.remove(WAKE_LOG_PREV_PATH);
        }
        Storage.rename(WAKE_LOG_PATH, WAKE_LOG_PREV_PATH);
      }
    }
  }

  HalFile f = Storage.open(WAKE_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND);
  if (!f) {
    LOG_ERR("DASH", "Failed to open %s for append", WAKE_LOG_PATH);
    return;
  }
  const size_t len = std::strlen(line);
  if (len > 0) {
    f.write(reinterpret_cast<const uint8_t*>(line), len);
  }
  f.write(static_cast<uint8_t>('\n'));
  f.close();
}

void logCycleResult(const WakeLogEntry& entry, const bool writeToSd) {
  char line[320];
  formatWakeLogLine(line, sizeof(line), entry);
  LOG_INF("DASH", "%s", line);
  if (writeToSd) {
    appendWakeLogToSd(line);
  }
}

bool validateBmpFileAtPath(const char* path, const Orientation expectedOrientation, const char*& failReason) {
  HalFile f;
  if (!Storage.openFileForRead("DASH", path, f)) {
    failReason = "skipped(sd)";
    return false;
  }
  const size_t fileSize = f.fileSize();
  uint8_t header[MIN_BMP_HEADER_BYTES] = {};
  const int readBytes = f.read(header, sizeof(header));
  f.close();

  if (readBytes < static_cast<int>(sizeof(header))) {
    failReason = "skipped(bad_bmp)";
    return false;
  }

  const BmpValidationError err =
      validate1BitBmpHeader(header, static_cast<size_t>(readBytes), fileSize, expectedOrientation);
  if (err != BmpValidationError::Ok) {
    LOG_ERR("DASH", "BMP validation failed at %s (err=%u, size=%zu)", path, static_cast<unsigned>(err), fileSize);
    failReason = "skipped(bad_bmp)";
    return false;
  }
  return true;
}

void hangWatchdogCallback(void*) { esp_restart(); }

class ScopedHangWatchdog {
 public:
  ScopedHangWatchdog() {
    esp_timer_create_args_t args{};
    args.callback = hangWatchdogCallback;
    args.name = "dash_wdt";
    if (esp_timer_create(&args, &handle_) == ESP_OK && handle_ != nullptr) {
      if (esp_timer_start_once(handle_, HANG_WATCHDOG_US) != ESP_OK) {
        esp_timer_delete(handle_);
        handle_ = nullptr;
      }
    } else {
      handle_ = nullptr;
      LOG_ERR("DASH", "Failed to create hang watchdog timer");
    }
  }

  ~ScopedHangWatchdog() { stop(); }

  void stop() {
    if (handle_ != nullptr) {
      esp_timer_stop(handle_);
      esp_timer_delete(handle_);
      handle_ = nullptr;
    }
  }

  ScopedHangWatchdog(const ScopedHangWatchdog&) = delete;
  ScopedHangWatchdog& operator=(const ScopedHangWatchdog&) = delete;

 private:
  esp_timer_handle_t handle_ = nullptr;
};

struct ScopedWifiTeardown {
  ScopedWifiTeardown() = default;
  ~ScopedWifiTeardown() {
    if (WiFi.getMode() != WIFI_MODE_NULL) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
  }
  ScopedWifiTeardown(const ScopedWifiTeardown&) = delete;
  ScopedWifiTeardown& operator=(const ScopedWifiTeardown&) = delete;
};

struct MetaInfo {
  uint8_t pageCount = 0;  // ordered swipe ring length
  uint8_t pageTotal = 0;  // all pages listed in meta, including tap-only ones
  uint8_t showPage = 1;
  uint32_t nextWakeSeconds = 0;
  Orientation orientation = Orientation::Portrait;
  std::string nextPageAt;
  std::array<uint8_t, MAX_PAGES> swipePages{};
  uint8_t swipeCount = 0;
  std::array<std::string, MAX_PAGES> inlineEtags;
  std::array<std::string, MAX_PAGES> titles;
  BoardRegions regions;
};

void parsePageRegionsArray(const JsonArrayConst regionsArr, std::vector<InteractiveRegion>& outList) {
  outList.clear();
  if (regionsArr.isNull()) return;
  for (const JsonVariantConst entry : regionsArr) {
    if (outList.size() >= MAX_PAGE_REGIONS) break;
    if (!entry.is<JsonObjectConst>()) continue;
    const JsonObjectConst rObj = entry.as<JsonObjectConst>();
    InteractiveRegion r;
    const char* rawAction = rObj["action"].is<const char*>() ? rObj["action"].as<const char*>() : "";
    r.action = parseRegionAction(rawAction ? rawAction : "");
    if (rObj["x"].is<int>()) r.x = static_cast<int16_t>(std::clamp(rObj["x"].as<int>(), -32768, 32767));
    if (rObj["y"].is<int>()) r.y = static_cast<int16_t>(std::clamp(rObj["y"].as<int>(), -32768, 32767));
    if (rObj["w"].is<int>()) r.w = static_cast<int16_t>(std::clamp(rObj["w"].as<int>(), -32768, 32767));
    if (rObj["h"].is<int>()) r.h = static_cast<int16_t>(std::clamp(rObj["h"].as<int>(), -32768, 32767));
    if (rObj["reminder_id"].is<int32_t>()) {
      r.reminderId = rObj["reminder_id"].as<int32_t>();
    } else if (rObj["reminderId"].is<int32_t>()) {
      r.reminderId = rObj["reminderId"].as<int32_t>();
    }
    if (rObj["occurrence_id"].is<int32_t>()) {
      r.occurrenceId = rObj["occurrence_id"].as<int32_t>();
    } else if (rObj["occurrenceId"].is<int32_t>()) {
      r.occurrenceId = rObj["occurrenceId"].as<int32_t>();
    }
    const char* rawLabel = rObj["label"].is<const char*>() ? rObj["label"].as<const char*>() : "";
    if (rawLabel && rawLabel[0] != '\0') {
      r.label = sanitizeHeaderValue(rawLabel, MAX_REGION_LABEL_LEN);
    }
    const char* rawPage = rObj["page"].is<const char*>() ? rObj["page"].as<const char*>() : "";
    if (rawPage && rawPage[0] != '\0') {
      r.pageTarget = sanitizeHeaderValue(rawPage, MAX_NAV_TARGET_LEN);
    }
    const char* rawConfirm =
        rObj["confirm_title"].is<const char*>()
            ? rObj["confirm_title"].as<const char*>()
            : (rObj["confirmTitle"].is<const char*>() ? rObj["confirmTitle"].as<const char*>() : "");
    if (rawConfirm && rawConfirm[0] != '\0') {
      r.confirmTitle = sanitizeHeaderValue(rawConfirm, MAX_REGION_TITLE_LEN);
    }
    if (isValidRegion(r)) {
      outList.push_back(std::move(r));
    }
  }
}

bool parseMetaPayload(const std::string& body, MetaInfo& out) {
  out = MetaInfo{};
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    LOG_ERR("DASH", "Failed to parse board meta JSON: %s", err.c_str());
    return false;
  }

  const JsonArrayConst pages = doc["pages"].as<JsonArrayConst>();
  std::array<bool, MAX_PAGES> scheduled{true, true, true, true, true, true, true, true,
                                        true, true, true, true, true, true, true, true};
  if (!pages.isNull()) {
    size_t idx = 0;
    for (const JsonVariantConst entry : pages) {
      if (idx >= MAX_PAGES) break;
      if (entry.is<JsonObjectConst>()) {
        const JsonObjectConst obj = entry.as<JsonObjectConst>();
        const char* rawEtag = obj["etag"].is<const char*>() ? obj["etag"].as<const char*>() : "";
        if (rawEtag && rawEtag[0] != '\0') {
          out.inlineEtags[idx] = sanitizeHeaderValue(rawEtag, MAX_ETAG_LEN);
        }
        const char* rawTitle = obj["title"].is<const char*>() ? obj["title"].as<const char*>() : "";
        if (rawTitle && rawTitle[0] != '\0') {
          out.titles[idx] = sanitizeHeaderValue(rawTitle, 64u);
        }
        // scheduled:false marks a tap-only page (the transactions page).
        // Absent means scheduled, so older servers keep every page swipeable.
        if (obj["scheduled"].is<bool>()) {
          scheduled[idx] = obj["scheduled"].as<bool>();
        }
        parsePageRegionsArray(obj["regions"].as<JsonArrayConst>(), out.regions.pages[idx]);
      }
      ++idx;
    }
    out.pageTotal = static_cast<uint8_t>(idx);
  } else {
    int count = 0;
    if (doc["page_count"].is<int>()) {
      count = doc["page_count"].as<int>();
    } else if (doc["pageCount"].is<int>()) {
      count = doc["pageCount"].as<int>();
    }
    if (count > 0) {
      out.pageTotal = (count > static_cast<int>(MAX_PAGES)) ? MAX_PAGES : static_cast<uint8_t>(count);
    }
  }

  if (out.pageTotal == 0u) {
    return false;
  }

  // The ordered ring is preferred: the evening order is not derivable from a
  // page count. Fall back to the scheduled pages (older servers) only when the
  // field is absent, and to 1..pageTotal when a server sends no flags.
  const JsonArrayConst swipe = doc["swipe_pages"].as<JsonArrayConst>();
  if (!swipe.isNull()) {
    for (const JsonVariantConst entry : swipe) {
      if (out.swipeCount >= MAX_PAGES) break;
      if (!entry.is<int>()) continue;
      const int raw = entry.as<int>();
      if (raw < 1 || raw > static_cast<int>(out.pageTotal)) continue;
      const uint8_t page = static_cast<uint8_t>(raw);
      bool duplicate = false;
      for (uint8_t i = 0; i < out.swipeCount; ++i) {
        if (out.swipePages[i] == page) {
          duplicate = true;
          break;
        }
      }
      if (!duplicate) out.swipePages[out.swipeCount++] = page;
    }
  }
  if (out.swipeCount == 0u) {
    for (uint8_t i = 0; i < out.pageTotal; ++i) {
      if (!scheduled[i]) continue;
      if (out.swipeCount >= MAX_PAGES) break;
      out.swipePages[out.swipeCount++] = static_cast<uint8_t>(i + 1u);
    }
    if (out.swipeCount == 0u) {
      for (uint8_t i = 0; i < out.pageTotal; ++i) {
        if (out.swipeCount >= MAX_PAGES) break;
        out.swipePages[out.swipeCount++] = static_cast<uint8_t>(i + 1u);
      }
    }
  }
  out.pageCount = out.swipeCount;

  if (out.pageCount == 0u) {
    return false;
  }

  int rawShow = 1;
  if (doc["show_page"].is<int>()) {
    rawShow = doc["show_page"].as<int>();
  } else if (doc["showPage"].is<int>()) {
    rawShow = doc["showPage"].as<int>();
  }
  out.showPage = clampPage(rawShow, out.pageTotal);

  if (doc["next_wake_seconds"].is<uint64_t>()) {
    const uint64_t rawWake = doc["next_wake_seconds"].as<uint64_t>();
    if (rawWake > 0) {
      out.nextWakeSeconds = clampIntervalSeconds(rawWake);
    }
  }

  const char* rawNextPageAt = doc["next_page_at"].is<const char*>() ? doc["next_page_at"].as<const char*>() : "";
  if (rawNextPageAt && rawNextPageAt[0] != '\0') {
    out.nextPageAt = sanitizeHeaderValue(rawNextPageAt, 64u);
  }

  const char* rawOrientation = doc["orientation"].is<const char*>() ? doc["orientation"].as<const char*>() : "";
  out.orientation = parseOrientation(rawOrientation ? rawOrientation : "", Orientation::Portrait);
  if (out.orientation == Orientation::Auto) {
    out.orientation = Orientation::Portrait;
  }

  return true;
}

template <typename AbortFn>
bool downloadSinglePage(freeink::SecureHttpClient& http, const Config& cfg, const uint8_t pageNum,
                        const Orientation expectedOrientation, const std::string& prevEtag,
                        const unsigned long netDeadlineMs, const AbortFn& shouldAbort, std::string& outEtag,
                        size_t& totalBytesReceived, int& lastHttpStatus, const char*& failReason, char* reasonBuf,
                        const size_t reasonBufSize) {
  const std::string pageUrl = buildPageBmpUrl(cfg.baseUrl, pageNum, cfg.orientation);
  if (pageUrl.empty()) {
    failReason = "skipped(cfg)";
    return false;
  }

  char destPath[48];
  char partPath[48];
  if (!buildPageFilePath(pageNum, destPath, sizeof(destPath)) ||
      !buildPageTempFilePath(pageNum, partPath, sizeof(partPath))) {
    failReason = "skipped(cfg)";
    return false;
  }

  const long remaining = static_cast<long>(netDeadlineMs - millis());
  if (remaining <= 0) {
    failReason = "skipped(timeout)";
    return false;
  }

  http.setTimeout(static_cast<uint32_t>(remaining));
  if (!http.begin(pageUrl)) {
    failReason = "skipped(cfg)";
    return false;
  }
  if (!http.connect(shouldAbort)) {
    lastHttpStatus = -1;
    failReason = (http.aborted() || shouldAbort()) ? "skipped(timeout)" : "skipped(net)";
    return false;
  }

  if (!cfg.token.empty()) {
    http.addHeader("X-Board-Token", cfg.token);
  }
  if (!prevEtag.empty() && hasValidCachedPage(pageNum, expectedOrientation)) {
    http.addHeader("If-None-Match", prevEtag);
  }

  if (Storage.exists(partPath)) {
    Storage.remove(partPath);
  }

  HalFile partFile;
  bool partOpened = false;
  bool writeErr = false;
  bool sizeOverflow = false;
  size_t pageBytes = 0;

  const int status = http.GET(
      [&](const uint8_t* data, const size_t len) {
        if (http.getStatus() != 200) {
          return false;
        }
        if (len > MAX_BMP_BYTES || pageBytes > MAX_BMP_BYTES - len) {
          sizeOverflow = true;
          return false;
        }
        if (!partOpened) {
          if (!Storage.openFileForWrite("DASH", partPath, partFile)) {
            writeErr = true;
            return false;
          }
          partOpened = true;
        }
        if (len > 0 && partFile.write(data, len) != len) {
          writeErr = true;
          return false;
        }
        pageBytes += len;
        return true;
      },
      shouldAbort);

  if (partOpened && !partFile.close()) {
    writeErr = true;
  }

  lastHttpStatus = status;
  totalBytesReceived += pageBytes;

  if (status == 304) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    outEtag = prevEtag;
    return hasValidCachedPage(pageNum, expectedOrientation);
  }

  const bool complete = http.responseComplete();
  const bool cbAborted = http.callbackAborted();
  const bool aborted = http.aborted();
  const bool hasKnownLength = http.hasContentLength() && http.getHeader("transfer-encoding").empty();
  const size_t expectedLength = http.getContentLength();

  if (status == 401) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    failReason = "skipped(401)";
    return false;
  }
  if (status < 0) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    failReason = aborted ? "skipped(timeout)" : "skipped(net)";
    return false;
  }
  if (status != 200) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    std::snprintf(reasonBuf, reasonBufSize, "skipped(http_%d)", status);
    failReason = reasonBuf;
    return false;
  }
  if (sizeOverflow) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    failReason = "skipped(too_large)";
    return false;
  }
  if (writeErr) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    failReason = "skipped(sd)";
    return false;
  }
  if (aborted || cbAborted || !complete || (hasKnownLength && pageBytes != expectedLength) || pageBytes == 0) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    failReason = aborted ? "skipped(timeout)" : "skipped(short_read)";
    return false;
  }

  if (!validateBmpFileAtPath(partPath, expectedOrientation, failReason)) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    return false;
  }

  if (!Storage.replaceFile(partPath, destPath)) {
    if (Storage.exists(partPath)) Storage.remove(partPath);
    failReason = "skipped(sd)";
    return false;
  }

  outEtag = sanitizeHeaderValue(http.getHeader("etag"), MAX_ETAG_LEN);
  return true;
}

template <typename AbortFn>
bool syncBoardOverHttp(freeink::SecureHttpClient& http, const Config& cfg, const int16_t wifiRssi,
                       const char* wakeCause, const bool forceRefresh, const unsigned long netDeadlineMs,
                       const AbortFn& shouldAbort, WakeLogEntry& logEntry, char* reasonBuf, const size_t reasonBufSize,
                       BoardState& outState, BoardRegions& outRegions, uint32_t& outSleepSeconds) {
  const std::string metaUrl = buildMetaUrl(cfg.baseUrl, cfg.orientation, forceRefresh);
  if (metaUrl.empty()) {
    logEntry.panelAction = "skipped(cfg)";
    return false;
  }

  auto prevState = makeUniqueNoThrow<BoardState>();
  if (!prevState) {
    LOG_ERR("DASH", "OOM: prev BoardState (%zu bytes)", sizeof(BoardState));
    logEntry.panelAction = "skipped(oom)";
    return false;
  }
  const bool hadPrevState = loadBoardState(*prevState);

  const long remaining = static_cast<long>(netDeadlineMs - millis());
  if (remaining <= 0) {
    logEntry.panelAction = "skipped(timeout)";
    return false;
  }

  http.setTimeout(static_cast<uint32_t>(remaining));
  if (!http.begin(metaUrl)) {
    logEntry.panelAction = "skipped(cfg)";
    return false;
  }
  if (!http.connect(shouldAbort)) {
    logEntry.httpStatus = -1;
    logEntry.panelAction = (http.aborted() || shouldAbort()) ? "skipped(timeout)" : "skipped(net)";
    http.end();
    return false;
  }

  if (!cfg.token.empty()) {
    http.addHeader("X-Board-Token", cfg.token);
  }

  std::string metaBody;
  metaBody.reserve(4096u);
  bool metaOverflow = false;
  const int metaStatus = http.GET(
      [&](const uint8_t* data, const size_t len) {
        if (http.getStatus() != 200) return false;
        if (len > MAX_META_BODY_BYTES || metaBody.size() > MAX_META_BODY_BYTES - len) {
          metaOverflow = true;
          return false;
        }
        metaBody.append(reinterpret_cast<const char*>(data), len);
        return true;
      },
      shouldAbort);

  logEntry.httpStatus = metaStatus;
  logEntry.bytesReceived += metaBody.size();

  if (metaStatus == 401) {
    logEntry.panelAction = "skipped(401)";
    http.end();
    return false;
  }
  if (metaStatus < 0) {
    logEntry.panelAction = (http.aborted() || shouldAbort()) ? "skipped(timeout)" : "skipped(net)";
    http.end();
    return false;
  }
  if (metaStatus != 200) {
    std::snprintf(reasonBuf, reasonBufSize, "skipped(meta_%d)", metaStatus);
    logEntry.panelAction = reasonBuf;
    http.end();
    return false;
  }
  if (metaOverflow || http.aborted() || !http.responseComplete()) {
    logEntry.panelAction = "skipped(bad_meta)";
    http.end();
    return false;
  }

  auto meta = makeUniqueNoThrow<MetaInfo>();
  if (!meta) {
    LOG_ERR("DASH", "OOM: MetaInfo (%zu bytes)", sizeof(MetaInfo));
    logEntry.panelAction = "skipped(oom)";
    http.end();
    return false;
  }
  const bool metaParsed = parseMetaPayload(metaBody, *meta);
  std::string().swap(metaBody);
  if (!metaParsed) {
    logEntry.panelAction = "skipped(bad_meta)";
    http.end();
    return false;
  }

  // Server meta next_wake_seconds is the single source of truth for wake cadence.
  if (meta->nextWakeSeconds > 0u) {
    outSleepSeconds = clampIntervalSeconds(meta->nextWakeSeconds);
  }

  auto nextState = makeUniqueNoThrow<BoardState>();
  if (!nextState) {
    LOG_ERR("DASH", "OOM: next BoardState (%zu bytes)", sizeof(BoardState));
    logEntry.panelAction = "skipped(oom)";
    http.end();
    return false;
  }
  nextState->pageCount = meta->pageCount;
  nextState->pageTotal = meta->pageTotal;
  nextState->swipeCount = meta->swipeCount;
  nextState->swipePages = meta->swipePages;
  nextState->showPage = meta->showPage;
  nextState->lastDisplayedPage =
      (hadPrevState && prevState->lastDisplayedPage >= 1u && prevState->lastDisplayedPage <= meta->pageTotal)
          ? prevState->lastDisplayedPage
          : meta->showPage;
  nextState->nextWakeSeconds = outSleepSeconds;
  nextState->nextPageAt = meta->nextPageAt;
  nextState->orientation = meta->orientation;
  nextState->lastWifiRssi = wifiRssi;
  nextState->lastWakeCause = wakeCause ? wakeCause : "timer";
  nextState->titles = meta->titles;

  const char* failReason = "skipped(net)";

  for (uint8_t i = 0; i < meta->pageTotal; ++i) {
    const uint8_t pageNum = static_cast<uint8_t>(i + 1u);
    const std::string& prevEtag = hadPrevState ? prevState->etags[i] : std::string{};
    const std::string& inlineEtag = meta->inlineEtags[i];

    if (!inlineEtag.empty() && !prevEtag.empty() && inlineEtag == prevEtag &&
        hasValidCachedPage(pageNum, meta->orientation)) {
      nextState->etags[i] = prevEtag;
      continue;
    }

    std::string newEtag;
    int pageStatus = 0;
    if (!downloadSinglePage(http, cfg, pageNum, meta->orientation, prevEtag, netDeadlineMs, shouldAbort, newEtag,
                            logEntry.bytesReceived, pageStatus, failReason, reasonBuf, reasonBufSize)) {
      logEntry.httpStatus = pageStatus;
      logEntry.panelAction = failReason;
      http.end();
      return false;
    }
    logEntry.httpStatus = pageStatus;
    if (!newEtag.empty()) {
      nextState->etags[i] = newEtag;
    } else if (!inlineEtag.empty()) {
      nextState->etags[i] = inlineEtag;
    } else {
      nextState->etags[i] = prevEtag;
    }
  }

  http.end();

  for (uint8_t stale = static_cast<uint8_t>(meta->pageTotal + 1u); stale <= MAX_PAGES; ++stale) {
    char stalePath[48];
    if (buildPageFilePath(stale, stalePath, sizeof(stalePath)) && Storage.exists(stalePath)) {
      Storage.remove(stalePath);
    }
  }

  char syncTs[28];
  uint64_t syncEpoch = 0;
  formatUtcTimestamp(syncTs, sizeof(syncTs), &syncEpoch);
  nextState->lastSyncEpoch = syncEpoch;
  nextState->lastSyncTime = syncTs;

  if (!saveBoardState(*nextState) || !saveBoardRegions(meta->regions) ||
      !hasValidCachedPage(nextState->showPage, meta->orientation)) {
    logEntry.panelAction = "skipped(sd)";
    return false;
  }

  outState = std::move(*nextState);
  outRegions = std::move(meta->regions);
  return true;
}

bool syncBoardFromServer(const WifiJoinFn joinWifi, const char* wakeCause, WakeLogEntry& logEntry, char* reasonBuf,
                         const size_t reasonBufSize, BoardState& outState, uint32_t& outSleepSeconds) {
  const Config& cfg = getConfig();
  outSleepSeconds = resolveSleepSeconds(cfg);

  const std::string metaUrl = buildMetaUrl(cfg.baseUrl, cfg.orientation);
  if (metaUrl.empty() || !joinWifi) {
    logEntry.wifiResult = "skip_cfg";
    logEntry.panelAction = "skipped(cfg)";
    return false;
  }

  if (!Storage.ensureDirectoryExists(BOARD_DIR)) {
    logEntry.wifiResult = "skip";
    logEntry.panelAction = "skipped(sd)";
    return false;
  }

  ScopedWifiTeardown wifiTeardown;

  const unsigned long netStartMs = millis();
  const unsigned long netDeadlineMs = netStartMs + SYNC_NETWORK_BUDGET_MS;
  const bool joined = joinWifi(netDeadlineMs);
  logEntry.wifiMs = millis() - netStartMs;
  if (!joined) {
    logEntry.wifiResult = "fail";
    logEntry.panelAction = "skipped(wifi)";
    return false;
  }
  logEntry.wifiResult = "ok";
  const int16_t wifiRssi = readWifiRssi();

  WifiPowerSaveGuard psGuard;
  auto httpPtr = makeUniqueNoThrow<freeink::SecureHttpClient>();
  if (!httpPtr) {
    LOG_ERR("DASH", "OOM: SecureHttpClient (%zu bytes)", sizeof(freeink::SecureHttpClient));
    logEntry.panelAction = "skipped(oom)";
    return false;
  }

  freeink::SecureHttpClient& http = *httpPtr;
  http.setUserAgent("CrossPoint-Dashboard");
  http.setInsecure();
  http.setReserveFullRecord(true);
  http.setReuse(true);

  const auto shouldAbort = [netDeadlineMs]() {
    resetTaskWatchdogIfSubscribed();
    return static_cast<long>(millis() - netDeadlineMs) >= 0;
  };

  auto regions = makeUniqueNoThrow<BoardRegions>();
  if (!regions) {
    LOG_ERR("DASH", "OOM: BoardRegions (%zu bytes)", sizeof(BoardRegions));
    logEntry.panelAction = "skipped(oom)";
    return false;
  }

  return syncBoardOverHttp(http, cfg, wifiRssi, wakeCause ? wakeCause : "timer", /*forceRefresh=*/false, netDeadlineMs,
                           shouldAbort, logEntry, reasonBuf, reasonBufSize, outState, *regions, outSleepSeconds);
}

InteractiveResultStatus mapSyncFailureToInteractive(const char* panelAction) {
  if (!panelAction) return InteractiveResultStatus::ServerError;
  if (std::strcmp(panelAction, "skipped(cfg)") == 0) return InteractiveResultStatus::ConfigError;
  if (std::strcmp(panelAction, "skipped(wifi)") == 0) return InteractiveResultStatus::WifiFailed;
  if (std::strcmp(panelAction, "skipped(401)") == 0) return InteractiveResultStatus::AuthFailed;
  if (std::strcmp(panelAction, "skipped(timeout)") == 0) return InteractiveResultStatus::Timeout;
  if (std::strcmp(panelAction, "skipped(sd)") == 0) return InteractiveResultStatus::StorageError;
  if (std::strcmp(panelAction, "skipped(oom)") == 0) return InteractiveResultStatus::Oom;
  return InteractiveResultStatus::ServerError;
}

bool parseActionStatusIsAlreadyDone(const std::string& body) {
  if (body.empty()) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  const char* st = doc["status"].is<const char*>() ? doc["status"].as<const char*>() : "";
  return st && std::strcmp(st, "already_done") == 0;
}

}  // namespace

void setInteractiveWifiJoiner(const WifiJoinFn joinWifi) { gInteractiveWifiJoiner = joinWifi; }

InteractiveResult runInteractiveRefresh(BoardState& outState, BoardRegions& outRegions) {
  initRtcStateIfInvalid();
  reloadConfig();
  const Config& cfg = getConfig();
  const unsigned long startMs = millis();

  char ts[28];
  formatUtcTimestamp(ts, sizeof(ts));

  WakeLogEntry logEntry;
  logEntry.timestamp = ts;
  logEntry.wakeCause = "refresh";
  logEntry.powerSource = currentPowerSource(gpio);
  logEntry.refreshMode = "none";

  uint16_t bat = 0;
  const bool batValid = powerManager.readBatteryPercentage(bat);
  logEntry.batteryValid = batValid;
  logEntry.batteryPercent = bat;
  if (batValid && rtcState.lastBatteryPercent >= 0) {
    logEntry.hasBatteryDrop = true;
    logEntry.batteryDropPercent = static_cast<int>(rtcState.lastBatteryPercent) - static_cast<int>(bat);
  }
  if (batValid) {
    rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
  }

  InteractiveResult result;
  uint32_t nextSleepSeconds = resolveSleepSeconds(cfg);
  char reasonBuf[40] = {};

  const std::string metaUrl = buildMetaUrl(cfg.baseUrl, cfg.orientation, true);
  if (metaUrl.empty() || !gInteractiveWifiJoiner) {
    logEntry.wifiResult = "skip_cfg";
    logEntry.panelAction = "skipped(cfg)";
    result.status = InteractiveResultStatus::ConfigError;
  } else if (!Storage.ensureDirectoryExists(BOARD_DIR)) {
    logEntry.wifiResult = "skip";
    logEntry.panelAction = "skipped(sd)";
    result.status = InteractiveResultStatus::StorageError;
  } else {
    ScopedWifiTeardown wifiTeardown;
    const unsigned long netStartMs = millis();
    const unsigned long netDeadlineMs = netStartMs + SYNC_NETWORK_BUDGET_MS;
    const bool joined = gInteractiveWifiJoiner(netDeadlineMs);
    logEntry.wifiMs = millis() - netStartMs;
    if (!joined) {
      logEntry.wifiResult = "fail";
      logEntry.panelAction = "skipped(wifi)";
      result.status = InteractiveResultStatus::WifiFailed;
    } else {
      logEntry.wifiResult = "ok";
      const int16_t wifiRssi = readWifiRssi();

      WifiPowerSaveGuard psGuard;
      auto httpPtr = makeUniqueNoThrow<freeink::SecureHttpClient>();
      if (!httpPtr) {
        logEntry.panelAction = "skipped(oom)";
        result.status = InteractiveResultStatus::Oom;
      } else {
        freeink::SecureHttpClient& http = *httpPtr;
        http.setUserAgent("CrossPoint-Dashboard");
        http.setInsecure();
        http.setReserveFullRecord(true);
        http.setReuse(true);
        const auto shouldAbort = [netDeadlineMs]() {
          resetTaskWatchdogIfSubscribed();
          return static_cast<long>(millis() - netDeadlineMs) >= 0;
        };
        if (syncBoardOverHttp(http, cfg, wifiRssi, "interactive_refresh", /*forceRefresh=*/true, netDeadlineMs,
                              shouldAbort, logEntry, reasonBuf, sizeof(reasonBuf), outState, outRegions,
                              nextSleepSeconds)) {
          logEntry.refreshMode = "full";
          logEntry.panelAction = "refreshed";
          result.status = InteractiveResultStatus::Ok;
          result.httpStatus = 200;
        } else {
          result.status = mapSyncFailureToInteractive(logEntry.panelAction);
          result.httpStatus = logEntry.httpStatus;
        }
      }
    }
  }

  logEntry.sleepSeconds = nextSleepSeconds;
  logEntry.totalMs = millis() - startMs;
  logCycleResult(logEntry, /*writeToSd=*/true);
  rtcState.lastIntervalSeconds = nextSleepSeconds;
  return result;
}

// Shared POST /action runner for tap actions. The navigate and reminder_done
// paths differ only in the payload and the wake-log/status bookkeeping: both
// post, then refetch meta with force=1 so the server's choice (pinned page or
// updated reminder state) drives what gets painted. Any failure leaves the
// current page on screen untouched and maps to the existing popup statuses.
static InteractiveResult runInteractiveActionPayload(const std::string& payload, const bool isNavigate,
                                                     BoardState& outState, BoardRegions& outRegions) {
  initRtcStateIfInvalid();
  reloadConfig();
  const Config& cfg = getConfig();
  const unsigned long startMs = millis();

  char ts[28];
  formatUtcTimestamp(ts, sizeof(ts));

  WakeLogEntry logEntry;
  logEntry.timestamp = ts;
  logEntry.wakeCause = "action";
  logEntry.powerSource = currentPowerSource(gpio);
  logEntry.refreshMode = "none";

  uint16_t bat = 0;
  const bool batValid = powerManager.readBatteryPercentage(bat);
  logEntry.batteryValid = batValid;
  logEntry.batteryPercent = bat;
  if (batValid && rtcState.lastBatteryPercent >= 0) {
    logEntry.hasBatteryDrop = true;
    logEntry.batteryDropPercent = static_cast<int>(rtcState.lastBatteryPercent) - static_cast<int>(bat);
  }
  if (batValid) {
    rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
  }

  InteractiveResult result;
  uint32_t nextSleepSeconds = resolveSleepSeconds(cfg);
  char reasonBuf[40] = {};

  const std::string actionUrl = buildActionUrl(cfg.baseUrl);
  if (actionUrl.empty() || payload.empty() || !gInteractiveWifiJoiner) {
    logEntry.wifiResult = "skip_cfg";
    logEntry.panelAction = "skipped(cfg)";
    result.status = InteractiveResultStatus::ConfigError;
  } else if (!Storage.ensureDirectoryExists(BOARD_DIR)) {
    logEntry.wifiResult = "skip";
    logEntry.panelAction = "skipped(sd)";
    result.status = InteractiveResultStatus::StorageError;
  } else {
    ScopedWifiTeardown wifiTeardown;
    const unsigned long netStartMs = millis();
    const unsigned long netDeadlineMs = netStartMs + SYNC_NETWORK_BUDGET_MS;
    const bool joined = gInteractiveWifiJoiner(netDeadlineMs);
    logEntry.wifiMs = millis() - netStartMs;
    if (!joined) {
      logEntry.wifiResult = "fail";
      logEntry.panelAction = "skipped(wifi)";
      result.status = InteractiveResultStatus::WifiFailed;
    } else {
      logEntry.wifiResult = "ok";
      const int16_t wifiRssi = readWifiRssi();

      WifiPowerSaveGuard psGuard;
      auto httpPtr = makeUniqueNoThrow<freeink::SecureHttpClient>();
      if (!httpPtr) {
        logEntry.panelAction = "skipped(oom)";
        result.status = InteractiveResultStatus::Oom;
      } else {
        freeink::SecureHttpClient& http = *httpPtr;
        http.setUserAgent("CrossPoint-Dashboard");
        http.setInsecure();
        http.setReserveFullRecord(true);
        http.setReuse(true);
        const auto shouldAbort = [netDeadlineMs]() {
          resetTaskWatchdogIfSubscribed();
          return static_cast<long>(millis() - netDeadlineMs) >= 0;
        };

        const long remaining = static_cast<long>(netDeadlineMs - millis());
        if (remaining <= 0) {
          logEntry.panelAction = "skipped(timeout)";
          result.status = InteractiveResultStatus::Timeout;
        } else if (!http.begin(actionUrl)) {
          logEntry.panelAction = "skipped(cfg)";
          result.status = InteractiveResultStatus::ConfigError;
        } else {
          http.setTimeout(static_cast<uint32_t>(remaining));
          if (!http.connect(shouldAbort)) {
            logEntry.httpStatus = -1;
            const bool timedOut = http.aborted() || shouldAbort();
            logEntry.panelAction = timedOut ? "skipped(timeout)" : "skipped(net)";
            result.status = timedOut ? InteractiveResultStatus::Timeout : InteractiveResultStatus::ServerError;
            result.httpStatus = -1;
            http.end();
          } else {
            http.addHeader("Content-Type", "application/json");
            if (!cfg.token.empty()) {
              http.addHeader("X-Board-Token", cfg.token);
            }
            std::string respBody;
            respBody.reserve(256u);
            bool overflow = false;
            const int postStatus = http.sendRequest(
                "POST", reinterpret_cast<const uint8_t*>(payload.data()), payload.size(),
                [&](const uint8_t* data, const size_t len) {
                  if (len > MAX_ACTION_BODY_BYTES || respBody.size() > MAX_ACTION_BODY_BYTES - len) {
                    overflow = true;
                    return false;
                  }
                  respBody.append(reinterpret_cast<const char*>(data), len);
                  return true;
                },
                shouldAbort);

            logEntry.httpStatus = postStatus;
            logEntry.bytesReceived += respBody.size();
            result.httpStatus = postStatus;

            if (postStatus == 401) {
              logEntry.panelAction = "skipped(401)";
              result.status = InteractiveResultStatus::AuthFailed;
              http.end();
            } else if (postStatus < 0) {
              const bool timedOut = http.aborted() || shouldAbort();
              logEntry.panelAction = timedOut ? "skipped(timeout)" : "skipped(net)";
              result.status = timedOut ? InteractiveResultStatus::Timeout : InteractiveResultStatus::ServerError;
              http.end();
            } else if (postStatus == 200 && !overflow) {
              const bool alreadyDone = !isNavigate && parseActionStatusIsAlreadyDone(respBody);
              std::string().swap(respBody);
              if (syncBoardOverHttp(http, cfg, wifiRssi, "interactive_action", /*forceRefresh=*/true, netDeadlineMs,
                                    shouldAbort, logEntry, reasonBuf, sizeof(reasonBuf), outState, outRegions,
                                    nextSleepSeconds)) {
                logEntry.refreshMode = "full";
                if (isNavigate) {
                  logEntry.panelAction = "navigated";
                  result.status = InteractiveResultStatus::Ok;
                } else {
                  logEntry.panelAction = alreadyDone ? "already_done" : "action_done";
                  result.status = alreadyDone ? InteractiveResultStatus::AlreadyDone : InteractiveResultStatus::Ok;
                }
                result.httpStatus = 200;
              } else {
                result.status = mapSyncFailureToInteractive(logEntry.panelAction);
                result.httpStatus = logEntry.httpStatus;
              }
            } else if (postStatus == 404 || postStatus == 409) {
              std::string().swap(respBody);
              // Refresh stale board pages so the UI reflects server state even on conflict.
              syncBoardOverHttp(http, cfg, wifiRssi, "interactive_conflict", /*forceRefresh=*/true, netDeadlineMs,
                                shouldAbort, logEntry, reasonBuf, sizeof(reasonBuf), outState, outRegions,
                                nextSleepSeconds);
              logEntry.panelAction = "conflict";
              result.status = InteractiveResultStatus::Conflict;
              result.httpStatus = postStatus;
            } else {
              std::snprintf(reasonBuf, sizeof(reasonBuf), "skipped(act_%d)", postStatus);
              logEntry.panelAction = reasonBuf;
              result.status = InteractiveResultStatus::ServerError;
              http.end();
            }
          }
        }
      }
    }
  }

  logEntry.sleepSeconds = nextSleepSeconds;
  logEntry.totalMs = millis() - startMs;
  logCycleResult(logEntry, /*writeToSd=*/true);
  rtcState.lastIntervalSeconds = nextSleepSeconds;
  return result;
}

InteractiveResult runInteractiveCompleteReminder(const int32_t reminderId, const int32_t occurrenceId,
                                                 BoardState& outState, BoardRegions& outRegions) {
  return runInteractiveActionPayload(buildReminderDonePayload(reminderId, occurrenceId), /*isNavigate=*/false, outState,
                                     outRegions);
}

InteractiveResult runInteractiveNavigate(const std::string_view pageTarget, BoardState& outState,
                                         BoardRegions& outRegions) {
  return runInteractiveActionPayload(buildNavigatePayload(pageTarget), /*isNavigate=*/true, outState, outRegions);
}

void handleStorageFailureOnTimerWake(HalGPIO& gpio) {
  if (rtcState.magic != DASHBOARD_RTC_MAGIC || rtcState.armed == 0 || rtcState.wakeInProgress != 0 ||
      rtcState.lastIntervalSeconds < MIN_INTERVAL_SECONDS) {
    return;
  }
  initRtcStateIfInvalid();

  char ts[28];
  formatUtcTimestamp(ts, sizeof(ts));

  const uint32_t sleepSec = clampIntervalSeconds(rtcState.lastIntervalSeconds);
  uint16_t bat = 0;
  const bool batValid = powerManager.readBatteryPercentage(bat);
  WakeLogEntry entry;
  entry.timestamp = ts;
  entry.wakeCause = "timer";
  entry.batteryValid = batValid;
  entry.batteryPercent = bat;
  if (batValid && rtcState.lastBatteryPercent >= 0) {
    entry.hasBatteryDrop = true;
    entry.batteryDropPercent = static_cast<int>(rtcState.lastBatteryPercent) - static_cast<int>(bat);
  }
  if (batValid) {
    rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
  }
  entry.powerSource = currentPowerSource(gpio);
  entry.wifiResult = "skip";
  entry.refreshMode = "none";
  entry.sleepSeconds = sleepSec;
  entry.panelAction = "skipped(sd_mount)";
  entry.totalMs = millis();
  logCycleResult(entry, /*writeToSd=*/false);

#ifdef ENABLE_SERIAL_LOG
  logSerial.flush();
#endif
  halTiltSensor.deepSleep();
  powerManager.startDeepSleep(gpio, /*wakeOnHeldButton=*/false, intervalSecondsToUs(sleepSec));
}

void onBootWithStorage(const HalGPIO::WakeupReason wakeupReason, const bool rebootedFromPanic) {
  initRtcStateIfInvalid();
  reloadConfig();
  const char* wakeCause = wakeupReasonToString(wakeupReason);
  setLastWakeCause(wakeCause);

  if (wakeupReason != HalGPIO::WakeupReason::Timer && rtcState.wakeInProgress != 0) {
    LOG_ERR("DASH", "Recovered from incomplete timer wake (reset=%d, panic=%d)", static_cast<int>(esp_reset_reason()),
            rebootedFromPanic ? 1 : 0);
    rtcState.wakeInProgress = 0;

    char ts[28];
    formatUtcTimestamp(ts, sizeof(ts));
    WakeLogEntry entry;
    entry.timestamp = ts;
    entry.wakeCause = "recovery";
    entry.powerSource = currentPowerSource(gpio);
    entry.wifiResult = "skip";
    entry.refreshMode = "none";
    entry.sleepSeconds = resolveSleepSeconds(getConfig());
    entry.panelAction = "skipped(crash_recovery)";
    entry.totalMs = millis();
    logCycleResult(entry, /*writeToSd=*/true);
  } else if (wakeupReason != HalGPIO::WakeupReason::Timer && getConfig().enabled) {
    char ts[28];
    formatUtcTimestamp(ts, sizeof(ts));
    uint16_t bat = 0;
    const bool batValid = powerManager.readBatteryPercentage(bat);
    WakeLogEntry entry;
    entry.timestamp = ts;
    entry.wakeCause = wakeCause;
    entry.batteryValid = batValid;
    entry.batteryPercent = bat;
    if (batValid && rtcState.lastBatteryPercent >= 0) {
      entry.hasBatteryDrop = true;
      entry.batteryDropPercent = static_cast<int>(rtcState.lastBatteryPercent) - static_cast<int>(bat);
    }
    if (batValid) {
      rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
    }
    entry.powerSource = currentPowerSource(gpio);
    entry.wifiResult = "skip";
    entry.refreshMode = "full";
    entry.sleepSeconds = resolveSleepSeconds(getConfig());
    entry.panelAction = "interactive";
    entry.totalMs = millis();
    logCycleResult(entry, /*writeToSd=*/true);
  }
}

void runTimerWake(HalGPIO& gpio, GfxRenderer& renderer, const PrepareDisplayFn prepareDisplay,
                  const WifiJoinFn joinWifi) {
  initRtcStateIfInvalid();
  const Config& cfg = getConfig();

  if (!cfg.enabled) {
    rtcState.armed = 0;
    rtcState.wakeInProgress = 0;
    return;
  }

  if (rtcState.wakeInProgress != 0) {
    LOG_ERR("DASH", "Repeated timer-wake entry detected; falling through to normal boot");
    rtcState.armed = 0;
    rtcState.wakeInProgress = 0;
    char ts[28];
    formatUtcTimestamp(ts, sizeof(ts));
    WakeLogEntry entry;
    entry.timestamp = ts;
    entry.wakeCause = "timer";
    entry.wifiResult = "skip";
    entry.sleepSeconds = resolveSleepSeconds(cfg);
    entry.panelAction = "skipped(boot_loop_guard)";
    entry.totalMs = millis();
    logCycleResult(entry, /*writeToSd=*/true);
    return;
  }

  ScopedHangWatchdog watchdog;
  rtcState.armed = 1;
  rtcState.wakeInProgress = 1;

  char ts[28];
  formatUtcTimestamp(ts, sizeof(ts));

  WakeLogEntry logEntry;
  logEntry.timestamp = ts;
  logEntry.wakeCause = "timer";
  logEntry.powerSource = currentPowerSource(gpio);
  logEntry.refreshMode = "none";

  uint16_t bat = 0;
  const bool batValid = powerManager.readBatteryPercentage(bat);
  logEntry.batteryValid = batValid;
  logEntry.batteryPercent = bat;
  if (batValid && rtcState.lastBatteryPercent >= 0) {
    logEntry.hasBatteryDrop = true;
    logEntry.batteryDropPercent = static_cast<int>(rtcState.lastBatteryPercent) - static_cast<int>(bat);
  }
  if (batValid) {
    rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
  }

  bool syncOk = false;
  auto newState = makeUniqueNoThrow<BoardState>();
  uint32_t nextSleepSeconds = resolveSleepSeconds(cfg);
  char reasonBuf[40] = {};

  if (!newState) {
    LOG_ERR("DASH", "OOM: timer-wake BoardState (%zu bytes)", sizeof(BoardState));
    logEntry.panelAction = "skipped(oom)";
  } else if (batValid && bat < cfg.minBatteryPercent) {
    logEntry.wifiResult = "skip_low_bat";
    logEntry.panelAction = "skipped(low_bat)";
  } else {
    syncOk =
        syncBoardFromServer(joinWifi, "timer", logEntry, reasonBuf, sizeof(reasonBuf), *newState, nextSleepSeconds);
  }

  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }

  if (syncOk && newState) {
    if (prepareDisplay) {
      prepareDisplay();
    }
    if (DashboardActivity::drawPageToRenderer(renderer, *newState, newState->showPage, HalDisplay::FULL_REFRESH,
                                              /*failClosedOnMissingBmp=*/true)) {
      logEntry.paintedPage = newState->showPage;
      logEntry.refreshMode = "full";
      logEntry.panelAction = "painted";
    } else {
      logEntry.refreshMode = "none";
      logEntry.panelAction = "skipped(render_fail)";
    }
    display.deepSleep();
  }

  logEntry.sleepSeconds = nextSleepSeconds;
  logEntry.totalMs = millis();
  logCycleResult(logEntry, /*writeToSd=*/true);

#ifdef ENABLE_SERIAL_LOG
  logSerial.flush();
#endif

  rtcState.wakeInProgress = 0;
  rtcState.lastIntervalSeconds = nextSleepSeconds;
  watchdog.stop();

  halTiltSensor.deepSleep();
  Storage.prepareForDeepSleep();
  powerManager.startDeepSleep(gpio, /*wakeOnHeldButton=*/false, intervalSecondsToUs(nextSleepSeconds));
}

uint64_t prepareForNormalDeepSleep(const HalPowerManager& pm) {
  initRtcStateIfInvalid();
  const Config& cfg = getConfig();
  if (!cfg.enabled) {
    rtcState.armed = 0;
    return 0;
  }
  const uint32_t sleepSeconds = resolveSleepSeconds(cfg);
  rtcState.armed = 1;
  rtcState.wakeInProgress = 0;
  rtcState.lastIntervalSeconds = sleepSeconds;
  uint16_t bat = 0;
  if (pm.readBatteryPercentage(bat)) {
    rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
  }
  return intervalSecondsToUs(sleepSeconds);
}

uint64_t pendingTimerWakeUs() {
  initRtcStateIfInvalid();
  const Config& cfg = getConfig();
  if (!cfg.enabled) {
    rtcState.armed = 0;
    return 0;
  }
  const uint32_t sleepSeconds = resolveSleepSeconds(cfg);
  rtcState.armed = 1;
  rtcState.wakeInProgress = 0;
  rtcState.lastIntervalSeconds = sleepSeconds;
  return intervalSecondsToUs(sleepSeconds);
}

ManualSyncResult runManualSync() {
  initRtcStateIfInvalid();
  reloadConfig();
  const Config& cfg = getConfig();

  const unsigned long startMs = millis();
  char ts[28];
  formatUtcTimestamp(ts, sizeof(ts));

  WakeLogEntry logEntry;
  logEntry.timestamp = ts;
  logEntry.wakeCause = "manual";
  logEntry.powerSource = currentPowerSource(gpio);
  logEntry.refreshMode = "none";

  uint16_t bat = 0;
  const bool batValid = powerManager.readBatteryPercentage(bat);
  logEntry.batteryValid = batValid;
  logEntry.batteryPercent = bat;
  if (batValid && rtcState.lastBatteryPercent >= 0) {
    logEntry.hasBatteryDrop = true;
    logEntry.batteryDropPercent = static_cast<int>(rtcState.lastBatteryPercent) - static_cast<int>(bat);
  }
  if (batValid) {
    rtcState.lastBatteryPercent = static_cast<int16_t>(bat);
  }

  ManualSyncResult result;
  auto newState = makeUniqueNoThrow<BoardState>();
  uint32_t nextSleepSeconds = resolveSleepSeconds(cfg);
  char reasonBuf[40] = {};

  if (!newState) {
    LOG_ERR("DASH", "OOM: manual-sync BoardState (%zu bytes)", sizeof(BoardState));
    logEntry.panelAction = "skipped(oom)";
    std::snprintf(result.message, sizeof(result.message), "Sync failed: oom");
  } else {
    const bool syncOk = syncBoardFromServer(gInteractiveWifiJoiner, "manual", logEntry, reasonBuf, sizeof(reasonBuf),
                                            *newState, nextSleepSeconds);

    if (syncOk) {
      setLastWakeCause("manual");
      rtcState.lastIntervalSeconds = nextSleepSeconds;
      logEntry.paintedPage = newState->showPage;
      logEntry.refreshMode = "full";
      logEntry.panelAction = "synced(manual)";
      result.ok = true;
      result.showPage = newState->showPage;
    } else {
      const char* reason = logEntry.panelAction ? logEntry.panelAction : "error";
      std::snprintf(result.message, sizeof(result.message), "Sync failed: %s", reason);
    }
  }

  logEntry.sleepSeconds = nextSleepSeconds;
  logEntry.totalMs = millis() - startMs;
  logCycleResult(logEntry, /*writeToSd=*/true);
  return result;
}

}  // namespace dashboard

#endif  // CROSSPOINT_DASHBOARD_ENABLED
