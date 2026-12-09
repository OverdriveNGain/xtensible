#include "DashboardActivity.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <Arduino.h>
#include <Bitmap.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "DashboardDiagnosticsActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/DashboardStore.h"

namespace {

constexpr int INDICATOR_DOT_MAX_PX = 8;
constexpr int INDICATOR_DOT_MIN_PX = 5;
constexpr int INDICATOR_DOT_GAP_PX = 7;
constexpr int INDICATOR_TEXT_DOTS_GAP_PX = 10;

int pickLargestIndicatorFont(const GfxRenderer& renderer, const int maxHeightPx) {
  static constexpr int CANDIDATES[] = {
      NOTOSANS_18_FONT_ID, NOTOSANS_16_FONT_ID, UI_12_FONT_ID, NOTOSANS_14_FONT_ID,
      NOTOSANS_12_FONT_ID, UI_10_FONT_ID,       SMALL_FONT_ID,
  };

  int bestFont = SMALL_FONT_ID;
  int bestLineH = -1;
  for (const int fontId : CANDIDATES) {
    const int lh = renderer.getLineHeight(fontId);
    if (lh > 0 && lh <= maxHeightPx && lh > bestLineH) {
      bestFont = fontId;
      bestLineH = lh;
    }
  }
  if (bestLineH <= 0) {
    return UI_10_FONT_ID;
  }
  return bestFont;
}

void formatUpdatedLabel(const dashboard::BoardState& state, char* buf, const size_t size) {
  if (!buf || size == 0u) return;
  if (state.lastSyncEpoch <= dashboard::MIN_VALID_EPOCH) {
    std::snprintf(buf, size, "Updated --");
    return;
  }
  const time_t epoch = static_cast<time_t>(state.lastSyncEpoch);
  struct tm local{};
  if (!localtime_r(&epoch, &local)) {
    std::snprintf(buf, size, "Updated --");
    return;
  }
  int hour = local.tm_hour % 12;
  if (hour == 0) hour = 12;
  const char* ampm = (local.tm_hour < 12) ? "AM" : "PM";
  std::snprintf(buf, size, "Updated %d:%02d %s", hour, local.tm_min, ampm);
}

void renderPageIndicator(const GfxRenderer& renderer, const dashboard::BoardState& state, const uint8_t currentPage) {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int bandY = screenH - dashboard::INDICATOR_BAR_HEIGHT;

  int topInset = 0;
  int rightInset = 0;
  int bottomInset = 0;
  int leftInset = 0;
  renderer.getOrientedViewableTRBL(&topInset, &rightInset, &bottomInset, &leftInset);
  bottomInset = std::max(0, std::min(bottomInset, 8));
  leftInset = std::max(0, std::min(leftInset, 16));
  rightInset = std::max(0, std::min(rightInset, 16));

  // White strip guarantees dark-on-light contrast regardless of underlying page ink.
  renderer.fillRect(0, bandY, screenW, dashboard::INDICATOR_BAR_HEIGHT, false);
  renderer.drawLine(0, bandY, screenW - 1, bandY, true);

  const int contentTop = bandY + 2;
  const int contentBottom = screenH - bottomInset;
  const int availH = std::max(10, contentBottom - contentTop);
  const int fontId = pickLargestIndicatorFont(renderer, availH);
  const int lineH = std::max(1, renderer.getLineHeight(fontId));
  const int textY = contentTop + std::max(0, (availH - lineH) / 2);

  // Page position within the ordered swipe ring (a tap-only page borrows the
  // Spending position so the bar never jumps to a nonsensical number).
  const uint8_t pageCount = dashboard::swipeRingCount(state);
  uint8_t position = dashboard::swipePosition(state, currentPage);
  if (position == 0u) {
    position = dashboard::swipePosition(state, dashboard::PAGE_SPENDING);
    if (position == 0u) position = (pageCount > 0u) ? 1u : 0u;
  }

  char label[24];
  std::snprintf(label, sizeof(label), "%u/%u", static_cast<unsigned>(position), static_cast<unsigned>(pageCount));

  char updated[32];
  formatUpdatedLabel(state, updated, sizeof(updated));
  const int updatedW = renderer.getTextWidth(fontId, updated);
  const int updatedX = screenW - rightInset - updatedW;

  // Left cluster: page number then dots, both flush to the left edge.
  const int leftX = leftInset;
  const int leftAvailW = std::max(40, updatedX - leftX - 14);
  const int textW = renderer.getTextWidth(fontId, label);
  const int total = static_cast<int>(pageCount);
  int dotSize = std::max(INDICATOR_DOT_MIN_PX, std::min(INDICATOR_DOT_MAX_PX, availH - 6));
  int dotGap = INDICATOR_DOT_GAP_PX;
  int dotsW = (total > 0) ? (total * dotSize + (total - 1) * dotGap) : 0;
  const int gapBetween = (total > 0) ? INDICATOR_TEXT_DOTS_GAP_PX : 0;

  while (total > 0 && textW + gapBetween + dotsW > leftAvailW && dotGap > 3) {
    --dotGap;
    dotsW = total * dotSize + (total - 1) * dotGap;
  }
  while (total > 0 && textW + gapBetween + dotsW > leftAvailW && dotSize > INDICATOR_DOT_MIN_PX) {
    --dotSize;
    dotsW = total * dotSize + (total - 1) * dotGap;
  }
  // If the dots still cannot fit beside the number, drop them; the number and
  // the update time are the information that must survive.
  const bool drawDots = total > 0 && textW + gapBetween + dotsW <= leftAvailW;

  renderer.drawText(fontId, leftX, textY, label, true);

  if (drawDots) {
    const int dotStartX = leftX + textW + gapBetween;
    const int dotY = contentTop + std::max(0, (availH - dotSize) / 2);
    const int radius = dotSize / 2;
    for (int i = 0; i < total; ++i) {
      const int dotX = dotStartX + i * (dotSize + dotGap);
      if ((i + 1) == static_cast<int>(position)) {
        renderer.fillRoundedRect(dotX, dotY, dotSize, dotSize, radius, Color::Black);
      } else {
        renderer.drawRoundedRect(dotX, dotY, dotSize, dotSize, 1, radius, true);
      }
    }
  }

  renderer.drawText(fontId, updatedX, textY, updated, true);
}

}  // namespace

DashboardActivity::DashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const uint8_t initialPage)
    : Activity("Dashboard", renderer, mappedInput), initialPage(initialPage) {}

void DashboardActivity::onEnter() {
  Activity::onEnter();
  dashboard::reloadConfig();
  if (!dashboard::loadBoardState(boardState)) {
    boardState = dashboard::BoardState{};
  }
  if (!dashboard::loadBoardRegions(boardRegions)) {
    boardRegions = dashboard::BoardRegions{};
  }

  if (dashboard::displayPageCount(boardState) > 0u) {
    const uint8_t startPage = (initialPage > 0u) ? initialPage : boardState.showPage;
    currentPage = dashboard::clampPage(startPage, dashboard::displayPageCount(boardState));
  } else {
    currentPage = 0u;
  }

  flipsSinceFullRefresh = 0u;
  diagTapCount = 0u;
  diagFirstTapMs = 0u;
  actionPopup.dismiss();
  statusOverlay.clear();
  pendingOp = PendingOp::None;
  pendingReminderId = 0;
  pendingOccurrenceId = 0;
  pendingLabel.clear();
  nextRefreshMode = HalDisplay::FULL_REFRESH;
  requestUpdate();
}

void DashboardActivity::onExit() {
  actionPopup.dismiss();
  statusOverlay.clear();
  for (auto& pageRegions : boardRegions.pages) {
    pageRegions.clear();
  }
  pendingOp = PendingOp::None;
  pendingReminderId = 0;
  pendingOccurrenceId = 0;
  pendingLabel.clear();
  // Always restore Portrait so Home, Settings, and Diagnostics render normally.
  renderer.setOrientation(GfxRenderer::Portrait);
  Activity::onExit();
}

bool DashboardActivity::handleHomeGesture() {
  // Require a deliberate long press of Home to escape wall-dashboard mode so
  // configured short-tap shortcuts do not exit accidentally.
  return !mappedInput.wasHomeKeyLongPressed();
}

void DashboardActivity::selectPage(const uint8_t page) {
  if (dashboard::displayPageCount(boardState) == 0u) return;
  const uint8_t clamped = dashboard::clampPage(page, dashboard::displayPageCount(boardState));
  if (clamped == 0u) return;

  const auto decision = dashboard::nextFlipRefresh(flipsSinceFullRefresh, dashboard::getConfig().fullRefreshEvery);
  {
    RenderLock lock;
    currentPage = clamped;
    flipsSinceFullRefresh = decision.nextFlipCount;
    nextRefreshMode = decision.fullRefresh ? HalDisplay::FULL_REFRESH : HalDisplay::FAST_REFRESH;
  }
  dashboard::updateLastDisplayedPage(clamped);
  requestUpdate();
}

void DashboardActivity::openDiagnostics() {
  diagTapCount = 0u;
  diagFirstTapMs = 0u;
  auto diag = makeUniqueNoThrow<DashboardDiagnosticsActivity>(renderer, mappedInput, currentPage);
  if (!diag) {
    LOG_ERR("DASH", "OOM: DashboardDiagnosticsActivity");
    return;
  }
  startActivityForResult(std::move(diag), [this](const ActivityResult&) {
    flipsSinceFullRefresh = 0u;
    nextRefreshMode = HalDisplay::FULL_REFRESH;
    requestUpdate();
  });
}

void DashboardActivity::showConfirmReminder(const dashboard::InteractiveRegion& region) {
  pendingReminderId = region.reminderId;
  pendingOccurrenceId = region.occurrenceId;
  pendingLabel = region.label;
  const std::string title = region.confirmTitle.empty() ? std::string("Mark reminder done?") : region.confirmTitle;
  const char* options[] = {tr(STR_CANCEL), "Mark Done"};
  {
    RenderLock lock;
    actionPopup.show(title.c_str(), pendingLabel.c_str(), options, 2, 0, [this](const int index) {
      if (index == 1) {
        pendingOp = PendingOp::CompleteReminder;
      } else {
        nextRefreshMode = HalDisplay::FAST_REFRESH;
        requestUpdate();
      }
    });
  }
  requestUpdate();
}

void DashboardActivity::showResultPopup(const char* title, const char* message, const PendingOp retryOp) {
  RenderLock lock;
  if (retryOp != PendingOp::None) {
    const char* options[] = {tr(STR_OK_BUTTON), tr(STR_RETRY)};
    actionPopup.showMessage(title, message, options, 2, 1, [this, retryOp](const int index) {
      if (index == 1) {
        pendingOp = retryOp;
      } else {
        nextRefreshMode = HalDisplay::FAST_REFRESH;
        requestUpdate();
      }
    });
  } else {
    const char* options[] = {tr(STR_OK_BUTTON)};
    actionPopup.showMessage(title, message, options, 1, 0, [this](const int) {
      nextRefreshMode = HalDisplay::FULL_REFRESH;
      requestUpdate();
    });
  }
  requestUpdate();
}

void DashboardActivity::executePendingOp() {
  const PendingOp op = pendingOp;
  pendingOp = PendingOp::None;
  if (op == PendingOp::None) return;

#if CROSSPOINT_DASHBOARD_ENABLED
  {
    RenderLock lock;
    statusOverlay = (op == PendingOp::Refresh) ? "Refreshing..." : "Marking done...";
  }
  requestUpdateAndWait();

  auto nextState = makeUniqueNoThrow<dashboard::BoardState>();
  auto nextRegions = makeUniqueNoThrow<dashboard::BoardRegions>();
  dashboard::InteractiveResult res;
  if (!nextState || !nextRegions) {
    res.status = dashboard::InteractiveResultStatus::Oom;
  } else if (op == PendingOp::Refresh) {
    res = dashboard::runInteractiveRefresh(*nextState, *nextRegions);
  } else {
    res = dashboard::runInteractiveCompleteReminder(pendingReminderId, pendingOccurrenceId, *nextState, *nextRegions);
  }

  {
    RenderLock lock;
    statusOverlay.clear();
    const bool applyUpdatedBoard = (res.status == dashboard::InteractiveResultStatus::Ok ||
                                    res.status == dashboard::InteractiveResultStatus::AlreadyDone ||
                                    (res.status == dashboard::InteractiveResultStatus::Conflict && nextState &&
                                     dashboard::displayPageCount(*nextState) > 0u));
    if (applyUpdatedBoard && nextState && nextRegions) {
      boardState = std::move(*nextState);
      boardRegions = std::move(*nextRegions);
      const uint8_t displayCount = dashboard::displayPageCount(boardState);
      if (displayCount > 0u) {
        // Refresh / reminder-done keep the page the user was looking at.
        currentPage = dashboard::clampPage(currentPage > 0u ? currentPage : boardState.showPage, displayCount);
      } else {
        currentPage = 0u;
      }
      flipsSinceFullRefresh = 0u;
      nextRefreshMode = HalDisplay::FULL_REFRESH;
    }
  }

  switch (res.status) {
    case dashboard::InteractiveResultStatus::Ok:
      requestUpdate();
      break;
    case dashboard::InteractiveResultStatus::AlreadyDone:
      showResultPopup("Already done", "This reminder was already completed.", PendingOp::None);
      break;
    case dashboard::InteractiveResultStatus::Conflict:
      showResultPopup("Board updated", "Reminder state changed. Page refreshed.", PendingOp::None);
      break;
    case dashboard::InteractiveResultStatus::WifiFailed:
      showResultPopup("Wi-Fi failed", "Could not connect to a saved Wi-Fi network.", op);
      break;
    case dashboard::InteractiveResultStatus::AuthFailed:
      showResultPopup("Auth failed", "Server rejected the board token (401).", PendingOp::None);
      break;
    case dashboard::InteractiveResultStatus::Timeout:
      showResultPopup("Timed out", "Dashboard server did not respond in time.", op);
      break;
    case dashboard::InteractiveResultStatus::ConfigError:
      showResultPopup("Not configured", "Check dashboard.json baseUrl and token.", PendingOp::None);
      break;
    case dashboard::InteractiveResultStatus::StorageError:
      showResultPopup("SD error", "Could not write updated board files.", op);
      break;
    case dashboard::InteractiveResultStatus::Oom:
      showResultPopup("Memory low", "Not enough memory to sync right now.", PendingOp::None);
      break;
    case dashboard::InteractiveResultStatus::ServerError:
    default:
      showResultPopup("Sync failed", "Could not reach the dashboard server.", op);
      break;
  }
#else
  showResultPopup("Dashboard", "Network sync is unavailable in the simulator.", PendingOp::None);
#endif
}

void DashboardActivity::loop() {
  if (mappedInput.wasHomeKeyLongPressed()) {
    mappedInput.resetHomeButtonInput();
    onGoHome();
    return;
  }

  if (actionPopup.isActive()) {
    actionPopup.handleInput(mappedInput, [this] {
      nextRefreshMode = HalDisplay::FAST_REFRESH;
      requestUpdate();
    });
    return;
  }

  if (pendingOp != PendingOp::None) {
    executePendingOp();
    return;
  }

  // Turn within the ordered ring. A page outside the ring (the tap-only
  // transactions timeline) returns to Spending on any turn instead of jumping
  // to the first ring page.
  const auto turnPage = [this](const bool forward) {
    if (dashboard::swipePosition(boardState, currentPage) == 0u) {
      selectPage(dashboard::PAGE_SPENDING);
      return;
    }
    selectPage(forward ? dashboard::nextSwipePage(boardState, currentPage)
                       : dashboard::prevSwipePage(boardState, currentPage));
  };

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left) {
    turnPage(true);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Right) {
    turnPage(false);
    return;
  }

  int longX = 0;
  int longY = 0;
  if (mappedInput.wasScreenLongPress(longX, longY)) {
    const int screenH = renderer.getScreenHeight();
    if (longY >= screenH - dashboard::INDICATOR_BAR_HEIGHT) {
      openDiagnostics();
      return;
    }
  }

  int tapX = 0;
  int tapY = 0;
  if (mappedInput.wasScreenTapped(tapX, tapY)) {
    const int screenW = renderer.getScreenWidth();
    const int screenH = renderer.getScreenHeight();
    if (tapY >= screenH - dashboard::INDICATOR_BAR_HEIGHT) {
      const unsigned long now = millis();
      if (diagTapCount == 0u || (now - diagFirstTapMs) > 1500UL) {
        diagTapCount = 1u;
        diagFirstTapMs = now;
      } else {
        ++diagTapCount;
      }
      if (diagTapCount >= 3u) {
        openDiagnostics();
      }
      return;
    }

    diagTapCount = 0u;
    if (currentPage >= 1u && currentPage <= dashboard::MAX_PAGES) {
      const dashboard::InteractiveRegion* hit =
          dashboard::hitTestRegions(boardRegions.pages[static_cast<size_t>(currentPage - 1u)], tapX, tapY);
      if (hit) {
        if (hit->action == dashboard::RegionAction::Refresh) {
          pendingOp = PendingOp::Refresh;
        } else if (hit->action == dashboard::RegionAction::ReminderDone) {
          showConfirmReminder(*hit);
        } else if (hit->action == dashboard::RegionAction::Navigate) {
          // Both targets are already cached with the Spending page, so this is
          // a local page change: no POST and no meta fetch.
          const uint8_t target = dashboard::navigationTargetPage(hit->pageTarget);
          if (target >= 1u && target <= dashboard::displayPageCount(boardState)) {
            selectPage(target);
          }
        }
        return;
      }
    }

    if (tapX < screenW / 3) {
      turnPage(false);
      return;
    }
    if (tapX >= (screenW * 2) / 3) {
      turnPage(true);
      return;
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::PageForward) ||
      mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    turnPage(true);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::PageBack) ||
      mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    turnPage(false);
    return;
  }
}

namespace {

bool composePageToRenderer(GfxRenderer& renderer, const dashboard::BoardState& boardState, const uint8_t currentPage,
                           const bool failClosedOnMissingBmp) {
  // Keep dashboard BMP and 24 px indicator bar in consistent normal polarity
  // even when reader Night Mode is active.
  display.setInverted(false);

  const dashboard::Orientation fallbackOrientation =
      dashboard::resolveCanvasOrientation(boardState.orientation, dashboard::getConfig().orientation);
  GfxRenderer::Orientation gfxOrientation = (fallbackOrientation == dashboard::Orientation::Landscape)
                                                ? GfxRenderer::LandscapeCounterClockwise
                                                : GfxRenderer::Portrait;

  HalFile file;
  std::unique_ptr<Bitmap> bitmap;
  bool validBmp = false;

  const uint8_t displayCount = dashboard::displayPageCount(boardState);
  if (displayCount > 0u && currentPage >= 1u && currentPage <= displayCount) {
    char path[48];
    if (dashboard::buildPageFilePath(currentPage, path, sizeof(path))) {
      if (Storage.openFileForRead("DASH", path, file)) {
        bitmap = makeUniqueNoThrow<Bitmap>(file, false, false);
        if (!bitmap) {
          LOG_ERR("DASH", "OOM: Bitmap (%zu bytes)", sizeof(Bitmap));
        } else if (bitmap->parseHeaders() == BmpReaderError::Ok && bitmap->is1Bit()) {
          if (bitmap->getWidth() == dashboard::LANDSCAPE_BMP_WIDTH &&
              bitmap->getHeight() == dashboard::LANDSCAPE_BMP_HEIGHT) {
            // Native 800x480 panel scan (LandscapeCounterClockwise): no device rotation math.
            gfxOrientation = GfxRenderer::LandscapeCounterClockwise;
            validBmp = true;
          } else if (bitmap->getWidth() == dashboard::EXPECTED_BMP_WIDTH &&
                     bitmap->getHeight() == dashboard::EXPECTED_BMP_HEIGHT) {
            gfxOrientation = GfxRenderer::Portrait;
            validBmp = true;
          } else {
            LOG_ERR("DASH", "Unexpected dashboard BMP dimensions %dx%d at %s", bitmap->getWidth(), bitmap->getHeight(),
                    path);
          }
        } else {
          LOG_ERR("DASH", "Invalid dashboard BMP at %s", path);
        }
        if (!validBmp) {
          bitmap.reset();
          file.close();
        }
      } else {
        LOG_ERR("DASH", "Missing cached page %s", path);
      }
    }
  }

  if (!validBmp && failClosedOnMissingBmp) {
    return false;
  }

  renderer.setOrientation(gfxOrientation);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen(0xFF);

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  bool paintedBmp = false;

  if (validBmp && bitmap) {
    const int x = (bitmap->getWidth() < screenW) ? (screenW - bitmap->getWidth()) / 2 : 0;
    const int y = (bitmap->getHeight() < screenH) ? (screenH - bitmap->getHeight()) / 2 : 0;
    paintedBmp = renderer.drawBitmap(*bitmap, x, y, screenW, screenH, 0, 0);
    bitmap.reset();
    file.close();
  }

  if (!paintedBmp) {
    if (failClosedOnMissingBmp) {
      return false;
    }
    renderer.drawCenteredText(UI_12_FONT_ID, screenH / 2 - 20, "Dashboard empty", true);
    renderer.drawCenteredText(UI_10_FONT_ID, screenH / 2 + 12, "Hold Home to exit", true);
  }

  renderPageIndicator(renderer, boardState, currentPage);
  return paintedBmp;
}

}  // namespace

bool DashboardActivity::drawPageToRenderer(GfxRenderer& renderer, const dashboard::BoardState& boardState,
                                           const uint8_t currentPage, const HalDisplay::RefreshMode refreshMode,
                                           const bool failClosedOnMissingBmp) {
  const bool paintedBmp = composePageToRenderer(renderer, boardState, currentPage, failClosedOnMissingBmp);
  if (!paintedBmp && failClosedOnMissingBmp) {
    return false;
  }
  renderer.displayBuffer(refreshMode);
  return paintedBmp;
}

void DashboardActivity::render(RenderLock&&) {
  const HalDisplay::RefreshMode mode = nextRefreshMode;
  nextRefreshMode = HalDisplay::FAST_REFRESH;
  composePageToRenderer(renderer, boardState, currentPage, false);
  if (!statusOverlay.empty()) {
    GUI.drawPopup(renderer, statusOverlay.c_str());
    return;
  }
  if (actionPopup.isActive()) {
    actionPopup.render(renderer);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }
  renderer.displayBuffer(mode);
}

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
