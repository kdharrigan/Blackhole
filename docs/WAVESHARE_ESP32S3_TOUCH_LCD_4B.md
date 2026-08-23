# Waveshare ESP32-S3-Touch-LCD-4B — board guide

Supplied by the project owner, distilled from `firmware-esp32-lcd/` in the
`kdharrigan/CMS-LCD` repo — **a build known working on this exact hardware**
(panel, backlight, capacitive touch, LVGL UI, plus a UART sensor and WiFi/MQTT).

Treat the tables here as **authoritative over anything found online**: most
Waveshare demo code targets the *4.3B*, the *ESP32_Display_Panel* presets, or
ESP-IDF, and none of those drop in cleanly here.

---

## How this project uses it

`src/board_config.h` is transcribed from §2 and §5 below. What carries over
verbatim: the RGB pin map, the sync pins, the panel timings, the I²C pins, the
TCA9554 bit map, the GT911 reset dance, and the backlight warning.

Three places where **this** project deliberately differs — see the README's
"Deviations" section for the full reasoning:

| | CMS-LCD build | This project |
|---|---|---|
| Arduino core | 2.0.x (`espressif32@6.5.0`) | **3.3.x** (pioarduino platform) |
| Panel driver | Arduino_GFX 1.5.0 | **esp_lcd directly**, no GFX |
| Sensor mux | n/a | 3× CD74HC4051 on the only 3 free lines |

The core-version difference is forced: the renderer needs a raw framebuffer
pointer from `esp_lcd_rgb_panel_get_frame_buffer()`, which does not exist in
ESP-IDF 4.4. That in turn removes the Arduino_GFX version constraint in
gotcha #3, since this project does not use Arduino_GFX at all. The ST7701 init
table is still Arduino_GFX's `st7701_type1_init_operations`, converted by
`tools/st7701_convert.py`.

---

## 1. Board identity

| | |
|---|---|
| Board | Waveshare **ESP32-S3-Touch-LCD-4B** (4-inch, **480×480** IPS, capacitive touch) |
| Module | ESP32-S3-WROOM-1-**N16R8** — 16 MB QIO flash, **8 MB OCTAL (OPI) PSRAM** |
| Panel controller | **ST7701S**, over a **16-bit RGB565 parallel bus** (not SPI, not QSPI) |
| Panel init bus | 3-wire SPI, but CS/SDA/SCL hang off a **TCA9554 I²C expander**, not GPIO |
| Touch | **GT911** capacitive, shared I²C bus, reset lines also on the expander |
| Audio | ES8311 codec + NS4150B amp (enable on expander), ES7210 mic ADC, I²S |
| Also on I²C | AXP2101 PMU (0x34), PCF85063 RTC (0x51), QMI8658 IMU (0x6b) |
| Flash/console | **UART0 (IO43/IO44) via an onboard CH343P USB-C bridge** — a *separate* port from the S3's native USB |
| PlatformIO board id | `esp32-s3-devkitc-1` (there is **no** Waveshare 4B board definition) |

> **There is no ESP32_Display_Panel preset for the 4B.**

> **Two USB-C ports.** Flash and `Serial` go through the **CH343P/UART0** port.
> The native-USB port is intentionally unused so IO19/IO20 stay free.
> Build with `-DARDUINO_USB_CDC_ON_BOOT=0`.

---

## 2. Verified pin map

### RGB565 bus (16-bit)

The board's silk/nets are labelled R1-R5, G0-G5, B1-B5 (the panel's LSBs are not
wired), so the **R1..R5 nets go into the driver's R0..R4 slots**, likewise blue.

| Driver slot | R0 | R1 | R2 | R3 | R4 | G0 | G1 | G2 | G3 | G4 | G5 | B0 | B1 | B2 | B3 | B4 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| **GPIO** | 10 | 11 | 12 | 13 | 14 | **21** | **8** | **18** | 45 | 38 | 39 | 40 | 41 | 42 | 2 | 1 |

> **G0 = IO21**, then IO8, IO18. Lists that read "G0-5 = 8,18,21,45,38,39" are in
> ascending-pin order, not bit order — green comes out scrambled.

| Sync / control | GPIO |
|---|---|
| PCLK | 9 |
| DE | 17 |
| HSYNC | 46 |
| VSYNC | 3 |
| Backlight | 4 (**do not drive — gotcha #1**) |

**Working panel timings:**

```
hsync_pol = 1, hfp = 10, hpw = 8, hbp = 50
vsync_pol = 1, vfp = 10, vpw = 8, vbp = 20
```

Arduino_GFX's default pclk for a 16-bit bus is **12 MHz**, which is what the
working build ran at → 12e6 / (548 × 518) ≈ 42.3 Hz refresh.

If you see tearing or a shifted image, the official BSP alternative is
`hfp=20, hpw=10, hbp=10 / vfp=10, vpw=10, vbp=10`, pclk 16 MHz,
`pclk_active_neg = false`.

### I²C (one shared bus)

| | GPIO |
|---|---|
| SDA | 47 |
| SCL | 48 |

Scan sanity check: `0x20` TCA9554, `0x34` AXP2101, `0x5d` (or `0x14`) GT911,
`0x18` ES8311, `0x51` RTC, `0x6b` IMU.

### TCA9554PWR expander @ 0x20 — the part people miss

| Bit | Function |
|---|---|
| EXIO0 | LCD **CS** (3-wire SPI panel init) |
| EXIO1 | LCD **SDA** (3-wire SPI panel init) |
| EXIO2 | LCD **SCL** (3-wire SPI panel init) |
| EXIO3 | NS4150B speaker-amp enable |
| EXIO4 | *free — the only spare bit* |
| EXIO5 | GT911 touch **RST** |
| EXIO6 | GT911 touch **INT** |
| EXIO7 | LCD **RST** |

The panel cannot be initialised without talking to this expander, and the touch
controller cannot be reset (or have its I²C address latched) without it either.

### I²S audio

| MCLK | BCLK | LRCK | DOUT (→codec) | DIN (←codec) |
|---|---|---|---|---|
| 5 | 16 | 7 | 6 | 15 |

### Free / usable GPIO

Almost nothing. The 16-bit RGB bus + octal PSRAM (IO35-37) + I²S + I²C + USB
consume nearly every pin.

| GPIO | Header | Notes |
|---|---|---|
| **IO19** | H3 pin 11 | native-USB D-; free because flashing uses CH343P/UART0 |
| **IO20** | H3 pin 9 | native-USB D+; same |
| IO0 | H3 pin 13 | BOOT strapping pin, external pull-up, usable as an active-LOW button |

Plan any peripheral around **two** general pins.

---

## 3. Build configuration notes

The CMS build pins `platform = espressif32@6.5.0` + `Arduino_GFX@1.5.0`. This
project uses the pioarduino platform instead (see "How this project uses it").
What carries over regardless:

```ini
board_build.arduino.memory_type = qio_opi   ; wrong value = no PSRAM = no framebuffer
board_build.flash_mode  = qio
board_build.f_flash     = 80000000L
board_upload.flash_size = 16MB
build_flags = -DBOARD_HAS_PSRAM -DARDUINO_USB_CDC_ON_BOOT=0
```

---

## 4. Bring-up order

```
Wire.begin(SDA=47, SCL=48)
      ↓
GT911 reset via the TCA9554 (INT held LOW across the RST pulse → latches 0x5D)
      ↓
ST7701 3-wire SPI init through the expander, then the RGB panel + PSRAM framebuffer
      ↓
touch controller init on the same bus (reset already done)
```

The RGB framebuffer (480×480×2 = 450 KB) comes out of the 8 MB PSRAM. This board
is unusable without working OPI PSRAM; log `ESP.getPsramSize()` early.

---

## 5. Gotchas — the expensive ones

1. **Do not drive the backlight (GPIO4).** It is enabled by default (AP3032 with
   its pull). Driving it — even `digitalWrite(4, HIGH)` — was leaving the screen
   **dark**. Waveshare's own working Hello-World never touches it. A black screen
   with a successful panel init is almost always this.

2. **The AXP2101 needs no rail sequencing on the 4B.** Panel, touch and backlight
   come up on PMU defaults; the working firmware never writes to `0x34`. Guides
   for other Waveshare boards insist you must init the PMU first — on this board
   that is wasted effort.

3. **Pin Arduino_GFX at 1.5.0** *if you use it*. 1.6.x requires
   `esp32-hal-periman.h` from Arduino-ESP32 core 3.x and will not compile against
   `espressif32@6.5.0`. (Not applicable to this project, which uses esp_lcd.)

4. **`-DLV_SPRINTF_USE_FLOAT=1` or floats vanish** in LVGL labels. (LVGL only.)

5. **`EspSoftwareSerial` crashes at boot on this board** — `begin()` overflows the
   ESP32-S3 ipc task stack. Use a hardware UART.

6. **Green channel bit order.** See §2 — G0 is IO21, not IO8.

7. **Never touch LVGL widgets from another task.** (LVGL only.)

8. **Deferred theme/screen rebuilds** — a callback must not `lv_obj_clean()` its
   own tree. (LVGL only.)

9. **Two USB ports, one useless for flashing.** If uploads fail or the serial
   monitor is silent, you are on the native-USB port. Use the CH343P one.

10. **`lib_ldf_mode = deep+`** if you use libraries with conditional includes;
    `lib_ignore = Ethernet` if a dependency pulls `<ETH.h>`.

---

## 6. Bring-up procedure on new hardware

1. Flash the bring-up build. Expect a **solid fill and nothing else**. If it
   appears, the RGB bus, timings, panel init and backlight are all correct.
   (In this project: `-DBH_BRINGUP=1`, the default, cycles R/G/B/white/black.)
2. If the screen is dark: confirm you did **not** drive GPIO4; confirm
   `memory_type = qio_opi`; confirm the expander answers at 0x20.
3. Check the I²C scan: `0x20`, `0x34`, `0x5d`/`0x14`, `0x18`, `0x51`, `0x6b`.
   Missing `0x20` → panel init will never work. Missing both `0x5d` and `0x14` →
   the GT911 reset didn't latch; check EXIO5/EXIO6.
4. Garbled/tearing image: switch to the alternate BSP timings in §2.

---

## 7. Flash layout

16 MB with dual OTA — a display stack makes for a large binary:

```csv
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x5000
otadata,  data, ota,     0xe000,   0x2000
app0,     app,  ota_0,   0x10000,  0x600000
app1,     app,  ota_1,   0x610000, 0x600000
spiffs,   data, spiffs,  0xc10000, 0x3F0000
```

---

## 8. Reference implementation

`firmware-esp32-lcd/` in `kdharrigan/CMS-LCD` — `platformio.ini` for the full
build config, `src/configuration.h` for the complete pin set, `src/display.cpp`
for the authoritative bring-up sequence.

> *The original document also carried a full LVGL + Arduino_GFX `display.cpp`
> listing and an LVGL task-architecture section. Both are specific to that
> project's UI stack and do not apply here, so they are not reproduced; see the
> CMS-LCD repo for them.*
