#include "Ssd1683Driver.h"

#include <BoardConfig.h>

#include <cstring>
#include <vector>

#include "../lut/Ssd1683Luts.h"

namespace freeink {
namespace {

// SSD1683 command set.
constexpr uint8_t CMD_DRIVER_OUTPUT_CONTROL = 0x01;
constexpr uint8_t CMD_GATE_VOLTAGE = 0x03;
constexpr uint8_t CMD_SOURCE_VOLTAGE = 0x04;
constexpr uint8_t CMD_SOFT_START = 0x0C;
constexpr uint8_t CMD_DEEP_SLEEP = 0x10;
constexpr uint8_t CMD_DATA_ENTRY_MODE = 0x11;
constexpr uint8_t CMD_SOFT_RESET = 0x12;
constexpr uint8_t CMD_TEMP_SENSOR_CONTROL = 0x18;
constexpr uint8_t CMD_WRITE_TEMP = 0x1A;
constexpr uint8_t CMD_MASTER_ACTIVATION = 0x20;
constexpr uint8_t CMD_DISPLAY_UPDATE_CTRL1 = 0x21;
constexpr uint8_t CMD_DISPLAY_UPDATE_CTRL2 = 0x22;
constexpr uint8_t CMD_WRITE_RAM_BW = 0x24;
constexpr uint8_t CMD_WRITE_RAM_RED = 0x26;
constexpr uint8_t CMD_WRITE_VCOM = 0x2C;
constexpr uint8_t CMD_WRITE_LUT = 0x32;
constexpr uint8_t CMD_END_OPTION = 0x3F;
constexpr uint8_t CMD_BORDER_WAVEFORM = 0x3C;
constexpr uint8_t CMD_SET_RAM_X_RANGE = 0x44;
constexpr uint8_t CMD_SET_RAM_Y_RANGE = 0x45;
constexpr uint8_t CMD_SET_RAM_X_COUNTER = 0x4E;
constexpr uint8_t CMD_SET_RAM_Y_COUNTER = 0x4F;

constexpr uint8_t CTRL1_NORMAL = 0x00;
constexpr uint8_t CTRL1_BYPASS_RED = 0x40;  // RED read as 0: non-differential
constexpr uint8_t CTRL1_SINGLE_CHIP = 0x00;
constexpr uint8_t CTRL2_POWER_OFF = 0x83;   // ANALOG_OFF | CLOCK_OFF
constexpr uint8_t CTRL2_OFF_BITS = 0x03;    // a sequence with both ends powered down
// Clock and analog on, display mode 2 from the LUT register (no temperature or
// OTP waveform load), then analog and clock off.
constexpr uint8_t CTRL2_GRAY = 0xCF;
constexpr uint8_t DATA_ENTRY_XINC_YINC = 0x03;
constexpr uint8_t TEMP_SENSOR_INTERNAL = 0x80;
constexpr uint8_t SCAN_TB_FLIP = 0x01;      // OR into the scan byte for mirrorY
constexpr uint8_t DEEP_SLEEP_MODE1 = 0x01;  // RAM retained; RES# needed to wake

}  // namespace

const Ssd1683Config& ssd1683DefaultConfig() {
  // GDEY042T81 (GxEPD2_420_GDEY042T81):
  // INIT: 01=2B 01 00, 3C=01, 18=80, 11=03
  // FULL: 21=40 00, 22=F7, 20
  // HALF: 21=40 00, 1A=6E (2024 panel, ok for 2023), 22=D7, 20
  // PART: 21=00 00, 22=FC, 20
  // GRAY (Waveshare epd4in2_V2, Adafruit ThinkInk_420_Grayscale4_MFGN):
  //       3C=03, 0C=8B 9C A4 0F, the table in lut/Ssd1683Luts.h
  static const Ssd1683Config cfg = [] {
    Ssd1683Config c = {
        {0x2B, 0x01, 0x00},
        0x01,
        0x6E,
        0xF7,
        0xD7,
        0xFC,
    };
    c.absoluteGrayscale = true;
    c.grayLut = lut_ssd1683_gray4;
    c.borderWaveformGray = 0x03;
    const uint8_t softStart[4] = {0x8B, 0x9C, 0xA4, 0x0F};
    memcpy(c.softStartGray, softStart, sizeof(softStart));
    return c;
  }();
  return cfg;
}

Ssd1683Driver::Ssd1683Driver(const Ssd1683Config& cfg)
    : _cfg(cfg),
      _w(BoardConfig::ACTIVE.displayWidth),
      _h(BoardConfig::ACTIVE.displayHeight),
      _wb(BoardConfig::ACTIVE.displayWidth / 8),
      _bufferSize(static_cast<uint32_t>(BoardConfig::ACTIVE.displayWidth / 8) * BoardConfig::ACTIVE.displayHeight),
      _mirrorY(BoardConfig::ACTIVE.orientation.mirrorY) {}

uint32_t Ssd1683Driver::spiHz() const {
  return BoardConfig::ACTIVE.displaySpiHz != 0 ? BoardConfig::ACTIVE.displaySpiHz : 4000000;
}

void Ssd1683Driver::begin(EpdBus& bus) {
  bus.reset();
  initController(bus);
  // A differential cannot clear whatever the glass shows at boot.
  _needsInitialFull = true;
}

void Ssd1683Driver::beginFromDeepSleep(EpdBus& bus) {
  (void)bus;
  _panelAsleep = true;
  _isScreenOn = false;
  _pendingPowerOff = false;
  _pendingFrameSync = false;
  // The last boot's deepSleepWithFrame() synced the planes.
  _planesDiffer = false;
  _needsInitialFull = false;
}

void Ssd1683Driver::ensureAwake(EpdBus& bus) {
  if (!_panelAsleep) return;
  bus.reset();
  initController(bus);
}

void Ssd1683Driver::initController(EpdBus& bus) {
  bus.cmd(CMD_SOFT_RESET);
  // Datasheet: 10 ms after SWRESET. BUSY may not have asserted by the first
  // sample, so the wait alone is not enough.
  delay(10);
  bus.waitBusy(" CMD_SOFT_RESET");

  bus.cmd(CMD_DRIVER_OUTPUT_CONTROL);
  bus.data(_cfg.muxLines[0]);
  bus.data(_cfg.muxLines[1]);
  bus.data(_mirrorY ? (_cfg.muxLines[2] | SCAN_TB_FLIP) : _cfg.muxLines[2]);

  bus.cmd(CMD_BORDER_WAVEFORM);
  bus.data(_cfg.borderWaveformInit);

  bus.cmd(CMD_TEMP_SENSOR_CONTROL);
  bus.data(TEMP_SENSOR_INTERNAL);

  setRamArea(bus, 0, 0, _w, _h);

  _isScreenOn = false;
  _pendingPowerOff = false;
  _pendingFrameSync = false;
  _panelAsleep = false;
  _grayRegisters = false;
}

void Ssd1683Driver::setRamArea(EpdBus& bus, uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  // X is addressed in bytes, Y in gate lines; both increment.
  const uint16_t yEnd = y + h - 1;

  bus.cmd(CMD_DATA_ENTRY_MODE);
  bus.data(DATA_ENTRY_XINC_YINC);

  bus.cmd(CMD_SET_RAM_X_RANGE);
  bus.data(x / 8);
  bus.data((x + w - 1) / 8);

  bus.cmd(CMD_SET_RAM_Y_RANGE);
  bus.data(y % 256);
  bus.data(y / 256);
  bus.data(yEnd % 256);
  bus.data(yEnd / 256);

  bus.cmd(CMD_SET_RAM_X_COUNTER);
  bus.data(x / 8);

  bus.cmd(CMD_SET_RAM_Y_COUNTER);
  bus.data(y % 256);
  bus.data(y / 256);
}

void Ssd1683Driver::writeRam(EpdBus& bus, uint8_t ramCmd, const uint8_t* data, uint32_t size) {
  bus.cmd(ramCmd);
  bus.data(data, static_cast<uint16_t>(size));
}

void Ssd1683Driver::refresh(EpdBus& bus, RefreshMode mode, bool turnOff, bool async) {
  _pendingPowerOff = false;
  bus.cmd(CMD_DISPLAY_UPDATE_CTRL1);
  bus.data(mode == RefreshMode::Fast ? CTRL1_NORMAL : CTRL1_BYPASS_RED);
  bus.data(CTRL1_SINGLE_CHIP);

  uint8_t seq = _cfg.fastSeq;
  if (mode == RefreshMode::Full) {
    seq = _cfg.fullSeq;
  } else if (mode == RefreshMode::Half) {
    // Forced temperature selects the shorter warm waveform from OTP.
    bus.cmd(CMD_WRITE_TEMP);
    bus.data(_cfg.halfRefreshTemp);
    seq = _cfg.halfSeq;
  }

  // F7/D7/FC all carry CLOCK_ON|ANALOG_ON, so no separate power-on is needed.
  bus.cmd(CMD_DISPLAY_UPDATE_CTRL2);
  bus.data(seq);
  bus.cmd(CMD_MASTER_ACTIVATION);
  if (!async) bus.waitRefreshComplete("refresh");

  // F7/D7 end with ANALOG_OFF|CLOCK_OFF; FC leaves the rails up.
  _isScreenOn = (seq & CTRL2_OFF_BITS) != CTRL2_OFF_BITS;
  _pendingPowerOff = turnOff && _isScreenOn;
}

void Ssd1683Driver::powerOffController(EpdBus& bus) {
  // Never true while asleep (begin paths and deepSleep() clear it), so this
  // cannot talk to a sleeping controller.
  if (!_isScreenOn) return;
  bus.cmd(CMD_DISPLAY_UPDATE_CTRL2);
  bus.data(CTRL2_POWER_OFF);
  bus.cmd(CMD_MASTER_ACTIVATION);
  bus.waitBusy(" display power-down");
  _isScreenOn = false;
}

void Ssd1683Driver::display(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool turnOff) {
  displayImpl(bus, fb, prev, mode, turnOff, /*async=*/false);
}

bool Ssd1683Driver::displayStart(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode,
                                 bool turnOff) {
  displayImpl(bus, fb, prev, mode, turnOff, /*async=*/true);
  return true;
}

// RAM plane sync. Symptom it fixes (Glyph v1 board, GDEY042T81, single-buffer
// mode): after a power-down (0x22 83) or a reset (RES#, e.g. waking from deep
// sleep) that followed a differential partial (0x22 FC), the next partial
// compared against an older frame, so content the previous partial had
// replaced stayed on the glass. A menu highlight moved by an odd number of
// partials before a sleep stayed after the wake, an even number cleared, and
// with a power-down after every partial nothing ever cleared.
//
// Working model, inferred from that board behaviour, not taken from a
// datasheet: after each FC the controller exchanges which physical RAM plane
// 0x24 (current) and 0x26 (previous) address, and a power-down or reset
// restores the default mapping. Re-seeding 0x26 with the displayed frame after
// a partial is then right while the rails stay up, but after an odd number of
// FCs the restored mapping points 0x26 at the plane still holding the frame
// from before the last partial. With both planes holding the displayed frame
// the mapping no longer matters.
//
// GxEPD2 writes both planes after every partial for this panel
// (GxEPD2_420_GDEY042T81::writeImageAgain(): 0x26, then 0x24); doing the same
// here was also verified to fix it, at about 30 ms more SPI per partial (4 MHz,
// estimated). This driver re-seeds 0x26 alone after a partial (_planesDiffer)
// and writes both planes only just before the controller is powered down: a
// partial's turnOff (runPendingPowerOff()) or deepSleepWithFrame(). Same
// result, no per-partial cost. The frame given there must be the frame on the
// glass; a plain deepSleep(bus) has none and cannot sync.
void Ssd1683Driver::syncPlanes(EpdBus& bus, const uint8_t* frame) {
  setRamArea(bus, 0, 0, _w, _h);
  writeRam(bus, CMD_WRITE_RAM_RED, frame, _bufferSize);
  setRamArea(bus, 0, 0, _w, _h);
  writeRam(bus, CMD_WRITE_RAM_BW, frame, _bufferSize);
  _planesDiffer = false;
}

// After an FC, 0x26 does not hold the frame just shown, so single-buffer mode
// re-seeds it as the next baseline (syncPlanes() for why that alone is only
// enough while the rails stay up).
void Ssd1683Driver::reseedAfterPartial(EpdBus& bus, const uint8_t* fb) {
  if (_pendingPowerOff) {
    syncPlanes(bus, fb);
    return;
  }
  setRamArea(bus, 0, 0, _w, _h);
  writeRam(bus, CMD_WRITE_RAM_RED, fb, _bufferSize);
  _planesDiffer = true;
}

void Ssd1683Driver::runPendingPowerOff(EpdBus& bus, const uint8_t* shown) {
  if (!_pendingPowerOff) return;
  _pendingPowerOff = false;
  if (_planesDiffer && shown) syncPlanes(bus, shown);
  powerOffController(bus);
}

void Ssd1683Driver::displayFinish(EpdBus& bus, const uint8_t* fb) {
  bus.waitRefreshComplete("refresh");
  if (_pendingFrameSync && fb) reseedAfterPartial(bus, fb);
  _pendingFrameSync = false;
  runPendingPowerOff(bus, fb);
}

void Ssd1683Driver::displayImpl(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, RefreshMode mode, bool turnOff,
                                bool async) {
  if (!fb) return;
  ensureAwake(bus);
  // A FULL or HALF the caller asked for already clears the glass; only FAST
  // needs promoting.
  if (_needsInitialFull) {
    if (mode == RefreshMode::Fast) mode = RefreshMode::Full;
    _needsInitialFull = false;
  }
  // Leaving grey (a grey refresh, a pass that was opened, or requestResync()).
  // Measured on Glyph v1: a warm full (HALF) right after a grey refresh leaves
  // no trace, with or without a re-init first, and a partial after it is clean;
  // a partial with no full first, even after deep sleep + RES# + init, ghosts
  // heavily. The re-init is the cheap, certain way back to the B/W registers.
  if (_needsGrayClear) {
    if (_grayRegisters) initController(bus);
    if (mode == RefreshMode::Fast) mode = RefreshMode::Half;
    _needsGrayClear = false;
    _grayPass = false;
  }

  setRamArea(bus, 0, 0, _w, _h);
  writeRam(bus, CMD_WRITE_RAM_BW, fb, _bufferSize);
  if (mode != RefreshMode::Fast) {
    // Both planes, so the next differential starts from this frame.
    writeRam(bus, CMD_WRITE_RAM_RED, fb, _bufferSize);
  } else if (prev != nullptr) {
    // Dual-buffer: RED holds the previous frame for the differential compare.
    // Single-buffer: RED already holds it from the last refresh's re-seed (or
    // both planes do, after a FULL/HALF or syncPlanes()).
    writeRam(bus, CMD_WRITE_RAM_RED, prev, _bufferSize);
  }

  refresh(bus, mode, turnOff, async);
  // FULL/HALF wrote fb to both planes above.
  if (mode != RefreshMode::Fast) _planesDiffer = false;

  // Single-buffer FAST: re-seed the baseline (reseedAfterPartial()). Async
  // defers this to displayFinish().
  const bool needsSync = mode == RefreshMode::Fast && prev == nullptr;
  if (async) {
    _pendingFrameSync = needsSync;
    return;
  }
  if (needsSync) reseedAfterPartial(bus, fb);
  runPendingPowerOff(bus, fb);
}

void Ssd1683Driver::displayWindow(EpdBus& bus, const uint8_t* fb, const uint8_t* prev, uint16_t x, uint16_t y,
                                  uint16_t w, uint16_t h, bool turnOff) {
  if (w == 0 || h == 0 || x + w > _w || y + h > _h) return;
  if (x % 8 != 0 || w % 8 != 0) return;  // RAM X is byte addressed
  if (!fb) return;
  ensureAwake(bus);

  if (_needsInitialFull) {
    display(bus, fb, prev, RefreshMode::Full, turnOff);
    return;
  }
  // A window cannot clear grey either: the whole frame, as HALF (displayImpl()).
  if (_needsGrayClear) {
    display(bus, fb, prev, RefreshMode::Half, turnOff);
    return;
  }

  const uint16_t windowWidthBytes = w / 8;
  const uint32_t windowBufferSize = static_cast<uint32_t>(windowWidthBytes) * h;
  auto copyWindow = [&](const uint8_t* src, std::vector<uint8_t>& dst) {
    dst.resize(windowBufferSize);
    for (uint16_t row = 0; row < h; row++) {
      const uint32_t srcOffset = static_cast<uint32_t>(y + row) * _wb + (x / 8);
      memcpy(&dst[static_cast<uint32_t>(row) * windowWidthBytes], &src[srcOffset], windowWidthBytes);
    }
  };

  std::vector<uint8_t> windowBuffer;
  copyWindow(fb, windowBuffer);
  setRamArea(bus, x, y, w, h);
  writeRam(bus, CMD_WRITE_RAM_BW, windowBuffer.data(), windowBufferSize);
  if (prev != nullptr) {
    std::vector<uint8_t> previousWindow;
    copyWindow(prev, previousWindow);
    writeRam(bus, CMD_WRITE_RAM_RED, previousWindow.data(), windowBufferSize);
  }

  refresh(bus, RefreshMode::Fast, turnOff, /*async=*/false);

  if (prev == nullptr) {
    // Re-seed the window's 0x26; with turnOff, runPendingPowerOff() syncs both
    // full planes from fb instead (syncPlanes()).
    _planesDiffer = true;
    if (!_pendingPowerOff) {
      setRamArea(bus, x, y, w, h);
      writeRam(bus, CMD_WRITE_RAM_RED, windowBuffer.data(), windowBufferSize);
    }
  }
  setRamArea(bus, 0, 0, _w, _h);
  runPendingPowerOff(bus, fb);
}

void Ssd1683Driver::seedPreviousFrame(EpdBus& bus, const uint8_t* buf) {
  if (!buf) return;
  ensureAwake(bus);
  setRamArea(bus, 0, 0, _w, _h);
  writeRam(bus, CMD_WRITE_RAM_RED, buf, _bufferSize);
}

// ---- Four-tone grayscale (GrayscaleMode::Absolute) --------------------------
// A pass: beginGrayscale(Absolute), both planes as complete buffers or strips,
// then displayGray() or displayGrayStart(). The order of the board experiment
// (and of Waveshare's and Adafruit's drivers) was registers, planes,
// activation; here the planes come first, through the facade's upload calls,
// and the registers follow in startGray(). The registers do not touch RAM.

void Ssd1683Driver::beginGrayscale(EpdBus& bus, const uint8_t* fb, GrayscaleMode mode, RefreshMode fallback,
                                   bool turnOff) {
  if (!grayscaleCapabilities(mode).supported()) {
    PanelDriver::beginGrayscale(bus, fb, mode, fallback, turnOff);
    return;
  }
  ensureAwake(bus);
  // Upload with the rails down, as on the board (every step there began with
  // RES#): after a FAST, 0x24 and 0x26 may address swapped planes until a
  // power-down (see syncPlanes()). The planes get no sync first; they are about
  // to be overwritten, and the next B/W paint writes both of them again.
  powerOffController(bus);
  _pendingPowerOff = false;
  _planesDiffer = false;
  _needsGrayClear = true;
  _grayPass = true;
}

void Ssd1683Driver::writeGrayPlane(EpdBus& bus, uint8_t ramCmd, const uint8_t* data, uint16_t y, uint16_t rows) {
  if (!_grayPass || !data || rows == 0 || y >= _h || rows > _h - y) return;
  ensureAwake(bus);
  // No conversion: with LSB in 0x24 and MSB in 0x26 the controller's codes for
  // this table are the SDK's Absolute encoding, black (0,0), dark (1,0), light
  // (0,1), white (1,1), as the four-bar test on the Glyph v1 showed. RAM rows
  // are not flipped for mirrorY: the gate scan (0x01 TB) flips them, as for B/W.
  setRamArea(bus, 0, y, _w, rows);
  writeRam(bus, ramCmd, data, static_cast<uint32_t>(rows) * _wb);
}

void Ssd1683Driver::copyGrayscaleLsb(EpdBus& bus, const uint8_t* lsb) {
  writeGrayPlane(bus, CMD_WRITE_RAM_BW, lsb, 0, _h);
}

void Ssd1683Driver::copyGrayscaleMsb(EpdBus& bus, const uint8_t* msb) {
  writeGrayPlane(bus, CMD_WRITE_RAM_RED, msb, 0, _h);
}

void Ssd1683Driver::writeGrayscalePlaneStrip(EpdBus& bus, GrayPlane plane, const uint8_t* rows, uint16_t yStart,
                                             uint16_t numRows) {
  writeGrayPlane(bus, plane == GrayPlane::Lsb ? CMD_WRITE_RAM_BW : CMD_WRITE_RAM_RED, rows, yStart, numRows);
}

void Ssd1683Driver::startGray(EpdBus& bus) {
  ensureAwake(bus);
  const uint8_t* lut = _cfg.grayLut;

  // Not bypassing RED: the waveform reads both planes.
  bus.cmd(CMD_DISPLAY_UPDATE_CTRL1);
  bus.data(CTRL1_NORMAL);
  bus.data(CTRL1_SINGLE_CHIP);
  bus.cmd(CMD_BORDER_WAVEFORM);
  bus.data(_cfg.borderWaveformGray);
  bus.cmd(CMD_SOFT_START);
  bus.data(_cfg.softStartGray, sizeof(_cfg.softStartGray));
  bus.cmd(CMD_WRITE_LUT);
  bus.data(lut, SSD1683_GRAY4_WAVEFORM_BYTES);
  bus.cmd(CMD_END_OPTION);
  bus.data(lut[SSD1683_GRAY4_END_OPTION]);
  bus.cmd(CMD_GATE_VOLTAGE);
  bus.data(lut[SSD1683_GRAY4_GATE_VOLTAGE]);
  bus.cmd(CMD_SOURCE_VOLTAGE);
  bus.data(lut + SSD1683_GRAY4_SOURCE_VOLTAGE, 3);
  // On the board the table looked almost the same without this write; it is
  // kept because the reference drivers send it.
  bus.cmd(CMD_WRITE_VCOM);
  bus.data(lut[SSD1683_GRAY4_VCOM]);

  bus.cmd(CMD_DISPLAY_UPDATE_CTRL2);
  bus.data(CTRL2_GRAY);
  bus.cmd(CMD_MASTER_ACTIVATION);

  // The rails have been down since beginGrayscale() (_isScreenOn false), and
  // 0xCF powers them down again itself. No FAST ran since then, so the planes
  // are not marked as differing (_planesDiffer false).
  _grayPass = false;
  _grayRegisters = true;
  _needsGrayClear = true;
  _pendingFrameSync = false;
  _pendingPowerOff = false;
}

void Ssd1683Driver::displayGray(EpdBus& bus, const uint8_t* fb, bool turnOff, const unsigned char* lut,
                                bool factoryMode) {
  if (!_grayPass || !factoryMode || lut != nullptr) {
    PanelDriver::displayGray(bus, fb, turnOff, lut, factoryMode);
    return;
  }
  startGray(bus);
  // About 5.4 s on the Glyph v1 at room temperature.
  bus.waitRefreshComplete("gray");
}

bool Ssd1683Driver::displayGrayStart(EpdBus& bus, const uint8_t* fb, bool turnOff) {
  if (!_grayPass) return PanelDriver::displayGrayStart(bus, fb, turnOff);
  startGray(bus);
  // displayFinish() waits; it has no re-seed or power-off to run after it.
  return true;
}

void Ssd1683Driver::requestResync(uint8_t settlePasses) {
  (void)settlePasses;
  // _planesDiffer is left alone: without grey it still asks for the plane
  // sync before the next power-down; with grey, beginGrayscale() and
  // startGray() have already cleared it.
  _needsGrayClear = true;
  _grayPass = false;
}

void Ssd1683Driver::deepSleep(EpdBus& bus) { deepSleepWithFrame(bus, nullptr); }

void Ssd1683Driver::deepSleepWithFrame(EpdBus& bus, const uint8_t* shownFrame) {
  // Already asleep: a second 0x10 would need RES# + init first, and deep sleep
  // from that state is what darkens the glass. Send nothing.
  if (_panelAsleep) return;
  // Both planes from the shown frame first (syncPlanes()) when RAM does not
  // hold it:
  // - after a single-buffer partial (_planesDiffer), else the next wake's
  //   first partial may compare against an older frame;
  // - after a grey pass that was opened but never activated (grey rows in RAM,
  //   no grey register written): the glass still shows that frame in B/W, so
  //   a host has no reason to call requestResync() after the wake, and its
  //   first partial would compare against the uploaded rows.
  // After a grey refresh (_grayRegisters) neither applies: the planes hold the
  // picture on the glass, the rails are already down, and this sends the bare
  // 0x10 01. Without a frame nothing can be synced.
  const bool unusedGrayRows = _needsGrayClear && !_grayRegisters;
  if ((_planesDiffer || unusedGrayRows) && shownFrame) syncPlanes(bus, shownFrame);
  _planesDiffer = false;
  // An open pass cannot go on after the sync overwrote its rows.
  _grayPass = false;
  powerOffController(bus);
  bus.cmd(CMD_DEEP_SLEEP);
  bus.data(DEEP_SLEEP_MODE1);
  // Only RES# wakes the controller: the next command runs ensureAwake(). The
  // next paint is promoted to FULL unless the host calls skipInitialResync()
  // or wakes through beginFromDeepSleep().
  _panelAsleep = true;
  _needsInitialFull = true;
}

// Per-board config injection, same idiom as the other drivers: define
// `const Ssd1683Config& yourConfig();` in namespace freeink and build with
// -DFREEINK_SSD1683_CONFIG=yourConfig.
#ifdef FREEINK_SSD1683_CONFIG
const Ssd1683Config& FREEINK_SSD1683_CONFIG();
static const Ssd1683Config& ssd1683ActiveConfig() { return FREEINK_SSD1683_CONFIG(); }
#else
static const Ssd1683Config& ssd1683ActiveConfig() { return ssd1683DefaultConfig(); }
#endif

PanelDriver& ssd1683Driver() {
  static Ssd1683Driver instance(ssd1683ActiveConfig());
  return instance;
}

}  // namespace freeink
