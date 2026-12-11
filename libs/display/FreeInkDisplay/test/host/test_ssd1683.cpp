// Glyph v1 (GDEY042T81 / SSD1683): register sequences per FIRMWARE.md §5,
// checked against the recording bus.
#include <cassert>
#include <cstdio>
#include <vector>
#include <BoardConfig.h>
#define private public
#include "FreeInkDisplay.h"
#include "src/driver/Ssd1683Driver.h"
#undef private
#include "src/lut/Ssd1683Luts.h"

using namespace freeink;
using Bytes = std::vector<uint8_t>;
using Write = EpdBus::Write;

static bool is(const Write& w, uint8_t command, const Bytes& bytes) { return w.command == command && w.bytes == bytes; }

// Index of the first write of `command` at or after `from`; -1 if none.
static int find(const EpdBus& bus, uint8_t command, size_t from = 0) {
  for (size_t i = from; i < bus.writes.size(); ++i)
    if (bus.writes[i].command == command) return static_cast<int>(i);
  return -1;
}

static int count(const EpdBus& bus, uint8_t command) {
  int n = 0;
  for (const Write& w : bus.writes) n += w.command == command;
  return n;
}

// The last three writes are CTRL1, [1A], CTRL2, 0x20 for `ctrl1`/`ctrl2`.
static void expectTail(const EpdBus& bus, const Bytes& ctrl1, uint8_t ctrl2, int temp) {
  const size_t n = bus.writes.size();
  assert(is(bus.writes[n - 1], 0x20, {}));
  assert(is(bus.writes[n - 2], 0x22, {ctrl2}));
  if (temp >= 0) {
    assert(is(bus.writes[n - 3], 0x1A, {static_cast<uint8_t>(temp)}));
    assert(is(bus.writes[n - 4], 0x21, ctrl1));
  } else {
    assert(is(bus.writes[n - 3], 0x21, ctrl1));
    assert(count(bus, 0x1A) == 0);
  }
}

static void expectFullScreenArea(const EpdBus& bus, size_t at) {
  assert(is(bus.writes[at], 0x11, {0x03}));
  assert(is(bus.writes[at + 1], 0x44, {0, 49}));
  assert(is(bus.writes[at + 2], 0x45, {0, 0, 0x2B, 0x01}));
  assert(is(bus.writes[at + 3], 0x4E, {0}));
  assert(is(bus.writes[at + 4], 0x4F, {0, 0}));
}

// A plane-sized buffer with no repeating byte pattern.
static Bytes pattern(unsigned seed) {
  Bytes b(15000);
  for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<uint8_t>((i * 37 + i / 50 * 11 + seed) ^ (i >> 8));
  return b;
}

// The grey refresh from `at`: 0x21 00 00, border 03, soft start, the 227-byte
// table, 0x3F 07, 0x03 17, 0x04 41 A8 32, 0x2C 30, 0x22 CF, 0x20. Ten writes.
static void expectGraySequence(const EpdBus& bus, size_t at) {
  assert(bus.writes.size() >= at + 10);
  assert(is(bus.writes[at], 0x21, {0x00, 0x00}));
  assert(is(bus.writes[at + 1], 0x3C, {0x03}));
  assert(is(bus.writes[at + 2], 0x0C, {0x8B, 0x9C, 0xA4, 0x0F}));
  assert(is(bus.writes[at + 3], 0x32, Bytes(lut_ssd1683_gray4, lut_ssd1683_gray4 + 227)));
  assert(is(bus.writes[at + 4], 0x3F, {0x07}));
  assert(is(bus.writes[at + 5], 0x03, {0x17}));
  assert(is(bus.writes[at + 6], 0x04, {0x41, 0xA8, 0x32}));
  assert(is(bus.writes[at + 7], 0x2C, {0x30}));
  assert(is(bus.writes[at + 8], 0x22, {0xCF}));
  assert(is(bus.writes[at + 9], 0x20, {}));
}

// Concatenated payloads of every write of `command`.
static Bytes plane(const EpdBus& bus, uint8_t command) {
  Bytes out;
  for (const Write& w : bus.writes)
    if (w.command == command) out.insert(out.end(), w.bytes.begin(), w.bytes.end());
  return out;
}

// The grey pass through the facade (Glyph's single-driver selection).
static void testFacadeGray() {
  FreeInkDisplay display(1, 2, 3, 4, 5, 6);
  display.begin();
  auto& drv = static_cast<Ssd1683Driver&>(*display._driver);
  EpdBus& bus = display._bus;
  const Bytes lsb = pattern(5), msb = pattern(6);
  const auto caps = display.grayscaleCapabilities(GrayscaleMode::Absolute);
  assert(caps.supported() && caps.base == GrayscaleBase::Combined && caps.stripUploads && !caps.asyncBase);
  assert(!display.grayscaleCapabilities(GrayscaleMode::Overlay).supported());
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);  // the first paint, promoted to FULL

  // Blocking, from full planes: the planes, the grey sequence, one wait.
  assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
  bus.clear();
  display.copyGrayscaleBuffers(lsb.data(), msb.data());
  display.displayGrayBuffer();
  assert(bus.writes.size() == 22 && is(bus.writes[5], 0x24, lsb) && is(bus.writes[11], 0x26, msb));
  expectGraySequence(bus, 12);
  assert(bus.waits == 1 && !display.isRefreshPending() && drv._needsGrayClear);

  // Async, from strips: the same sequence, nothing waited until the finish.
  assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
  bus.clear();
  for (uint16_t y = 0; y < 300; y += 100) {
    display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_LSB, lsb.data() + y * 50, y, 100);
    display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_MSB, msb.data() + y * 50, y, 100);
  }
  assert(plane(bus, 0x24) == lsb && plane(bus, 0x26) == msb);
  bus.clear();
  display.displayGrayBufferAsync();
  assert(bus.writes.size() == 10 && bus.waits == 0 && display.isRefreshPending());
  expectGraySequence(bus, 0);
  bus.busy = true;  // the panel raises BUSY for the waveform
  assert(display.refreshBusy());
  display.waitRefreshComplete();
  assert(bus.waits == 1 && bus.writes.size() == 10 && !display.isRefreshPending());
  assert(!bus.busy && !display.refreshBusy());
  assert(display._grayscaleMode == GrayscaleMode::Overlay && drv._needsGrayClear);

  // The next B/W paint: re-init (SWRESET keeps RAM), then HALF.
  bus.clear();
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
  assert(is(bus.writes[0], 0x12, {}) && count(bus, 0x12) == 1 && bus.resets == 0);
  expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);

  // A blocking call drains a pending grey refresh first; the deep sleep after
  // it is the bare 0x10 01 (0xCF powered the rails down, no plane sync).
  assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
  display.copyGrayscaleBuffers(lsb.data(), msb.data());
  display.displayGrayBufferAsync();
  bus.clear();
  display.deepSleep();
  assert(bus.waits == 1 && bus.writes.size() == 1 && is(bus.writes[0], 0x10, {0x01}));
  assert(!display.isRefreshPending());

  // Next boot: the host knows grey is on the glass and asks for the clean
  // first paint. RES# + one init, then HALF.
  display.beginFromDeepSleep();
  display.requestResync();
  bus.clear();
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
  assert(bus.resets == 1 && count(bus, 0x12) == 1);
  expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);

  // A pass cancelled by a deep sleep after half its strips: the sleep writes
  // both planes from the shown frame (B/W still on the glass), so the next
  // boot's first FAST, with no requestResync(), compares against that frame.
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
  assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
  for (uint16_t y = 0; y < 150; y += 50) {
    display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_LSB, lsb.data() + y * 50, y, 50);
    display.writeGrayscalePlaneStrip(FreeInkDisplay::GRAY_PLANE_MSB, msb.data() + y * 50, y, 50);
  }
  bus.clear();
  display.deepSleep();
  {
#ifdef EINK_DISPLAY_SINGLE_BUFFER_MODE
    const uint8_t* shown = display.frameBuffer;
#else
    const uint8_t* shown = display.frameBufferActive;
#endif
    const Bytes frame(shown, shown + 15000);
    assert(bus.writes.size() == 13 && is(bus.writes[5], 0x26, frame) && is(bus.writes[11], 0x24, frame));
    assert(is(bus.writes.back(), 0x10, {0x01}) && count(bus, 0x22) == 0);
  }
  // A new boot: the driver's grey state does not survive the MCU's deep sleep.
  assert(!drv._grayRegisters);
  drv._needsGrayClear = false;
  display.beginFromDeepSleep();
  bus.clear();
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
  assert(is(bus.writes[find(bus, 0x20) - 1], 0x22, {0xFC}));

  // An incomplete upload (MSB missing) is never activated; the next paint is
  // still promoted, and needs no re-init (no grey register was written).
  assert(display.displayGrayscaleBase(GrayscaleMode::Absolute));
  display.copyGrayscaleLsbBuffers(lsb.data());
  bus.clear();
  display.displayGrayBufferAsync();
  assert(bus.writes.empty() && !display.isRefreshPending());
  display.displayBuffer(FreeInkDisplay::FAST_REFRESH);
  assert(count(bus, 0x12) == 0 && count(bus, 0xCF) == 0);
  expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);
  display.releaseBuffers();

  // A driver without displayGrayStart(): displayGrayBufferAsync() is the
  // blocking displayGrayBuffer(), and nothing is left pending.
  struct BlockingAbsolute : PanelDriver {
    int grays = 0;
    bool factory = false;
    uint32_t spiHz() const override { return 0; }
    BusyPolarity busyPolarity() const override { return BusyPolarity::ActiveHigh; }
    PanelGeometry geometry() const override { return {400, 300, 50, 15000}; }
    void begin(EpdBus&) override {}
    void deepSleep(EpdBus&) override {}
    void display(EpdBus&, const uint8_t*, const uint8_t*, RefreshMode, bool) override {}
    GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode) const override {
      if (mode != GrayscaleMode::Absolute) return {};
      return {GrayscaleEncoding::AbsolutePlanes, GrayscaleBase::Combined, true, false, false};
    }
    void beginGrayscale(EpdBus&, const uint8_t*, GrayscaleMode, RefreshMode, bool) override {}
    void displayGray(EpdBus&, const uint8_t*, bool, const unsigned char* lut, bool factoryMode) override {
      ++grays;
      factory = factoryMode && lut == nullptr;
    }
  } blocking;
  FreeInkDisplay other(1, 2, 3, 4, 5, 6);
  other._driver = &blocking;
  const Bytes big(48000, 0);  // covers the facade's default geometry before begin()
  assert(other.displayGrayscaleBase(GrayscaleMode::Absolute));
  other.copyGrayscaleBuffers(big.data(), big.data());
  other.displayGrayBufferAsync();
  assert(blocking.grays == 1 && blocking.factory && !other.isRefreshPending());
  other._bus.busy = true;
  assert(!other.refreshBusy());  // nothing pending: BUSY alone is not "busy"
}

int main() {
  Ssd1683Driver d;
  const Bytes fb(15000, 0x5A), prev(15000, 0xC3);

  // Bus configuration and geometry come from the Glyph profile.
  const PanelGeometry g = d.geometry();
  assert(g.width == 400 && g.height == 300 && g.widthBytes == 50 && g.bufferSize == 15000);
  assert(d.spiHz() == 4000000);
  assert(d.busyPolarity() == BusyPolarity::ActiveHigh);
  assert(d.supportsAsyncDisplay());
  assert(!d.grayscaleCapabilities(GrayscaleMode::Overlay).supported());

  // begin: RES#, SWRESET + wait, MUX, border, temp sensor, full-screen RAM area.
  EpdBus bus;
  d.begin(bus);
  assert(bus.writes.size() == 9 && bus.waits == 1 && bus.resets == 1);
  assert(is(bus.writes[0], 0x12, {}));
  assert(is(bus.writes[1], 0x01, {0x2B, 0x01, 0x00}));
  assert(is(bus.writes[2], 0x3C, {0x01}));
  assert(is(bus.writes[3], 0x18, {0x80}));
  expectFullScreenArea(bus, 4);

  // First paint after begin: FAST is promoted to FULL.
  bus.clear();
  d.display(bus, fb.data(), prev.data(), RefreshMode::Fast, false);
  expectTail(bus, {0x40, 0x00}, 0xF7, -1);
  assert(bus.waits == 1 && !d._isScreenOn);

  // Deep-sleep wake: begin() re-arms the promotion; skipInitialResync() (the
  // host knows the glass still shows the frame in controller RAM) lets the
  // first paint stay a differential.
  bus.clear();
  d.deepSleep(bus);
  d.begin(bus);
  d.skipInitialResync();
  bus.clear();
  d.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  {
    const int act = find(bus, 0x20);
    assert(act > 0 && is(bus.writes[act - 1], 0x22, {0xFC}) && is(bus.writes[act - 2], 0x21, {0x00, 0x00}));
  }

  // FULL: both planes get fb, bypass RED, F7.
  bus.clear();
  d.display(bus, fb.data(), prev.data(), RefreshMode::Full, false);
  expectFullScreenArea(bus, 0);
  assert(is(bus.writes[5], 0x24, fb) && is(bus.writes[6], 0x26, fb));
  assert(bus.writes.size() == 10);
  expectTail(bus, {0x40, 0x00}, 0xF7, -1);
  assert(bus.waits == 1);

  // HALF: warmed full (forced temperature, D7).
  bus.clear();
  d.display(bus, fb.data(), nullptr, RefreshMode::Half, false);
  assert(is(bus.writes[5], 0x24, fb) && is(bus.writes[6], 0x26, fb));
  expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);
  assert(bus.waits == 1);

  // FAST, dual-buffer: BW = fb, RED = prev, differential FC. No resync after.
  bus.clear();
  d.display(bus, fb.data(), prev.data(), RefreshMode::Fast, false);
  assert(is(bus.writes[5], 0x24, fb) && is(bus.writes[6], 0x26, prev));
  assert(bus.writes.size() == 10);
  expectTail(bus, {0x00, 0x00}, 0xFC, -1);
  assert(bus.waits == 1 && d._isScreenOn);

  // FAST, single-buffer: only BW before activation, then RED re-seeded with fb
  // (0x26 alone; the planes are synced before the next power-down).
  bus.clear();
  d.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  const int act = find(bus, 0x20);
  assert(act > 0 && is(bus.writes[act - 1], 0x22, {0xFC}));
  assert(find(bus, 0x24) >= 0 && find(bus, 0x24) < act && is(bus.writes[find(bus, 0x24)], 0x24, fb));
  assert(find(bus, 0x26) > act && is(bus.writes[find(bus, 0x26)], 0x26, fb));
  expectFullScreenArea(bus, act + 1);
  assert(count(bus, 0x24) == 1 && is(bus.writes.back(), 0x26, fb) && d._planesDiffer);
  assert(bus.waits == 1);

  // FAST + turnOff: power down after the waveform.
  bus.clear();
  d.display(bus, fb.data(), prev.data(), RefreshMode::Fast, true);
  {
    const size_t n = bus.writes.size();
    assert(is(bus.writes[n - 2], 0x22, {0x83}) && is(bus.writes[n - 1], 0x20, {}));
    assert(bus.waits == 2 && !d._isScreenOn);
  }

  // Window: byte-aligned RAM area, window rows only, FC, full area restored.
  Bytes framed(15000, 0x00);
  for (uint16_t row = 0; row < 20; ++row)
    for (uint16_t b = 0; b < 2; ++b) framed[(10 + row) * 50 + 1 + b] = static_cast<uint8_t>(row * 2 + b + 1);
  bus.clear();
  d.displayWindow(bus, framed.data(), nullptr, 8, 10, 16, 20, false);
  assert(is(bus.writes[0], 0x11, {0x03}));
  assert(is(bus.writes[1], 0x44, {1, 2}));
  assert(is(bus.writes[2], 0x45, {10, 0, 29, 0}));
  assert(is(bus.writes[3], 0x4E, {1}));
  assert(is(bus.writes[4], 0x4F, {10, 0}));
  assert(bus.writes[5].command == 0x24 && bus.writes[5].bytes.size() == 40);
  for (uint8_t i = 0; i < 40; ++i) assert(bus.writes[5].bytes[i] == i + 1);
  const int wAct = find(bus, 0x20);
  assert(is(bus.writes[wAct - 1], 0x22, {0xFC}) && is(bus.writes[wAct - 2], 0x21, {0x00, 0x00}));
  assert(find(bus, 0x26) > wAct && bus.writes[find(bus, 0x26)].bytes == bus.writes[5].bytes);
  expectFullScreenArea(bus, bus.writes.size() - 5);
  assert(bus.waits == 1);

  // Window with prev: RED gets prev's window rows before activation.
  bus.clear();
  d.displayWindow(bus, framed.data(), prev.data(), 8, 10, 16, 20, false);
  assert(bus.writes[6].command == 0x26 && bus.writes[6].bytes == Bytes(40, 0xC3));
  assert(find(bus, 0x26) < find(bus, 0x20) && count(bus, 0x26) == 1);

  // Unaligned or out-of-range windows are rejected without touching the bus.
  bus.clear();
  d.displayWindow(bus, fb.data(), nullptr, 3, 10, 16, 20, false);
  d.displayWindow(bus, fb.data(), nullptr, 8, 10, 12, 20, false);
  d.displayWindow(bus, fb.data(), nullptr, 392, 0, 16, 20, false);
  assert(bus.writes.empty() && bus.waits == 0);

  // seedPreviousFrame: RED only, no refresh.
  bus.clear();
  d.seedPreviousFrame(bus, prev.data());
  assert(bus.writes.size() == 6 && is(bus.writes[5], 0x26, prev) && find(bus, 0x20) < 0);

  // Async: start fires the waveform without waiting; finish waits once.
  bus.clear();
  assert(d.displayStart(bus, fb.data(), prev.data(), RefreshMode::Fast, false));
  assert(bus.waits == 0 && bus.writes.back().command == 0x20);
  const size_t started = bus.writes.size();
  d.displayFinish(bus, fb.data());
  assert(bus.waits == 1 && bus.writes.size() == started);

  // Async single-buffer + turnOff: RED re-seed and power-off deferred to finish.
  bus.clear();
  assert(d.displayStart(bus, fb.data(), nullptr, RefreshMode::Fast, true));
  assert(bus.waits == 0 && bus.writes.back().command == 0x20 && count(bus, 0x26) == 0);
  d.displayFinish(bus, fb.data());
  assert(count(bus, 0x26) == 1 && is(bus.writes[find(bus, 0x26)], 0x26, fb));
  assert(is(bus.writes[bus.writes.size() - 2], 0x22, {0x83}) && bus.waits == 2);

  // Deep sleep: power off (rails up after a FAST), then 0x10 01.
  bus.clear();
  d.display(bus, fb.data(), prev.data(), RefreshMode::Fast, false);
  bus.clear();
  d.deepSleep(bus);
  assert(bus.writes.size() == 3);
  assert(is(bus.writes[0], 0x22, {0x83}) && is(bus.writes[1], 0x20, {}) && is(bus.writes[2], 0x10, {0x01}));

  // Wake: begin() re-arms the first-paint FULL, also for a window.
  bus.clear();
  d.begin(bus);
  bus.clear();
  d.displayWindow(bus, fb.data(), nullptr, 8, 10, 16, 20, false);
  expectTail(bus, {0x40, 0x00}, 0xF7, -1);
  assert(count(bus, 0x24) == 1 && bus.writes[find(bus, 0x24)].bytes.size() == 15000);

  // Lazy wake: beginFromDeepSleep() leaves the controller in the deep sleep the
  // last boot sent. No RES#, no SWRESET, no registers.
  Ssd1683Driver lazy;
  bus.clear();
  lazy.beginFromDeepSleep(bus);
  assert(bus.writes.empty() && bus.resets == 0 && bus.waits == 0 && lazy.panelAsleep());

  // A quiet cycle: deepSleep() before any paint sends nothing (the panel is
  // already asleep; deep sleep from reset + init is what darkens the glass).
  lazy.deepSleep(bus);
  assert(bus.writes.empty() && bus.resets == 0 && bus.waits == 0);

  // The first paint after a lazy wake runs RES# + SWRESET + init, then the
  // frame, and stays a FAST differential (the retained image is the baseline).
  lazy.beginFromDeepSleep(bus);
  bus.clear();
  lazy.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  assert(bus.resets == 1 && count(bus, 0x12) == 1 && is(bus.writes[0], 0x12, {}));
  assert(is(bus.writes[1], 0x01, {0x2B, 0x01, 0x00}) && is(bus.writes[2], 0x3C, {0x01}));
  assert(is(bus.writes[3], 0x18, {0x80}));
  expectFullScreenArea(bus, 4);
  expectFullScreenArea(bus, 9);
  assert(is(bus.writes[14], 0x24, fb));
  {
    const int a = find(bus, 0x20);
    assert(a > 0 && is(bus.writes[a - 1], 0x22, {0xFC}) && is(bus.writes[a - 2], 0x21, {0x00, 0x00}));
    assert(find(bus, 0x26) > a && is(bus.writes[find(bus, 0x26)], 0x26, fb));
  }
  assert(bus.waits == 2 && lazy._isScreenOn);

  // A second paint does not re-init.
  assert(!lazy.panelAsleep());
  bus.clear();
  lazy.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  assert(bus.resets == 0 && count(bus, 0x12) == 0 && bus.waits == 1);

  // Sleep after a refresh is unchanged: power off, 0x10 01. A second deepSleep()
  // sends nothing.
  bus.clear();
  lazy.deepSleep(bus);
  assert(bus.writes.size() == 3 && bus.resets == 0);
  assert(is(bus.writes[0], 0x22, {0x83}) && is(bus.writes[1], 0x20, {}) && is(bus.writes[2], 0x10, {0x01}));
  assert(lazy.panelAsleep());
  bus.clear();
  lazy.deepSleep(bus);
  assert(bus.writes.empty());

  // A paint after deepSleep() in the same boot wakes the controller first and,
  // without skipInitialResync(), is promoted to FULL.
  bus.clear();
  lazy.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  assert(bus.resets == 1 && count(bus, 0x12) == 1);
  expectTail(bus, {0x40, 0x00}, 0xF7, -1);

  // ... and with skipInitialResync() before the lazy init, it stays FAST: the
  // init does not clobber the host's request.
  lazy.deepSleep(bus);
  lazy.skipInitialResync();
  bus.clear();
  lazy.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  assert(bus.resets == 1 && count(bus, 0x12) == 1);
  {
    const int a = find(bus, 0x20);
    assert(is(bus.writes[a - 1], 0x22, {0xFC}));
  }

  // Every entry point wakes the controller: a window (FAST, not promoted),
  // displayStart(), seedPreviousFrame().
  lazy.deepSleep(bus);
  lazy.beginFromDeepSleep(bus);
  bus.clear();
  lazy.displayWindow(bus, framed.data(), nullptr, 8, 10, 16, 20, false);
  assert(bus.resets == 1 && is(bus.writes[0], 0x12, {}));
  assert(is(bus.writes[find(bus, 0x20) - 1], 0x22, {0xFC}));
  assert(bus.writes[find(bus, 0x24)].bytes.size() == 40);

  lazy.deepSleep(bus);
  lazy.beginFromDeepSleep(bus);
  bus.clear();
  assert(lazy.displayStart(bus, fb.data(), nullptr, RefreshMode::Fast, false));
  assert(bus.resets == 1 && is(bus.writes[0], 0x12, {}) && bus.writes.back().command == 0x20);
  assert(is(bus.writes[bus.writes.size() - 2], 0x22, {0xFC}));
  lazy.displayFinish(bus, fb.data());

  lazy.deepSleep(bus);
  lazy.beginFromDeepSleep(bus);
  bus.clear();
  lazy.seedPreviousFrame(bus, prev.data());
  assert(bus.resets == 1 && is(bus.writes[0], 0x12, {}) && is(bus.writes.back(), 0x26, prev));

  // A cold begin() always resets and re-arms the first-paint FULL.
  lazy.deepSleep(bus);
  bus.clear();
  lazy.begin(bus);
  assert(bus.resets == 1 && bus.writes.size() == 9 && lazy._needsInitialFull && !lazy._panelAsleep);

  // The PanelDriver default for drivers without a lazy path: begin() +
  // skipInitialResync() at once.
  struct Eager : PanelDriver {
    int begins = 0, skips = 0;
    uint32_t spiHz() const override { return 0; }
    BusyPolarity busyPolarity() const override { return BusyPolarity::ActiveHigh; }
    PanelGeometry geometry() const override { return {}; }
    void begin(EpdBus&) override { ++begins; }
    void deepSleep(EpdBus&) override {}
    void display(EpdBus&, const uint8_t*, const uint8_t*, RefreshMode, bool) override {}
    void skipInitialResync() override { skips += begins; }
  } eager;
  eager.beginFromDeepSleep(bus);
  assert(eager.begins == 1 && eager.skips == 1);

  // ---- RAM plane sync (Ssd1683Driver::syncPlanes()) ------------------------
  // After a single-buffer partial only 0x26 is re-seeded; both planes are
  // written just before any power-down that follows one.
  {
    const Bytes shown(15000, 0x3C);  // the frame handed to deepSleepWithFrame()

    // Partial finish: RAM area + 0x26 fb, nothing else.
    auto partial = [&](Ssd1683Driver& drv) {
      bus.clear();
      assert(drv.displayStart(bus, fb.data(), nullptr, RefreshMode::Fast, false));
      assert(is(bus.writes[bus.writes.size() - 2], 0x22, {0xFC}) && count(bus, 0x26) == 0);
      bus.clear();
      drv.displayFinish(bus, fb.data());
      assert(bus.writes.size() == 6);
      expectFullScreenArea(bus, 0);
      assert(is(bus.writes[5], 0x26, fb));
      assert(bus.waits == 1 && drv._isScreenOn && drv._planesDiffer);
    };
    // Sync then sleep: 0x26 shown, 0x24 shown, 0x22 83, 0x20, 0x10 01.
    auto expectSyncedSleep = [&](const Bytes& frame) {
      assert(bus.writes.size() == 15);
      expectFullScreenArea(bus, 0);
      assert(is(bus.writes[5], 0x26, frame));
      expectFullScreenArea(bus, 6);
      assert(is(bus.writes[11], 0x24, frame));
      assert(is(bus.writes[12], 0x22, {0x83}) && is(bus.writes[13], 0x20, {}) && is(bus.writes[14], 0x10, {0x01}));
      assert(bus.waits == 1);  // the power-down
    };

    // Deep sleep after 1, 2 and 3 partials (each boot a lazy wake, as on Glyph).
    for (int n = 1; n <= 3; ++n) {
      Ssd1683Driver b;
      b.beginFromDeepSleep(bus);
      for (int i = 0; i < n; ++i) partial(b);
      bus.clear();
      b.deepSleepWithFrame(bus, shown.data());
      expectSyncedSleep(shown);
      assert(b.panelAsleep() && !b._planesDiffer);
      // Asleep: a second sleep sends nothing.
      bus.clear();
      b.deepSleepWithFrame(bus, shown.data());
      assert(bus.writes.empty());
    }

    // The sync path with a sync (blocking) partial too.
    {
      Ssd1683Driver b;
      b.beginFromDeepSleep(bus);
      bus.clear();
      b.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
      const int a = find(bus, 0x20);
      assert(count(bus, 0x26) == 1 && find(bus, 0x26) > a && count(bus, 0x24) == 1 && find(bus, 0x24) < a);
      assert(is(bus.writes.back(), 0x26, fb) && b._planesDiffer);
      bus.clear();
      b.deepSleepWithFrame(bus, fb.data());
      expectSyncedSleep(fb);
    }

    // Deep sleep after a full (and after partials then a full): bare 0x10 01.
    {
      Ssd1683Driver b;
      b.begin(bus);
      bus.clear();
      b.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);  // promoted to F7
      expectTail(bus, {0x40, 0x00}, 0xF7, -1);
      bus.clear();
      b.deepSleepWithFrame(bus, shown.data());
      assert(bus.writes.size() == 1 && is(bus.writes[0], 0x10, {0x01}) && bus.waits == 0);

      b.beginFromDeepSleep(bus);
      partial(b);
      partial(b);
      partial(b);
      bus.clear();
      b.display(bus, fb.data(), nullptr, RefreshMode::Half, false);
      assert(!b._planesDiffer && !b._isScreenOn);
      bus.clear();
      b.deepSleepWithFrame(bus, shown.data());
      assert(bus.writes.size() == 1 && is(bus.writes[0], 0x10, {0x01}) && bus.waits == 0);
    }

    // Quiet cycle: lazy wake, no present, sleep: nothing sent, no sync.
    {
      Ssd1683Driver b;
      bus.clear();
      b.beginFromDeepSleep(bus);
      b.deepSleepWithFrame(bus, shown.data());
      assert(bus.writes.empty() && bus.resets == 0 && bus.waits == 0);
    }

    // Partial with turnOff: both planes before 0x22 83 (async and blocking);
    // the deep sleep after it is the bare 0x10 01.
    {
      Ssd1683Driver b;
      b.beginFromDeepSleep(bus);
      partial(b);  // an earlier partial left the planes differing
      bus.clear();
      assert(b.displayStart(bus, fb.data(), nullptr, RefreshMode::Fast, true));
      bus.clear();
      b.displayFinish(bus, fb.data());
      assert(bus.writes.size() == 14);
      expectFullScreenArea(bus, 0);
      assert(is(bus.writes[5], 0x26, fb));
      expectFullScreenArea(bus, 6);
      assert(is(bus.writes[11], 0x24, fb));
      assert(is(bus.writes[12], 0x22, {0x83}) && is(bus.writes[13], 0x20, {}));
      assert(bus.waits == 2 && !b._isScreenOn && !b._planesDiffer);
      bus.clear();
      b.deepSleepWithFrame(bus, shown.data());
      assert(bus.writes.size() == 1 && is(bus.writes[0], 0x10, {0x01}));

      b.beginFromDeepSleep(bus);
      bus.clear();
      b.display(bus, fb.data(), nullptr, RefreshMode::Fast, true);
      {
        const int a = find(bus, 0x20);
        assert(is(bus.writes[a - 1], 0x22, {0xFC}));
        assert(count(bus, 0x26) == 1 && is(bus.writes[find(bus, 0x26)], 0x26, fb) && find(bus, 0x26) > a);
        assert(count(bus, 0x24) == 2 && is(bus.writes[bus.writes.size() - 3], 0x24, fb));
        assert(is(bus.writes[bus.writes.size() - 2], 0x22, {0x83}) && is(bus.writes.back(), 0x20, {}));
      }
    }

    // Window partial: the window's 0x26 only; the sleep syncs both full planes
    // from the frame. Window + turnOff: full planes before 0x22 83.
    {
      Ssd1683Driver b;
      b.beginFromDeepSleep(bus);
      bus.clear();
      b.displayWindow(bus, framed.data(), nullptr, 8, 10, 16, 20, false);
      const int a = find(bus, 0x20);
      assert(count(bus, 0x24) == 1 && find(bus, 0x24) < a);
      assert(count(bus, 0x26) == 1 && find(bus, 0x26) > a && bus.writes[find(bus, 0x26)].bytes.size() == 40);
      expectFullScreenArea(bus, bus.writes.size() - 5);
      assert(b._planesDiffer);
      bus.clear();
      b.deepSleepWithFrame(bus, framed.data());
      expectSyncedSleep(framed);

      b.beginFromDeepSleep(bus);
      bus.clear();
      b.displayWindow(bus, framed.data(), nullptr, 8, 10, 16, 20, true);
      const int wa = find(bus, 0x20);
      assert(count(bus, 0x26) == 1 && find(bus, 0x26) > wa && is(bus.writes[find(bus, 0x26)], 0x26, framed));
      assert(is(bus.writes[bus.writes.size() - 3], 0x24, framed));
      assert(is(bus.writes[bus.writes.size() - 2], 0x22, {0x83}) && !b._planesDiffer);
    }

    // deepSleep() without a frame cannot sync: power-down and sleep only.
    {
      Ssd1683Driver b;
      b.beginFromDeepSleep(bus);
      partial(b);
      bus.clear();
      b.deepSleep(bus);
      assert(bus.writes.size() == 3 && is(bus.writes[0], 0x22, {0x83}) && is(bus.writes[2], 0x10, {0x01}));
    }
  }

  // ---- Four-tone grayscale (GrayscaleMode::Absolute) ----------------------
  {
    // The table: 227 waveform bytes, then 0x3F, 0x03, 0x04 x3, 0x2C.
    static_assert(sizeof(lut_ssd1683_gray4) == 233, "233-byte table");
    assert(Bytes(lut_ssd1683_gray4, lut_ssd1683_gray4 + 7) == Bytes({0x01, 0x0A, 0x1B, 0x0F, 0x03, 0x01, 0x01}));
    assert(Bytes(lut_ssd1683_gray4 + 224, lut_ssd1683_gray4 + 233) ==
           Bytes({0x02, 0x00, 0x00, 0x07, 0x17, 0x41, 0xA8, 0x32, 0x30}));

    // Descriptor: Absolute only, planes or strips, one combined activation,
    // no overlap with a B/W waveform.
    Ssd1683Driver g;
    const GrayscaleCapabilities abs = g.grayscaleCapabilities(GrayscaleMode::Absolute);
    assert(abs.supported() && abs.encoding == GrayscaleEncoding::AbsolutePlanes);
    assert(abs.base == GrayscaleBase::Combined && abs.stripUploads && !abs.asyncBase && !abs.stagingWhileBusy);
    assert(!g.grayscaleCapabilities(GrayscaleMode::Overlay).supported());
    assert(!g.grayscaleCapabilities(GrayscaleMode::Direct).supported());
    // A board config without the table, or with the flag off, advertises nothing.
    Ssd1683Config noTable = ssd1683DefaultConfig();
    noTable.grayLut = nullptr;
    Ssd1683Config noFlag = ssd1683DefaultConfig();
    noFlag.absoluteGrayscale = false;
    assert(!Ssd1683Driver(noTable).grayscaleCapabilities(GrayscaleMode::Absolute).supported());
    assert(!Ssd1683Driver(noFlag).grayscaleCapabilities(GrayscaleMode::Absolute).supported());

    const Bytes lsb = pattern(1), msb = pattern(2), shown(15000, 0x3C);

    // From full planes, after a FAST left the rails up and the planes
    // differing: beginGrayscale() powers down (no plane sync) and paints
    // nothing; the planes go to 0x24 / 0x26 as given; then the grey sequence.
    g.begin(bus);
    g.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);  // promoted to FULL
    g.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(g._isScreenOn && g._planesDiffer);
    bus.clear();
    g.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
    assert(bus.writes.size() == 2 && is(bus.writes[0], 0x22, {0x83}) && is(bus.writes[1], 0x20, {}));
    assert(bus.waits == 1 && !g._planesDiffer && g._grayPass);
    bus.clear();
    g.copyGrayscaleLsb(bus, lsb.data());
    g.copyGrayscaleMsb(bus, msb.data());
    assert(find(bus, 0x20) < 0);
    g.displayGray(bus, fb.data(), false, nullptr, true);
    assert(bus.writes.size() == 22);
    expectFullScreenArea(bus, 0);
    assert(is(bus.writes[5], 0x24, lsb));
    expectFullScreenArea(bus, 6);
    assert(is(bus.writes[11], 0x26, msb));
    expectGraySequence(bus, 12);
    assert(bus.waits == 1 && bus.resets == 0);
    assert(!g._isScreenOn && !g._grayPass && g._grayRegisters && g._needsGrayClear && !g._planesDiffer);
    const std::vector<Write> fullPassTail(bus.writes.begin() + 12, bus.writes.end());

    // From strips: each strip in its own RAM window, the same plane bytes and
    // the same grey sequence. Rails already down: beginGrayscale() sends nothing.
    Ssd1683Driver s;
    s.begin(bus);
    s.display(bus, fb.data(), nullptr, RefreshMode::Half, false);
    bus.clear();
    s.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
    assert(bus.writes.empty() && bus.waits == 0);
    for (uint16_t y = 0; y < 300; y += 60) {
      s.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, lsb.data() + y * 50, y, 60);
      s.writeGrayscalePlaneStrip(bus, GrayPlane::Msb, msb.data() + y * 50, y, 60);
    }
    assert(count(bus, 0x24) == 5 && count(bus, 0x26) == 5);
    assert(is(bus.writes[2], 0x45, {0, 0, 59, 0}) && is(bus.writes[4], 0x4F, {0, 0}));
    // The fifth LSB strip (rows 240..299): six writes per strip, two per step.
    assert(is(bus.writes[48], 0x11, {0x03}) && is(bus.writes[49], 0x44, {0, 49}));
    assert(is(bus.writes[50], 0x45, {240, 0, 0x2B, 0x01}) && is(bus.writes[52], 0x4F, {240, 0}));
    assert(is(bus.writes[53], 0x24, Bytes(lsb.begin() + 240 * 50, lsb.end())));
    assert(plane(bus, 0x24) == lsb && plane(bus, 0x26) == msb);
    const size_t uploads = bus.writes.size();
    s.displayGray(bus, fb.data(), false, nullptr, true);
    assert(std::vector<Write>(bus.writes.begin() + uploads, bus.writes.end()).size() == fullPassTail.size());
    for (size_t i = 0; i < fullPassTail.size(); ++i)
      assert(is(bus.writes[uploads + i], fullPassTail[i].command, fullPassTail[i].bytes));

    // No open pass: uploads send nothing, and displayGray() is the PanelDriver
    // fallback, a B/W refresh (here promoted to HALF: grey is on the glass).
    bus.clear();
    s.copyGrayscaleLsb(bus, lsb.data());
    s.writeGrayscalePlaneStrip(bus, GrayPlane::Msb, msb.data(), 0, 10);
    assert(bus.writes.empty());
    s.displayGray(bus, fb.data(), false, nullptr, true);
    assert(count(bus, 0xCF) == 0 && count(bus, 0x32) == 0);
    expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);
    // Out-of-range strips are dropped too.
    s.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
    bus.clear();
    s.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, lsb.data(), 290, 20);
    s.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, nullptr, 0, 10);
    s.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, lsb.data(), 0, 0);
    assert(bus.writes.empty());

    // The next FAST after a grey refresh: SWRESET + init (RAM kept, no RES#),
    // then HALF with both planes written. The one after is a FAST again.
    bus.clear();
    g.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(bus.writes.size() == 20 && bus.resets == 0 && count(bus, 0x12) == 1);
    assert(is(bus.writes[0], 0x12, {}) && is(bus.writes[1], 0x01, {0x2B, 0x01, 0x00}));
    assert(is(bus.writes[2], 0x3C, {0x01}) && is(bus.writes[3], 0x18, {0x80}));
    expectFullScreenArea(bus, 4);
    expectFullScreenArea(bus, 9);
    assert(is(bus.writes[14], 0x24, fb) && is(bus.writes[15], 0x26, fb));
    expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);
    assert(bus.waits == 2 && !g._needsGrayClear && !g._grayRegisters && !g._planesDiffer);
    bus.clear();
    g.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(count(bus, 0x12) == 0 && is(bus.writes[find(bus, 0x20) - 1], 0x22, {0xFC}));

    // A FULL asked for after grey stays FULL (both planes, re-init first).
    auto grayPass = [&](Ssd1683Driver& drv) {
      drv.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
      drv.copyGrayscaleLsb(bus, lsb.data());
      drv.copyGrayscaleMsb(bus, msb.data());
      drv.displayGray(bus, fb.data(), false, nullptr, true);
    };
    grayPass(g);
    bus.clear();
    g.display(bus, fb.data(), nullptr, RefreshMode::Full, false);
    assert(count(bus, 0x12) == 1 && is(bus.writes[14], 0x24, fb) && is(bus.writes[15], 0x26, fb));
    expectTail(bus, {0x40, 0x00}, 0xF7, -1);

    // A window after grey: the whole frame as HALF.
    grayPass(g);
    bus.clear();
    g.displayWindow(bus, framed.data(), nullptr, 8, 10, 16, 20, false);
    assert(count(bus, 0x12) == 1 && count(bus, 0x24) == 1 && is(bus.writes[find(bus, 0x24)], 0x24, framed));
    assert(is(bus.writes[find(bus, 0x26)], 0x26, framed));
    expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);

    // An async B/W paint after grey is promoted the same way.
    grayPass(g);
    bus.clear();
    assert(g.displayStart(bus, fb.data(), nullptr, RefreshMode::Fast, false));
    assert(count(bus, 0x12) == 1 && is(bus.writes[bus.writes.size() - 2], 0x22, {0xD7}));
    g.displayFinish(bus, fb.data());
    assert(!g._planesDiffer);

    // Deep sleep after grey, even with partials before the pass: no plane
    // sync, no power-down (0xCF already powered down), the bare 0x10 01.
    g.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(g._planesDiffer);
    grayPass(g);
    bus.clear();
    g.deepSleepWithFrame(bus, shown.data());
    assert(bus.writes.size() == 1 && is(bus.writes[0], 0x10, {0x01}) && bus.waits == 0);
    // A paint in the same boot: RES# + one init, promoted to FULL (begin's
    // promotion wins over HALF: both clear grey).
    bus.clear();
    g.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(bus.resets == 1 && count(bus, 0x12) == 1);
    expectTail(bus, {0x40, 0x00}, 0xF7, -1);
    assert(!g._needsGrayClear);

    // Next boot (a fresh driver): without requestResync() the first paint is a
    // differential, which leaves grey behind on the board; with it, HALF.
    Ssd1683Driver noHint;
    noHint.beginFromDeepSleep(bus);
    bus.clear();
    noHint.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(is(bus.writes[find(bus, 0x20) - 1], 0x22, {0xFC}));
    Ssd1683Driver hinted;
    hinted.beginFromDeepSleep(bus);
    hinted.requestResync(1);
    bus.clear();
    hinted.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(bus.resets == 1 && count(bus, 0x12) == 1);
    assert(count(bus, 0x24) == 1 && count(bus, 0x26) == 1);
    expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);

    // requestResync() with no grey registers written: HALF, no extra init.
    hinted.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    hinted.requestResync(1);
    bus.clear();
    hinted.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(count(bus, 0x12) == 0);
    expectTail(bus, {0x40, 0x00}, 0xD7, 0x6E);
    // ... and it keeps the plane sync a FAST asked for: FAST (rails up), then
    // requestResync(), then a deep sleep still writes both planes first.
    hinted.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);  // the promoted HALF
    hinted.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
    assert(hinted._planesDiffer && hinted._isScreenOn);
    hinted.requestResync(1);
    bus.clear();
    hinted.deepSleepWithFrame(bus, shown.data());
    assert(bus.writes.size() == 15 && is(bus.writes[5], 0x26, shown) && is(bus.writes[11], 0x24, shown));
    assert(is(bus.writes[12], 0x22, {0x83}) && is(bus.writes[14], 0x10, {0x01}));

    // Driver level: a pass opened and part-uploaded, then a deep sleep. Both
    // planes from the shown frame, no power-down (rails already down); the
    // pass is closed, so the rows it had cannot be activated after the wake.
    // Without a frame there is nothing to sync: the bare 0x10 01.
    {
      Ssd1683Driver c;
      c.begin(bus);
      c.display(bus, fb.data(), nullptr, RefreshMode::Half, false);
      c.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
      c.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, lsb.data(), 0, 150);
      c.writeGrayscalePlaneStrip(bus, GrayPlane::Msb, msb.data(), 0, 150);
      bus.clear();
      c.deepSleepWithFrame(bus, shown.data());
      assert(bus.writes.size() == 13 && is(bus.writes[5], 0x26, shown) && is(bus.writes[11], 0x24, shown));
      assert(is(bus.writes[12], 0x10, {0x01}) && !c._grayPass);
      bus.clear();
      c.writeGrayscalePlaneStrip(bus, GrayPlane::Lsb, lsb.data() + 150 * 50, 150, 150);
      c.displayGray(bus, fb.data(), false, nullptr, true);
      assert(count(bus, 0x24) == 1 && bus.writes[find(bus, 0x24)].bytes.size() == 15000);  // the fallback's frame
      assert(count(bus, 0xCF) == 0);
      c.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
      c.copyGrayscaleLsb(bus, lsb.data());
      bus.clear();
      c.deepSleep(bus);
      assert(bus.writes.size() == 1 && is(bus.writes[0], 0x10, {0x01}));
    }

    // Async grey: the start sends the sequence and does not wait; the finish
    // waits once and sends nothing.
    Ssd1683Driver a;
    a.begin(bus);
    a.display(bus, fb.data(), nullptr, RefreshMode::Half, false);
    a.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
    a.copyGrayscaleLsb(bus, lsb.data());
    a.copyGrayscaleMsb(bus, msb.data());
    bus.clear();
    assert(a.displayGrayStart(bus, fb.data(), false));
    assert(bus.writes.size() == 10 && bus.waits == 0);
    expectGraySequence(bus, 0);
    a.displayFinish(bus, fb.data());
    assert(bus.writes.size() == 10 && bus.waits == 1 && a._needsGrayClear);
    // No open pass: the blocking fallback, nothing deferred.
    bus.clear();
    assert(!a.displayGrayStart(bus, fb.data(), false));
    assert(count(bus, 0xCF) == 0 && bus.waits >= 1);

    // Lazy wake: opening a pass wakes the controller first (RES# + init).
    Ssd1683Driver lazyGray;
    lazyGray.beginFromDeepSleep(bus);
    bus.clear();
    lazyGray.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
    assert(bus.resets == 1 && bus.writes.size() == 9 && is(bus.writes[0], 0x12, {}) && lazyGray._grayPass);
  }

  testFacadeGray();

  // mirrorY sets the TB bit in the scan byte, and the re-init after a grey
  // refresh keeps it. The grey pass itself does not touch 0x01.
  BoardConfig::ACTIVE.orientation.mirrorY = true;
  Ssd1683Driver flipped;
  bus.clear();
  flipped.begin(bus);
  assert(is(bus.writes[1], 0x01, {0x2B, 0x01, 0x01}));
  flipped.display(bus, fb.data(), nullptr, RefreshMode::Half, false);
  flipped.beginGrayscale(bus, fb.data(), GrayscaleMode::Absolute, RefreshMode::Half, false);
  bus.clear();
  flipped.copyGrayscaleLsb(bus, fb.data());
  flipped.copyGrayscaleMsb(bus, fb.data());
  flipped.displayGray(bus, fb.data(), false, nullptr, true);
  assert(count(bus, 0x01) == 0);
  bus.clear();
  flipped.display(bus, fb.data(), nullptr, RefreshMode::Fast, false);
  assert(is(bus.writes[1], 0x01, {0x2B, 0x01, 0x01}));
  BoardConfig::ACTIVE.orientation.mirrorY = false;

  std::puts("ssd1683 host test: ok");
  return 0;
}
