#pragma once

#include "DashboardCore.h"
#include "DashboardMode.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <cstdint>
#include <string>
#include <vector>

namespace dashboard {

inline constexpr char CONFIG_DIR[] = "/.crosspoint";
inline constexpr char CONFIG_PATH[] = "/.crosspoint/dashboard.json";
inline constexpr char CONFIG_TMP_PATH[] = "/.crosspoint/dashboard.json.part";
inline constexpr char BOARD_DIR[] = "/board";
inline constexpr char BOARD_STATE_PATH[] = "/board/state.json";
inline constexpr char BOARD_STATE_TMP_PATH[] = "/board/state.json.part";
inline constexpr char BOARD_REGIONS_PATH[] = "/board/regions.json";
inline constexpr char BOARD_REGIONS_TMP_PATH[] = "/board/regions.json.part";
inline constexpr char CACHE_DIR[] = "/.crosspoint/dashboard";
inline constexpr char WAKE_LOG_PATH[] = "/.crosspoint/dashboard/wake.log";
inline constexpr char WAKE_LOG_PREV_PATH[] = "/.crosspoint/dashboard/wake.log.prev";

const Config& getConfig();
bool reloadConfig();
bool saveConfig(const Config& cfg);

bool isEnabled();
bool setEnabled(bool enabled);
bool setOrientation(Orientation orientation);
bool setFullRefreshEvery(uint8_t fullRefreshEvery);

bool loadBoardState(BoardState& out);
bool saveBoardState(const BoardState& state);
bool loadBoardRegions(BoardRegions& out);
bool saveBoardRegions(const BoardRegions& regions);
bool updateLastDisplayedPage(uint8_t page);
bool hasValidCachedPage(uint8_t pageNum, Orientation expectedOrientation = Orientation::Auto);

std::vector<std::string> readWakeLogTail(size_t maxLines);
void setLastWakeCause(const char* cause);
const char* getLastWakeCause();
uint64_t currentUtcEpoch();

}  // namespace dashboard

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
