#pragma once

#include "DashboardCore.h"
#include "DashboardMode.h"

#if CROSSPOINT_DASHBOARD_UI_ENABLED

#include <cstdint>

namespace dashboard {

inline constexpr char CONFIG_DIR[] = "/.crosspoint";
inline constexpr char CONFIG_PATH[] = "/.crosspoint/dashboard.json";
inline constexpr char CONFIG_TMP_PATH[] = "/.crosspoint/dashboard.json.part";
inline constexpr char BOARD_DIR[] = "/board";
inline constexpr char BOARD_STATE_PATH[] = "/board/state.json";
inline constexpr char BOARD_STATE_TMP_PATH[] = "/board/state.json.part";

const Config& getConfig();
bool reloadConfig();
bool saveConfig(const Config& cfg);

bool isEnabled();
bool setEnabled(bool enabled);

bool loadBoardState(BoardState& out);
bool saveBoardState(const BoardState& state);
bool updateLastDisplayedPage(uint8_t page);
bool hasValidCachedPage(uint8_t pageNum);

}  // namespace dashboard

#endif  // CROSSPOINT_DASHBOARD_UI_ENABLED
