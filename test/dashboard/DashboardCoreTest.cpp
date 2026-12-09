#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "util/DashboardCore.h"

namespace {

std::array<uint8_t, 54> makeBmpHeader(const uint32_t bfOffBits, const uint32_t biSize, const int32_t width,
                                      const int32_t height, const uint16_t planes, const uint16_t bpp,
                                      const uint32_t compression, const uint32_t clrUsed) {
  std::array<uint8_t, 54> h{};
  auto write16 = [&](const size_t off, const uint16_t v) {
    h[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    h[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  };
  auto write32 = [&](const size_t off, const uint32_t v) {
    h[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    h[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    h[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    h[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
  };

  write16(0, 0x4D42u);  // 'BM'
  write32(10, bfOffBits);
  write32(14, biSize);
  write32(18, static_cast<uint32_t>(width));
  write32(22, static_cast<uint32_t>(height));
  write16(26, planes);
  write16(28, bpp);
  write32(30, compression);
  write32(46, clrUsed);
  return h;
}

}  // namespace

TEST(DashboardCore, IntervalClampingAndMicrosecondConversion) {
  EXPECT_EQ(dashboard::clampIntervalSeconds(0), 10800u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(1), 900u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(899), 900u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(900), 900u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(1800), 1800u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(10800), 10800u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(86400), 86400u);
  EXPECT_EQ(dashboard::clampIntervalSeconds(999999), 86400u);

  EXPECT_EQ(dashboard::intervalSecondsToUs(10800), 10800000000ULL);
  EXPECT_EQ(dashboard::intervalSecondsToUs(0), 10800000000ULL);
  EXPECT_EQ(dashboard::intervalSecondsToUs(1800), 1800000000ULL);
}

TEST(DashboardCore, MinBatteryClamping) {
  EXPECT_EQ(dashboard::clampMinBatteryPercent(-10), 20u);
  EXPECT_EQ(dashboard::clampMinBatteryPercent(0), 20u);
  EXPECT_EQ(dashboard::clampMinBatteryPercent(20), 20u);
  EXPECT_EQ(dashboard::clampMinBatteryPercent(35), 35u);
  EXPECT_EQ(dashboard::clampMinBatteryPercent(50), 50u);
  EXPECT_EQ(dashboard::clampMinBatteryPercent(90), 50u);
}

TEST(DashboardCore, BaseUrlValidationAndTestUrlBuilding) {
  EXPECT_TRUE(dashboard::isValidBaseUrl("https://dashboard.example.com/board"));
  EXPECT_TRUE(dashboard::isValidBaseUrl("http://192.168.68.101:8792"));
  EXPECT_TRUE(dashboard::isValidBaseUrl("https://example.com/"));

  EXPECT_FALSE(dashboard::isValidBaseUrl(""));
  EXPECT_FALSE(dashboard::isValidBaseUrl("ftp://example.com"));
  EXPECT_FALSE(dashboard::isValidBaseUrl("https://"));
  EXPECT_FALSE(dashboard::isValidBaseUrl("https:///board"));
  EXPECT_FALSE(dashboard::isValidBaseUrl("https://:8080"));
  EXPECT_FALSE(dashboard::isValidBaseUrl("https://example.com/has space"));
  EXPECT_FALSE(dashboard::isValidBaseUrl("https://example.com/\n"));

  EXPECT_EQ(dashboard::buildTestBmpUrl("https://dashboard.example.com/board"),
            "https://dashboard.example.com/board/api/v1/board/test.bmp");
  EXPECT_EQ(dashboard::buildTestBmpUrl("https://dashboard.example.com/board///"),
            "https://dashboard.example.com/board/api/v1/board/test.bmp");
  EXPECT_EQ(dashboard::buildTestBmpUrl("http://192.168.68.101:8792"),
            "http://192.168.68.101:8792/api/v1/board/test.bmp");
  EXPECT_EQ(dashboard::buildTestBmpUrl("not-a-url"), "");
}

TEST(DashboardCore, SanitizeHeaderValue) {
  EXPECT_EQ(dashboard::sanitizeHeaderValue("  \"abc-123\" \r\n", dashboard::MAX_ETAG_LEN), "\"abc-123\"");
  EXPECT_EQ(dashboard::sanitizeHeaderValue("W/\"etag-1\"", dashboard::MAX_ETAG_LEN), "W/\"etag-1\"");
  EXPECT_EQ(dashboard::sanitizeHeaderValue("   \t ", dashboard::MAX_ETAG_LEN), "");
  EXPECT_EQ(dashboard::sanitizeHeaderValue("abc\r\nX-Evil: 1", dashboard::MAX_ETAG_LEN), "");
  EXPECT_EQ(dashboard::sanitizeHeaderValue("abc\ndef", dashboard::MAX_ETAG_LEN), "");
  EXPECT_EQ(dashboard::sanitizeHeaderValue(std::string(200, 'a'), 128), "");
}

TEST(DashboardCore, BmpHeaderValidationAcceptsExactPortrait1Bit) {
  const auto bottomUp = makeBmpHeader(62, 40, 480, 800, 1, 1, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(bottomUp.data(), bottomUp.size(), 48062),
            dashboard::BmpValidationError::Ok);

  const auto topDown = makeBmpHeader(62, 40, 480, -800, 1, 1, 0, 2);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(topDown.data(), topDown.size(), 48062),
            dashboard::BmpValidationError::Ok);

  const auto v4 = makeBmpHeader(130, 108, 480, 800, 1, 1, 0, 2);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(v4.data(), v4.size(), 48130), dashboard::BmpValidationError::Ok);
}

TEST(DashboardCore, BmpHeaderValidationRejectsMalformedInputs) {
  const auto valid = makeBmpHeader(62, 40, 480, 800, 1, 1, 0, 0);

  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(nullptr, 54, 48062), dashboard::BmpValidationError::TooSmall);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(valid.data(), 53, 48062), dashboard::BmpValidationError::TooSmall);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(valid.data(), valid.size(), 61),
            dashboard::BmpValidationError::TooSmall);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(valid.data(), valid.size(), 48061),
            dashboard::BmpValidationError::TruncatedPixels);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(valid.data(), valid.size(), dashboard::MAX_BMP_BYTES + 1),
            dashboard::BmpValidationError::TooLarge);

  auto badSig = valid;
  badSig[0] = 'X';
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(badSig.data(), badSig.size(), 48062),
            dashboard::BmpValidationError::BadSignature);

  const auto smallDib = makeBmpHeader(62, 12, 480, 800, 1, 1, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(smallDib.data(), smallDib.size(), 48062),
            dashboard::BmpValidationError::BadDibSize);

  const auto landscape = makeBmpHeader(62, 40, 800, 480, 1, 1, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(landscape.data(), landscape.size(), 48062),
            dashboard::BmpValidationError::BadDimensions);

  const auto intMinHeight = makeBmpHeader(62, 40, 480, std::numeric_limits<int32_t>::min(), 1, 1, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(intMinHeight.data(), intMinHeight.size(), 48062),
            dashboard::BmpValidationError::BadDimensions);

  const auto badPlanes = makeBmpHeader(62, 40, 480, 800, 2, 1, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(badPlanes.data(), badPlanes.size(), 48062),
            dashboard::BmpValidationError::BadPlanes);

  const auto bpp8 = makeBmpHeader(62, 40, 480, 800, 1, 8, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(bpp8.data(), bpp8.size(), 48062),
            dashboard::BmpValidationError::BadBpp);

  const auto compressed = makeBmpHeader(62, 40, 480, 800, 1, 1, 1, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(compressed.data(), compressed.size(), 48062),
            dashboard::BmpValidationError::BadCompression);

  const auto missingPalette = makeBmpHeader(54, 40, 480, 800, 1, 1, 0, 0);
  EXPECT_EQ(dashboard::validate1BitPortraitBmpHeader(missingPalette.data(), missingPalette.size(), 48054),
            dashboard::BmpValidationError::BadPixelOffset);
}

TEST(DashboardCore, FormatsWakeLogLines) {
  char buf[256];

  dashboard::WakeLogEntry painted;
  painted.timestamp = "2026-12-08T14:44:42Z";
  painted.wakeCause = "timer";
  painted.batteryValid = true;
  painted.batteryPercent = 84;
  painted.hasBatteryDrop = true;
  painted.batteryDropPercent = 1;
  painted.powerSource = "battery";
  painted.wifiResult = "ok";
  painted.wifiMs = 1420;
  painted.httpStatus = 200;
  painted.bytesReceived = 48062;
  painted.paintedPage = 2;
  painted.refreshMode = "full";
  painted.sleepSeconds = 1800;
  painted.panelAction = "painted";
  painted.totalMs = 4360;

  dashboard::formatWakeLogLine(buf, sizeof(buf), painted);
  EXPECT_STREQ(buf,
               "2026-12-08T14:44:42Z wake=timer bat=84% bat_drop=1% pwr=battery wifi=ok(1420ms) http=200 "
               "bytes=48062 page=2 refresh=full sleep_s=1800 panel=painted total_ms=4360 awake_s=4.4");

  dashboard::WakeLogEntry skipped;
  skipped.timestamp = "-";
  skipped.wakeCause = "timer";
  skipped.batteryValid = false;
  skipped.hasBatteryDrop = false;
  skipped.powerSource = "usb";
  skipped.wifiResult = "ok";
  skipped.wifiMs = 950;
  skipped.httpStatus = 304;
  skipped.bytesReceived = 0;
  skipped.paintedPage = 0;
  skipped.refreshMode = "none";
  skipped.sleepSeconds = 10800;
  skipped.panelAction = "skipped(net)";
  skipped.totalMs = 1840;

  dashboard::formatWakeLogLine(buf, sizeof(buf), skipped);
  EXPECT_STREQ(buf,
               "- wake=timer bat=na bat_drop=na pwr=usb wifi=ok(950ms) http=304 bytes=0 page=na refresh=none "
               "sleep_s=10800 panel=skipped(net) total_ms=1840 awake_s=1.8");
}

TEST(DashboardCore, OrientationParsingResolutionAndUrls) {
  EXPECT_EQ(dashboard::parseOrientation("portrait"), dashboard::Orientation::Portrait);
  EXPECT_EQ(dashboard::parseOrientation("LANDSCAPE"), dashboard::Orientation::Landscape);
  EXPECT_EQ(dashboard::parseOrientation("Auto"), dashboard::Orientation::Auto);
  EXPECT_EQ(dashboard::parseOrientation("sideways", dashboard::Orientation::Portrait),
            dashboard::Orientation::Portrait);

  EXPECT_STREQ(dashboard::orientationToString(dashboard::Orientation::Auto), "auto");
  EXPECT_STREQ(dashboard::orientationToString(dashboard::Orientation::Portrait), "portrait");
  EXPECT_STREQ(dashboard::orientationToString(dashboard::Orientation::Landscape), "landscape");

  EXPECT_EQ(dashboard::resolveCanvasOrientation(dashboard::Orientation::Landscape, dashboard::Orientation::Auto),
            dashboard::Orientation::Landscape);
  EXPECT_EQ(dashboard::resolveCanvasOrientation(dashboard::Orientation::Landscape, dashboard::Orientation::Portrait),
            dashboard::Orientation::Portrait);
  EXPECT_EQ(dashboard::resolveCanvasOrientation(dashboard::Orientation::Portrait, dashboard::Orientation::Landscape),
            dashboard::Orientation::Landscape);

  EXPECT_EQ(dashboard::buildMetaUrl("https://dashboard.example.com/board", dashboard::Orientation::Auto),
            "https://dashboard.example.com/board/api/v1/board/meta");
  EXPECT_EQ(dashboard::buildMetaUrl("https://dashboard.example.com/board", dashboard::Orientation::Landscape),
            "https://dashboard.example.com/board/api/v1/board/meta?orientation=landscape");
  EXPECT_EQ(dashboard::buildPageBmpUrl("https://dashboard.example.com/board", 2, dashboard::Orientation::Portrait),
            "https://dashboard.example.com/board/api/v1/board/page/2.bmp?orientation=portrait");
}

TEST(DashboardCore, ValidatesLandscapeAndDetectsBmpOrientation) {
  const auto landscapeBottomUp = makeBmpHeader(62, 40, 800, 480, 1, 1, 0, 0);
  const auto landscapeTopDown = makeBmpHeader(62, 40, 800, -480, 1, 1, 0, 2);
  const auto portrait = makeBmpHeader(62, 40, 480, 800, 1, 1, 0, 0);

  EXPECT_EQ(dashboard::validate1BitBmpHeader(landscapeBottomUp.data(), landscapeBottomUp.size(), 48062,
                                             dashboard::Orientation::Landscape),
            dashboard::BmpValidationError::Ok);
  EXPECT_EQ(dashboard::validate1BitBmpHeader(landscapeTopDown.data(), landscapeTopDown.size(), 48062,
                                             dashboard::Orientation::Landscape),
            dashboard::BmpValidationError::Ok);
  EXPECT_EQ(
      dashboard::validate1BitBmpHeader(portrait.data(), portrait.size(), 48062, dashboard::Orientation::Landscape),
      dashboard::BmpValidationError::BadDimensions);

  dashboard::Orientation detected = dashboard::Orientation::Auto;
  EXPECT_EQ(dashboard::detectBmpOrientation(landscapeBottomUp.data(), landscapeBottomUp.size(), 48062, detected),
            dashboard::BmpValidationError::Ok);
  EXPECT_EQ(detected, dashboard::Orientation::Landscape);

  EXPECT_EQ(dashboard::detectBmpOrientation(portrait.data(), portrait.size(), 48062, detected),
            dashboard::BmpValidationError::Ok);
  EXPECT_EQ(detected, dashboard::Orientation::Portrait);

  const auto zeroBytes = makeBmpHeader(62, 40, 800, 480, 1, 1, 0, 0);
  EXPECT_EQ(dashboard::detectBmpOrientation(zeroBytes.data(), zeroBytes.size(), 0, detected),
            dashboard::BmpValidationError::TooSmall);
}

TEST(DashboardCore, RefreshPolicyTwentyFlipSoak) {
  EXPECT_EQ(dashboard::clampFullRefreshEvery(0), 8u);
  EXPECT_EQ(dashboard::clampFullRefreshEvery(-3), 8u);
  EXPECT_EQ(dashboard::clampFullRefreshEvery(1), 1u);
  EXPECT_EQ(dashboard::clampFullRefreshEvery(99), 50u);

  uint8_t flipCount = 0;
  std::vector<int> fullFlips;
  for (int flip = 1; flip <= 20; ++flip) {
    const auto decision = dashboard::nextFlipRefresh(flipCount, 8);
    flipCount = decision.nextFlipCount;
    if (decision.fullRefresh) {
      fullFlips.push_back(flip);
    }
  }
  ASSERT_EQ(fullFlips.size(), 2u);
  EXPECT_EQ(fullFlips[0], 8);
  EXPECT_EQ(fullFlips[1], 16);

  // N=1 always triggers full refresh on every flip.
  flipCount = 0;
  for (int flip = 1; flip <= 5; ++flip) {
    const auto decision = dashboard::nextFlipRefresh(flipCount, 1);
    flipCount = decision.nextFlipCount;
    EXPECT_TRUE(decision.fullRefresh);
    EXPECT_EQ(flipCount, 0u);
  }
}

TEST(DashboardCore, ExtractsWakeLogTailLines) {
  EXPECT_TRUE(dashboard::extractTailLines("", 5).empty());

  const auto three = dashboard::extractTailLines("line1\r\nline2\nline3\n", 5);
  ASSERT_EQ(three.size(), 3u);
  EXPECT_EQ(three[0], "line1");
  EXPECT_EQ(three[2], "line3");

  const auto seven = dashboard::extractTailLines("l1\nl2\nl3\nl4\nl5\nl6\nl7\n", 5);
  ASSERT_EQ(seven.size(), 5u);
  EXPECT_EQ(seven[0], "l3");
  EXPECT_EQ(seven[4], "l7");
}

TEST(DashboardCore, WrapsAndClampsPageIndices) {
  EXPECT_EQ(dashboard::clampPage(1, 0), 0u);
  EXPECT_EQ(dashboard::clampPage(0, 4), 1u);
  EXPECT_EQ(dashboard::clampPage(3, 4), 3u);
  EXPECT_EQ(dashboard::clampPage(9, 4), 4u);

  EXPECT_EQ(dashboard::nextPage(1, 0), 0u);
  EXPECT_EQ(dashboard::prevPage(1, 0), 0u);

  EXPECT_EQ(dashboard::nextPage(1, 4), 2u);
  EXPECT_EQ(dashboard::nextPage(4, 4), 1u);
  EXPECT_EQ(dashboard::nextPage(0, 4), 1u);

  EXPECT_EQ(dashboard::prevPage(2, 4), 1u);
  EXPECT_EQ(dashboard::prevPage(1, 4), 4u);
  EXPECT_EQ(dashboard::prevPage(9, 4), 4u);
}

TEST(DashboardCore, BuildsMetaPageUrlsAndBoardPaths) {
  EXPECT_EQ(dashboard::buildMetaUrl("https://dashboard.example.com/board/"),
            "https://dashboard.example.com/board/api/v1/board/meta");
  EXPECT_EQ(dashboard::buildPageBmpUrl("https://dashboard.example.com/board", 1),
            "https://dashboard.example.com/board/api/v1/board/page/1.bmp");
  EXPECT_EQ(dashboard::buildPageBmpUrl("http://192.0.2.10:8792", 4), "http://192.0.2.10:8792/api/v1/board/page/4.bmp");
  EXPECT_EQ(dashboard::buildPageBmpUrl("http://192.0.2.10:8792", 0), "");
  EXPECT_EQ(dashboard::buildPageBmpUrl("http://192.0.2.10:8792", dashboard::MAX_PAGES + 1u), "");

  char path[48];
  EXPECT_TRUE(dashboard::buildPageFilePath(1, path, sizeof(path)));
  EXPECT_STREQ(path, "/board/page-1.bmp");
  EXPECT_TRUE(dashboard::buildPageTempFilePath(4, path, sizeof(path)));
  EXPECT_STREQ(path, "/board/page-4.bmp.part");
  EXPECT_FALSE(dashboard::buildPageFilePath(0, path, sizeof(path)));
  EXPECT_FALSE(dashboard::buildPageFilePath(dashboard::MAX_PAGES + 1u, path, sizeof(path)));
}

TEST(DashboardCore, RegionActionParsingAndHitTesting) {
  EXPECT_EQ(dashboard::parseRegionAction("refresh"), dashboard::RegionAction::Refresh);
  EXPECT_EQ(dashboard::parseRegionAction("reminder_done"), dashboard::RegionAction::ReminderDone);
  EXPECT_EQ(dashboard::parseRegionAction("navigate"), dashboard::RegionAction::Navigate);
  EXPECT_EQ(dashboard::parseRegionAction("unknown"), dashboard::RegionAction::None);
  EXPECT_STREQ(dashboard::regionActionToString(dashboard::RegionAction::Refresh), "refresh");
  EXPECT_STREQ(dashboard::regionActionToString(dashboard::RegionAction::ReminderDone), "reminder_done");
  EXPECT_STREQ(dashboard::regionActionToString(dashboard::RegionAction::Navigate), "navigate");
  EXPECT_STREQ(dashboard::regionActionToString(dashboard::RegionAction::None), "none");

  dashboard::InteractiveRegion invalidDim;
  invalidDim.action = dashboard::RegionAction::Refresh;
  invalidDim.x = 10;
  invalidDim.y = 10;
  invalidDim.w = 0;
  invalidDim.h = 20;
  EXPECT_FALSE(dashboard::isValidRegion(invalidDim));

  dashboard::InteractiveRegion invalidDone;
  invalidDone.action = dashboard::RegionAction::ReminderDone;
  invalidDone.x = 10;
  invalidDone.y = 10;
  invalidDone.w = 50;
  invalidDone.h = 50;
  invalidDone.reminderId = 1;
  invalidDone.occurrenceId = 0;
  EXPECT_FALSE(dashboard::isValidRegion(invalidDone));

  dashboard::InteractiveRegion refreshBtn;
  refreshBtn.action = dashboard::RegionAction::Refresh;
  refreshBtn.x = 340;
  refreshBtn.y = 14;
  refreshBtn.w = 120;
  refreshBtn.h = 58;
  EXPECT_TRUE(dashboard::isValidRegion(refreshBtn));

  dashboard::InteractiveRegion doneBox;
  doneBox.action = dashboard::RegionAction::ReminderDone;
  doneBox.x = 6;
  doneBox.y = 126;
  doneBox.w = 56;
  doneBox.h = 56;
  doneBox.reminderId = 12;
  doneBox.occurrenceId = 42;
  EXPECT_TRUE(dashboard::isValidRegion(doneBox));

  std::vector<dashboard::InteractiveRegion> regions{invalidDim, invalidDone, refreshBtn, doneBox};
  // Inclusive start, exclusive end: [x, x+w) x [y, y+h)
  const auto* hit1 = dashboard::hitTestRegions(regions, 340, 14);
  ASSERT_NE(hit1, nullptr);
  EXPECT_EQ(hit1->action, dashboard::RegionAction::Refresh);
  EXPECT_EQ(dashboard::hitTestRegions(regions, 460, 14), nullptr);
  EXPECT_EQ(dashboard::hitTestRegions(regions, 340, 72), nullptr);

  const auto* hit2 = dashboard::hitTestRegions(regions, 61, 181);
  ASSERT_NE(hit2, nullptr);
  EXPECT_EQ(hit2->action, dashboard::RegionAction::ReminderDone);
  EXPECT_EQ(hit2->reminderId, 12);
  EXPECT_EQ(hit2->occurrenceId, 42);
  EXPECT_EQ(dashboard::hitTestRegions(regions, 62, 181), nullptr);
}

TEST(DashboardCore, NavigateRegionCarriesAndValidatesPageTarget) {
  // Page 3 "See all transactions" link.
  dashboard::InteractiveRegion toDetail;
  toDetail.action = dashboard::RegionAction::Navigate;
  toDetail.x = 14;
  toDetail.y = 538;
  toDetail.w = 230;
  toDetail.h = 48;
  toDetail.pageTarget = "transactions_detail";
  EXPECT_TRUE(dashboard::isValidRegion(toDetail));

  // Page 5 back chevron.
  dashboard::InteractiveRegion toSpending;
  toSpending.action = dashboard::RegionAction::Navigate;
  toSpending.x = 8;
  toSpending.y = 11;
  toSpending.w = 47;
  toSpending.h = 66;
  toSpending.pageTarget = "spending";
  EXPECT_TRUE(dashboard::isValidRegion(toSpending));

  // Missing target is rejected.
  dashboard::InteractiveRegion missingTarget = toDetail;
  missingTarget.pageTarget.clear();
  EXPECT_FALSE(dashboard::isValidRegion(missingTarget));

  // Unknown target is rejected.
  dashboard::InteractiveRegion unknownTarget = toDetail;
  unknownTarget.pageTarget = "settings";
  EXPECT_FALSE(dashboard::isValidRegion(unknownTarget));

  // Degenerate geometry is still rejected.
  dashboard::InteractiveRegion noDims = toDetail;
  noDims.w = 0;
  EXPECT_FALSE(dashboard::isValidRegion(noDims));

  // A dropped region never wins a hit test.
  const std::vector<dashboard::InteractiveRegion> regions{missingTarget, unknownTarget, toSpending};
  const auto* hit = dashboard::hitTestRegions(regions, 20, 20);
  ASSERT_NE(hit, nullptr);
  EXPECT_EQ(hit->action, dashboard::RegionAction::Navigate);
  EXPECT_EQ(hit->pageTarget, "spending");
}

TEST(DashboardCore, BuildsNavigatePayload) {
  EXPECT_EQ(dashboard::buildNavigatePayload("transactions_detail"),
            "{\"action\":\"navigate\",\"page\":\"transactions_detail\"}");
  EXPECT_EQ(dashboard::buildNavigatePayload("spending"), "{\"action\":\"navigate\",\"page\":\"spending\"}");

  EXPECT_EQ(dashboard::buildNavigatePayload(""), "");
  EXPECT_EQ(dashboard::buildNavigatePayload("unknown_page"), "");
  EXPECT_EQ(dashboard::buildNavigatePayload("transactions_detail "), "");
  EXPECT_EQ(dashboard::buildNavigatePayload("Transactions_Detail"), "");
  EXPECT_EQ(dashboard::buildNavigatePayload(std::string(dashboard::MAX_NAV_TARGET_LEN + 1u, 'a')), "");
}

TEST(DashboardCore, ScheduledPageCountSkipsTapOnlyPages) {
  std::array<bool, dashboard::MAX_PAGES> allScheduled{};
  allScheduled.fill(true);
  EXPECT_EQ(dashboard::countScheduledPages(allScheduled, 5), 5u);

  // Meta lists five pages, page 5 is the tap-only detail page.
  std::array<bool, dashboard::MAX_PAGES> detailPinned{};
  detailPinned.fill(false);
  detailPinned[0] = true;
  detailPinned[1] = true;
  detailPinned[2] = true;
  detailPinned[3] = true;
  EXPECT_EQ(dashboard::countScheduledPages(detailPinned, 5), 4u);

  // Everything unscheduled falls back to the full range so swipes keep working.
  std::array<bool, dashboard::MAX_PAGES> noneScheduled{};
  EXPECT_EQ(dashboard::countScheduledPages(noneScheduled, 3), 3u);

  EXPECT_EQ(dashboard::countScheduledPages(allScheduled, 0), 0u);

  // Total above MAX_PAGES is clamped, never read past the flags array.
  EXPECT_EQ(dashboard::countScheduledPages(allScheduled, 200), dashboard::MAX_PAGES);
}

TEST(DashboardCore, DisplayRangeIncludesTapOnlyPages) {
  dashboard::BoardState state;
  state.pageCount = 4;  // scheduled pages: swipe range
  state.pageTotal = 5;  // includes the tap-only detail page
  EXPECT_EQ(dashboard::displayPageCount(state), 5u);

  // The server may show page 5 even though swipes stay in 1..4.
  EXPECT_EQ(dashboard::clampPage(5, dashboard::displayPageCount(state)), 5u);
  EXPECT_EQ(dashboard::clampPage(9, dashboard::displayPageCount(state)), 5u);
  EXPECT_EQ(dashboard::nextPage(3, state.pageCount), 4u);
  EXPECT_EQ(dashboard::nextPage(4, state.pageCount), 1u);

  // State files written before pageTotal existed behave as before.
  dashboard::BoardState legacy;
  legacy.pageCount = 5;
  EXPECT_EQ(dashboard::displayPageCount(legacy), 5u);

  // pageTotal below pageCount never shrinks the display range.
  dashboard::BoardState odd;
  odd.pageCount = 6;
  odd.pageTotal = 3;
  EXPECT_EQ(dashboard::displayPageCount(odd), 6u);
}

TEST(DashboardCore, OrderedSwipeRing) {
  dashboard::BoardState state;
  state.pageTotal = 4;
  state.pageCount = 3;
  state.swipeCount = 3;
  state.swipePages = {1, 3, 4};

  EXPECT_EQ(dashboard::swipeRingCount(state), 3u);
  EXPECT_EQ(dashboard::swipePageAt(state, 1), 1u);
  EXPECT_EQ(dashboard::swipePageAt(state, 2), 3u);
  EXPECT_EQ(dashboard::swipePageAt(state, 3), 4u);
  EXPECT_EQ(dashboard::swipePageAt(state, 4), 0u);
  EXPECT_EQ(dashboard::swipePosition(state, 1), 1u);
  EXPECT_EQ(dashboard::swipePosition(state, 3), 2u);
  EXPECT_EQ(dashboard::swipePosition(state, 4), 3u);
  // The transactions page is outside the ring.
  EXPECT_EQ(dashboard::swipePosition(state, dashboard::PAGE_TRANSACTIONS), 0u);

  EXPECT_EQ(dashboard::nextSwipePage(state, 4), 1u);  // wraps
  EXPECT_EQ(dashboard::prevSwipePage(state, 1), 4u);  // wraps
  EXPECT_EQ(dashboard::nextSwipePage(state, dashboard::PAGE_TRANSACTIONS), 1u);
  EXPECT_EQ(dashboard::prevSwipePage(state, dashboard::PAGE_TRANSACTIONS), 4u);

  // Evening order starts at the wrap page.
  state.swipePages = {4, 1, 3};
  EXPECT_EQ(dashboard::swipePosition(state, 4), 1u);
  EXPECT_EQ(dashboard::swipePosition(state, 3), 3u);
  EXPECT_EQ(dashboard::nextSwipePage(state, 4), 1u);
  EXPECT_EQ(dashboard::prevSwipePage(state, 4), 3u);

  // Older state files have no ring: fall back to 1..pageCount.
  dashboard::BoardState legacy;
  legacy.pageCount = 3;
  EXPECT_EQ(dashboard::swipeRingCount(legacy), 3u);
  EXPECT_EQ(dashboard::swipePageAt(legacy, 2), 2u);
  EXPECT_EQ(dashboard::nextSwipePage(legacy, 3), 1u);

  // Tap navigation resolves to physical pages locally.
  EXPECT_EQ(dashboard::navigationTargetPage(dashboard::NAV_TARGET_TRANSACTIONS_DETAIL), dashboard::PAGE_TRANSACTIONS);
  EXPECT_EQ(dashboard::navigationTargetPage(dashboard::NAV_TARGET_SPENDING), dashboard::PAGE_SPENDING);
  EXPECT_EQ(dashboard::navigationTargetPage("nope"), 0u);
}

TEST(DashboardCore, BuildsMetaForceAndActionUrls) {
  EXPECT_EQ(dashboard::buildMetaUrl("https://dashboard.example.com/board/", dashboard::Orientation::Auto, true),
            "https://dashboard.example.com/board/api/v1/board/meta?force=1");
  EXPECT_EQ(dashboard::buildMetaUrl("https://dashboard.example.com/board", dashboard::Orientation::Portrait, false),
            "https://dashboard.example.com/board/api/v1/board/meta?orientation=portrait");
  EXPECT_EQ(dashboard::buildMetaUrl("https://dashboard.example.com/board", dashboard::Orientation::Landscape, true),
            "https://dashboard.example.com/board/api/v1/board/meta?orientation=landscape&force=1");

  EXPECT_EQ(dashboard::buildActionUrl("https://dashboard.example.com/board/"),
            "https://dashboard.example.com/board/api/v1/board/action");
  EXPECT_EQ(dashboard::buildActionUrl("not-a-url"), "");

  EXPECT_EQ(dashboard::buildReminderDonePayload(0, 42), "");
  EXPECT_EQ(dashboard::buildReminderDonePayload(12, -1), "");
  EXPECT_EQ(dashboard::buildReminderDonePayload(12, 42),
            "{\"action\":\"reminder_done\",\"reminder_id\":12,\"occurrence_id\":42}");
}

TEST(DashboardCore, ComputesNextSyncEstimateSnapshot) {
  dashboard::Config cfg;
  cfg.enabled = false;
  cfg.intervalSeconds = 1800;

  dashboard::BoardState state;
  state.nextWakeSeconds = 1800;
  state.lastSyncEpoch = 1760000000ULL;

  // Disabled dashboard reports Disabled regardless of state/clock.
  const auto disabled = dashboard::computeNextSyncEstimate(cfg, state, true, 1760000600ULL);
  EXPECT_EQ(disabled.status, dashboard::NextSyncStatus::Disabled);
  EXPECT_EQ(disabled.remainingSeconds, 0u);
  EXPECT_EQ(disabled.armedSeconds, 0u);

  cfg.enabled = true;

  // Countdown while nowEpoch < lastSyncEpoch + armed.
  const auto countdown = dashboard::computeNextSyncEstimate(cfg, state, true, 1760000600ULL);
  EXPECT_EQ(countdown.status, dashboard::NextSyncStatus::Countdown);
  EXPECT_EQ(countdown.remainingSeconds, 1200u);
  EXPECT_EQ(countdown.armedSeconds, 1800u);

  // Clock behind lastSyncEpoch clamps remainingSeconds to armedSeconds.
  const auto clockBehind = dashboard::computeNextSyncEstimate(cfg, state, true, 1759999000ULL);
  EXPECT_EQ(clockBehind.status, dashboard::NextSyncStatus::Countdown);
  EXPECT_EQ(clockBehind.remainingSeconds, 1800u);
  EXPECT_EQ(clockBehind.armedSeconds, 1800u);

  // At or past targetEpoch reports Due (0s remaining, armedSeconds still reported).
  const auto dueExact = dashboard::computeNextSyncEstimate(cfg, state, true, 1760001800ULL);
  EXPECT_EQ(dueExact.status, dashboard::NextSyncStatus::Due);
  EXPECT_EQ(dueExact.remainingSeconds, 0u);
  EXPECT_EQ(dueExact.armedSeconds, 1800u);

  const auto duePast = dashboard::computeNextSyncEstimate(cfg, state, true, 1760005000ULL);
  EXPECT_EQ(duePast.status, dashboard::NextSyncStatus::Due);
  EXPECT_EQ(duePast.remainingSeconds, 0u);
  EXPECT_EQ(duePast.armedSeconds, 1800u);

  // Missing state, missing lastSyncEpoch, or unset system clock falls back to AfterSleep.
  const auto noState = dashboard::computeNextSyncEstimate(cfg, state, false, 1760000600ULL);
  EXPECT_EQ(noState.status, dashboard::NextSyncStatus::AfterSleep);
  EXPECT_EQ(noState.remainingSeconds, 1800u);
  EXPECT_EQ(noState.armedSeconds, 1800u);

  dashboard::BoardState unsynced = state;
  unsynced.lastSyncEpoch = 0;
  const auto noSyncEpoch = dashboard::computeNextSyncEstimate(cfg, unsynced, true, 1760000600ULL);
  EXPECT_EQ(noSyncEpoch.status, dashboard::NextSyncStatus::AfterSleep);
  EXPECT_EQ(noSyncEpoch.remainingSeconds, 1800u);
  EXPECT_EQ(noSyncEpoch.armedSeconds, 1800u);

  const auto unsetClock = dashboard::computeNextSyncEstimate(cfg, state, true, 0ULL);
  EXPECT_EQ(unsetClock.status, dashboard::NextSyncStatus::AfterSleep);
  EXPECT_EQ(unsetClock.remainingSeconds, 1800u);
  EXPECT_EQ(unsetClock.armedSeconds, 1800u);
}
