# Wall Dashboard Mode (Xteink X4 Pro)

Wall dashboard mode turns the Xteink X4 Pro (`x4pro` firmware) into a multi-page dashboard display. Sleep is the default state: on every deep-sleep timer wakeup, the device keeps the frontlight off, connects to a saved Wi-Fi network, checks `GET <baseUrl>/api/v1/board/meta`, downloads only changed `480x800` 1-bit portrait BMP pages into `/board/`, paints the wake-time `show_page` (1:1 with the 24 px bottom indicator), tears down Wi-Fi, and goes straight back to deep sleep for the `next_wake_seconds` returned by `meta`.

When the user turns the device on deliberately (Power button wake), it opens the cached page for the current slot (`showPage`) immediately before any network activity, accepts horizontal swipes and Previous/Next button flips, and returns to deep sleep on the standard idle timeout or Power button press. The next scheduled timer wake always paints the wake-time `show_page` again, never the page the user last swiped to.

## Prerequisites

1. Join and save at least one Wi-Fi network on the device (`Settings -> Connectivity -> Wi-Fi Networks`, stored in `/.crosspoint/wifi.json`).
2. Create `/.crosspoint/dashboard.json` on the SD card (for example via USB Drive mode or an SD card reader).

## Configuration (`/.crosspoint/dashboard.json`)

```json
{
  "enabled": true,
  "baseUrl": "https://dashboard.example.com/board",
  "token": "YOUR_BOARD_TOKEN",
  "intervalSeconds": 10800
}
```

### Fields

| Field | Type | Default | Description |
| --- | --- | --- | --- |
| `enabled` | boolean | `false` | Enables timer-wake dashboard sync and arms the wake timer whenever the device enters deep sleep. |
| `baseUrl` | string | `""` | Server base URL (`http://` or `https://`). Syncs `<baseUrl>/api/v1/board/meta` and `<baseUrl>/api/v1/board/page/{n}.bmp`. Trailing slashes are stripped. |
| `token` | string | `""` | Sent as the `X-Board-Token` HTTP request header. |
| `intervalSeconds` | number | `10800` | Fallback deep-sleep wakeup interval in seconds (`900`..`86400`) used before `meta` supplies `next_wake_seconds`. |
| `minBatteryPercent` | number | `20` | Optional battery percentage cutoff (`20`..`50`). Below this level, Wi-Fi join is skipped and the timer re-arms. |

`/.crosspoint/dashboard.json` is listed in `protectedpaths::SENSITIVE_FILES` so the web file manager and SD plugins cannot read or overwrite your `token`.

## Wake Timing (`next_wake_seconds`)

- On every successful sync, `meta.next_wake_seconds` (aligned server-side to `meta.next_page_at`) is clamped to `900`..`86400` seconds (`15 min`..`24 h`) and used as the single source of truth for the next deep-sleep timer wakeup.
- That resolved `nextWakeSeconds` is persisted in `/board/state.json` and RTC state so deliberate wake sessions and fail-closed cycles preserve the server's schedule.

## Page Store (`/board/`)

- Pages are cached atomically (`.part` validated then `replaceFile`) at `/board/page-{n}.bmp` (`1`-based up to `16` pages).
- `/board/state.json` tracks:
  - `pageCount`: number of cached pages
  - `etags`: per-page `ETag` list (`If-None-Match` sends `304` for unchanged pages)
  - `titles`: page titles read from `meta` (never hardcoded)
  - `showPage`: wake-time page requested by server `meta.show_page`
  - `lastDisplayedPage`: local display preference updated on user swipes (never overrides `showPage` on wake)
  - `nextWakeSeconds` / `nextPageAt`: server-provided wake cadence and boundary timestamp
  - `lastSyncTime` / `lastSyncEpoch`: timestamp of the last successful sync

## Navigation & Indicator

- **Swipe**: Horizontal swipe left advances to the next page; swipe right goes to the previous page, wrapping at both ends (works completely offline).
- **Physical buttons**: Previous / Next side keys (`PageBack` / `PageForward`, plus `Left` / `Right` in simulator) perform the same wrapped page turn.
- **Page indicator**: Rendered at display time in the bottom `24 px` strip (`n/total` plus filled/hollow dots, black ink on a solid white strip) so it remains readable over dark pages with zero extra download. The server leaves the bottom 24 px band clean.
- **Session persistence**: When sleeping from `DashboardActivity` (idle timeout or Power button), `SleepActivity` is skipped so the dashboard image remains on screen. Next timer wake restores `showPage`.

## Fail-Closed & Recovery

- **Image contract**: Expects uncompressed 1-bit `480x800` BMPs (`biPlanes == 1`, `biBitCount == 1`, `biCompression == 0`, valid palette before pixels, `<= 128 KB`), rendered 1:1 (`HALF_REFRESH` on timer wake and initial open, `FAST_REFRESH` on page flips).
- **Fail closed**: Network errors, timeouts, `401`, non-`200`/`304`, short reads, or malformed BMP/meta responses leave cached `/board/` files and the current panel image untouched and immediately return to deep sleep with the wake timer re-armed.
- **Escape to reader UI**: **Long-press the Home button** (`wasHomeKeyLongPressed`) exits `DashboardActivity` back to the normal Home screen at any time, even if `/board/` is empty or corrupt. In the simulator (or on boards with a physical Back key), holding Back on power-button wake also boots to Home.
- **Settings controls** (`Settings -> System`):
  - `Wall Dashboard`: toggle automatic wake sync and dashboard wake routing on/off without erasing credentials
  - `Open Wall Dashboard`: enter the dashboard viewer immediately from cached pages

## Diagnostics (`/.crosspoint/dashboard/wake.log`)

Each wake logs one summary line to serial (`[DASH]`) and appends it to `/.crosspoint/dashboard/wake.log` (rotated at 256 KB), including the painted page number and sleep duration:

```text
2026-12-08T14:44:42Z wake=timer bat=84% bat_drop=1% wifi=ok(1420ms) http=200 bytes=48062 page=2 sleep_s=1800 panel=painted total_ms=4360 awake_s=4.4
```
