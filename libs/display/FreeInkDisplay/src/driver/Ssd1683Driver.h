#pragma once

// SSD1683 panel driver — Glyph v1 (Good Display GDEY042T81, 4.2" 400x300 mono).
// Dual-RAM (BW 0x24 / RED 0x26) controller: OTP full (0xF7), warmed full
// (0xD7) and differential partial (0xFC) waveforms. RAM X addressing is in
// bytes. Active-HIGH BUSY, write-only 4-wire SPI.
//
// Register sequences follow GxEPD2's GxEPD2_420_GDEY042T81, the class the
// Glyph hwtest validated on the real panel. Geometry and SPI clock come from
// BoardConfig; waveform values come from an Ssd1683Config.
//
// Four-tone grayscale (GrayscaleMode::Absolute, docs/grayscale-capabilities.md)
// loads a host-supplied waveform, lut/Ssd1683Luts.h, with the register values
// Waveshare's epd4in2_V2 and Adafruit's ThinkInk_420_Grayscale4_MFGN drivers
// send with it: the planes go to 0x24 (LSB) and 0x26 (MSB) as given, then
// 0x21 00 00, 0x3C, 0x0C soft start, the table and its settings (0x32, 0x3F,
// 0x03, 0x04, 0x2C), 0x22 CF, 0x20. 0xCF runs display mode 2 from that table
// and powers the rails down after. Measured on a Glyph v1 at room temperature
// (2026-12-11): the refresh holds BUSY about 5.4 s, and the planes need no
// conversion, the controller's codes for this table being the SDK's Absolute
// encoding. The table has no temperature compensation and was not tried at
// other temperatures. After a grey refresh the next black-and-white paint
// re-inits the controller and runs as HALF with both planes written: on the
// board a partial with no full first left heavy ghosting, even across a deep
// sleep. Overlay grayscale (AA masks over a B/W base) is not implemented.

#include "PanelDriver.h"

namespace freeink {

struct Ssd1683Config {
  uint8_t muxLines[3];         // CMD 0x01: gate lines - 1 (lo, hi), scan byte; mirrorY ORs TB
  uint8_t borderWaveformInit;  // CMD 0x3C value written during controller init
  uint8_t halfRefreshTemp;     // CMD 0x1A forced temperature for the warmed HALF waveform
  // Display Update Control 2 (0x22) sequence per refresh type.
  uint8_t fullSeq;  // FULL: OTP full waveform, temp load, powers down after
  uint8_t halfSeq;  // HALF: same, with the forced temperature (no load)
  uint8_t fastSeq;  // FAST: OTP mode-2 differential, rails stay up
  // Not implemented for this controller; must stay false.
  bool overlayGrayscale = false;
  // Four-tone Absolute grayscale. Advertised only with grayLut set too, so a
  // board config that leaves the table out advertises nothing.
  bool absoluteGrayscale = false;
  // 233 bytes in the layout of lut/Ssd1683Luts.h: 0x32 waveform, then the
  // 0x3F, 0x03, 0x04 (three bytes) and 0x2C values.
  const uint8_t* grayLut = nullptr;
  uint8_t borderWaveformGray = 0;  // CMD 0x3C value for the grey refresh
  uint8_t softStartGray[4] = {};   // CMD 0x0C booster soft start for the grey refresh
};

// GDEY042T81 values. Panel mounting comes from BoardProfile.orientation.
const Ssd1683Config& ssd1683DefaultConfig();

class Ssd1683Driver : public PanelDriver {
 public:
  explicit Ssd1683Driver(const Ssd1683Config& cfg = ssd1683DefaultConfig());

  uint32_t spiHz() const override;
  BusyPolarity busyPolarity() const override { return BusyPolarity::ActiveHigh; }
  PanelGeometry geometry() const override { return {_w, _h, _wb, _bufferSize}; }

  void begin(EpdBus& bus) override;
  // Lazy wake: touches nothing. The controller stays in the mode-1 deep sleep
  // the last deepSleep() sent; RES# + SWRESET + init run in ensureAwake()
  // before the first command, and that first paint is not promoted to FULL
  // (deep sleep mode 1 retains RAM; RES# and SWRESET do not clear it). A
  // deepSleep() before any paint sends nothing. Measured on Glyph v1: deep
  // sleep entered from the reset + init state, with no display sequence since,
  // darkens the whole active area on every such cycle.
  void beginFromDeepSleep(EpdBus& bus) override;
  // 0x22 83 0x20 if the rails are up, then 0x10 01. Nothing while the panel is
  // still asleep from a lazy wake or an earlier deepSleep(). Has no frame, so
  // it cannot sync the RAM planes (syncPlanes()); hosts that ran single-buffer
  // partials, or opened a grey pass they then abandoned, use
  // deepSleepWithFrame(). Otherwise the first partial after the next wake
  // compares against what RAM holds unless the host calls requestResync().
  void deepSleep(EpdBus& bus) override;
  // deepSleep(), preceded by syncPlanes(shownFrame) when a single-buffer
  // partial left the planes differing or an abandoned grey pass left grey rows
  // in RAM; never after a grey refresh. `shownFrame` must be the frame on the
  // glass.
  void deepSleepWithFrame(EpdBus& bus, const uint8_t* shownFrame) override;
  bool panelAsleep() const override { return _panelAsleep; }
  // The host asserts that the glass still shows the frame the controller RAM
  // holds, so the first paint may be a differential against it instead of a
  // promoted FULL. Survives a lazy init still to come.
  void skipInitialResync() override { _needsInitialFull = false; }

  void display(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool turnOff) override;
  // Deferred refresh: displayStart() writes RAM and fires MASTER_ACTIVATION;
  // displayFinish() waits on BUSY, re-seeds RED in single-buffer mode, and runs
  // any requested power-off.
  bool displayStart(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool turnOff) override;
  void displayFinish(EpdBus& bus, const uint8_t* fb) override;
  bool supportsAsyncDisplay() const override { return true; }
  void displayWindow(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, uint16_t x, uint16_t y, uint16_t w,
                     uint16_t h, bool turnOff) override;

  void seedPreviousFrame(EpdBus& bus, const uint8_t* buf) override;

  // Absolute only: complete planes or strips, one combined activation, no
  // overlap with a B/W waveform.
  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode = GrayscaleMode::Overlay) const override {
    if (mode == GrayscaleMode::Absolute && _cfg.absoluteGrayscale && _cfg.grayLut)
      return {GrayscaleEncoding::AbsolutePlanes, GrayscaleBase::Combined, true, false, false};
    return {};
  }
  // Absolute: opens the pass and paints nothing (the rails are powered down if
  // a FAST left them up). Other modes keep the PanelDriver fallback.
  void beginGrayscale(EpdBus& bus, const uint8_t* fb, GrayscaleMode mode, RefreshMode fallback, bool turnOff) override;
  // While an Absolute pass is open: LSB straight to 0x24, MSB to 0x26.
  // Otherwise ignored.
  void copyGrayscaleLsb(EpdBus& bus, const uint8_t* lsb) override;
  void copyGrayscaleMsb(EpdBus& bus, const uint8_t* msb) override;
  void writeGrayscalePlaneStrip(EpdBus& bus, GrayPlane plane, const uint8_t* rows, uint16_t yStart,
                                uint16_t numRows) override;
  // Open Absolute pass with factoryMode and no lut: the grey refresh, blocking
  // (about 5.4 s). Anything else: the PanelDriver fallback, a B/W refresh.
  void displayGray(EpdBus& bus, const uint8_t* fb, bool turnOff, const unsigned char* lut, bool factoryMode) override;
  // The same grey refresh, returning once it is started; displayFinish() waits
  // it out.
  bool displayGrayStart(EpdBus& bus, const uint8_t* fb, bool turnOff) override;
  // The next B/W paint re-inits the controller (if a grey refresh changed its
  // registers) and runs as HALF with both planes written, and an open pass
  // closes. The facade calls it when an Absolute pass ends or is cancelled; a
  // host calls it after a wake when it knows grey is on the glass, since this
  // state does not survive a deep sleep of the MCU.
  void requestResync(uint8_t settlePasses) override;

 private:
  // SWRESET + registers. Leaves _needsInitialFull alone: begin() arms it, a
  // lazy wake keeps what the host asked for.
  void initController(EpdBus& bus);
  // RES# + initController() once if the panel is still asleep; every entry
  // point that sends commands calls it first.
  void ensureAwake(EpdBus& bus);
  void setRamArea(EpdBus& bus, uint16_t x, uint16_t y, uint16_t w, uint16_t h);
  void writeRam(EpdBus& bus, uint8_t ramCmd, const uint8_t* data, uint32_t size);
  // `frame` to 0x26 then 0x24, full screen; clears _planesDiffer. Why and
  // when: see the .cpp.
  void syncPlanes(EpdBus& bus, const uint8_t* frame);
  // The single-buffer re-seed after a FAST: 0x26 alone, or both planes when a
  // power-off follows.
  void reseedAfterPartial(EpdBus& bus, const uint8_t* fb);
  // A power-off a refresh asked for (turnOff): planes synced first if they
  // differ, then 0x22 83.
  void runPendingPowerOff(EpdBus& bus, const uint8_t* shown);
  // async: fire MASTER_ACTIVATION and return without waiting on BUSY.
  void refresh(EpdBus& bus, RefreshMode mode, bool turnOff, bool async);
  // CLOCK/ANALOG off (0x83); no-op when the last sequence already powered down.
  void powerOffController(EpdBus& bus);
  void displayImpl(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool turnOff, bool async);
  // One plane's rows [y, y + rows) to `ramCmd`, while an Absolute pass is open.
  void writeGrayPlane(EpdBus& bus, uint8_t ramCmd, const uint8_t* data, uint16_t y, uint16_t rows);
  // The grey registers and the 0xCF activation, without waiting on BUSY.
  void startGray(EpdBus& bus);

  const Ssd1683Config& _cfg;

  uint16_t _w;
  uint16_t _h;
  uint16_t _wb;
  uint32_t _bufferSize;

  // mirrorY flips the gate scan (TB). mirrorX is not applied: RAM X is byte
  // addressed here, so an X-decrement entry mode reverses bytes but not the
  // pixels inside them; a clean horizontal flip needs a host-side bit reverse.
  bool _mirrorY = false;

  bool _isScreenOn = false;
  // Async FAST cannot power down until the waveform completes; displayFinish()
  // consumes this.
  bool _pendingPowerOff = false;
  // Async single-buffer FAST: RED must be re-seeded with the new frame after the
  // waveform, never during it.
  bool _pendingFrameSync = false;
  // A single-buffer FAST re-seeded 0x26 alone since both planes last held the
  // same frame (a FULL/HALF write or syncPlanes()). Correct while the rails
  // stay up; every power-down while set syncs the planes first (syncPlanes()).
  bool _planesDiffer = false;
  // First paint after begin(): a differential cannot clear whatever is on the
  // glass at boot, so FAST is promoted to FULL once. skipInitialResync() clears
  // it when the host knows the glass still shows the frame in controller RAM.
  bool _needsInitialFull = false;
  // The controller is in deep sleep (after deepSleep(), or untouched since
  // beginFromDeepSleep()); only RES# + init bring it back.
  bool _panelAsleep = false;
  // An Absolute pass is open: beginGrayscale() ran and no grey refresh,
  // requestResync() or deep sleep has closed it. Plane uploads go to RAM only
  // while it is set.
  bool _grayPass = false;
  // A grey refresh wrote its own border, soft start, waveform and voltages;
  // initController() (SWRESET, which keeps RAM) puts the B/W values back.
  bool _grayRegisters = false;
  // The planes, and perhaps the glass, hold grey rather than a B/W frame: the
  // next B/W paint promotes FAST to HALF and writes both planes. Set when a
  // pass opens and by requestResync(). With _grayRegisters clear (no grey
  // refresh ran), deepSleepWithFrame() syncs the planes from the shown frame.
  bool _needsGrayClear = false;
};

// Singleton accessor (Meyers, zero-heap).
PanelDriver& ssd1683Driver();

}  // namespace freeink
