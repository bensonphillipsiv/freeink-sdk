#pragma once

// FreeInk SDK — CSS subset for FreeInkBook (Phase 4).
//
// Implements the slice of CSS that reflowable books actually use, resolved
// per element during the streaming parse — there is no style tree. The
// tokenizer is tolerant by design: unknown properties, selectors, at-rules,
// and units are skipped, never fatal.
//
// Supported selectors: element, .class, element.class and `*`, joined by
// the descendant (space) and child (`>`) combinators: `section.note p`,
// `hgroup > *`. A selector that uses anything else anywhere in its chain (#id,
// :pseudo, [attr], the sibling combinators `+` and `~`) is dropped whole, so a
// rule never lands on more elements than its author wrote it for. Matching
// rules apply in specificity order, then in source order; specificity counts
// the classes and the elements of the whole chain, and one class outweighs
// any number of elements. Inline style applies last.
//
// Supported properties: font-size (em/%/px/pt/rem + keywords), font-weight,
// font-style, text-align, text-indent (em/px), margin-left/margin-top/
// margin-bottom (em/px, also via the margin shorthand), display:none.

#include <stdint.h>

#include "BookArena.h"
#include "BookProfile.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"

namespace freeink {
namespace book {

enum class TextAlign : uint8_t { Inherit = 0, Left, Right, Center, Justify };

// One declaration block with per-property "set" sentinels so later rules
// override only what they declare.
struct CssDecl {
  uint16_t sizePct = 0;        // 0 = unset; % of the parent font size
  bool sizeRootRelative = false;  // true = % of reader root size, for rem
  int8_t weightBold = -1;      // -1 unset, 0 normal, 1 bold
  int8_t styleItalic = -1;     // -1 unset, 0 normal, 1 italic
  TextAlign align = TextAlign::Inherit;
  int16_t textIndentPct = -1;  // -1 unset; % of em
  int16_t marginLeftPct = -1;   // -1 unset; % of em, applied as inline/block start margin
  int16_t marginTopPct = -1;   // -1 unset; % of em
  int16_t marginBottomPct = -1;
  int8_t displayNone = -1;     // -1 unset, 1 = display:none
  int8_t underline = -1;       // -1 unset, 0 none, 1 underline
  int8_t vertAlign = -1;       // -1 unset, 0 baseline, 1 super, 2 sub

  // Applies every property `over` declares on top of this one.
  void applyOver(const CssDecl& over);
};

// How a compound of a selector chain relates to the compound on its right.
enum class CssCombinator : uint8_t { Descendant = 0, Child = 1 };

// One compound to the left of a rule's subject: `section.x` in
// `section.x > p`. A chain is stored nearest-the-subject first, contiguous in
// the sheet's compound pool; its leftmost compound has `last` set.
struct CssCompound {
  uint32_t elemHash;         // 0 = any element
  uint32_t classHash;        // 0 = no class requirement
  CssCombinator combinator;  // relation to the compound on its right
  uint8_t last;              // 1 on the chain's leftmost compound
};

constexpr uint16_t kCssNoChain = 0xFFFFu;

struct CssRule {
  uint32_t elemHash;   // 0 = any element
  uint32_t classHash;  // 0 = no class requirement
  CssDecl decl;
  uint16_t chain;      // first compound in the sheet's pool, kCssNoChain for none
};

struct CssStylesheet {
  const CssRule* rules = nullptr;
  uint16_t ruleCount = 0;
  const CssCompound* compounds = nullptr;
  uint16_t compoundCount = 0;
  uint32_t contentHash = 0;  // folds into the layout generation hash
};

// One open element around the element being styled, as the cascade sees it:
// its name and up to kCssAncestorClasses of its classes, hashed.
constexpr uint8_t kCssAncestorClasses = 4;
struct CssAncestor {
  uint32_t elemHash = 0;
  uint32_t classHashes[kCssAncestorClasses] = {};
  uint8_t classCount = 0;
};

// The open elements around the element being styled, outermost first, so
// levels[count - 1] is its parent. A caller that keeps a bounded stack sets
// `complete` false once elements are open deeper than the stack: the levels
// then miss the element's nearest ancestors, a child rule fails and a
// descendant rule is matched against the levels that were kept.
struct CssAncestors {
  const CssAncestor* levels = nullptr;
  uint8_t count = 0;
  bool complete = true;
};

// Hashes an element's name and class attribute (may be nullptr) for use as an
// ancestor level.
CssAncestor cssAncestorFor(const char* elementLocalName, const char* classAttr);

// Accumulates rules from one or more CSS files into a single stylesheet.
// Rules and the builder's working copy live in `arena`.
class CssStylesheetBuilder {
 public:
  bool begin(Arena& arena);

  // Parses one CSS entry from the container. Sheets larger than the internal
  // read cap are skipped (counted, not fatal). Scratch is released on return.
  BookStatus addSheet(BookSource& source, const ZipEntry& entry, Arena& scratch);

  // Parses raw CSS text (for tests or <style> blocks).
  void addText(const char* css, uint32_t len);

  CssStylesheet finish();

  uint16_t skippedSheets() const { return skippedSheets_; }

  // Bounds of one sheet: begin() allocates both arrays whole (28 B a rule,
  // 12 B a compound). A rule or a chain that does not fit is dropped, so a
  // full pool leaves a chained rule unapplied rather than misapplied.
  static constexpr uint16_t kMaxRules = 512;
#if FREEINK_BOOK_PROFILE == FREEINK_BOOK_PROFILE_SMALL
  static constexpr uint16_t kMaxCompounds = 128;
#else
  static constexpr uint16_t kMaxCompounds = 256;
#endif
  static constexpr uint8_t kMaxChain = 8;  // compounds left of the subject

 private:
  void addSelector(const char* sel, const char* end, const CssDecl& decl);

  Arena* arena_ = nullptr;
  CssRule* rules_ = nullptr;
  uint16_t ruleCount_ = 0;
  CssCompound* compounds_ = nullptr;
  uint16_t compoundCount_ = 0;
  uint16_t skippedSheets_ = 0;
  uint32_t contentHash_ = 2166136261u;
};

// Parses an inline style="" attribute value.
CssDecl parseInlineStyle(const char* text);

// Resolves the cascade for one element: the rules whose subject matches
// (element, any of the element's classes) and whose chain, if any, matches
// `ancestors` are applied in specificity then source order, then `inline`
// last. `classAttr` is the raw class attribute (may be nullptr).
CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl,
                   const CssAncestors& ancestors);

// As above with no ancestors: a rule with a chain never matches.
CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl);

}  // namespace book
}  // namespace freeink
