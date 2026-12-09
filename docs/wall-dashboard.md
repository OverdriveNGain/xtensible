# Wall Dashboard Mode (Xteink X4 Pro)

Wall dashboard mode turns the Xteink X4 Pro (`x4pro` firmware) into a multi-page dashboard display. Sleep is the default state: on every deep-sleep timer wakeup, the device keeps the frontlight off, connects to a saved Wi-Fi network, checks `GET <baseUrl>/api/v1/board/meta`, downloads only changed 1-bit BMP pages (`480x800` portrait or `800x480` landscape) into `/board/`, paints the wake-time `show_page` with a full refresh and the 24 px bottom indicator, tears down Wi-Fi, and goes straight back to deep sleep for the `next_wake_seconds` returned by `meta`.

When the user turns the device on deliberately (Power button wake), it opens the cached page for the current slot (`showPage`) immediately before any network activity, accepts horizontal swipes, edge taps, and Previous/Next button flips, and returns to deep sleep on the standard idle timeout or Power button press. The next scheduled timer wake always paints the wake-time `show_page` again, never the page the user last swiped to.

## Companion Server Repository

Wall Dashboard Mode works together with the companion server repository [`OverdriveNGain/pudgy-eink-board`](https://github.com/OverdriveNGain/pudgy-eink-board) (local sibling workspace `../workspace-eink-board`). That repository serves the `/api/v1/board/*` endpoints, renders the 1-bit BMP pages (`480x800` portrait or `800x480` landscape), schedules `show_page` and `next_wake_seconds`, and hosts the shared wire contract in its `docs/01-api-contract.md`. Keep protocol, orientation, and BMP layout changes (including the reserved 24 px bottom strip) in sync across both repositories.

## Prerequisites

1. Join and save at least one Wi-Fi network on the device (`Settings -> Connectivity -> Wi-Fi Networks`, stored in `/.crosspoint/wifi.json`).
2. Configure `/.crosspoint/dashboard.json` either:
   - **Over Wi-Fi (recommended):** Open File Transfer (`http://crosspoint.local/settings`) in a browser and fill in the **Wall Dashboard** card (or `POST /api/dashboard`). The board `token` is write-only over HTTP and never sent back by `GET /api/dashboard`.
   - **Via SD card:** Create `/.crosspoint/dashboard.json` directly on the SD card (for example via USB Drive mode or an SD card reader).

## Configuration (`/.crosspoint/dashboard.json`)

```json
{
  "enabled": true,
  "baseUrl": "https://dashboard.example.com/board",
  "token": "YOUR_BOARD_TOKEN",
  "intervalSeconds": 10800,
  "minBatteryPercent": 20,
  "orientation": "auto",
  "fullRefreshEvery": 8
}
```

### Settings Table

| Field (`dashboard.json`) | Settings UI (`Settings -> System`) | Type / Values | Default | Description |
| --- | --- | --- | --- | --- |
| `enabled` | `Wall Dashboard` | boolean | `false` | Enables timer-wake dashboard sync and arms the wake timer whenever the device enters deep sleep. |
| `baseUrl` | — | string | `""` | Server base URL (`http://` or `https://`). Syncs `<baseUrl>/api/v1/board/meta` and `<baseUrl>/api/v1/board/page/{n}.bmp`. Trailing slashes are stripped. |
| `token` | — | string | `""` | Sent as the `X-Board-Token` HTTP request header. |
| `intervalSeconds` | — | number (`900`..`86400`) | `10800` | Fallback deep-sleep wakeup interval in seconds used before `meta` supplies `next_wake_seconds`. |
| `minBatteryPercent` | — | number (`20`..`50`) | `20` | Battery percentage cutoff. Below this level, Wi-Fi join is skipped and the timer re-arms. |
| `orientation` | `Dashboard Orientation` | `"auto"`, `"portrait"`, `"landscape"` | `"auto"` | `"auto"` follows `meta.orientation` from the server; `"portrait"` or `"landscape"` appends `?orientation=<value>` to requests. |
| `fullRefreshEvery` | `Dashboard Full Refresh` | number (`1`..`50`; UI cycles `1, 4, 8, 12, 16, 20`) | `8` | Runs a `FULL_REFRESH` every N interactive page flips to clear e-ink ghosting; timer wakes and initial opens always perform a `FULL_REFRESH`. |
| — | `Open Wall Dashboard` | action | — | Opens `DashboardActivity` immediately from cached pages. |
| — | `Sync Wall Dashboard Now` | action | — | Connects to saved Wi-Fi, downloads updated pages into `/board/`, logs `wake=manual`, and opens the dashboard without sleeping. |
| — | `Dashboard Diagnostics` | action | — | Opens the read-only `DashboardDiagnosticsActivity` screen (no network needed). |

`/.crosspoint/dashboard.json` is listed in `protectedpaths::SENSITIVE_FILES` so the web file manager and SD plugins cannot read or overwrite your `token`.

## Orientation & Native Scan Direction

- Pages are rendered server-side in either **480x800** (`portrait`) or **800x480** (`landscape`).
- The X4 Pro panel's native scan direction is **800x480 landscape** (`GfxRenderer::LandscapeCounterClockwise`, `phyX = x`, `phyY = y`).
- The device paints whichever canvas arrives 1:1 with **zero device-side rotation math**.
- Both `renderPageIndicator` (bottom `24 px` strip) and touch hit areas (swipes, left/right third taps, and bottom indicator bar diagnostics trigger) follow the active canvas orientation automatically.
- Exiting `DashboardActivity` restores `GfxRenderer::Portrait` so Home, Settings, and Diagnostics always render in portrait.

## Refresh Policy

- **Timer wakes and opening the dashboard**: always `HalDisplay::FULL_REFRESH` so ghosting never accumulates over unattended operation.
- **Interactive page flips**: `HalDisplay::FAST_REFRESH` for responsiveness, automatically promoted to `HalDisplay::FULL_REFRESH` every `fullRefreshEvery` flips (default `8`).

## Wake Timing (`next_wake_seconds`)

- On every successful sync, `meta.next_wake_seconds` (aligned server-side to `meta.next_page_at`) is clamped to `900`..`86400` seconds (`15 min`..`24 h`) and used as the single source of truth for the next deep-sleep timer wakeup.
- That resolved `nextWakeSeconds` is persisted in `/board/state.json` and RTC state so deliberate wake sessions and fail-closed cycles preserve the server's schedule.

## Page Store (`/board/`)

- Pages are cached atomically (`.part` validated then `replaceFile`) at `/board/page-{n}.bmp` (`1`-based up to `16` pages).
- `/board/state.json` tracks:
  - `pageCount` / `swipePages`: the ordered swipe ring length and physical page order from `meta.swipe_pages`
  - `etags`: per-page `ETag` list (`If-None-Match` sends `304` for unchanged pages)
  - `titles`: page titles read from `meta` (never hardcoded)
  - `orientation`: active canvas orientation (`portrait` or `landscape`)
  - `showPage`: wake-time page requested by server `meta.show_page`
  - `lastDisplayedPage`: local display preference updated on user swipes (never overrides `showPage` on wake)
  - `nextWakeSeconds` / `nextPageAt`: server-provided wake cadence and boundary timestamp
  - `lastSyncTime` / `lastSyncEpoch`: timestamp of the last successful sync
  - `lastWifiRssi` / `lastWakeCause`: telemetry displayed on the Diagnostics screen
- `/board/regions.json` caches the per-page interactive hit-box map (`regions` from `meta`) in the active canvas's pixel coordinates.

## Navigation, Indicator & Diagnostics Screen

- **Swipe / Taps**: Horizontal swipe left (or tap right third) advances to the next page in `meta.swipe_pages`; swipe right (or tap left third) goes to the previous one, wrapping at both ends (works completely offline). Before 18:00 the ring is Reminders → Spending; from 18:00 it is Evening Wrap → Reminders → Spending. A page outside the ring (the transactions timeline) returns to Spending on any turn.
- **Interactive UI elements**:
  - **Reminder checkboxes (Pages 1 & 4)**: Tapping the padded hit-box around any visible reminder checkbox on Page 1 (Reminders) or Page 4 (Evening Wrap) opens a confirmation dialog (`Cancel` / `Mark Done`) showing the reminder name. Confirming connects to saved Wi-Fi, sends `POST <baseUrl>/api/v1/board/action`, refreshes all changed pages (`?force=1` + ETag diff), and repaints with a full refresh.
  - **Top-bar Refresh button (every page)**: Tapping `Refresh` in the upper-right header connects to saved Wi-Fi, fetches `GET <baseUrl>/api/v1/board/meta?force=1`, downloads any changed pages across the board, and repaints. The pill is centred across the title and subheader.
  - **Transactions link (Page 3 → Page 2)**: The underlined `See all transactions` link and Page 2's back chevron are local page changes. Both pages are already cached by the last sync, so neither posts an action nor refetches `meta`.
  - **Hit-box precedence**: Interactive hit-boxes are checked before left/right-third page turns; swipes and side buttons always flip pages. If Wi-Fi or the server is unreachable, the cached pages stay intact and an error dialog offers `Retry` or `OK`.
- **Physical buttons**: Previous / Next side keys (`PageBack` / `PageForward`, plus `Left` / `Right` in simulator) perform the same wrapped page turn.
- **Page indicator**: Rendered at display time in the bottom `24 px` strip at the bottom edge of whichever canvas (`480x800` or `800x480`) is delivered. The page position (`n/total`) and filled/hollow dots are flush left; the right side shows the last successful sync time as `Updated H:MM AM/PM` (or `Updated --` before a sync). Black ink on a solid white strip.
- **Diagnostics screen**: Reachable offline from the dashboard by **triple-tapping** or **long-pressing** the bottom 24 px indicator bar, or via `Settings -> System -> Dashboard Diagnostics`. Displays last wake cause, last sync time, a snapshot `Next sync in:` estimate (captured on screen entry), orientation, current page and full-refresh cadence, battery percent and power source, Wi-Fi RSSI, free SD space, per-page ETags, and the last 5 lines of `wake.log`.
- **Session persistence**: When sleeping from `DashboardActivity` (idle timeout or Power button), `SleepActivity` is skipped so the dashboard image remains on screen. Next timer wake restores `showPage`.

## Fail-Closed & Recovery Steps

- **Image contract**: Expects uncompressed 1-bit `480x800` (portrait) or `800x480` (landscape) BMPs (`biPlanes == 1`, `biBitCount == 1`, `biCompression == 0`, valid palette before pixels, `<= 128 KB`).
- **Fail closed (no stack traces, no blank panel)**: Network errors, timeouts, `401`, non-`200`/`304`, short reads, full SD card writes, or corrupt/missing BMPs leave cached `/board/` files and the current panel image untouched and immediately return to deep sleep with the wake timer re-armed.
- **Token rotated (`401`)**: The device logs `http=401 panel=skipped(401)` and sleeps safely without crashing or blanking the panel. Update the **Board Token** in the Web UI (`Settings -> Wall Dashboard`) or `"token"` in `/.crosspoint/dashboard.json` on the SD card to match the server's new token; the next wake recovers automatically.
- **Corrupt or missing page file**: `hasValidCachedPage` detects missing/corrupt BMPs before `If-None-Match` is sent, forcing a clean re-download into `.part` before replacing `/board/page-{n}.bmp`.
- **SD card full**: Short writes to `.part` fail cleanly, remove the partial file, leave existing cached pages intact, log `skipped(sd)`, and go back to sleep.
- **Crash-loop guard**: If a timer wake ever reboots mid-cycle (`rtcState.wakeInProgress != 0`), the next wake clears the latch, logs `skipped(boot_loop_guard)` or `skipped(crash_recovery)`, and falls through safely.
- **Escape to reader UI**: **Long-press the Home button** (`wasHomeKeyLongPressed`) exits `DashboardActivity` back to the normal Home screen at any time, even if `/board/` is empty or corrupt. In the simulator (or on boards with a physical Back key), holding Back on power-button wake also boots to Home.

## Diagnostics (`/.crosspoint/dashboard/wake.log`)

Each wake logs one summary line to serial (`[DASH]`) and appends it to `/.crosspoint/dashboard/wake.log` (rotated at 256 KB), recording wake cause, battery percentage, power source, refresh mode, painted page, and sleep duration:

```text
2026-12-08T14:44:42Z wake=timer bat=84% bat_drop=1% pwr=battery wifi=ok(1420ms) http=200 bytes=48062 page=2 refresh=full sleep_s=1800 panel=painted total_ms=4360 awake_s=4.4
```
