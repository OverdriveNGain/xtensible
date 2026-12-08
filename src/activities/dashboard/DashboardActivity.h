#pragma once

#include "util/DashboardMode.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <HalDisplay.h>

#include <cstdint>

#include "../Activity.h"
#include "util/DashboardCore.h"

class DashboardActivity final : public Activity {
 public:
  explicit DashboardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, uint8_t initialPage = 0);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool handleHomeGesture() override;

  // Shared 1:1 BMP + 24 px bottom indicator renderer used by both interactive UI
  // and headless timer-wake repaints.
  static bool drawPageToRenderer(GfxRenderer& renderer, const dashboard::BoardState& boardState, uint8_t currentPage,
                                 HalDisplay::RefreshMode refreshMode);

 private:
  uint8_t initialPage = 0;
  uint8_t currentPage = 0;
  dashboard::BoardState boardState;
  HalDisplay::RefreshMode nextRefreshMode = HalDisplay::HALF_REFRESH;

  void selectPage(uint8_t page, HalDisplay::RefreshMode refreshMode);
};

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
