#pragma once

#include <BoardConfig.h>

#if defined(FREEINK_DEVICE_X4PRO) && FREEINK_DEVICE_X4PRO
#define CROSSPOINT_DASHBOARD_UI_ENABLED 1
#else
#define CROSSPOINT_DASHBOARD_UI_ENABLED 0
#endif

#if CROSSPOINT_DASHBOARD_UI_ENABLED && !defined(SIMULATOR)
#define CROSSPOINT_DASHBOARD_ENABLED 1
#else
#define CROSSPOINT_DASHBOARD_ENABLED 0
#endif

#if CROSSPOINT_DASHBOARD_ENABLED

#include <HalGPIO.h>
#include <HalPowerManager.h>

#include <cstdint>

#include "DashboardCore.h"

class GfxRenderer;

namespace dashboard {

using WifiJoinFn = bool (*)(unsigned long deadlineMs);
using PrepareDisplayFn = void (*)();

enum class InteractiveResultStatus : uint8_t {
  Ok = 0,
  AlreadyDone = 1,
  Conflict = 2,
  WifiFailed = 3,
  AuthFailed = 4,
  Timeout = 5,
  ServerError = 6,
  ConfigError = 7,
  StorageError = 8,
  Oom = 9,
};

struct InteractiveResult {
  InteractiveResultStatus status = InteractiveResultStatus::Ok;
  int httpStatus = 0;
};

void setInteractiveWifiJoiner(WifiJoinFn joinWifi);
InteractiveResult runInteractiveRefresh(BoardState& outState, BoardRegions& outRegions);
InteractiveResult runInteractiveCompleteReminder(int32_t reminderId, int32_t occurrenceId, BoardState& outState,
                                                 BoardRegions& outRegions);

// POSTs {"action":"navigate","page":<pageTarget>} and refetches meta, so the
// server's pinned show_page decides the next painted page. No client-side
// routing: a failed post/refetch leaves the current page on screen.
InteractiveResult runInteractiveNavigate(std::string_view pageTarget, BoardState& outState, BoardRegions& outRegions);

// Fail-closed SD mount failure handler on a timer wake: logs and re-arms the
// timer without touching the panel when a prior dashboard cycle armed the timer.
void handleStorageFailureOnTimerWake(HalGPIO& gpio);

// Initializes dashboard RTC tracking and loads /.crosspoint/dashboard.json.
// Clears stale wake-in-progress state when a prior timer wake crashed or hung.
void onBootWithStorage(HalGPIO::WakeupReason wakeupReason, bool rebootedFromPanic);

// Executes the headless timer-wake sync cycle, paints show_page + indicator
// directly on success, and always returns to deep sleep when enabled (unless
// crash recovery falls through to normal boot).
void runTimerWake(HalGPIO& gpio, GfxRenderer& renderer, PrepareDisplayFn prepareDisplay, WifiJoinFn joinWifi);

// Returns the timer wakeup interval in microseconds for a normal enterDeepSleep()
// (0 when dashboard mode is disabled), and snapshots battery telemetry for drop tracking.
uint64_t prepareForNormalDeepSleep(const HalPowerManager& pm);

// Returns the pending timer wakeup interval in microseconds (0 when disabled)
// for rejected power-button wakes that immediately return to deep sleep.
uint64_t pendingTimerWakeUs();

struct ManualSyncResult {
  bool ok = false;
  uint8_t showPage = 0;
  char message[64] = {};
};

// Triggers an on-demand sync from Settings -> System -> Sync Wall Dashboard Now.
// Connects to saved Wi-Fi, downloads changed pages into /board/, logs one
// wake=manual line to wake.log, and tears down Wi-Fi without entering deep sleep.
ManualSyncResult runManualSync();

}  // namespace dashboard

#endif  // CROSSPOINT_DASHBOARD_ENABLED
