# Glyph v1 support

`-DFREEINK_DEVICE_GLYPH=1` (`Board::Glyph`, profile name `glyph_v1`).

A custom ESP32-S3-MINI-1-N4R2 board (4 MB quad flash, 2 MB quad PSRAM) behind a
4.2" 400x300 B/W e-paper panel (GDEY042T81, SSD1683). In the profile the input is
two keys plus BOOT (`InputStyle::DigitalButtons`); the board's real input is three
force sensors, read by the consumer ([below](#consumer-side-by-design)), and the
keys are a bench fallback not planned for the final product. It has a PDM
microphone, a LIS2DW12 accelerometer, an ADC battery divider and a TP4056 charger.
There is no SD slot, touch digitizer, frontlight or audio output.

The pin source of truth in this SDK is the `GLYPH_V1` profile in
`libs/hardware/BoardConfig/include/BoardConfig.h` and the comment block above it.
The tables below restate it.

## Pins

From `GLYPH_V1`:

| Function | Pins |
|---|---|
| EPD SPI | SCK 41, MOSI 42 (write-only, no MISO) |
| EPD control | CS 40, DC 39, RST 38, BUSY 37 (BUSY HIGH = busy) |
| EPD power rail | none: the on-board booster is driven by the panel's GDR/RESE |
| EPD SPI clock | 4 MHz (`displaySpiHz`) |
| Buttons | A = GPIO12 (confirm), B = GPIO13 (back), BOOT = GPIO0 (power); all active-low |
| Battery | ADC GPIO10 (ADC1_CH9), 1 MΩ / 1 MΩ divider, multiplier 2.0 |
| Charge status | CHRG GPIO47 (open drain, LOW = charging) |
| PDM mic | CLK 5, DATA 4, no enable pin; `pdmDownsample` 16 (2.048 MHz PDM clock at 16 kHz) |
| I²C bus | SDA 34, SCL 48, 400 kHz |
| Accelerometer | LIS2DW12 @ 0x19 (`ImuType::Lis2dw12`) |

From the comment above `GLYPH_V1` (no profile field; see
[Consumer-side by design](#consumer-side-by-design)):

| Function | Pins |
|---|---|
| Accelerometer interrupts | INT1 GPIO15, INT2 GPIO16 |
| Charge complete | STDBY GPIO33 (LOW = charge complete) |
| Haptic driver | DRV2605L @ 0x5A on the sensor bus, EN GPIO1 |
| Touch pad | GPIO14 (TOUCH14, single pad) |
| FSR ×3 | shared supply GPIO36, sense GPIO8 / GPIO7 / GPIO9 (TOP / MID / BOT, ADC1_CH7 / CH6 / CH8); bodge wires |
| Reserved | GPIO35 is driven by the fitted but unused NAU7802 (0x2A); leave it an input |

GPIO12 and GPIO13 have **no external pull-up**. `InputManager` configures every
`DigitalButtons` pin with `INPUT_PULLUP`, which supplies it. BOOT has a 10 kΩ
external pull-up.

## In the profile

`GLYPH_V1` carries the display, buttons, ADC battery and CHRG pin, the PDM mic and
the sensor bus with `ImuType::Lis2dw12`. Capabilities: `FREEINK_CAP_MIC` and
`FREEINK_CAP_IMU` turn on. Touch, frontlight, RTC, buzzer, LED, haptic, SDMMC and
the I²C battery gauge stay off. The panel uses its own `FREEINK_DRIVER_SSD1683`
driver (`DisplayController::SSD1683`); register sequences and their provenance are
in [display driver references](display-driver-references.md).

The `Imu` lib's LIS2DW12 backend runs the part at 100 Hz in high-performance mode
(14-bit), ±2 g, with block data update. `read()` returns g; the gyro fields are zero
and `hasGyroscope()` is false. `sleep()` powers the part down (ODR = 0) and `wake()`
restores 100 Hz.

## Consumer-side by design

These have no `BoardProfile` field and stay in the consumer's own pin header:

* **FSR force sensors** (GPIO36 shared supply, GPIO8 / GPIO7 / GPIO9 sense).
* **Capacitive touch pad** on GPIO14. It is one pad, not an I²C digitizer, so the
  profile says `NO_TOUCH`.
* **DRV2605L haptics.** It is an I²C waveform engine, not the GPIO-PWM motor that
  `HapticConfig` describes, so `haptic` stays unassigned.
* **LIS2DW12 interrupts and wake-on-motion.** The `Imu` lib has no interrupt API.
  The wake-up interrupt routes only to INT1 (GPIO15).
* **STDBY** (GPIO33). The profile's `batteryChargeStatus` is CHRG. USB presence is
  inferred from CHRG and STDBY together, since there is no VBUS sense pin.

## Validated on hardware

**Confirmed on hardware** on a Glyph v1, 2026-10-09/10:

* **Panel (`Ssd1683Driver`).** FULL (`0x22 F7`) 1.64 s; FAST differential
  (`0x22 FC`) 462 ms; a windowed refresh (`displayWindow`) 400 ms. HALF (warm
  `0x22 D7` with `0x1A 6E`) 1 798 ms, measured on the board 2026-10-16/17.
* **Deep sleep and wake.** Deep sleep (`0x10 01`) with ext1 motion wake: the panel
  image and RAM are retained across sleep. On wake the consumer calls
  `beginFromDeepSleep()`, which leaves the controller asleep: RES#, SWRESET and
  init run on the first refresh (about 40 ms more on that one), and that
  refresh stays a differential instead of a promoted FULL. A sleep with no
  refresh since the wake sends nothing. Measured 2026-10-12: entering deep sleep
  (mode 1 or 2) from the reset + init state, with no display sequence since,
  darkened the whole active area a little on every such wake-and-sleep cycle;
  the lazy wake does not send that sequence.
* **LIS2DW12.** `Imu::read()` reads ~1.0 g at rest.
* **Orientation.** `NO_FLIP` with the UI's landscape base reads upright on the glass;
  the consumer's four-way facing table was checked on the glass 2026-10-10.
* **PDM mic.** Streams at 16 kHz with `pdmDownsample` 16. The consumer's rate check
  passed: 3072 bytes in 105 ms against 3200 expected.

## RAM plane sync before power-down

Found on a Glyph v1 on 2026-12-06. In single-buffer mode, after a power-down
(`0x22 83`) or a reset (RES#, e.g. the first refresh after a deep-sleep wake)
that followed an odd number of FAST partials (`0x22 FC`), the next partial
compared against an older frame: a menu highlight the last partial had moved
away from stayed on the glass. With a power-down after every partial nothing
ever cleared.

Cause, inferred from that behaviour rather than from the datasheet: after each
FC the controller exchanges which physical plane `0x24` (current) and `0x26`
(previous) address, and a power-down or reset restores the default mapping.
Re-seeding `0x26` alone after a partial is right only while the rails stay up.
GxEPD2 writes the displayed frame to `0x26` and then `0x24` after every partial
(`GxEPD2_420_GDEY042T81::writeImageAgain()`); doing that here was verified on the
board to fix it too, at about 30 ms more SPI per partial (estimated).

`Ssd1683Driver` instead re-seeds `0x26` alone after a partial and writes both
planes just before any power-down that follows one: a partial's `turnOff`, and
deep sleep (`0x26`, `0x24`, `0x22 83`, `0x20`, `0x10 01`; after a FULL or HALF the
bare `0x10 01`). Same result, no per-partial cost; this was chosen after
comparing the two on the board. The frame comes from `FreeInkDisplay::deepSleep()`
through `PanelDriver::deepSleepWithFrame()` (no copy), so the framebuffer (or
the async shadow) must still hold the frame on the glass when `deepSleep()` is
called. A bare `PanelDriver::deepSleep(bus)` has no frame and cannot sync.
Whether the exchange can be disabled in a register is not known. The final,
cleaned-up build of this change (`86a386f`) was not re-run on the board before
it was merged; the owner confirmed the board check afterwards (2026-12-06).

## Four-tone grayscale

`Ssd1683Driver` advertises `GrayscaleMode::Absolute` (see
[grayscale capabilities](grayscale-capabilities.md)): black, dark grey, light grey
and white, from complete planes or strips. Overlay (anti-aliasing masks over a
B/W base) is not implemented.

**Inherited, not measured here.** The waveform is the 233-byte table in
`libs/display/FreeInkDisplay/src/lut/Ssd1683Luts.h` (227 bytes for `0x32`, then the
`0x3F`, `0x03`, `0x04` and `0x2C` values), with border `0x3C 03` and soft start
`0x0C 8B 9C A4 0F`. It is `LUT_ALL` from Waveshare's `epd4in2_V2` (MIT-style
notice, reproduced in the header); Adafruit_EPD's `ThinkInk_420_Grayscale4_MFGN.h`
(MIT) carries the same bytes. The register order and values follow those two
drivers. It is one waveform with no temperature compensation: the driver sends it
whatever the temperature, and its behaviour away from room temperature is
unknown.

**Measured on a Glyph v1, 2026-12-11, room temperature**, with a raw-SPI
experiment sending the same bytes as this driver:

* The sequence works: `0x21 00 00`, `0x3C 03`, `0x0C 8B 9C A4 0F`, the table to
  `0x32`, `0x3F 07`, `0x03 17`, `0x04 41 A8 32`, `0x2C 30`, one plane to `0x24` and
  one to `0x26`, `0x22 CF`, `0x20`. BUSY stays high 5 377 ms; `0xCF` powers the
  rails down itself.
* Tone codes as (`0x24` bit, `0x26` bit): black (0,0), dark (1,0), light (0,1),
  white (1,1). That is the SDK's Absolute encoding with the LSB plane to `0x24` and
  the MSB plane to `0x26`, so the driver sends the planes unchanged.
* Back to black and white: a warm full (HALF, `0x22 D7` with `0x1A 6E`) straight
  after a grey refresh leaves no trace, with or without RES# + init first, and a
  differential partial after that full is clean.
* A grey picture, deep sleep (`0x10 01`), RES# + init, then a warm full: clean.
  The same with a partial and no full first: heavy ghosting. So after grey a full
  must come before any partial, across a deep sleep too.
* Without the table's VCOM write (`0x2C`) the result looked almost the same. The
  driver keeps the write, as the reference drivers do.

The experiment sent the registers before the planes; the driver uploads the
planes first (the facade's upload calls) and sends the registers just before the
activation. The registers do not touch RAM, but this order was not itself run on
the board.

What the driver does with that:

* `displayGrayscaleBase(GrayscaleMode::Absolute)` paints nothing. If a FAST left
  the rails up it powers them down first (`0x22 83`), so the planes are written
  with the default plane mapping (see [RAM plane sync](#ram-plane-sync-before-power-down)).
* The planes go to `0x24` (LSB) and `0x26` (MSB); `displayGrayBuffer()` sends the
  registers, `0x22 CF`, `0x20` and waits. `displayGrayBufferAsync()` returns once
  `0x20` is sent; `refreshBusy()` and `waitRefreshComplete()` finish it.
* The next B/W refresh re-initialises the controller (SWRESET and the B/W
  registers; RAM is kept) and a FAST or window is promoted to HALF with both
  planes written. A FULL stays FULL. The first refresh after an in-boot deep sleep
  is promoted to FULL as before.
* A deep sleep after a grey refresh sends only `0x10 01`: no plane sync and no
  power-down. After a pass cancelled before its refresh (grey rows in RAM, B/W on
  the glass) `deepSleepWithFrame()` first writes both planes from the shown frame,
  so the next boot's first partial compares against what the glass shows.
* The driver's state does not survive a deep sleep of the MCU. A consumer that
  wakes with grey on the glass calls `requestResync()` (after
  `beginFromDeepSleep()`, before the first paint) to get the HALF.

## Pending hardware validation

* **Viewable insets.** Default values; measure on the bezel.
* **SPI clock.** 4 MHz is the GxEPD2 bring-up value. The driver may raise it.
* **IMU axes.** `imuSwapXY` and the flips stay false; the consumer maps raw axes to
  panel edges.
* **Four-tone grayscale in the cold.** `Ssd1683Driver`'s pass, with its
  plane-first order and the asynchronous path, ran on Glyph v1 through the
  consumer firmware (two images, 5 502 ms and 5 504 ms), as did the resync after
  a wake. Grey at temperatures other than room temperature is untested.
