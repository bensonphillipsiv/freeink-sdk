#pragma once

// FreeInk SDK — FreeInkBook font bridges for FreeInkUI (opt-in).
//
// Holds TtfGlyphSource, the DisplayTarget glyph fallback over a FreeInkBook
// TtfFont, and includes FreeInkUIBitmapBookFont.h for BitmapBookFont, so
// either class can be had from here. Like FreeInkUIGfxRenderer.h, this header
// is opt-in: it is only compilable in firmwares that also link FreeInkBook.
// It includes FreeInkUIDisplayTarget.h (and, through it, the panel driver
// where that is on the include path); a reader that needs only BitmapBookFont
// includes FreeInkUIBitmapBookFont.h instead.

#include <render/TtfFont.h>

#include "FreeInkUIBitmapBookFont.h"
#include "FreeInkUIDisplayTarget.h"

namespace freeink {
namespace ui {

// DisplayTarget glyph fallback backed by a FreeInkBook TtfFont: UI chrome
// renders scripts the bitmap font can't pre-bake (Hangul, CJK, Cyrillic…)
// from a TTF on the card, sized per slot. Register with
// target.setGlyphFallback(&source).
class TtfGlyphSource : public RuntimeGlyphSource {
 public:
  void setFont(book::TtfFont* font) { font_ = font; }

  bool glyph(uint32_t codepoint, uint16_t pixelSize, Glyph* out) override {
    if (font_ == nullptr || !font_->hasGlyph(codepoint)) return false;
    const book::GlyphBitmap* g = font_->rasterize(codepoint, pixelSize);
    if (g == nullptr) return false;
    out->coverage = g->pixels;
    out->width = g->width;
    out->height = g->height;
    out->xoff = g->xoff;
    out->yoff = g->yoff;
    out->advance = g->advance;
    return true;
  }

  int16_t advance(uint32_t codepoint, uint16_t pixelSize) override {
    if (font_ == nullptr || !font_->hasGlyph(codepoint)) return 0;
    return font_->advance(codepoint, pixelSize, 0);
  }

 private:
  book::TtfFont* font_ = nullptr;
};

}  // namespace ui
}  // namespace freeink
