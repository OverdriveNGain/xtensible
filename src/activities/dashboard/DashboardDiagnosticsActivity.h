#pragma once

#include "util/DashboardMode.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <cstdint>
#include <string>
#include <vector>

#include "../Activity.h"

class DashboardDiagnosticsActivity final : public Activity {
 public:
  explicit DashboardDiagnosticsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                        uint8_t currentPage = 0);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  uint8_t currentPage = 0;
  std::vector<std::string> rawLines;
  std::vector<std::string> wrappedLines;
  int scrollOffset = 0;
  bool linesWrapped = false;

  void collectDiagnostics();
  void ensureWrappedLines();
  void scrollBy(int delta);
};

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
