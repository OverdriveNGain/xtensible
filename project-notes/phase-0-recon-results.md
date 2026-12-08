# Phase 0 Device Recon: Xteink X4 Pro Dashboard Mode

- **Date**: 2026-12-08
- **Repository (`origin`)**: `https://github.com/OverdriveNGain/xtensible.git`
- **Base branch**: `develop` (`a0f9ed6a2ccbc51fa161acabc02532c8ce208b99`)
- **Work branch**: `feature/pudgy-integration`
- **FreeInk SDK submodule (`freeink-sdk/`)**: `fe8d01fd4ceaa18fa60f9eed5d2577f25d7103d8` (`remotes/origin/picco-aw32001-charger-3-gfe8d01f`)
- **Target device / PlatformIO env**: Xteink X4 Pro (`esp32s3`), `[env:x4pro]`
- **Scope**: Read-only recon. No `.cpp` or `.h` files, build configs, partitions, or translations were modified.

---

## 1. Summary of Repository Docs & Build Configuration

- **`AGENTS.md` and `CLAUDE.md`** (identical 72-line files; `AGENTS.md:1-72`, `CLAUDE.md:1-72`):
  - Integration work targets `develop` (`:17`). Claims must cite file paths and line numbers; every heap allocation must be justified (`:19`).
  - `freeink-sdk/` supplies board profiles, drivers, and UI components; submodule revision differences must be tracked (`:7-13`).
  - Human ownership (`:50-66`): humans write PR descriptions and open/close PRs (`:59-62`); local commits and pushes require explicit human approval (`:60-62`).
  - `firmware-handoff` is mandatory before declaring any firmware/build-affecting change ready (`:68-72`); read-only recon/docs skip implementation handoff (`:72`).
  - Upstream `SCOPE.md:35,58` excludes new external network connectors and background Wi-Fi; this work targets the personal fork (`OverdriveNGain/xtensible.git`).
- **`docs/sd-plugins.md`**:
  - SD plugin roots are `/.crosspoint/plugins`, `/plugins`, and `/.plugins` (`:29-32`), providing 4 surfaces: browser `plugin.js`, `/api/plugin-jobs`, on-device `device.json` catalogs, and firmware events (`:92-151,521-533`).
  - Keeps one TLS session alive across requests because repeated TLS handshakes fragment heap (`:502-503`).
  - `TrustedTime` keeps a monotonic clock floor in NVS, advances on sleep entry, and snaps via SNTP on Wi-Fi join (`:627-634`).
- **`docs/plugin-events.md`**:
  - Event whitelist: `reader.open`, `reader.exit`, `reader.session`, `book.downloaded`, `sleep.enter` (`:47-53`).
  - `sleep.enter` implies `"connect": true` (`:174-177`) and supports streaming `"download"` handlers (1 MB cap) straight to SD before the sleep screen renders (`:138-157`).
  - Sleep Wi-Fi bring-up requires battery ≥ 20% and uses a 10 s join deadline, followed by a cooperative drain budget of 4 HTTP operations and 15 s (`:186-206,287-297`).
- **`docs/controls.md`**:
  - On X4 Pro, power button **Double click** defaults to Frontlight, which delays single-click sleep/action by up to 0.5 s unless set to **Ignore** (`:19-24`).
  - Capacitive **Home** button tap defaults to Home (`:28-32`).
- **`platformio.ini`**:
  - `[env:x4pro]` (`:409-430`) extends `[base]` (`:410`), intentionally skipping `[firmware_tuned]` so PioArduino's prebuilt `dio_opi` TinyUSB CDC/MSC stack remains linked (`:199-202,414-416`).
  - TLS stack is `wolfssl/Arduino-wolfSSL @ 5.7.2` (`:194`) with `-DFREEINK_NET_WOLFSSL=1`, TLS 1.3, SP ECC, software RSA (`-DNO_WOLFSSL_ESP32_CRYPT_RSA_PRI`), `HAVE_MAX_FRAGMENT`, and custom wolfSSL patches (`:83-125,147`).

---

## 2. `x4pro` PlatformIO Environment

- **Environment**: `[env:x4pro]` extending `[base]` (`platformio.ini:409-430`).
- **Platform & Framework**: `pioarduino/platform-espressif32` `55.03.311`, `framework = arduino` (`platformio.ini:10,12`), `framework-arduinoespressif32 @ 3.3.11` (`framework-arduinoespressif32-libs @ 5.5.5`), `toolchain-xtensa-esp-elf @ 14.2.0+20260121`, `tool-esptoolpy @ 5.3.0`.
- **Board & MCU**: `board = esp32-s3-devkitc1-n16r8`, `board_build.mcu = esp32s3` (`platformio.ini:411-412`), 240 MHz dual-core Xtensa ESP32-S3, 16 MB flash, 8 MB octal PSRAM (`-DBOARD_HAS_PSRAM`, `platformio.ini:421`).
- **Memory type & flash mode**:
  - `board_build.arduino.memory_type = dio_opi` (`platformio.ini:413`): DIO flash + OPI PSRAM (overrides the board JSON's `qio_opi`).
  - `board_build.flash_mode = dio`, `board_build.flash_size = 16MB`, `board_upload.maximum_size = 16777216` (`platformio.ini:34-35,135-136`).
- **Partition table** (`board_build.partitions = partitions.csv`, `platformio.ini:137`, `partitions.csv:1-7`):
  - `nvs` (`0x9000`, `0x5000` / 20 KB)
  - `otadata` (`0xe000`, `0x2000` / 8 KB)
  - `app0` (`0x10000`, `0x640000` / 6,553,600 B = 6.25 MB)
  - `app1` (`0x650000`, `0x640000` / 6,553,600 B = 6.25 MB)
  - `spiffs` (`0xc90000`, `0x360000` / 3.375 MB)
  - `coredump` (`0xFF0000`, `0x10000` / 64 KB)
  - Note: CrossPoint's `partitions.csv` differs from the OEM X4 Pro partition table documented in `freeink-sdk/docs/xteink-x4pro-support.md:366-382` (`app0` `0x10000`..`0x7E0000`, `app1` `0x7F0000`..`0x7E0000`), so flashing CrossPoint replaces the partition table as well as the app.
- **Flash offsets**:
  - `board_upload.offset_address = 0x10000` (`platformio.ini:36`).
  - Combined `firmware.factory.bin` layout reported by PlatformIO build: `0x0000` `bootloader.bin`, `0x8000` `partitions.bin`, `0xe000` `boot_app0.bin`, `0x10000` `firmware.bin`.
- **Key `x4pro` build flags** (`platformio.ini:38-128,417-429`):
  - `-DFREEINK_DEVICE_X4PRO=1`, `-DFREEINK_CAP_USB_MSC=1`, `-DBOARD_HAS_PSRAM`, `-DUSE_BLOCK_DEVICE_INTERFACE=1` (1-bit SDMMC), `-DEINK_DISPLAY_SINGLE_BUFFER_MODE=1`, `-DFREEINK_NET_WOLFSSL=1`, `-DCROSSPOINT_WAIT_FOR_USB_SERIAL`, `-DCROSSPOINT_SERIAL_TEST_HOOKS`, `-DENABLE_SERIAL_LOG`, `-DLOG_LEVEL=2`.
- **Exact build command & artifact path**:
  - Host note: on this macOS host, `/opt/homebrew/bin/pio` runs under Python 3.15.2 and fails the PlatformIO Python version check (`<= 3.14`); use PlatformIO's own Python 3.13 environment:
    ```bash
    /Users/jeremy.amon/.platformio/penv/bin/pio run -e x4pro
    ```
  - Upload command (`platformio.ini:408`):
    ```bash
    /Users/jeremy.amon/.platformio/penv/bin/pio run -e x4pro -t upload
    ```
  - Built artifacts verified on 2026-12-08:
    - `.pio/build/x4pro/firmware.bin` — 5,371,216 bytes (`81.9%` of 6,553,600 B `app0` slot; RAM `34.6%`, 113,540 / 327,680 bytes; DIRAM 203,798 / 341,760 bytes)
    - `.pio/build/x4pro/bootloader.bin` — 18,720 bytes
    - `.pio/build/x4pro/partitions.bin` — 3,072 bytes
    - `.pio/build/x4pro/firmware.factory.bin` — 5,436,752 bytes

---

## 3. Panel Geometry

**Truth from source: the X4 Pro panel's native physical framebuffer is `800×480` LANDSCAPE, NOT `480×800` portrait.**

- **Board profile (`freeink-sdk/libs/hardware/BoardConfig/include/BoardConfig.h:1942-1944,2023`)**:
  - `displayController = DisplayController::SSD1677` (runtime boot probe in `src/main.cpp:646-652` via `freeink::applyXteinkDisplayController()` may switch `ACTIVE.displayController` to `UC8179` or `UC8279` depending on batch, `BoardConfig.h:158-168,516-519`, `freeink-sdk/docs/xteink-x4pro-support.md:24-53`).
  - `displayWidth = 800`, `displayHeight = 480`, `orientation = NO_FLIP`.
- **Panel drivers**:
  - `Ssd1677Driver::geometry()` (`freeink-sdk/libs/display/FreeInkDisplay/src/driver/Ssd1677Driver.cpp:411-414,426`): `_w = 800`, `_h = 480`, `_wb = 100`, `_bufferSize = 48000`.
  - `Uc8179Driver::geometry()` (`freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8179Driver.cpp:106-110,117`): `_w = 800`, `_h = 480`, `_wb = 100`, `_bufferSize = 48000`.
  - `Uc8279X4Driver::geometry()` (`freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8279X4Driver.cpp:245-249,256`): `_w = 800`, `_h = 480`, `_wb = 100`, `_bufferSize = 48000`.
  - Compile-time facade constants (`FreeInkDisplay.h:79-82`, `HalDisplay.h:52-55`): `DISPLAY_WIDTH = 800`, `DISPLAY_HEIGHT = 480`, `DISPLAY_WIDTH_BYTES = 100`, `BUFFER_SIZE = 48000`.
- **Framebuffer bit depth, stride, and allocation**:
  - **Bit depth**: **1 bit per pixel** (MSB-first within each byte, `1 = white`, `0 = black`; `GfxRenderer.cpp:696-703`, `FreeInkDisplay.cpp:321,377`).
  - **Single buffer mode**: `-DEINK_DISPLAY_SINGLE_BUFFER_MODE=1` (`platformio.ini:42`, `FreeInkDisplay.cpp:298-308`).
  - **Bytes per physical row**: **100 bytes** (`800 / 8`).
  - **Total buffer size**: **48,000 bytes** (`100 × 480`).
  - **Storage location on `x4pro`**: allocated via `heap_caps_malloc(48000, MALLOC_CAP_SPIRAM)` in **PSRAM** (`FREEINK_FB_PSRAM = 1` when `BOARD_HAS_PSRAM` is defined; `BoardConfig.h:417-423`, `FreeInkDisplay.cpp:459-471`), falling back to `malloc` only if PSRAM fails.
- **How 480×800 Portrait works on top of the 800×480 panel**:
  - `GfxRenderer` defaults to `Orientation::Portrait` (`lib/GfxRenderer/GfxRenderer.h:42,147`).
  - In `Portrait`, `GfxRenderer::getScreenWidth()` returns `panelHeight` (**480**) and `GfxRenderer::getScreenHeight()` returns `panelWidth` (**800**) (`lib/GfxRenderer/GfxRenderer.cpp:2092-2118`).
  - `GfxRenderer::drawPixel(x, y, state)` rotates every logical pixel 90° clockwise into the 800×480 physical buffer via `rotateCoordinates()`: `phyX = y`, `phyY = panelHeight - 1 - x` (`lib/GfxRenderer/GfxRenderer.cpp:404-410,665`).
  - **Phase 1 consequence**: A server sending a `480×800` portrait BMP is compatible with `GfxRenderer::drawBitmap()` in `Orientation::Portrait` (no scaling, software 90° CW rotation per pixel in `drawPixel()`). Direct raw `memcpy` into `frameBuffer` would require `800×480` (100 B/row), NOT `480×800` (60 B/row).
  - **Physical uprightness & bezel overlap (`unverified`)**: `BoardConfig.h:1937,2023` notes panel mount orientation is pending hardware confirmation across batches, and `viewableInsets` is `{9, 7, 3, 7}` (`BoardConfig.h:2056`).
    - *Physical test*: Render a `480×800` 1-bit BMP with labeled `TOP`/`BOTTOM`/`LEFT`/`RIGHT` border markers (1 px border + 8 px inset ticks) in `Orientation::Portrait` on the target X4 Pro and inspect which physical edge is up and whether any border pixels are clipped by the bezel.

---

## 4. Accepted BMP Variants & 480×800 Rendering Path

Inspected `src/activities/util/BmpViewerActivity.cpp`, `lib/GfxRenderer/Bitmap.h`, `lib/GfxRenderer/Bitmap.cpp`, `lib/GfxRenderer/BitmapHelpers.h`, `lib/GfxRenderer/BitmapHelpers.cpp`, and `lib/GfxRenderer/GfxRenderer.cpp`:

- **Header & format rules (`Bitmap::parseHeaders()`, `lib/GfxRenderer/Bitmap.cpp:89-151`)**:
  - Signature: `'BM'` (`0x4D42`, `:94-95`).
  - DIB header size: `biSize >= 40` (`BITMAPINFOHEADER` / V4 / V5 accepted; 12-byte OS/2 `BITMAPCOREHEADER` rejected with `DIBTooSmall`, `:101-102`).
  - Planes: `biPlanes == 1` (`:109,114`).
  - **Allowed bit depths**: **1, 2, 4, 8, 24, or 32 bpp** (`:112,115`).
  - **Allowed compression**: `BI_RGB (0)` for all bit depths, or `BI_BITFIELDS (3)` for 32 bpp only (`:117`). RLE4/RLE8 are rejected.
  - **Dimension limits**: `width > 0`, `height != 0` (`height > 0` after abs), `width <= 2048`, `height <= 3072` (`:126-133`).
  - **Row stride**: `rowBytes = (width * bpp + 31) / 32 * 4` (`:136`). For `480×800` 1-bit: `60` bytes/row (480 / 8 = 60, already 4-byte aligned), pixel payload = `48,000` bytes.
- **Row order**:
  - Both **bottom-up (`biHeight > 0`)** and **top-down (`biHeight < 0`)** are accepted (`Bitmap.cpp:105-107`; `GfxRenderer::drawBitmap1Bit()` maps `bmpYOffset = bitmap.isTopDown() ? bmpY : bitmap.getHeight() - 1 - bmpY`, `GfxRenderer.cpp:1710`).
- **Palette requirements (1-bit)**:
  - `colorsUsed == 0` with `bpp <= 8` defaults to `1u << bpp` = `2` entries (`Bitmap.cpp:122`); `colorsUsed > 256` fails with `PaletteTooLarge` (`:123`).
  - Palette is read from file offset `14 + biSize` (`Bitmap.cpp:140-147`) as 4-byte `BGRA` (`rgbBlue`, `rgbGreen`, `rgbRed`, `rgbReserved`), converted to luminance `(77*R + 150*G + 29*B) >> 8` (`:145`).
  - For `bpp <= 2`, `nativePalette = true` (`:156`), so dithering is skipped (`:174-175`) and `readNextRow()` maps `lum >> 6` directly (`:220`; `adjustPixel()` is a no-op with `USE_BRIGHTNESS = false`, `BitmapHelpers.cpp:9,43-44`).
  - `GfxRenderer::drawBitmap1Bit()` draws black (`drawPixel(screenX, screenY, true)`) when `val < 3` (`lum < 192`) and leaves white (`val == 3`, `lum >= 192`) **untouched** (`GfxRenderer.cpp:1729-1736`). Callers must `renderer.clearScreen()` (white `0xFF`) beforehand.
  - **Server requirement**: Both `[black(0,0,0), white(255,255,255)]` and `[white, black]` palettes work (the palette entries decide polarity), **but a 2-entry (8-byte) color table MUST be present** immediately after the DIB header (`bfOffBits = 62` for a 40-byte DIB header, matching `createBmpHeader()` in `BitmapHelpers.cpp:111-150`). If omitted while `biClrUsed == 0`, `parseHeaders()` reads the first 8 pixel bytes as palette colors.
- **Exact `480×800` 1-bit BMP behavior**:
  - In `BmpViewerActivity::onEnter()` (`src/activities/util/BmpViewerActivity.cpp:170-171,197-214,226-227`): `pageWidth = 480`, `pageHeight = 800`, so `x = 0, y = 0`.
  - `GfxRenderer::drawBitmap()` detects `bitmap.is1Bit() && cropX == 0 && cropY == 0` and dispatches to `drawBitmap1Bit()` (`GfxRenderer.cpp:1564-1566`).
  - `drawBitmap1Bit()` computes `scale = 1.0f, isScaled = false` whenever `width <= maxWidth && height <= maxHeight` (`GfxRenderer.cpp:1677-1686`). Thus an exact `480×800` 1-bit BMP is painted **1:1 in logical portrait space with zero scaling and zero cropping** (and rotated 90° CW per pixel in `drawPixel()` into the `800×480` physical buffer).
  - Note: `BmpViewerActivity` uses `FAST_REFRESH` for 1-bit BMPs (`BmpViewerActivity.cpp:236,274-276`), whereas `SleepActivity` uses `HALF_REFRESH` (`kSleepClean`, `SleepActivity.cpp:41,956`). Also note `drawBitmap1Bit()` calls `preserveImagePolarity()` (`GfxRenderer.cpp:1744,1748-1751`), which counter-inverts the image when `display.isInverted()` (dark mode) is true.
- **Unexpected sizes**:
  - **Smaller than `480×800`**: not upscaled; centered with white borders in `BmpViewerActivity` (`:210-214`) and `SleepActivity` (`SleepActivity.cpp:179-182`).
  - **Larger than `480×800`** (up to `2048×3072`, including an `800×480` landscape BMP): **NOT auto-rotated**. Scaled down to fit using nearest-neighbor floor sampling (`std::floor(coord * scale)`, `GfxRenderer.cpp:1679-1686,1711,1720`) and letterboxed/pillarboxed (`BmpViewerActivity.cpp:197-209`). On 1-bit images, nearest-neighbor downscaling drops thin 1 px lines or smears black pixels.
  - **`> 2048` wide or `> 3072` tall (or `<= 0`)**: rejected by `parseHeaders()` (`Bitmap.cpp:126-133`), showing `STR_INVALID_BMP_FILE` in `BmpViewerActivity` (`:278-285`).
- **Live server validation**:
  - Corrected URLs:
    - LAN: `http://192.168.68.101:8792`
    - Canonical public (Tailscale Funnel, includes `/board` path prefix): `https://amon-server.taildf5270.ts.net/board` (full test endpoint: `https://amon-server.taildf5270.ts.net/board/api/v1/board/test.bmp`).
  - Unauthenticated probes verified from this host:
    - `http://192.168.68.101:8792/api/v1/board/test.bmp` → `HTTP/1.1 401 Unauthorized`, `Server: PudgyBoard/0.1 Python/3.14.4`, `Content-Length: 0`.
    - `https://amon-server.taildf5270.ts.net/board/api/v1/board/test.bmp` (`curl --http1.1`) → `HTTP/1.1 401 Unauthorized`, `Server: PudgyBoard/0.1 Python/3.14.4`, `Content-Length: 0`, zero redirects, `/board` prefix stripped cleanly by the proxy.
  - Server-side verified contract (reported by human; auth token not held by agent): authenticated `test.bmp` returns `200`, `480×800`, `1 bpp`, `Content-Length: 48062` (exact match for 14-byte BMP file header + 40-byte `BITMAPINFOHEADER` + 8-byte 2-entry `RGBQUAD` palette + `60 × 800 = 48,000` pixel bytes); `/api/v1/board/meta` returns pages `1..4` (`Daily digest`, `Expenses`, `Spending`, `Evening wrap`); matching `If-None-Match` returns `304` with empty body.
  - `SecureHttpClient` compatibility:
    - `SecureHttpClient::parseUrl()` (`freeink-sdk/libs/network/SecureNet/include/SecureHttpClient.h:470-505`) preserves the `/board` path prefix verbatim when constructing HTTP/1.1 request paths.
    - `SecureHttpClient::sendRequestOnce()` (`SecureHttpClient.h:320-321,338-342`) explicitly handles `304` as bodyless (`_bodyComplete = true`, RFC 9112 §6.3) and keeps the TLS socket reusable (`_connKeptAlive = true`).
  - Authenticated BMP byte inspection & on-device render remain **`unverified`** without the token:
    - *Physical/network test*: With the `X-Board-Token` provided separately, run:
      ```bash
      curl -f -H "X-Board-Token: <token>" https://amon-server.taildf5270.ts.net/board/api/v1/board/test.bmp -o test.bmp
      python3 -c 'import struct; d=open("test.bmp","rb").read(62); print(d[:2], struct.unpack("<IIIIIIHHIIIII", d[2:54]), list(d[54:62]))'
      ```
      Confirm `bfType=b'BM'`, `biWidth=480`, `biHeight=±800`, `biBitCount=1`, `biCompression=0`, `bfOffBits>=62`, valid 8-byte palette, and file size `48062`, then open `test.bmp` via `BmpViewerActivity` on the X4 Pro.

---

## 5. Deep Sleep Story

Inspected `enterDeepSleep()` (`src/main.cpp:580-639`), `HalPowerManager::startDeepSleep()` (`lib/hal/HalPowerManager.cpp:84-164`), and `freeink::PowerManager` (`freeink-sdk/libs/hardware/PowerManager/include/PowerManager.h`, `src/PowerManager.cpp:37-206`):

- **Sleep entry sequence (`enterDeepSleep()`, `src/main.cpp:580-639`)**:
  1. Acquires `HalPowerManager::Lock` (`:581`) and turns frontlight off (`Frontlight.setOn(false)`, `:586`).
  2. Persists `trustedtime::note()` to NVS (`:590`), stops BLE page-turner (`bleturner::beforeSleep(2000)`, `:594`), and runs `deliverSleepPluginEvents(bluetoothStopped)` (`:597`).
  3. Saves `APP_STATE` (`:607`), transitions to `SleepActivity` via `activityManager.goToSleep(fromTimeout)` (`:609`), optionally saves Quick Resume framebuffer (`:611-616`), and runs `syncBookOnSleep(bluetoothStopped)` (`:618`).
  4. Tears down Wi-Fi (`WiFi.disconnect(true); WiFi.mode(WIFI_OFF);`, `:622-625`), sleeps tilt sensor/display/SD (`:633-635`), and calls `powerManager.startDeepSleep(gpio, false)` (`:638`).
- **HAL & SDK sleep actions (`lib/hal/HalPowerManager.cpp:84-164`, `PowerManager.cpp:114-191`)**:
  - Tears down HWCDC USB serial (`logSerial.end()`, `HalPowerManager.cpp:96`).
  - Skips the C3-only GPIO13 battery-off path (`#if !SOC_PM_SUPPORT_EXT1_WAKEUP`, `:99-111`; on ESP32-S3 GPIO13 is display CS, `BoardConfig.h:1952`).
  - Latches `power.latch0` (**GPIO1**) HIGH with `gpio_hold_en()` (`HalPowerManager.cpp:123-132`, `BoardConfig.h:2050`).
  - Calls `PowerManager::powerDownRailsForSleep()` (`HalPowerManager.cpp:141`, `PowerManager.cpp:114-163`):
    - Holds `display.rst` (**GPIO14**) **HIGH** (since `display.powerEnable` is `PIN_UNASSIGNED`, `:153-155`) so an UltraChip/SSD controller stays in deep sleep.
    - Holds `sd.powerEnable` (**GPIO5**) **HIGH** (OFF, active-low rail, `:159`, `BoardConfig.h:1962`).
    - Holds `touch.powerEnable` (**GPIO2**) **HIGH** (OFF, active-low rail, `:160`, `BoardConfig.h:2005`), cutting power to the GT911 (forfeiting touch-to-wake).
  - Calls `PowerManager::deepSleepUntilPowerButton()` (`HalPowerManager.cpp:163`, `PowerManager.cpp:187-191`), which waits for power button release (`:88-98`), arms power button wake (`:77-86`), isolates GPIOs (`esp_sleep_config_gpio_isolate()`, `:166`), enables deep-sleep pad holds (`gpio_deep_sleep_hold_en()`, `:168`), and enters `esp_deep_sleep_start()` (`:170`).
- **Wake sources armed today**:
  - **Only RTC EXT1 on GPIO3** (`BoardConfig::ACTIVE.input.power = 3`, `powerActiveHigh = false`, `BoardConfig.h:1969`) with mode `ESP_EXT1_WAKEUP_ANY_LOW` (`PowerManager.cpp:48-50`), RTC pull-up enabled (`:62-63`), and `ESP_PD_DOMAIN_RTC_PERIPH` kept powered ON (`:55-57`).
  - No touch wake, no RTC alarm wake, and no deep-sleep timer wake are armed today.
- **Does `power.latch0` (GPIO1) stay HIGH across deep sleep on X4 Pro?**
  - **In source: YES.** `HalPowerManager.cpp:123-132` explicitly calls `gpio_hold_dis(GPIO_NUM_1)` → `digitalWrite(1, HIGH)` → `gpio_hold_en(GPIO_NUM_1)`, and `PowerManager.cpp:166-168` calls `gpio_deep_sleep_hold_en()`. Commit `f0c65506` (PR #3215) added this loop specifically to fix X4 Pro battery-only cold boots (#2863).
  - Note on wake: `BoardConfig::holdPowerRails()` (`BoardConfig.h:2506-2508,2533`) releases `gpio_hold_dis()` *before* `pinMode(OUTPUT)`/`digitalWrite(HIGH)` on non-Picco boards (creating a tiny window before re-asserting HIGH, unlike Picco's pre-release `gpio_set_level` on `:2501-2504`).
  - **Hardware verification (`unverified`)**: Not yet tested on this physical X4 Pro unit, especially across a 3-hour battery-only interval.
    - *Physical test*: Flash stock `x4pro`, unplug USB, put device to sleep on battery for ≥60 s (and separately 3 h), short-press power, and verify serial boot logs show `resetReason == ESP_RST_DEEPSLEEP` and `wakeupCause == ESP_SLEEP_WAKEUP_EXT1` (not `ESP_RST_POWERON`). Measure battery drain over 3 h if possible.
- **Timer wake availability in this SDK/IDF version**:
  - `freeink::PowerManager` (`PowerManager.h:20-70`) exposes **no** timer-wake method.
  - ESP-IDF's `esp_sleep_enable_timer_wakeup(uint64_t time_in_us)` (`<esp_sleep.h>`) **is** available and already used for light-sleep polling in `lib/hal/HalPowerManager.cpp:188`. A 3-hour interval (`10,800,000,000 us`) fits cleanly in `uint64_t`.
  - **Phase 1 implications**:
    1. `HalGPIO::getWakeupReason()` (`lib/hal/HalGPIO.cpp:338-358`) only classifies `ESP_SLEEP_WAKEUP_GPIO` and `ESP_SLEEP_WAKEUP_EXT1` as `PowerButton`; **`ESP_SLEEP_WAKEUP_TIMER` currently falls through to `WakeupReason::Other`** (`:358`) and must be handled explicitly in Phase 1.
    2. RTC slow-clock accuracy over 3 hours on ESP32-S3 (internal 136 kHz RC vs external 32.768 kHz crystal, if populated) is **`unverified`**; note the board has a BM8563 I2C RTC at `0x51` (`BoardConfig.h:2036-2040`).
       - *Physical test*: Arm `esp_sleep_enable_timer_wakeup` for 60 s and 3 h on battery, log `millis()` / BM8563 RTC timestamps across wakes, and measure timer drift.

---

## 6. Wi-Fi-on-Wake Behavior & Sleep Drain Budget

Inspected `joinWifiForSleep()` (`src/main.cpp:408-456`), `pickSleepNetworks()` (`src/main.cpp:372-402`), `SLEEP_DRAIN_LIMITS` (`src/main.cpp:458`), `src/util/PluginEvents.cpp:368-464`, `src/util/PluginDrainBudget.h`, and `src/activities/network/WifiSelectionActivity.cpp:461-495`:

- **`joinWifiForSleep(bool showPopup)` (`src/main.cpp:408-456`)**:
  - Returns immediately if `WiFi.status() == WL_CONNECTED` (`:409`).
  - Single-attempt guard per sleep cycle via `sleepJoinFailed` (`:411-412,596`).
  - Battery gate: reads `powerManager.readBatteryPercentage(battery)`; skips join if readable and `< 20%`, proceeds if unreadable (`:414-420`).
  - Loads credentials from SD (`/.crosspoint/wifi.json`, `WifiCredentialStore.h:44`) via `WIFI_STORE.loadFromFile()` (`:422`).
  - **UI side effect**: if `showPopup` is `true`, calls `GUI.drawPopup(renderer, tr(STR_LOADING_POPUP))` (`:423`). Phase 1 dashboard mode **must not** pass `showPopup = true` (or reuse `deliverSleepPluginEvents` as-is), because fail-closed mode must never touch the panel on network/HTTP failure.
  - Calls `WiFi.mode(WIFI_STA)` (`:424`), then `pickSleepNetworks()` (`:372-402`):
    - If `WIFI_STORE.getCredentialCount() <= 1`: skips `WiFi.scanNetworks()` and returns the single saved credential (`:374-377`).
    - If `> 1` saved network: runs synchronous `WiFi.scanNetworks()`, keeps up to 2 in-range networks prioritizing `lastConnectedSsid` (`INT32_MAX`) then strongest RSSI (`:378-401`).
  - Configures `WiFi.persistent(false)`, `WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN)`, `WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL)` (`:435-437`).
  - Loops over up to 2 networks: `WiFi.disconnect(true, true)` → `delay(100)` → `WiFi.begin(network.ssid.c_str(), network.password.c_str())` → polls `WiFi.status() != WL_CONNECTED` every `100 ms` up to a `10,000 ms` deadline (`:438-449`).
  - On connection: `WiFi.setSleep(false)` (`:452`) and `trustedtime::startSync()` (`:453`).
- **Sleep drain budget (`src/main.cpp:458,497,507`, `PluginEvents.cpp:368-464`, `PluginDrainBudget.h:12-33`)**:
  - `SLEEP_DRAIN_LIMITS{4, 15000}`: **4 HTTP operation attempts** (`maxAttempts = 4`) and **15,000 ms cooperative elapsed window** (`maxElapsedMs = 15000`) starting after Wi-Fi join (`PluginEvents.cpp:463-464`), plus `maxEvents = 4` delivered outbox lines (`src/main.cpp:497,507`).
  - Failed requests, `401/403` password-token mints, and retries each consume an attempt (`PluginEvents.cpp:391,423,433`).
  - `shouldAbort` is polled inside `SecureClient` / `SecureHttpClient` read/handshake loops, **not** during blocking DNS (`Network.hostByName`) or `WiFiClient::connect()`, which can exceed 15 s (`PluginDrainBudget.h:11`, `docs/plugin-events.md:199-201`).
  - Download handlers stream into `<dest>.part` (1 MB cap, `PluginEvents.cpp:387-395`) and perform a backup-guarded swap via `<dest>.bak` only on `2xx` (`:396-420`).
- **Does saved-credential join succeed unattended on wake without opening Join Network (upstream issue #3525)?**
  - **Code assessment for X4 Pro**:
    - `joinWifiForSleep()` explicitly loads `/.crosspoint/wifi.json` (`src/main.cpp:422`) and uses the same STA configuration (`persistent(false)`, `WIFI_STA`, `disconnect(true, true)`, `WIFI_ALL_CHANNEL_SCAN`, `WIFI_CONNECT_AP_BY_SIGNAL`) as `WifiSelectionActivity::attemptConnection()` (`src/activities/network/WifiSelectionActivity.cpp:468-494`).
    - X4 Pro runs on ESP32-S3 with 8 MB PSRAM, `wifiMaxTxPower = 0` (`BoardConfig.h:929,2057`), and the prebuilt Arduino Wi-Fi stack (no C3 DRAM pressure or `CONFIG_ESP_WIFI_IRAM_OPT=n`).
    - Minor code differences vs `WifiSelectionActivity`: `joinWifiForSleep()` always passes `network.password.c_str()` (never 1-arg `WiFi.begin(ssid)` for open networks, `src/main.cpp:442` vs `WifiSelectionActivity.cpp:490-494`), does not call `WiFi.setHostname()`, and on the single-saved-network path calls `WiFi.disconnect(true, true)` immediately after `WiFi.mode(WIFI_STA)` without a prior scan.
  - **Hardware outcome (`unverified`)**: Whether unattended saved-credential Wi-Fi join reliably obtains `WL_CONNECTED` + DHCP IP after deep-sleep wake on X4 Pro without first entering `WifiSelectionActivity` can only be settled on hardware.
    - *Physical test*: Save target Wi-Fi credentials once via Join Network, enter deep sleep, wake on battery/USB without opening Join Network, trigger `joinWifiForSleep()` (or Phase 1 wake join) + HTTP GET across 10 consecutive deep-sleep cycles, and verify `WL_CONNECTED`, RSSI, DHCP IP, and join time in serial logs.

---

## 7. Touch Input Capabilities (`src/MappedInputManager.h`)

Inspected `src/MappedInputManager.h`, `src/MappedInputManager.cpp`, `lib/hal/HalGPIO.cpp`, `freeink-sdk/libs/hardware/InputManager/src/InputManager.cpp`, `src/activities/ActivityManager.cpp`, and `src/activities/util/BmpViewerActivity.cpp`:

- **Is `hasTouch()` true on `x4pro`?**
  - **Compile-time**: **Yes.** `-DFREEINK_DEVICE_X4PRO=1` sets `FREEINK_TOUCH_DEVICE_SELECTED = 1` → `FREEINK_CAP_TOUCH = 1` and `FREEINK_TOUCH_GT911 = 1` (`BoardConfig.h:227-233,250-254`).
  - **Runtime**: `MappedInputManager::hasTouch()` (`MappedInputManager.cpp:257`) → `HalGPIO::hasTouch()` (`HalGPIO.cpp:181`) → `InputManager::hasTouch()` (`InputManager.cpp:762-771`), which returns `touchDataEnabled` set by `beginGt911()` when the GT911 ACKs at `0x5D` or `0x14` (`InputManager.cpp:2548-2610`). X4 Pro's `XTEINK_X4_PRO` profile enables GT911 on I2C SDA=39/SCL=38, INT=10, RST=4, active-LOW power GPIO2, `swapXY=true`, `flipY=true`, `hasHomeKey=true` (`BoardConfig.h:1991-2010`).
- **Tap and touch helpers (`src/MappedInputManager.h:92-120`, `src/MappedInputManager.cpp:257-358`)**:
  - `hasTouch()`
  - `wasScreenTapped(int& x, int& y)` (excludes taps inside `HeaderBackTapTarget`, `MappedInputManager.cpp:275`)
  - `wasScreenTouchPressed(int& x, int& y)` (immediate press edge)
  - `wasScreenTouchDown(int& x, int& y)` (held tap-candidate past `90 ms` dwell, `MappedInputManager.cpp:253,290-298`)
  - `wasScreenLongPress(int& x, int& y)` (one-shot SDK long-press; calls `gpio.suppressTouchContact()` so finger lift does not also fire a tap, `MappedInputManager.h:97-103`, `MappedInputManager.cpp:300-309`)
  - `isScreenTouchHeld(int& x, int& y)` (live drag position)
  - `wasScreenTouchReleased()` (raw release edge)
  - `rowTouch(...)` / `colTouch(...)` (hit-tested list/button helpers returning `RowTouch::None | Down | Tap`)
- **Swipe and edge-gesture helpers (`src/MappedInputManager.h:38,122-144`, `src/MappedInputManager.cpp:360-444`)**:
  - `enum class SwipeDir { None, Left, Right, Up, Down }` (`MappedInputManager.h:38`)
  - `SwipeDir wasSwipe(int* startX = nullptr, int* startY = nullptr)` (`:122`, decodes endpoints via `renderer.tapToLogical()` and classifies via `freeink::ui::swipeDirection()`, `MappedInputManager.cpp:360-391`)
  - `wasBackGesture()` (`:125`): header back-button tap or left-edge right-swipe (`ScreenEdge::Left`; also folded into `Button::Back` in `wasPressed()`/`wasReleased()`, `MappedInputManager.cpp:407-426,466,484`)
  - `wasHomeGesture()` (`:129`): on X4 Pro (`hasHomeKey() == true`), driven by `homeAction == HomeButtonAction::Home` from the GT911 capacitive Home key rather than bottom-edge swipe (`MappedInputManager.cpp:436-441`)
  - `wasMenuGesture()` (`:136`): top-edge down-swipe (`ScreenEdge::Top`, `:432`)
  - `wasReaderMenuSwipeUp()` (`:141`): bottom-edge up-swipe (available on home-key boards like X4 Pro, `:434`)
  - `wasLightPanelGesture()` (`:144`): top-edge down-swipe (`ScreenEdge::Top`, `:443`)
- **How an activity consumes a swipe**:
  - Example (`src/activities/util/BmpViewerActivity.cpp:464-477`):
    ```cpp
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) { ... return; }
    const auto swipe = mappedInput.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Left) { openSibling(1); return; }
    if (swipe == MappedInputManager::SwipeDir::Right) { openSibling(-1); return; }
    ```
  - Same pattern appears in `HomeActivity::loop()` (`src/activities/home/HomeActivity.cpp:378-388`) and `EpubReaderActivity.cpp:3226-3230` (`SwipeDir::Up` / `SwipeDir::Down`).
  - **Important `ActivityManager` interception**: `ActivityManager::loop()` intercepts `wasHomeGesture()` (`src/activities/ActivityManager.cpp:133-139`, calling `currentActivity->handleHomeGesture()` or `goHome()`) and `wasLightPanelGesture()` (`:154-159`, pushing `FrontlightPanelActivity`) **before** invoking `currentActivity->loop()`.

---

## 8. Stock Firmware Rollback Image & Restore Commands

### Saved Stock CrossPoint `x4pro` Rollback Artifacts

Built cleanly from `develop` (`a0f9ed6a2ccbc51fa161acabc02532c8ce208b99`, `freeink-sdk` `fe8d01fd`) and saved under gitignored `build/rollback/` (`.gitignore:17`):

| Artifact | Path | Size (bytes) | SHA-256 |
|---|---|---|---|
| App firmware | `build/rollback/x4pro-stock-crosspoint-a0f9ed6a-firmware.bin` | 5,371,216 | `75371703acdd1de5e8ca4196335a2d37fd997e2a0efe61ffb1cde588170f4e6` |
| Bootloader | `build/rollback/x4pro-stock-crosspoint-a0f9ed6a-bootloader.bin` | 18,720 | `15f88ae11793eddc5b7e1f770fba54b10a6f59809c14d7c51cfbf0db8d2fa3ca` |
| Partition table | `build/rollback/x4pro-stock-crosspoint-a0f9ed6a-partitions.bin` | 3,072 | `bd0f7954aca2ef7d925ee21aaa1f3dc8822d1d6ce5cbbd26a135e5886bfff6ce` |

### Physical Device OEM Flash Dump Status

- **`unverified` (device not attached over USB during Phase 0)**: `/dev/cu.*` showed no USB-attached ESP32-S3 (`usbmodem`/`usbserial`) during this session, so the unit's current on-flash OEM image was not dumped yet.
- *Physical step before first flash*: Attach the X4 Pro via USB-C, identify `/dev/cu.usbmodem*`, and dump the full 16 MB flash twice and compare SHA-256 hashes before flashing CrossPoint:
  ```bash
  /Users/jeremy.amon/.platformio/penv/bin/pio pkg exec -p tool-esptoolpy -- \
    esptool.py --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 921600 \
    read_flash 0x000000 0x1000000 build/rollback/x4pro-device-dump-0.bin

  /Users/jeremy.amon/.platformio/penv/bin/pio pkg exec -p tool-esptoolpy -- \
    esptool.py --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 921600 \
    read_flash 0x000000 0x1000000 build/rollback/x4pro-device-dump-1.bin

  shasum -a 256 build/rollback/x4pro-device-dump-*.bin
  ```

### Exact Restore Commands

- **Restore full 16 MB physical device dump** (if reverting from CrossPoint back to the pre-flash OEM image):
  ```bash
  /Users/jeremy.amon/.platformio/penv/bin/pio pkg exec -p tool-esptoolpy -- \
    esptool.py --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 921600 \
    write_flash --flash_mode dio --flash_size 16MB \
    0x000000 build/rollback/x4pro-device-dump-0.bin
  ```
- **Restore stock CrossPoint `x4pro` app only** (when CrossPoint `partitions.csv` is already on flash):
  ```bash
  /Users/jeremy.amon/.platformio/penv/bin/pio pkg exec -p tool-esptoolpy -- \
    esptool.py --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 921600 \
    write_flash --flash_mode dio --flash_size 16MB \
    0x10000 build/rollback/x4pro-stock-crosspoint-a0f9ed6a-firmware.bin
  ```
- **Restore full CrossPoint `x4pro` bootloader + partition table + app**:
  ```bash
  /Users/jeremy.amon/.platformio/penv/bin/pio pkg exec -p tool-esptoolpy -- \
    esptool.py --chip esp32s3 -p /dev/cu.usbmodemXXXX -b 921600 \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0 build/rollback/x4pro-stock-crosspoint-a0f9ed6a-bootloader.bin \
    0x8000 build/rollback/x4pro-stock-crosspoint-a0f9ed6a-partitions.bin \
    0x10000 build/rollback/x4pro-stock-crosspoint-a0f9ed6a-firmware.bin
  ```
- **Or rebuild & flash stock `x4pro` from `develop`**:
  ```bash
  /Users/jeremy.amon/.platformio/penv/bin/pio run -e x4pro -t upload
  ```

---

## 9. Phase 1 HTTPS / TLS Memory & Time Budget Notes

For the Phase 1 server contract (`GET /api/v1/board/meta`, `GET /api/v1/board/page/{n}.bmp`, `X-Board-Token` header, LAN HTTP for dev and HTTPS via tunnel for production):

- **TLS implementation & crypto cost (`platformio.ini:83-125`, `scripts/patch_wolfssl.py:15-20`, `SecureClient.cpp:74-232`)**:
  - `SecureClient` uses `wolfSSL 5.7.2` with TLS 1.3 + automatic TLS 1.2 retry (`SecureClient.cpp:223-231`), SNI (`:126`), `WOLFSSL_ECC_X25519` key share (`:137`), `WOLFSSL_HAVE_SP_ECC` (`platformio.ini:109`), and software RSA (`-DNO_WOLFSSL_ESP32_CRYPT_RSA_PRI`, `:98`, `FP_MAX_BITS=8192`).
  - No system CA bundle is compiled in; existing firmware callers call `setInsecure()` (`src/util/PluginHttp.cpp:27-29`). For production HTTPS via tunnel, `SecureHttpClient::setCACert(rootPem)` (`SecureHttpClient.h:77-80`) + `wolfSSL_check_domain_name()` (`SecureClient.cpp:128`) can verify a pinned root CA (e.g., Let's Encrypt ISRG Root X1 / Cloudflare) without adding a CA bundle.
- **Record buffer & heap fragmentation**:
  - `SecureClient` requests 2 KB TLS records via `HAVE_MAX_FRAGMENT` (`SecureClient.cpp:139-147`), but CDNs/tunnels that ignore MFL send 16 KB TLS records (`kFullRecordCapacity = 16704` bytes, `SecureClient.cpp:41`).
  - Calling `http.setReserveFullRecord(true)` (`SecureHttpClient.h:75`) pairs with `scripts/patch_wolfssl.py` to retain a single ~16.7 KB input buffer per connection instead of reallocating per record. `READ_CHUNK` is 2 KB on the stack (`SecureHttpClient.h:755`).
  - **Reuse one `SecureHttpClient` instance (`setReuse(true)`, default at `SecureHttpClient.h:770`)** across `GET /api/v1/board/meta` and `GET /api/v1/board/page/{n}.bmp` so only **one** TLS handshake and session allocation occurs per wake cycle (note `PluginEvents.cpp` passes `nullptr` as `session` and does not reuse connections).
- **Live Tailscale Funnel TLS Probe (`amon-server.taildf5270.ts.net:443`)**:
  - Probed directly from this host with `openssl s_client -groups X25519 -maxfraglen 2048` and `curl --http1.1`:
    - **Protocol & cipher**: Negotiated `TLSv1.3` / `TLS_AES_128_GCM_SHA256` cleanly (no TLS 1.2 fallback required).
    - **Key exchange**: Server accepts `X25519` directly (`key share` extension `id=51`, `len=36`, no `HelloRetryRequest`), matching `SecureClient::connectWithMethod()` (`SecureClient.cpp:137`, `wolfSSL_UseKeyShare(ssl, WOLFSSL_ECC_X25519)`) and avoiding fast-math bignum heap spikes.
    - **Certificate chain**: Leaf `CN=amon-server.taildf5270.ts.net` uses **ECDSA P-256 (`prime256v1`)** signed with `ecdsa-with-SHA384` (verified by wolfSSL single-precision ECC `-DWOLFSSL_HAVE_SP_ECC -DWOLFSSL_SP_SMALL`, `platformio.ini:109-110`); chain is Leaf → Let's Encrypt `YE2` → ISRG `Root YE` → `ISRG Root X2` (ECDSA) → `ISRG Root X1` (RSA-4096, within `FP_MAX_BITS=8192` in `scripts/patch_wolfssl.py:15-20` if pinned via `setCACert()`).
    - **RFC 6066 `max_fragment_length` ignored**: Server did not echo extension `id=1` when `2048` bytes was requested. Incoming HTTPS responses will use standard 16 KB TLS records, so wolfSSL will allocate up to `kFullRecordCapacity = 16704` bytes (`SecureClient.cpp:41`). Phase 1 should call `http.setReserveFullRecord(true)` (`SecureHttpClient.h:75`) and reuse one `SecureHttpClient` across `/meta` and `/page/{n}.bmp`.
- **Time & RAM budget assessment for Phase 1**:
  - **Time budget**: Host-side probe over Funnel measured DNS `~15 ms`, TCP connect `~111 ms`, TLS 1.3 handshake `~700–730 ms` (`~0.81–0.84 s` to TLS ready; `~1.03 s` total 401 RTT). With a single reused TLS 1.3 (`X25519` + `AES_128_GCM_SHA256`) session, `GET /meta` + `48,062`-byte BMP (or `304`) fits well inside the 15 s / 30 s wake budget alongside Wi-Fi join (up to 10 s/network), blocking DNS (`hostResolves()`, `SecureClient.cpp:304-309`), and `HALF_REFRESH` (~1.7 s). Exact on-device ESP32-S3 handshake latency and full wake-to-sleep duration remain **`unverified`** until measured on hardware.
  - **RAM budget**: The `x4pro` build has ~138 KB free DIRAM at link time (`203,798` / `341,760` bytes DIRAM used) plus 8 MB OPI PSRAM with the 48 KB framebuffer in PSRAM (`FREEINK_FB_PSRAM=1`, `BoardConfig.h:417-423`), versus the 380 KB PSRAM-less ESP32-C3 baseline wolfSSL was tuned for. Single-precision ECC + X25519 + one retained ~16.7 KB record buffer + 2 KB stack `READ_CHUNK` (`SecureHttpClient.h:755`) fits comfortably within internal heap; exact on-device `ESP.getFreeHeap()` / `ESP.getMaxAllocHeap()` low-water mark during handshake remains **`unverified`** until measured on X4 Pro hardware.
  - **Fail-closed rendering**: Phase 1 must skip any Wi-Fi popup (`showPopup = false`), stream the BMP to a temporary file on SD, validate `Bitmap::parseHeaders()` (exact `480×800`, 1-bit) before clearing the framebuffer or calling `displayBuffer()`, and on any Wi-Fi/DNS/TLS/HTTP/BMP error leave the framebuffer/panel untouched and enter deep sleep immediately.
