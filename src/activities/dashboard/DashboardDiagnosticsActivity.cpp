#include "DashboardDiagnosticsActivity.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/DashboardCore.h"
#include "util/DashboardStore.h"

namespace {

std::string formatBytesShort(const uint64_t bytes) {
  char buf[24];
  constexpr uint64_t MIB = 1024ULL * 1024ULL;
  constexpr uint64_t GIB = 1024ULL * MIB;
  if (bytes >= GIB) {
    const uint64_t tenths = (bytes * 10ULL + GIB / 2ULL) / GIB;
    std::snprintf(buf, sizeof(buf), "%u.%u GB", static_cast<unsigned>(tenths / 10ULL),
                  static_cast<unsigned>(tenths % 10ULL));
  } else {
    std::snprintf(buf, sizeof(buf), "%u MB", static_cast<unsigned>((bytes + MIB / 2ULL) / MIB));
  }
  return buf;
}

}  // namespace

DashboardDiagnosticsActivity::DashboardDiagnosticsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                           const uint8_t currentPage)
    : Activity("DashboardDiagnostics", renderer, mappedInput), currentPage(currentPage) {}

void DashboardDiagnosticsActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Portrait);
  scrollOffset = 0;
  linesWrapped = false;
  collectDiagnostics();
  requestUpdate();
}

void DashboardDiagnosticsActivity::collectDiagnostics() {
  rawLines.clear();
  wrappedLines.clear();
  linesWrapped = false;

  dashboard::reloadConfig();
  const dashboard::Config& cfg = dashboard::getConfig();

  dashboard::BoardState state;
  const bool hasState = dashboard::loadBoardState(state);

  const char* runtimeWake = dashboard::getLastWakeCause();
  const char* wakeCause = (runtimeWake && std::strcmp(runtimeWake, "unknown") != 0)
                              ? runtimeWake
                              : (!state.lastWakeCause.empty() ? state.lastWakeCause.c_str() : "unknown");
  rawLines.emplace_back(std::string("Last wake: ") + wakeCause);
  rawLines.emplace_back(std::string("Last sync: ") +
                        (hasState && !state.lastSyncTime.empty() ? state.lastSyncTime : "never"));

  {
    const uint64_t nowEpoch = dashboard::currentUtcEpoch();
    const auto nextSync = dashboard::computeNextSyncEstimate(cfg, state, hasState, nowEpoch);
    char nextBuf[72];
    switch (nextSync.status) {
      case dashboard::NextSyncStatus::Disabled:
        std::snprintf(nextBuf, sizeof(nextBuf), "Next sync in: disabled");
        break;
      case dashboard::NextSyncStatus::Countdown:
        if (nextSync.remainingSeconds != nextSync.armedSeconds) {
          std::snprintf(nextBuf, sizeof(nextBuf), "Next sync in: %lus (sleep arm: %lus)",
                        static_cast<unsigned long>(nextSync.remainingSeconds),
                        static_cast<unsigned long>(nextSync.armedSeconds));
        } else {
          std::snprintf(nextBuf, sizeof(nextBuf), "Next sync in: %lus",
                        static_cast<unsigned long>(nextSync.remainingSeconds));
        }
        break;
      case dashboard::NextSyncStatus::Due:
        std::snprintf(nextBuf, sizeof(nextBuf), "Next sync in: 0s (due; sleep arm: %lus)",
                      static_cast<unsigned long>(nextSync.armedSeconds));
        break;
      case dashboard::NextSyncStatus::AfterSleep:
      default:
        std::snprintf(nextBuf, sizeof(nextBuf), "Next sync in: %lus (after sleep)",
                      static_cast<unsigned long>(nextSync.armedSeconds));
        break;
    }
    rawLines.emplace_back(nextBuf);
  }

  const dashboard::Orientation effectiveOrientation =
      dashboard::resolveCanvasOrientation(state.orientation, cfg.orientation);
  rawLines.emplace_back(std::string("Orientation: ") + dashboard::orientationToString(effectiveOrientation) +
                        " (cfg: " + dashboard::orientationToString(cfg.orientation) + ")");

  {
    char pageBuf[80];
    const uint8_t displayPage = (currentPage > 0u) ? currentPage : (hasState ? state.showPage : 0u);
    std::snprintf(pageBuf, sizeof(pageBuf), "Page: %u/%u (show=%u, full/%u)", static_cast<unsigned>(displayPage),
                  static_cast<unsigned>(dashboard::displayPageCount(state)),
                  static_cast<unsigned>(hasState ? state.showPage : 0u),
                  static_cast<unsigned>(dashboard::clampFullRefreshEvery(cfg.fullRefreshEvery)));
    rawLines.emplace_back(pageBuf);
  }

  {
    uint16_t batPct = 0;
    const bool batValid = powerManager.readBatteryPercentage(batPct);
    const char* powerSource = gpio.isUsbConnected() ? "usb" : "battery";
    char batBuf[48];
    if (batValid) {
      std::snprintf(batBuf, sizeof(batBuf), "Battery: %u%% (%s)", static_cast<unsigned>(batPct), powerSource);
    } else {
      std::snprintf(batBuf, sizeof(batBuf), "Battery: na (%s)", powerSource);
    }
    rawLines.emplace_back(batBuf);
  }

  {
    int rssi = 0;
    if (WiFi.status() == WL_CONNECTED) {
      rssi = WiFi.RSSI();
    } else if (hasState && state.lastWifiRssi < 0) {
      rssi = state.lastWifiRssi;
    }
    char rssiBuf[40];
    if (rssi < 0) {
      std::snprintf(rssiBuf, sizeof(rssiBuf), "Wi-Fi RSSI: %d dBm", rssi);
    } else {
      std::snprintf(rssiBuf, sizeof(rssiBuf), "Wi-Fi RSSI: na");
    }
    rawLines.emplace_back(rssiBuf);
  }

  {
    const uint64_t sdTotal = Storage.sdTotalBytes();
    uint64_t sdUsed = 0;
    if (sdTotal > 0 && Storage.sdUsedBytes(sdUsed)) {
      const uint64_t sdFree = (sdUsed <= sdTotal) ? (sdTotal - sdUsed) : 0ULL;
      rawLines.emplace_back("SD free: " + formatBytesShort(sdFree) + " / " + formatBytesShort(sdTotal));
    } else {
      rawLines.emplace_back("SD free: na");
    }
  }

  rawLines.emplace_back("Page ETags:");
  if (!hasState || dashboard::displayPageCount(state) == 0u) {
    rawLines.emplace_back("  (none cached)");
  } else {
    for (uint8_t i = 0; i < dashboard::displayPageCount(state) && i < dashboard::MAX_PAGES; ++i) {
      char etagBuf[160];
      const char* etag = state.etags[i].empty() ? "none" : state.etags[i].c_str();
      std::snprintf(etagBuf, sizeof(etagBuf), "  p%u: %s", static_cast<unsigned>(i + 1u), etag);
      rawLines.emplace_back(etagBuf);
    }
  }

  rawLines.emplace_back("Wake log (last 5):");
  const auto logLines = dashboard::readWakeLogTail(5u);
  if (logLines.empty()) {
    rawLines.emplace_back("  (empty)");
  } else {
    for (const auto& entry : logLines) {
      rawLines.emplace_back("  " + entry);
    }
  }
}

void DashboardDiagnosticsActivity::ensureWrappedLines() {
  if (linesWrapped) return;
  wrappedLines.clear();
  const auto safeArea = UITheme::getInstance().getScreenSafeArea(renderer, /*hasFrontButtonHints=*/true);
  const int maxWidth = std::max(120, safeArea.width - 16);
  for (const auto& line : rawLines) {
    auto parts = renderer.wrappedText(SMALL_FONT_ID, line.c_str(), maxWidth, 6);
    if (parts.empty()) {
      wrappedLines.emplace_back(line);
    } else {
      for (auto& part : parts) {
        wrappedLines.push_back(std::move(part));
      }
    }
  }
  linesWrapped = true;
}

void DashboardDiagnosticsActivity::scrollBy(const int delta) {
  ensureWrappedLines();
  const auto safeArea = UITheme::getInstance().getScreenSafeArea(renderer, /*hasFrontButtonHints=*/true);
  const int lineH = std::max(12, renderer.getLineHeight(SMALL_FONT_ID) + 2);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int bodyH = std::max(lineH, safeArea.height - metrics.headerHeight - 8);
  const int visibleRows = std::max(1, bodyH / lineH);
  const int maxScroll = std::max(0, static_cast<int>(wrappedLines.size()) - visibleRows);
  const int next = std::max(0, std::min(maxScroll, scrollOffset + delta));
  if (next != scrollOffset) {
    scrollOffset = next;
    requestUpdate();
  }
}

void DashboardDiagnosticsActivity::loop() {
  if (mappedInput.wasHomeKeyLongPressed()) {
    mappedInput.resetHomeButtonInput();
    onGoHome();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasBackGesture()) {
    finish();
    return;
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    scrollBy(6);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    scrollBy(-6);
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Down) ||
      mappedInput.wasReleased(MappedInputManager::Button::PageForward) ||
      mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    scrollBy(6);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
      mappedInput.wasReleased(MappedInputManager::Button::PageBack) ||
      mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    scrollBy(-6);
    return;
  }
}

void DashboardDiagnosticsActivity::render(RenderLock&&) {
  display.setInverted(false);
  renderer.setOrientation(GfxRenderer::Portrait);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen(0xFF);

  ensureWrappedLines();

  auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  const auto headerRect = theme.getHeaderRect(renderer, /*hasFrontButtonHints=*/true);
  GUI.drawHeader(renderer, headerRect, "Dashboard Diagnostics");

  const auto safeArea = theme.getScreenSafeArea(renderer, /*hasFrontButtonHints=*/true);
  const int lineH = std::max(12, renderer.getLineHeight(SMALL_FONT_ID) + 2);
  const int bodyTop = safeArea.y + metrics.headerHeight + 6;
  const int bodyBottom = safeArea.y + safeArea.height - 4;
  const int visibleRows = std::max(1, (bodyBottom - bodyTop) / lineH);
  const int maxScroll = std::max(0, static_cast<int>(wrappedLines.size()) - visibleRows);
  scrollOffset = std::max(0, std::min(maxScroll, scrollOffset));

  int y = bodyTop;
  for (int i = 0; i < visibleRows && (scrollOffset + i) < static_cast<int>(wrappedLines.size()); ++i) {
    renderer.drawText(SMALL_FONT_ID, safeArea.x + 8, y, wrappedLines[static_cast<size_t>(scrollOffset + i)].c_str(),
                      true);
    y += lineH;
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
