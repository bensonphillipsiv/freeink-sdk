// FreeInkBook — tolerant CSS subset parser and cascade.

#include "css/Css.h"

#include <string.h>

namespace freeink {
namespace book {

namespace {

constexpr uint32_t kMaxSheetBytes = 64 * 1024;

uint32_t fnv1a(const char* s, uint32_t len) {
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < len; ++i) {
    hash ^= static_cast<uint8_t>(s[i]);
    hash *= 16777619u;
  }
  return hash;
}

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool isCommentStart(const char* p, const char* end) { return p + 1 < end && p[0] == '/' && p[1] == '*'; }

// Past the comment starting at `p` (an unclosed one runs to `end`).
const char* skipComment(const char* p, const char* end) {
  p += 2;
  while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
  return p + 2 <= end ? p + 2 : end;
}

// The first comma of [p, end) outside a comment, or nullptr.
const char* findSelectorComma(const char* p, const char* end) {
  while (p < end) {
    if (isCommentStart(p, end)) {
      p = skipComment(p, end);
    } else if (*p == ',') {
      return p;
    } else {
      ++p;
    }
  }
  return nullptr;
}

struct Cursor {
  const char* p;
  const char* end;

  bool done() const { return p >= end; }
  char peek() const { return p < end ? *p : '\0'; }
  void skipSpaceAndComments() {
    for (;;) {
      while (p < end && isSpace(*p)) ++p;
      if (p + 1 < end && p[0] == '/' && p[1] == '*') {
        p += 2;
        while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
        p = p + 2 <= end ? p + 2 : end;
        continue;
      }
      return;
    }
  }
};

// Parses "<number><unit>" into % of em. Returns -1 if unusable.
int32_t lengthToPct(const char* v, uint32_t len, bool* rootRelativeOut = nullptr) {
  if (rootRelativeOut != nullptr) *rootRelativeOut = false;
  // number
  uint32_t i = 0;
  bool neg = false;
  if (i < len && (v[i] == '-' || v[i] == '+')) {
    neg = v[i] == '-';
    ++i;
  }
  int32_t whole = 0;
  int32_t frac = 0;
  int32_t fracDiv = 1;
  bool any = false;
  while (i < len && v[i] >= '0' && v[i] <= '9') {
    whole = whole * 10 + (v[i] - '0');
    ++i;
    any = true;
  }
  if (i < len && v[i] == '.') {
    ++i;
    while (i < len && v[i] >= '0' && v[i] <= '9' && fracDiv < 1000) {
      frac = frac * 10 + (v[i] - '0');
      fracDiv *= 10;
      ++i;
      any = true;
    }
  }
  if (!any) return -1;
  const char* unit = v + i;
  const uint32_t unitLen = len - i;
  int32_t pct;
  if (unitLen == 0 && whole == 0 && frac == 0) {
    pct = 0;  // bare 0
  } else if (unitLen == 2 && strncmp(unit, "em", 2) == 0) {
    pct = whole * 100 + frac * 100 / fracDiv;
  } else if (unitLen == 3 && strncmp(unit, "rem", 3) == 0) {
    pct = whole * 100 + frac * 100 / fracDiv;
    if (rootRelativeOut != nullptr) *rootRelativeOut = true;
  } else if (unitLen == 1 && unit[0] == '%') {
    pct = whole + (fracDiv > 1 ? frac / fracDiv : 0);
  } else if (unitLen == 2 && strncmp(unit, "px", 2) == 0) {
    pct = (whole * 100 + frac * 100 / fracDiv) / 16;  // 16 px nominal em
  } else if (unitLen == 2 && strncmp(unit, "pt", 2) == 0) {
    pct = (whole * 100 + frac * 100 / fracDiv) / 12;  // 12 pt nominal em
  } else {
    return -1;
  }
  if (neg) pct = 0;  // negative indents/margins degrade to 0
  return pct;
}

void applyDeclaration(CssDecl* decl, const char* prop, uint32_t propLen, const char* value,
                      uint32_t valueLen) {
  // Trim value.
  while (valueLen > 0 && isSpace(value[0])) {
    ++value;
    --valueLen;
  }
  while (valueLen > 0 && isSpace(value[valueLen - 1])) --valueLen;
  if (valueLen == 0) return;

  auto propIs = [&](const char* name) {
    return propLen == strlen(name) && strncmp(prop, name, propLen) == 0;
  };
  auto valueIs = [&](const char* name) {
    return valueLen == strlen(name) && strncmp(value, name, valueLen) == 0;
  };

  if (propIs("font-size")) {
    if (valueIs("xx-small")) decl->sizePct = 58;
    else if (valueIs("x-small")) decl->sizePct = 69;
    else if (valueIs("small") || valueIs("smaller")) decl->sizePct = 87;
    else if (valueIs("medium")) decl->sizePct = 100;
    else if (valueIs("large") || valueIs("larger")) decl->sizePct = 120;
    else if (valueIs("x-large")) decl->sizePct = 150;
    else if (valueIs("xx-large")) decl->sizePct = 200;
    else {
      bool rootRelative = false;
      const int32_t pct = lengthToPct(value, valueLen, &rootRelative);
      if (pct > 0) {
        decl->sizePct = static_cast<uint16_t>(pct > 400 ? 400 : pct);
        decl->sizeRootRelative = rootRelative;
      }
    }
  } else if (propIs("font-weight")) {
    if (valueIs("bold") || valueIs("bolder")) decl->weightBold = 1;
    else if (valueIs("normal") || valueIs("lighter")) decl->weightBold = 0;
    else if (value[0] >= '1' && value[0] <= '9') decl->weightBold = value[0] >= '6' ? 1 : 0;
  } else if (propIs("font-style")) {
    if (valueIs("italic") || valueIs("oblique")) decl->styleItalic = 1;
    else if (valueIs("normal")) decl->styleItalic = 0;
  } else if (propIs("text-align")) {
    if (valueIs("left") || valueIs("start")) decl->align = TextAlign::Left;
    else if (valueIs("right") || valueIs("end")) decl->align = TextAlign::Right;
    else if (valueIs("center")) decl->align = TextAlign::Center;
    else if (valueIs("justify")) decl->align = TextAlign::Justify;
  } else if (propIs("text-indent")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->textIndentPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin-left")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->marginLeftPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin-top")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->marginTopPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin-bottom")) {
    const int32_t pct = lengthToPct(value, valueLen);
    if (pct >= 0) decl->marginBottomPct = static_cast<int16_t>(pct > 1000 ? 1000 : pct);
  } else if (propIs("margin")) {
    // Shorthand: top [right [bottom [left]]] — we take top and bottom.
    const char* parts[4] = {nullptr, nullptr, nullptr, nullptr};
    uint32_t partLens[4] = {0, 0, 0, 0};
    uint32_t count = 0;
    uint32_t i = 0;
    while (i < valueLen && count < 4) {
      while (i < valueLen && isSpace(value[i])) ++i;
      const uint32_t start = i;
      while (i < valueLen && !isSpace(value[i])) ++i;
      if (i > start) {
        parts[count] = value + start;
        partLens[count] = i - start;
        ++count;
      }
    }
    if (count > 0) {
      const int32_t top = lengthToPct(parts[0], partLens[0]);
      const uint32_t bottomIdx = count >= 3 ? 2 : 0;
      const int32_t bottom = lengthToPct(parts[bottomIdx], partLens[bottomIdx]);
      const uint32_t leftIdx = count >= 4 ? 3 : (count >= 2 ? 1 : 0);
      const int32_t left = lengthToPct(parts[leftIdx], partLens[leftIdx]);
      if (top >= 0) decl->marginTopPct = static_cast<int16_t>(top > 1000 ? 1000 : top);
      if (bottom >= 0) decl->marginBottomPct = static_cast<int16_t>(bottom > 1000 ? 1000 : bottom);
      if (left >= 0) decl->marginLeftPct = static_cast<int16_t>(left > 1000 ? 1000 : left);
    }
  } else if (propIs("display")) {
    if (valueIs("none")) decl->displayNone = 1;
  } else if (propIs("text-decoration") || propIs("text-decoration-line")) {
    if (valueIs("underline")) decl->underline = 1;
    else if (valueIs("none")) decl->underline = 0;
  } else if (propIs("vertical-align")) {
    if (valueIs("super")) decl->vertAlign = 1;
    else if (valueIs("sub")) decl->vertAlign = 2;
    else if (valueIs("baseline")) decl->vertAlign = 0;
  }
}

// Parses the inside of a declaration block into `decl`.
void parseDeclarations(const char* text, uint32_t len, CssDecl* decl) {
  uint32_t i = 0;
  while (i < len) {
    // property
    while (i < len && (isSpace(text[i]) || text[i] == ';')) ++i;
    const uint32_t propStart = i;
    while (i < len && text[i] != ':' && text[i] != ';' && text[i] != '}') ++i;
    if (i >= len || text[i] != ':') {
      while (i < len && text[i] != ';') ++i;
      continue;
    }
    uint32_t propEnd = i;
    while (propEnd > propStart && isSpace(text[propEnd - 1])) --propEnd;
    ++i;  // ':'
    const uint32_t valueStart = i;
    while (i < len && text[i] != ';') ++i;
    applyDeclaration(decl, text + propStart, propEnd - propStart, text + valueStart,
                     i - valueStart);
  }
}

// Parses one simple selector token ("p", ".note", "p.note", "*"). Returns
// false if it uses anything unsupported (#id, :pseudo, [attr], …).
bool parseSimpleSelector(const char* sel, uint32_t len, uint32_t* elemHash,
                         uint32_t* classHash) {
  *elemHash = 0;
  *classHash = 0;
  uint32_t i = 0;
  if (len > 0 && sel[0] == '*') {
    i = 1;  // the universal selector: any element, "*.note" as ".note"
  } else {
    while (i < len && sel[i] != '.' && sel[i] != '#' && sel[i] != ':' && sel[i] != '[') ++i;
    if (i > 0) *elemHash = fnv1a(sel, i);
  }
  if (i < len && sel[i] == '.') {
    ++i;
    const uint32_t clsStart = i;
    while (i < len && sel[i] != '.' && sel[i] != '#' && sel[i] != ':' && sel[i] != '[') ++i;
    if (i == clsStart) return false;
    *classHash = fnv1a(sel + clsStart, i - clsStart);
  }
  return i == len;  // anything left over is unsupported
}

}  // namespace

void CssDecl::applyOver(const CssDecl& over) {
  if (over.sizePct != 0) {
    sizePct = over.sizePct;
    sizeRootRelative = over.sizeRootRelative;
  }
  if (over.weightBold >= 0) weightBold = over.weightBold;
  if (over.styleItalic >= 0) styleItalic = over.styleItalic;
  if (over.align != TextAlign::Inherit) align = over.align;
  if (over.textIndentPct >= 0) textIndentPct = over.textIndentPct;
  if (over.marginLeftPct >= 0) marginLeftPct = over.marginLeftPct;
  if (over.marginTopPct >= 0) marginTopPct = over.marginTopPct;
  if (over.marginBottomPct >= 0) marginBottomPct = over.marginBottomPct;
  if (over.displayNone >= 0) displayNone = over.displayNone;
  if (over.underline >= 0) underline = over.underline;
  if (over.vertAlign >= 0) vertAlign = over.vertAlign;
}

bool CssStylesheetBuilder::begin(Arena& arena) {
  arena_ = &arena;
  rules_ = arena.allocArray<CssRule>(kMaxRules);
  compounds_ = arena.allocArray<CssCompound>(kMaxCompounds);
  ruleCount_ = 0;
  compoundCount_ = 0;
  skippedSheets_ = 0;
  contentHash_ = 2166136261u;
  if (compounds_ == nullptr) rules_ = nullptr;  // stay inert as a whole
  return rules_ != nullptr;
}

// Adds one selector of a comma list, [sel, end). The selector is split into
// compounds joined by combinators; the rightmost is the rule's subject and
// the rest go to the compound pool, nearest the subject first. Comments count
// as whitespace. A selector with a compound parseSimpleSelector() refuses, a
// sibling combinator, or a chain past kMaxChain is dropped whole.
void CssStylesheetBuilder::addSelector(const char* sel, const char* end, const CssDecl& decl) {
  struct Part {
    uint32_t elemHash;
    uint32_t classHash;
    CssCombinator combinator;  // relation to the next part on the right
  };
  Part parts[kMaxChain + 1];
  uint8_t count = 0;
  bool pendingChild = false;
  const char* p = sel;
  for (;;) {
    while (p < end && (isSpace(*p) || *p == '>' || *p == '+' || *p == '~' || isCommentStart(p, end))) {
      if (isCommentStart(p, end)) {
        p = skipComment(p, end);
        continue;
      }
      if (*p == '+' || *p == '~') return;  // sibling combinators are not supported
      if (*p == '>') {
        if (pendingChild || count == 0) return;  // "> >" or a leading '>'
        pendingChild = true;
      }
      ++p;
    }
    if (p >= end) break;
    const char* tokStart = p;
    while (p < end && !isSpace(*p) && *p != '>' && *p != '+' && *p != '~' && !isCommentStart(p, end)) {
      ++p;
    }
    if (count == kMaxChain + 1) return;
    Part& part = parts[count];
    if (!parseSimpleSelector(tokStart, static_cast<uint32_t>(p - tokStart), &part.elemHash,
                             &part.classHash)) {
      return;
    }
    if (count > 0) {
      parts[count - 1].combinator = pendingChild ? CssCombinator::Child : CssCombinator::Descendant;
    }
    pendingChild = false;
    ++count;
  }
  if (count == 0 || pendingChild) return;  // empty, or a trailing '>'
  if (ruleCount_ >= kMaxRules) return;

  uint16_t chain = kCssNoChain;
  const uint8_t ancestors = static_cast<uint8_t>(count - 1);
  if (ancestors > 0) {
    if (compoundCount_ + ancestors > kMaxCompounds) return;
    chain = compoundCount_;
    for (int i = ancestors - 1; i >= 0; --i) {
      CssCompound& c = compounds_[compoundCount_++];
      memset(&c, 0, sizeof(c));  // padding too: a stored sheet is byte-for-byte reproducible
      c.elemHash = parts[i].elemHash;
      c.classHash = parts[i].classHash;
      c.combinator = parts[i].combinator;
      c.last = i == 0 ? 1 : 0;
    }
  }
  const Part& subject = parts[count - 1];
  rules_[ruleCount_++] = CssRule{subject.elemHash, subject.classHash, decl, chain};
}

void CssStylesheetBuilder::addText(const char* css, uint32_t len) {
  if (rules_ == nullptr) return;  // begin() failed — stay inert
  for (uint32_t i = 0; i < len; ++i) {
    contentHash_ ^= static_cast<uint8_t>(css[i]);
    contentHash_ *= 16777619u;
  }

  Cursor cur{css, css + len};
  for (;;) {
    cur.skipSpaceAndComments();
    if (cur.done()) return;

    // Skip at-rules wholesale (@media blocks: skip the nested braces).
    if (cur.peek() == '@') {
      int depth = 0;
      bool sawBrace = false;
      while (!cur.done()) {
        const char c = *cur.p++;
        if (c == '{') {
          ++depth;
          sawBrace = true;
        } else if (c == '}') {
          if (--depth <= 0) break;
        } else if (c == ';' && !sawBrace) {
          break;
        }
      }
      continue;
    }

    // Selector list up to '{'.
    const char* selStart = cur.p;
    while (!cur.done() && cur.peek() != '{') ++cur.p;
    if (cur.done()) return;
    const char* selEnd = cur.p;
    ++cur.p;  // '{'
    const char* declStart = cur.p;
    while (!cur.done() && cur.peek() != '}') ++cur.p;
    const char* declEnd = cur.p;
    if (!cur.done()) ++cur.p;  // '}'

    CssDecl decl;
    parseDeclarations(declStart, static_cast<uint32_t>(declEnd - declStart), &decl);

    // One rule per selector in the comma list.
    const char* s = selStart;
    while (s < selEnd) {
      const char* comma = findSelectorComma(s, selEnd);
      const char* end = comma != nullptr ? comma : selEnd;
      addSelector(s, end, decl);
      s = comma != nullptr ? comma + 1 : selEnd;
    }
  }
}

BookStatus CssStylesheetBuilder::addSheet(BookSource& source, const ZipEntry& entry,
                                          Arena& scratch) {
  if (entry.uncompressedSize > kMaxSheetBytes) {
    ++skippedSheets_;
    return BookStatus::Ok;
  }
  const size_t marked = scratch.mark();
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) {
    scratch.release(marked);
    return status;
  }
  char* buf = static_cast<char*>(scratch.alloc(entry.uncompressedSize + 1, 1));
  if (buf == nullptr) {
    scratch.release(marked);
    return BookStatus::OutOfMemory;
  }
  uint32_t total = 0;
  while (total < entry.uncompressedSize) {
    const int32_t n = reader.read(buf + total, entry.uncompressedSize - total);
    if (n < 0) {
      scratch.release(marked);
      return BookStatus::IoError;
    }
    if (n == 0) break;
    total += static_cast<uint32_t>(n);
  }
  addText(buf, total);
  scratch.release(marked);
  return BookStatus::Ok;
}

CssStylesheet CssStylesheetBuilder::finish() {
  CssStylesheet sheet;
  sheet.rules = rules_;
  sheet.ruleCount = ruleCount_;
  sheet.compounds = compounds_;
  sheet.compoundCount = compoundCount_;
  sheet.contentHash = contentHash_;
  return sheet;
}

CssDecl parseInlineStyle(const char* text) {
  CssDecl decl;
  if (text != nullptr) parseDeclarations(text, static_cast<uint32_t>(strlen(text)), &decl);
  return decl;
}

CssAncestor cssAncestorFor(const char* elementLocalName, const char* classAttr) {
  CssAncestor out;
  if (elementLocalName != nullptr) {
    out.elemHash = fnv1a(elementLocalName, static_cast<uint32_t>(strlen(elementLocalName)));
  }
  if (classAttr != nullptr) {
    const char* p = classAttr;
    while (*p != '\0' && out.classCount < kCssAncestorClasses) {
      while (*p != '\0' && isSpace(*p)) ++p;
      const char* start = p;
      while (*p != '\0' && !isSpace(*p)) ++p;
      if (p > start) {
        out.classHashes[out.classCount++] = fnv1a(start, static_cast<uint32_t>(p - start));
      }
    }
  }
  return out;
}

namespace {

bool compoundMatches(const CssCompound& c, const CssAncestor& level) {
  if (c.elemHash != 0 && c.elemHash != level.elemHash) return false;
  if (c.classHash == 0) return true;
  for (uint8_t k = 0; k < level.classCount; ++k) {
    if (level.classHashes[k] == c.classHash) return true;
  }
  return false;
}

enum class ChainResult : uint8_t {
  Matched,
  Failed,          // not at this position; a candidate further out may match
  OutOfAncestors,  // a compound ran out of levels: no candidate further out can match
};

// Matches the chain from compound `c` leftwards, where the element on the
// compound's right sits at `right` (ancestors.count for the subject itself,
// else an index into ancestors.levels). A descendant combinator tries each
// matching level outwards, so a later child combinator that fails sends the
// search back to the next candidate. Once a compound to the left has run out
// of levels, a candidate further out leaves it fewer still, so the search
// stops there: the cost stays linear in the levels for every chain.
ChainResult chainMatches(const CssStylesheet& sheet, uint16_t c, const CssAncestors& ancestors,
                         int right) {
  if (c >= sheet.compoundCount) return ChainResult::OutOfAncestors;
  const CssCompound& compound = sheet.compounds[c];
  const bool rightIsSubject = right == ancestors.count;
  const uint16_t next = static_cast<uint16_t>(c + 1);
  if (compound.combinator == CssCombinator::Child) {
    if (rightIsSubject && !ancestors.complete) return ChainResult::Failed;  // the parent was not kept
    const int at = right - 1;
    if (at < 0) return ChainResult::OutOfAncestors;
    if (!compoundMatches(compound, ancestors.levels[at])) return ChainResult::Failed;
    return compound.last != 0 ? ChainResult::Matched : chainMatches(sheet, next, ancestors, at);
  }
  for (int at = right - 1; at >= 0; --at) {
    if (!compoundMatches(compound, ancestors.levels[at])) continue;
    if (compound.last != 0) return ChainResult::Matched;
    const ChainResult rest = chainMatches(sheet, next, ancestors, at);
    if (rest != ChainResult::Failed) return rest;
  }
  return ChainResult::OutOfAncestors;
}

// Classes weigh more than any number of elements; a chain holds at most
// kMaxChain + 1 compounds, so elements never reach the class field.
uint16_t specificityOf(const CssStylesheet& sheet, const CssRule& rule) {
  uint16_t classes = rule.classHash != 0 ? 1 : 0;
  uint16_t elements = rule.elemHash != 0 ? 1 : 0;
  if (rule.chain != kCssNoChain) {
    for (uint16_t c = rule.chain; c < sheet.compoundCount; ++c) {
      const CssCompound& compound = sheet.compounds[c];
      if (compound.classHash != 0) ++classes;
      if (compound.elemHash != 0) ++elements;
      if (compound.last != 0) break;
    }
  }
  return static_cast<uint16_t>(classes * 16 + elements);
}

}  // namespace

CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl) {
  return cascadeFor(sheet, elementLocalName, classAttr, inlineDecl, CssAncestors{});
}

CssDecl cascadeFor(const CssStylesheet& sheet, const char* elementLocalName,
                   const char* classAttr, const CssDecl* inlineDecl,
                   const CssAncestors& ancestors) {
  const uint32_t elemHash =
      elementLocalName != nullptr
          ? fnv1a(elementLocalName, static_cast<uint32_t>(strlen(elementLocalName)))
          : 0;

  // Hash each class token once (books rarely use more than a few).
  uint32_t classHashes[8];
  uint32_t classCount = 0;
  if (classAttr != nullptr) {
    const char* p = classAttr;
    while (*p != '\0' && classCount < 8) {
      while (*p != '\0' && isSpace(*p)) ++p;
      const char* start = p;
      while (*p != '\0' && !isSpace(*p)) ++p;
      if (p > start) classHashes[classCount++] = fnv1a(start, static_cast<uint32_t>(p - start));
    }
  }

  auto subjectMatches = [&](const CssRule& rule) {
    if (rule.elemHash != 0 && rule.elemHash != elemHash) return false;
    if (rule.classHash != 0) {
      for (uint32_t c = 0; c < classCount; ++c) {
        if (classHashes[c] == rule.classHash) return true;
      }
      return false;
    }
    // `*` matches as the subject of a chain; alone it is the empty selector.
    return rule.elemHash != 0 || rule.chain != kCssNoChain;
  };

  // Match every rule once, then apply the matches by ascending specificity,
  // each level in source order.
  constexpr uint16_t kMaxRules = CssStylesheetBuilder::kMaxRules;
  const uint16_t ruleCount = sheet.ruleCount < kMaxRules ? sheet.ruleCount : kMaxRules;
  uint32_t matched[(kMaxRules + 31) / 32] = {};
  bool any = false;
  for (uint16_t r = 0; r < ruleCount; ++r) {
    const CssRule& rule = sheet.rules[r];
    if (!subjectMatches(rule)) continue;
    if (rule.chain != kCssNoChain &&
        chainMatches(sheet, rule.chain, ancestors, static_cast<int>(ancestors.count)) !=
            ChainResult::Matched) {
      continue;
    }
    matched[r / 32] |= 1u << (r % 32);
    any = true;
  }

  CssDecl out;
  uint32_t level = 0;  // the specificity applied in this pass
  while (any) {
    uint32_t next = 0xFFFFFFFFu;
    for (uint16_t r = 0; r < ruleCount; ++r) {
      if ((matched[r / 32] & (1u << (r % 32))) == 0) continue;
      const uint32_t spec = specificityOf(sheet, sheet.rules[r]);
      if (spec == level) {
        out.applyOver(sheet.rules[r].decl);
      } else if (spec > level && spec < next) {
        next = spec;
      }
    }
    if (next == 0xFFFFFFFFu) break;
    level = next;
  }
  if (inlineDecl != nullptr) out.applyOver(*inlineDecl);
  return out;
}

}  // namespace book
}  // namespace freeink
