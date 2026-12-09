#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dashboard {

inline constexpr uint32_t DEFAULT_INTERVAL_SECONDS = 3u * 3600u;
inline constexpr uint32_t MIN_INTERVAL_SECONDS = 900u;
inline constexpr uint32_t MAX_INTERVAL_SECONDS = 24u * 3600u;
inline constexpr uint8_t DEFAULT_MIN_BATTERY_PERCENT = 20u;
inline constexpr uint8_t MIN_BATTERY_FLOOR_PERCENT = 20u;
inline constexpr uint8_t MAX_BATTERY_FLOOR_PERCENT = 50u;
inline constexpr uint8_t DEFAULT_FULL_REFRESH_EVERY = 8u;
inline constexpr uint8_t MIN_FULL_REFRESH_EVERY = 1u;
inline constexpr uint8_t MAX_FULL_REFRESH_EVERY = 50u;
inline constexpr uint8_t MAX_PAGES = 16u;
inline constexpr int INDICATOR_BAR_HEIGHT = 24;
inline constexpr size_t MAX_PAGE_REGIONS = 24u;
inline constexpr size_t MAX_REGION_LABEL_LEN = 96u;
inline constexpr size_t MAX_REGION_TITLE_LEN = 64u;
inline constexpr size_t MAX_NAV_TARGET_LEN = 32u;
inline constexpr std::string_view NAV_TARGET_TRANSACTIONS_DETAIL = "transactions_detail";
inline constexpr std::string_view NAV_TARGET_SPENDING = "spending";

// Physical page numbers. The transactions timeline (2) is tap-only: it is
// reached from Spending's link and never appears in the swipe ring.
inline constexpr uint8_t PAGE_REMINDERS = 1;
inline constexpr uint8_t PAGE_TRANSACTIONS = 2;
inline constexpr uint8_t PAGE_SPENDING = 3;
inline constexpr uint8_t PAGE_EVENING_WRAP = 4;

inline constexpr size_t MAX_BMP_BYTES = 128u * 1024u;
inline constexpr int EXPECTED_BMP_WIDTH = 480;
inline constexpr int EXPECTED_BMP_HEIGHT = 800;
inline constexpr int EXPECTED_BMP_STRIDE = 60;
inline constexpr int LANDSCAPE_BMP_WIDTH = 800;
inline constexpr int LANDSCAPE_BMP_HEIGHT = 480;
inline constexpr int LANDSCAPE_BMP_STRIDE = 100;
inline constexpr size_t EXPECTED_BMP_PIXEL_BYTES =
    static_cast<size_t>(EXPECTED_BMP_STRIDE) * static_cast<size_t>(EXPECTED_BMP_HEIGHT);
inline constexpr size_t MIN_BMP_HEADER_BYTES = 54u;

inline constexpr size_t MAX_URL_LEN = 256u;
inline constexpr size_t MAX_TOKEN_LEN = 256u;
inline constexpr size_t MAX_ETAG_LEN = 128u;
inline constexpr uint64_t MIN_VALID_EPOCH = 1700000000ULL;

enum class Orientation : uint8_t {
  Auto = 0,
  Portrait = 1,
  Landscape = 2,
};

inline const char* orientationToString(const Orientation orientation) {
  switch (orientation) {
    case Orientation::Auto:
      return "auto";
    case Orientation::Portrait:
      return "portrait";
    case Orientation::Landscape:
      return "landscape";
  }
  return "auto";
}

inline std::optional<Orientation> tryParseOrientation(const std::string_view raw) {
  auto iequals = [](const std::string_view a, const std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
      const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + ('a' - 'A')) : a[i];
      if (ca != b[i]) return false;
    }
    return true;
  };
  if (iequals(raw, "portrait")) return Orientation::Portrait;
  if (iequals(raw, "landscape")) return Orientation::Landscape;
  if (iequals(raw, "auto")) return Orientation::Auto;
  return std::nullopt;
}

inline Orientation parseOrientation(const std::string_view raw, const Orientation fallback = Orientation::Auto) {
  return tryParseOrientation(raw).value_or(fallback);
}

inline Orientation resolveCanvasOrientation(const Orientation stateOrientation, const Orientation configOrientation) {
  if (configOrientation == Orientation::Portrait || configOrientation == Orientation::Landscape) {
    return configOrientation;
  }
  return (stateOrientation == Orientation::Landscape) ? Orientation::Landscape : Orientation::Portrait;
}

inline void expectedBmpDimensions(const Orientation canvasOrientation, int& width, int& height, int& stride) {
  if (canvasOrientation == Orientation::Landscape) {
    width = LANDSCAPE_BMP_WIDTH;
    height = LANDSCAPE_BMP_HEIGHT;
    stride = LANDSCAPE_BMP_STRIDE;
  } else {
    width = EXPECTED_BMP_WIDTH;
    height = EXPECTED_BMP_HEIGHT;
    stride = EXPECTED_BMP_STRIDE;
  }
}

struct Config {
  bool enabled = false;
  std::string baseUrl;
  std::string token;
  uint32_t intervalSeconds = DEFAULT_INTERVAL_SECONDS;
  uint8_t minBatteryPercent = DEFAULT_MIN_BATTERY_PERCENT;
  Orientation orientation = Orientation::Auto;
  uint8_t fullRefreshEvery = DEFAULT_FULL_REFRESH_EVERY;
};

struct BoardState {
  // Pages the clock schedule rotates through: the swipe range. Pages whose meta
  // entry has scheduled:false (the tap-only transactions page) are not
  // counted here, so a swipe can never land on them.
  uint8_t pageCount = 0;
  // Ordered physical page numbers a plain swipe visits, as served in
  // meta.swipe_pages. Empty/zero entries mean "fall back to 1..pageCount" for
  // state files written by older firmware.
  std::array<uint8_t, MAX_PAGES> swipePages{};
  uint8_t swipeCount = 0;
  // Pages the server knows about (and that are cached on SD), including tap-only
  // pages. This is the range a page number may take when the server picks it via
  // meta.show_page. 0 means "same as pageCount" for state files written by older
  // firmware.
  uint8_t pageTotal = 0;
  uint8_t showPage = 1;
  uint8_t lastDisplayedPage = 1;
  uint32_t nextWakeSeconds = 0;
  std::string nextPageAt;
  uint64_t lastSyncEpoch = 0;
  std::string lastSyncTime;
  Orientation orientation = Orientation::Portrait;
  int16_t lastWifiRssi = 0;
  std::string lastWakeCause;
  std::array<std::string, MAX_PAGES> etags;
  std::array<std::string, MAX_PAGES> titles;
};

// Highest page number that may be displayed: every page the server listed, not
// just the scheduled ones. Swipes still cycle the ordered ring only.
inline uint8_t displayPageCount(const BoardState& state) {
  return (state.pageTotal > state.pageCount) ? state.pageTotal : state.pageCount;
}

// -- ordered swipe ring ----------------------------------------------------
// The ring can differ from 1..pageCount in order and contents: before 18:00 it
// is reminders -> spending, from 18:00 it is evening wrap -> reminders ->
// spending. The transactions page is always outside it.

inline uint8_t swipeRingCount(const BoardState& state) {
  if (state.swipeCount > 0u && state.swipeCount <= MAX_PAGES) return state.swipeCount;
  return (state.pageCount <= MAX_PAGES) ? state.pageCount : MAX_PAGES;
}

inline uint8_t swipePageAt(const BoardState& state, const uint8_t position1) {
  const uint8_t count = swipeRingCount(state);
  if (count == 0u || position1 < 1u || position1 > count) return 0u;
  if (state.swipeCount > 0u) {
    const uint8_t page = state.swipePages[static_cast<size_t>(position1 - 1u)];
    if (page >= 1u && page <= MAX_PAGES) return page;
  }
  return position1;  // legacy state: the ring was simply 1..pageCount
}

// 1-based position of ``page`` in the ring, or 0 when it is not a ring page.
inline uint8_t swipePosition(const BoardState& state, const uint8_t page) {
  const uint8_t count = swipeRingCount(state);
  for (uint8_t pos = 1u; pos <= count; ++pos) {
    if (swipePageAt(state, pos) == page) return pos;
  }
  return 0u;
}

inline uint8_t nextSwipePage(const BoardState& state, const uint8_t currentPage) {
  const uint8_t count = swipeRingCount(state);
  if (count == 0u) return 0u;
  const uint8_t pos = swipePosition(state, currentPage);
  if (pos == 0u) return swipePageAt(state, 1u);
  return swipePageAt(state, static_cast<uint8_t>((pos % count) + 1u));
}

inline uint8_t prevSwipePage(const BoardState& state, const uint8_t currentPage) {
  const uint8_t count = swipeRingCount(state);
  if (count == 0u) return 0u;
  const uint8_t pos = swipePosition(state, currentPage);
  if (pos == 0u) return swipePageAt(state, count);
  return swipePageAt(state, (pos <= 1u) ? count : static_cast<uint8_t>(pos - 1u));
}

enum class RegionAction : uint8_t {
  None = 0,
  Refresh = 1,
  ReminderDone = 2,
  Navigate = 3,
};

inline const char* regionActionToString(const RegionAction action) {
  switch (action) {
    case RegionAction::Refresh:
      return "refresh";
    case RegionAction::ReminderDone:
      return "reminder_done";
    case RegionAction::Navigate:
      return "navigate";
    case RegionAction::None:
    default:
      return "none";
  }
}

inline RegionAction parseRegionAction(const std::string_view raw) {
  if (raw == "refresh") return RegionAction::Refresh;
  if (raw == "reminder_done") return RegionAction::ReminderDone;
  if (raw == "navigate") return RegionAction::Navigate;
  return RegionAction::None;
}

// Only the two targets the server resolves (page 3 -> detail page, page 5 ->
// spending) are accepted; anything else is dropped at parse time so a bad board
// cannot send the device to an unknown page.
inline bool isKnownNavigateTarget(const std::string_view target) {
  return target == NAV_TARGET_TRANSACTIONS_DETAIL || target == NAV_TARGET_SPENDING;
}

// Physical page a navigate target names, or 0 for an unknown target. Navigation
// is local: both pages are already cached with the spending page.
inline uint8_t navigationTargetPage(const std::string_view target) {
  if (target == NAV_TARGET_TRANSACTIONS_DETAIL) return PAGE_TRANSACTIONS;
  if (target == NAV_TARGET_SPENDING) return PAGE_SPENDING;
  return 0u;
}

struct InteractiveRegion {
  RegionAction action = RegionAction::None;
  int16_t x = 0;
  int16_t y = 0;
  int16_t w = 0;
  int16_t h = 0;
  int32_t reminderId = 0;
  int32_t occurrenceId = 0;
  std::string label;
  std::string confirmTitle;
  // Navigate target, taken verbatim from the region's "page" key.
  std::string pageTarget;
};

struct BoardRegions {
  std::array<std::vector<InteractiveRegion>, MAX_PAGES> pages;
};

inline bool isValidRegion(const InteractiveRegion& region) {
  if (region.action == RegionAction::None || region.w <= 0 || region.h <= 0) {
    return false;
  }
  if (region.action == RegionAction::ReminderDone) {
    return region.reminderId > 0 && region.occurrenceId > 0;
  }
  if (region.action == RegionAction::Navigate) {
    return isKnownNavigateTarget(region.pageTarget);
  }
  return true;
}

inline const InteractiveRegion* hitTestRegions(const std::vector<InteractiveRegion>& regions, const int tapX,
                                               const int tapY) {
  for (const auto& r : regions) {
    if (!isValidRegion(r)) continue;
    const int x0 = static_cast<int>(r.x);
    const int y0 = static_cast<int>(r.y);
    const int x1 = x0 + static_cast<int>(r.w);
    const int y1 = y0 + static_cast<int>(r.h);
    if (tapX >= x0 && tapX < x1 && tapY >= y0 && tapY < y1) {
      return &r;
    }
  }
  return nullptr;
}

inline uint32_t clampIntervalSeconds(const uint64_t rawSeconds) {
  if (rawSeconds == 0) return DEFAULT_INTERVAL_SECONDS;
  if (rawSeconds < MIN_INTERVAL_SECONDS) return MIN_INTERVAL_SECONDS;
  if (rawSeconds > MAX_INTERVAL_SECONDS) return MAX_INTERVAL_SECONDS;
  return static_cast<uint32_t>(rawSeconds);
}

inline uint64_t intervalSecondsToUs(const uint32_t seconds) {
  return static_cast<uint64_t>(clampIntervalSeconds(seconds)) * 1000000ULL;
}

enum class NextSyncStatus : uint8_t {
  Disabled = 0,
  Countdown = 1,
  Due = 2,
  AfterSleep = 3,
};

struct NextSyncEstimate {
  NextSyncStatus status = NextSyncStatus::Disabled;
  uint32_t remainingSeconds = 0;
  uint32_t armedSeconds = 0;
};

inline NextSyncEstimate computeNextSyncEstimate(const Config& cfg, const BoardState& state, const bool hasState,
                                                const uint64_t nowEpoch) {
  if (!cfg.enabled) {
    return {NextSyncStatus::Disabled, 0u, 0u};
  }
  const uint32_t armed = (hasState && state.nextWakeSeconds > 0u) ? clampIntervalSeconds(state.nextWakeSeconds)
                                                                  : clampIntervalSeconds(cfg.intervalSeconds);
  if (hasState && state.lastSyncEpoch > MIN_VALID_EPOCH && state.nextWakeSeconds > 0u && nowEpoch > MIN_VALID_EPOCH) {
    const uint64_t targetEpoch = state.lastSyncEpoch + static_cast<uint64_t>(armed);
    if (nowEpoch < targetEpoch) {
      const uint64_t diff = targetEpoch - nowEpoch;
      const uint32_t clamped = (diff > static_cast<uint64_t>(armed)) ? armed : static_cast<uint32_t>(diff);
      return {NextSyncStatus::Countdown, clamped, armed};
    }
    return {NextSyncStatus::Due, 0u, armed};
  }
  return {NextSyncStatus::AfterSleep, armed, armed};
}

inline uint8_t clampMinBatteryPercent(const int rawPercent) {
  if (rawPercent < MIN_BATTERY_FLOOR_PERCENT) return MIN_BATTERY_FLOOR_PERCENT;
  if (rawPercent > MAX_BATTERY_FLOOR_PERCENT) return MAX_BATTERY_FLOOR_PERCENT;
  return static_cast<uint8_t>(rawPercent);
}

inline uint8_t clampFullRefreshEvery(const int rawEvery) {
  if (rawEvery <= 0) return DEFAULT_FULL_REFRESH_EVERY;
  if (rawEvery > static_cast<int>(MAX_FULL_REFRESH_EVERY)) return MAX_FULL_REFRESH_EVERY;
  return static_cast<uint8_t>(rawEvery);
}

struct FlipRefreshDecision {
  bool fullRefresh = false;
  uint8_t nextFlipCount = 0;
};

inline FlipRefreshDecision nextFlipRefresh(const uint8_t currentFlipCount, const uint8_t fullRefreshEvery) {
  const uint8_t limit = clampFullRefreshEvery(fullRefreshEvery);
  const uint16_t next = static_cast<uint16_t>(currentFlipCount) + 1u;
  if (next >= static_cast<uint16_t>(limit)) {
    return {true, 0u};
  }
  return {false, static_cast<uint8_t>(next)};
}

// Counts pages whose meta entry does not set scheduled:false. Falls back to the
// full page count when the field is missing everywhere (older servers), so a
// board without the flag keeps every page swipeable.
inline uint8_t countScheduledPages(const std::array<bool, MAX_PAGES>& scheduled, const uint8_t totalPages) {
  if (totalPages == 0u) return 0u;
  const uint8_t limit = (totalPages > MAX_PAGES) ? MAX_PAGES : totalPages;
  uint8_t count = 0u;
  // cppcheck-suppress knownConditionTrueFalse -- totalPages is a uint8 and may exceed MAX_PAGES
  for (uint8_t i = 0; i < limit; ++i) {
    if (scheduled[i]) ++count;
  }
  return (count == 0u) ? limit : count;
}

inline uint8_t clampPage(const int page, const uint8_t pageCount) {
  if (pageCount == 0u) return 0u;
  if (page < 1) return 1u;
  if (page > static_cast<int>(pageCount)) return pageCount;
  return static_cast<uint8_t>(page);
}

inline uint8_t nextPage(const uint8_t currentPage, const uint8_t pageCount) {
  if (pageCount == 0u) return 0u;
  if (currentPage < 1u || currentPage >= pageCount) return 1u;
  return static_cast<uint8_t>(currentPage + 1u);
}

inline uint8_t prevPage(const uint8_t currentPage, const uint8_t pageCount) {
  if (pageCount == 0u) return 0u;
  if (currentPage <= 1u || currentPage > pageCount) return pageCount;
  return static_cast<uint8_t>(currentPage - 1u);
}

inline bool isValidBaseUrl(const std::string_view url) {
  if (url.empty() || url.size() > MAX_URL_LEN) return false;
  size_t schemeLen = 0;
  if (url.compare(0, 7, "http://") == 0) {
    schemeLen = 7;
  } else if (url.compare(0, 8, "https://") == 0) {
    schemeLen = 8;
  } else {
    return false;
  }

  if (std::any_of(url.begin(), url.end(), [](const char c) {
        const unsigned char uc = static_cast<unsigned char>(c);
        return uc <= 0x20u || uc >= 0x7Fu;
      })) {
    return false;
  }

  const size_t hostEnd = url.find_first_of("/?#", schemeLen);
  const size_t actualHostEnd = (hostEnd == std::string_view::npos) ? url.size() : hostEnd;
  if (actualHostEnd <= schemeLen) return false;
  if (url[schemeLen] == ':') return false;
  return true;
}

inline std::string appendBoardPath(std::string_view baseUrl, const std::string_view suffix) {
  if (!isValidBaseUrl(baseUrl)) return {};
  while (!baseUrl.empty() && baseUrl.back() == '/') {
    baseUrl.remove_suffix(1);
  }
  std::string out;
  out.reserve(baseUrl.size() + suffix.size());
  out.append(baseUrl);
  out.append(suffix);
  return out;
}

inline std::string appendQueryParam(std::string url, const std::string_view param) {
  if (url.empty() || param.empty()) return url;
  url.push_back(url.find('?') == std::string::npos ? '?' : '&');
  url.append(param);
  return url;
}

inline std::string appendOrientationQuery(std::string url, const Orientation configOrientation) {
  if (url.empty()) return url;
  if (configOrientation == Orientation::Portrait) {
    return appendQueryParam(std::move(url), "orientation=portrait");
  }
  if (configOrientation == Orientation::Landscape) {
    return appendQueryParam(std::move(url), "orientation=landscape");
  }
  return url;
}

inline std::string buildTestBmpUrl(const std::string_view baseUrl) {
  return appendBoardPath(baseUrl, "/api/v1/board/test.bmp");
}

inline std::string buildMetaUrl(const std::string_view baseUrl, const Orientation configOrientation,
                                const bool force = false) {
  std::string url = appendOrientationQuery(appendBoardPath(baseUrl, "/api/v1/board/meta"), configOrientation);
  if (force && !url.empty()) {
    url = appendQueryParam(std::move(url), "force=1");
  }
  return url;
}

inline std::string buildMetaUrl(const std::string_view baseUrl) {
  return buildMetaUrl(baseUrl, Orientation::Auto, false);
}

inline std::string buildActionUrl(const std::string_view baseUrl) {
  return appendBoardPath(baseUrl, "/api/v1/board/action");
}

inline std::string buildReminderDonePayload(const int32_t reminderId, const int32_t occurrenceId) {
  if (reminderId <= 0 || occurrenceId <= 0) return {};
  char buf[96];
  const int written =
      std::snprintf(buf, sizeof(buf), "{\"action\":\"reminder_done\",\"reminder_id\":%ld,\"occurrence_id\":%ld}",
                    static_cast<long>(reminderId), static_cast<long>(occurrenceId));
  if (written <= 0 || static_cast<size_t>(written) >= sizeof(buf)) return {};
  return std::string(buf, static_cast<size_t>(written));
}

// {"action":"navigate","page":"<target>"} -- posted to buildActionUrl().
// Returns an empty string for an unknown target so the caller skips the request.
inline std::string buildNavigatePayload(const std::string_view pageTarget) {
  if (!isKnownNavigateTarget(pageTarget) || pageTarget.size() > MAX_NAV_TARGET_LEN) return {};
  std::string payload;
  payload.reserve(48u + pageTarget.size());
  payload.append("{\"action\":\"navigate\",\"page\":\"");
  payload.append(pageTarget);
  payload.append("\"}");
  return payload;
}

inline std::string buildPageBmpUrl(const std::string_view baseUrl, const uint8_t pageNum,
                                   const Orientation configOrientation) {
  if (pageNum == 0u || pageNum > MAX_PAGES) return {};
  char suffix[32];
  std::snprintf(suffix, sizeof(suffix), "/api/v1/board/page/%u.bmp", static_cast<unsigned>(pageNum));
  return appendOrientationQuery(appendBoardPath(baseUrl, suffix), configOrientation);
}

inline std::string buildPageBmpUrl(const std::string_view baseUrl, const uint8_t pageNum) {
  return buildPageBmpUrl(baseUrl, pageNum, Orientation::Auto);
}

inline bool buildPageFilePath(const uint8_t pageNum, char* buf, const size_t bufSize) {
  if (!buf || bufSize == 0u || pageNum == 0u || pageNum > MAX_PAGES) return false;
  const int written = std::snprintf(buf, bufSize, "/board/page-%u.bmp", static_cast<unsigned>(pageNum));
  return written > 0 && static_cast<size_t>(written) < bufSize;
}

inline bool buildPageTempFilePath(const uint8_t pageNum, char* buf, const size_t bufSize) {
  if (!buf || bufSize == 0u || pageNum == 0u || pageNum > MAX_PAGES) return false;
  const int written = std::snprintf(buf, bufSize, "/board/page-%u.bmp.part", static_cast<unsigned>(pageNum));
  return written > 0 && static_cast<size_t>(written) < bufSize;
}

inline std::string sanitizeHeaderValue(std::string_view raw, const size_t maxLen) {
  const auto isTrim = [](const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!raw.empty() && isTrim(raw.front())) {
    raw.remove_prefix(1);
  }
  while (!raw.empty() && isTrim(raw.back())) {
    raw.remove_suffix(1);
  }
  if (raw.empty() || raw.size() > maxLen) return {};
  if (std::any_of(raw.begin(), raw.end(), [](const char c) { return c == '\r' || c == '\n' || c == '\0'; })) {
    return {};
  }
  return std::string(raw);
}

enum class BmpValidationError : uint8_t {
  Ok = 0,
  TooSmall,
  TooLarge,
  BadSignature,
  BadDibSize,
  BadDimensions,
  BadPlanes,
  BadBpp,
  BadCompression,
  BadPalette,
  BadPixelOffset,
  TruncatedPixels,
};

inline uint16_t readLe16(const uint8_t* p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }

inline uint32_t readLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

inline BmpValidationError validate1BitBmpHeader(const uint8_t* header, const size_t headerLen, const size_t fileSize,
                                                const Orientation expectedOrientation) {
  if (!header || headerLen < MIN_BMP_HEADER_BYTES || fileSize < 62u) {
    return BmpValidationError::TooSmall;
  }
  if (fileSize > MAX_BMP_BYTES) {
    return BmpValidationError::TooLarge;
  }

  const uint16_t bfType = readLe16(header + 0);
  if (bfType != 0x4D42u) {
    return BmpValidationError::BadSignature;
  }

  const uint32_t bfOffBits = readLe32(header + 10);
  const uint32_t biSize = readLe32(header + 14);
  if (biSize < 40u) {
    return BmpValidationError::BadDibSize;
  }

  int expectedW = 0;
  int expectedH = 0;
  int expectedStride = 0;
  expectedBmpDimensions(expectedOrientation, expectedW, expectedH, expectedStride);
  (void)expectedStride;

  const int32_t biWidth = static_cast<int32_t>(readLe32(header + 18));
  const int32_t biHeight = static_cast<int32_t>(readLe32(header + 22));
  if (biWidth != expectedW || (biHeight != expectedH && biHeight != -expectedH)) {
    return BmpValidationError::BadDimensions;
  }

  const uint16_t biPlanes = readLe16(header + 26);
  if (biPlanes != 1u) {
    return BmpValidationError::BadPlanes;
  }

  const uint16_t biBitCount = readLe16(header + 28);
  if (biBitCount != 1u) {
    return BmpValidationError::BadBpp;
  }

  const uint32_t biCompression = readLe32(header + 30);
  if (biCompression != 0u) {
    return BmpValidationError::BadCompression;
  }

  const uint32_t biClrUsed = readLe32(header + 46);
  const uint32_t colorsUsed = (biClrUsed == 0u) ? 2u : biClrUsed;
  if (colorsUsed > 256u) {
    return BmpValidationError::BadPalette;
  }

  const uint64_t minOffBits = 14ULL + static_cast<uint64_t>(biSize) + static_cast<uint64_t>(colorsUsed) * 4ULL;
  if (static_cast<uint64_t>(bfOffBits) < minOffBits) {
    return BmpValidationError::BadPixelOffset;
  }

  if (static_cast<uint64_t>(bfOffBits) + EXPECTED_BMP_PIXEL_BYTES > static_cast<uint64_t>(fileSize)) {
    return BmpValidationError::TruncatedPixels;
  }

  return BmpValidationError::Ok;
}

inline BmpValidationError validate1BitPortraitBmpHeader(const uint8_t* header, const size_t headerLen,
                                                        const size_t fileSize) {
  return validate1BitBmpHeader(header, headerLen, fileSize, Orientation::Portrait);
}

inline BmpValidationError detectBmpOrientation(const uint8_t* header, const size_t headerLen, const size_t fileSize,
                                               Orientation& outOrientation) {
  const BmpValidationError portraitErr = validate1BitBmpHeader(header, headerLen, fileSize, Orientation::Portrait);
  if (portraitErr == BmpValidationError::Ok) {
    outOrientation = Orientation::Portrait;
    return BmpValidationError::Ok;
  }
  if (portraitErr != BmpValidationError::BadDimensions) {
    return portraitErr;
  }
  const BmpValidationError landscapeErr = validate1BitBmpHeader(header, headerLen, fileSize, Orientation::Landscape);
  if (landscapeErr == BmpValidationError::Ok) {
    outOrientation = Orientation::Landscape;
    return BmpValidationError::Ok;
  }
  return landscapeErr;
}

struct WakeLogEntry {
  const char* timestamp = "-";
  const char* wakeCause = "timer";
  bool batteryValid = false;
  uint16_t batteryPercent = 0;
  bool hasBatteryDrop = false;
  int batteryDropPercent = 0;
  const char* powerSource = "battery";
  const char* wifiResult = "skip";
  unsigned long wifiMs = 0;
  int httpStatus = 0;
  size_t bytesReceived = 0;
  uint8_t paintedPage = 0;
  const char* refreshMode = "none";
  uint32_t sleepSeconds = 0;
  const char* panelAction = "skipped";
  unsigned long totalMs = 0;
};

inline size_t formatWakeLogLine(char* buf, const size_t bufSize, const WakeLogEntry& entry) {
  if (!buf || bufSize == 0) return 0;

  char batBuf[12];
  if (entry.batteryValid) {
    std::snprintf(batBuf, sizeof(batBuf), "%u%%", static_cast<unsigned>(entry.batteryPercent));
  } else {
    std::snprintf(batBuf, sizeof(batBuf), "na");
  }

  char dropBuf[12];
  if (entry.hasBatteryDrop) {
    std::snprintf(dropBuf, sizeof(dropBuf), "%d%%", entry.batteryDropPercent);
  } else {
    std::snprintf(dropBuf, sizeof(dropBuf), "na");
  }

  char pageBuf[8];
  if (entry.paintedPage > 0u) {
    std::snprintf(pageBuf, sizeof(pageBuf), "%u", static_cast<unsigned>(entry.paintedPage));
  } else {
    std::snprintf(pageBuf, sizeof(pageBuf), "na");
  }

  const unsigned long tenthsTotal = (entry.totalMs + 50UL) / 100UL;
  const unsigned long awakeSec = tenthsTotal / 10UL;
  const unsigned long awakeTenths = tenthsTotal % 10UL;

  const int written = std::snprintf(
      buf, bufSize,
      "%s wake=%s bat=%s bat_drop=%s pwr=%s wifi=%s(%lums) http=%d bytes=%zu page=%s refresh=%s sleep_s=%lu "
      "panel=%s total_ms=%lu awake_s=%lu.%lu",
      entry.timestamp ? entry.timestamp : "-", entry.wakeCause ? entry.wakeCause : "timer", batBuf, dropBuf,
      entry.powerSource ? entry.powerSource : "battery", entry.wifiResult ? entry.wifiResult : "skip", entry.wifiMs,
      entry.httpStatus, entry.bytesReceived, pageBuf, entry.refreshMode ? entry.refreshMode : "none",
      static_cast<unsigned long>(entry.sleepSeconds), entry.panelAction ? entry.panelAction : "skipped", entry.totalMs,
      awakeSec, awakeTenths);
  if (written < 0) {
    buf[0] = '\0';
    return 0;
  }
  const size_t uWritten = static_cast<size_t>(written);
  return uWritten < bufSize ? uWritten : (bufSize - 1u);
}

inline std::vector<std::string> extractTailLines(const std::string_view content, const size_t maxLines) {
  std::vector<std::string> lines;
  if (maxLines == 0u || content.empty()) return lines;

  size_t pos = 0;
  while (pos < content.size()) {
    const size_t nl = content.find('\n', pos);
    const size_t end = (nl == std::string_view::npos) ? content.size() : nl;
    size_t len = end - pos;
    if (len > 0u && content[pos + len - 1u] == '\r') {
      --len;
    }
    if (len > 0u) {
      lines.emplace_back(content.substr(pos, len));
    }
    if (nl == std::string_view::npos) break;
    pos = nl + 1u;
  }

  if (lines.size() > maxLines) {
    lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(lines.size() - maxLines));
  }
  return lines;
}

}  // namespace dashboard
