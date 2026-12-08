#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>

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
  painted.wifiResult = "ok";
  painted.wifiMs = 1420;
  painted.httpStatus = 200;
  painted.bytesReceived = 48062;
  painted.paintedPage = 2;
  painted.sleepSeconds = 1800;
  painted.panelAction = "painted";
  painted.totalMs = 4360;

  dashboard::formatWakeLogLine(buf, sizeof(buf), painted);
  EXPECT_STREQ(buf,
               "2026-12-08T14:44:42Z wake=timer bat=84% bat_drop=1% wifi=ok(1420ms) http=200 bytes=48062 page=2 "
               "sleep_s=1800 panel=painted total_ms=4360 awake_s=4.4");

  dashboard::WakeLogEntry skipped;
  skipped.timestamp = "-";
  skipped.wakeCause = "timer";
  skipped.batteryValid = false;
  skipped.hasBatteryDrop = false;
  skipped.wifiResult = "ok";
  skipped.wifiMs = 950;
  skipped.httpStatus = 304;
  skipped.bytesReceived = 0;
  skipped.paintedPage = 0;
  skipped.sleepSeconds = 10800;
  skipped.panelAction = "skipped(net)";
  skipped.totalMs = 1840;

  dashboard::formatWakeLogLine(buf, sizeof(buf), skipped);
  EXPECT_STREQ(buf,
               "- wake=timer bat=na bat_drop=na wifi=ok(950ms) http=304 bytes=0 page=na sleep_s=10800 "
               "panel=skipped(net) total_ms=1840 awake_s=1.8");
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
