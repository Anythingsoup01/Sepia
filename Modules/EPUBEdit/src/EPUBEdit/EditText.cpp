#include "EPUBEdit/Dom.h"
#include "EPUBEdit/EditBook.h"

#include <libxml/tree.h>

#include <algorithm>
#include <functional>
#include <set>

namespace EPUBEdit {

using namespace EPUB;
using DocumentCore::ParagraphKind;

static bool IsTextPiece(const TextPiece &piece) { return Dom::IsText(piece.Node); }

static bool InTableCell(const xmlNode *e) {
  for (; e && !Dom::Is(e, "body"); e = e->parent)
    if (Dom::Is(e, "td") || Dom::Is(e, "th") || Dom::Is(e, "tr") || Dom::Is(e, "caption"))
      return true;
  return false;
}

static bool IsHeadingTag(const xmlNode *e) {
  const std::string n = Dom::Name(e);
  return n.size() == 2 && (n[0] == 'h' || n[0] == 'H') && n[1] >= '1' && n[1] <= '6';
}

// The piece's text, and where each byte of it is in its node.
static std::vector<size_t> MapPiece(const Block &block, const TextPiece &piece) {
  const std::string text = block.Text.substr(piece.Start, piece.End - piece.Start);
  std::vector<size_t> map = Dom::MapText(Dom::Content(piece.Node), text);
  if (map.empty()) {
    // Its case was changed by the style: the text as shown takes its place.
    Dom::SetContent(piece.Node, text);
    map.resize(text.size() + 1);
    for (size_t i = 0; i < map.size(); ++i)
      map[i] = i;
  }
  return map;
}

void EditBook::Normalize(Block &block) {
  BlockSource &from = block.From;
  if (from.Whole || !from.Element || !from.First || block.Kind != BlockKind::Text)
    return;
  xmlNode *p = Dom::NewElement(from.Element->doc, from.Element, "p");
  Dom::InsertBefore(p, from.First);
  for (xmlNode *cur = from.First; cur;) {
    xmlNode *next = cur->next;
    Dom::Append(cur, p);
    if (cur == from.Last)
      break;
    cur = next;
  }
  from = {p, nullptr, nullptr, true};
}

bool EditBook::PointAt(Block &block, uint32_t &offset, DomPoint &out) {
  if (block.Kind != BlockKind::Text || !block.From.Element)
    return false;
  const uint32_t size = static_cast<uint32_t>(block.Text.size());
  offset = std::clamp<uint32_t>(offset, block.Lead, size + block.Trailing);
  const std::vector<TextPiece> &pieces = block.Pieces;
  // After the space at the end: the end of the last text there is.
  if (offset > size) {
    for (auto it = pieces.rbegin(); it != pieces.rend(); ++it)
      if (IsTextPiece(*it)) {
        out = {it->Node, Dom::Content(it->Node).size()};
        return true;
      }
    offset = size;
  }
  // In text that comes before the place, if there is any (typing carries on
  // in its style), or else text that starts there.
  for (int pass = 0; pass < 2; ++pass)
    for (const TextPiece &piece : pieces) {
      if (!IsTextPiece(piece))
        continue;
      const bool in = pass == 0 ? piece.Start < offset && offset <= piece.End
                                : piece.Start == offset;
      if (!in)
        continue;
      const std::vector<size_t> map = MapPiece(block, piece);
      out = {piece.Node, map[offset - piece.Start]};
      return true;
    }
  xmlDoc *doc = block.From.Element->doc;
  // In a gap made up here: the end of the text before, or the start of the
  // text after.
  const TextPiece *before = nullptr, *after = nullptr;
  for (const TextPiece &piece : pieces) {
    if (!IsTextPiece(piece))
      continue;
    if (piece.End <= offset)
      before = &piece;
    else if (!after && piece.Start >= offset)
      after = &piece;
  }
  const bool inGap = std::any_of(pieces.begin(), pieces.end(), [&](const TextPiece &p) {
    return !p.Node && p.Start < offset && offset < p.End;
  });
  if (inGap && (before || after)) {
    const TextPiece &piece = before ? *before : *after;
    offset = before ? piece.End : piece.Start;
    const std::vector<size_t> map = MapPiece(block, piece);
    out = {piece.Node, map[offset - piece.Start]};
    return true;
  }
  // Beside a line break.
  for (const TextPiece &piece : pieces)
    if (piece.Node && Dom::Is(piece.Node, "br") &&
        (piece.End == offset || piece.Start == offset)) {
      xmlNode *text = Dom::NewText(doc, "");
      if (piece.End == offset)
        Dom::InsertAfter(text, piece.Node);
      else
        Dom::InsertBefore(text, piece.Node);
      out = {text, 0};
      return true;
    }
  // An empty paragraph: at its start.
  Normalize(block);
  xmlNode *text = Dom::NewText(doc, "");
  Dom::Prepend(text, block.From.Element);
  out = {text, 0};
  return true;
}

void EditBook::DeleteInBlock(Block &block, uint32_t from, uint32_t to,
                             std::vector<xmlNode *> &freed) {
  if (block.Kind != BlockKind::Text)
    return;
  const uint32_t size = static_cast<uint32_t>(block.Text.size());
  // The space at the end, if that's in it: white space at the end of the
  // last text.
  if (to > size && block.Trailing)
    for (auto it = block.Pieces.rbegin(); it != block.Pieces.rend(); ++it)
      if (IsTextPiece(*it)) {
        const std::vector<size_t> map = MapPiece(block, *it);
        std::string content = Dom::Content(it->Node);
        content.erase(std::min(map.back(), content.size()));
        Dom::SetContent(it->Node, content);
        break;
      }
  from = std::clamp(from, block.Lead, size);
  to = std::clamp(to, block.Lead, size);
  if (from >= to)
    return;
  for (const TextPiece &piece : block.Pieces) {
    if (piece.End <= from || piece.Start >= to || !piece.Node)
      continue;
    if (IsTextPiece(piece)) {
      const std::vector<size_t> map = MapPiece(block, piece);
      const size_t s = std::max(from, piece.Start) - piece.Start;
      const size_t e = std::min(to, piece.End) - piece.Start;
      std::string content = Dom::Content(piece.Node);
      content.erase(map[s], map[e] - map[s]);
      Dom::SetContent(piece.Node, content);
    } else if (Dom::Is(piece.Node, "br")) {
      Dom::Unlink(piece.Node);
      freed.push_back(piece.Node);
    }
  }
}

void EditBook::RemoveBlock(Block &block, std::vector<xmlNode *> &freed) {
  BlockSource &from = block.From;
  if (!from.Element)
    return;
  if (from.Whole) {
    xmlNode *parent = from.Element->parent;
    Dom::Unlink(from.Element);
    freed.push_back(from.Element);
    Dom::RemoveEmptyAncestors(parent, nullptr);
  } else if (from.First) {
    for (xmlNode *cur = from.First; cur;) {
      xmlNode *next = cur->next;
      const bool last = cur == from.Last;
      Dom::Unlink(cur);
      freed.push_back(cur);
      if (last)
        break;
      cur = next;
    }
  }
  from = {};
  block.Pieces.clear();
}

void EditBook::JoinBlocks(Block &a, Block &b, std::vector<xmlNode *> &freed,
                          const std::string &between) {
  Normalize(a);
  Normalize(b);
  if (!a.From.Element || !b.From.Element || a.From.Element == b.From.Element)
    return;
  // A blank line's <br/> (or one left at the end) goes: the text after
  // takes its place.
  for (xmlNode *last = a.From.Element->last; last;) {
    xmlNode *prev = last->prev;
    const bool space = Dom::IsText(last) &&
                       Dom::Content(last).find_first_not_of(" \t\r\n\f") == std::string::npos;
    if (Dom::Is(last, "br")) {
      Dom::Unlink(last);
      freed.push_back(last);
    } else if (!space) {
      break;
    }
    last = prev;
  }
  if (!between.empty())
    Dom::Append(Dom::NewText(a.From.Element->doc, between), a.From.Element);
  Dom::MoveChildren(b.From.Element, a.From.Element);
  xmlNode *parent = b.From.Element->parent;
  Dom::Unlink(b.From.Element);
  freed.push_back(b.From.Element);
  Dom::RemoveEmptyAncestors(parent, nullptr);
  b.From = {};
  b.Pieces.clear();
}

void EditBook::KeepBlankLine(xmlNode *element) {
  if (!element || element->type != XML_ELEMENT_NODE)
    return;
  const std::string text = Dom::Content(element);
  if (text.find_first_not_of(" \t\r\n\f") != std::string::npos)
    return;
  std::vector<xmlNode *> all;
  Dom::Elements(element, all);
  for (xmlNode *e : all)
    if (Dom::Is(e, "br") || Dom::Is(e, "img") || Dom::Is(e, "svg") ||
        Dom::Is(e, "image"))
      return;
  Dom::Append(Dom::NewElement(element->doc, element, "br"), element);
}

xmlNode *EditBook::SplitBlock(Block &block, uint32_t offset) {
  Normalize(block);
  DomPoint point;
  if (!PointAt(block, offset, point))
    return nullptr;
  xmlNode *element = block.From.Element;
  xmlNode *second = Dom::SplitText(point.Text, point.Offset);
  xmlNode *half = Dom::SplitElement(element, second);
  // A heading broken at its end goes on with ordinary text.
  if (IsHeadingTag(element) && !Dom::HasContent(half)) {
    xmlNodeSetName(half, reinterpret_cast<const xmlChar *>("p"));
    Dom::RemoveAttribute(half, "class");
  }
  KeepBlankLine(element);
  KeepBlankLine(half);
  return half;
}

void EditBook::DeleteRange(Spot from, Spot to) {
  std::vector<xmlNode *> freed;
  auto &chapters = m_Chapters;
  auto docOf = [&](uint32_t c) { return ChapterDoc(c) != nullptr; };
  if (from.Chapter == to.Chapter) {
    auto &blocks = chapters[from.Chapter].Blocks;
    if (from.Block == to.Block) {
      DeleteInBlock(blocks[from.Block], from.Offset, to.Offset, freed);
    } else {
      Block &a = blocks[from.Block], &b = blocks[to.Block];
      for (uint32_t k = from.Block + 1; k < to.Block; ++k)
        RemoveBlock(blocks[k], freed);
      const bool aText = a.Kind == BlockKind::Text, bText = b.Kind == BlockKind::Text;
      if (aText)
        DeleteInBlock(a, from.Offset, static_cast<uint32_t>(a.Text.size()), freed);
      else
        RemoveBlock(a, freed);
      if (bText)
        DeleteInBlock(b, b.Lead, to.Offset, freed);
      else
        RemoveBlock(b, freed);
      if (aText && bText)
        JoinBlocks(a, b, freed);
    }
  } else {
    // Across chapters: what's between goes, but each keeps its file.
    for (uint32_t c = from.Chapter; c <= to.Chapter; ++c) {
      if (!docOf(c))
        continue;
      auto &blocks = chapters[c].Blocks;
      const uint32_t first = c == from.Chapter ? from.Block : 0;
      const uint32_t last = c == to.Chapter ? to.Block
                                            : static_cast<uint32_t>(blocks.size());
      for (uint32_t k = first; k < last && k < blocks.size(); ++k) {
        Block &block = blocks[k];
        if (c == from.Chapter && k == from.Block && block.Kind == BlockKind::Text)
          DeleteInBlock(block, from.Offset, static_cast<uint32_t>(block.Text.size()),
                        freed);
        else
          RemoveBlock(block, freed);
      }
      if (c == to.Chapter && to.Block < blocks.size()) {
        Block &block = blocks[to.Block];
        if (block.Kind == BlockKind::Text)
          DeleteInBlock(block, block.Lead, to.Offset, freed);
      }
    }
  }
  for (xmlNode *n : freed)
    xmlFreeNode(n);
}

// Characters that can't be in XML text, and carriage returns, out.
static std::string CleanText(const std::string &text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 && c != '\n' && c != '\t')
      continue;
    out += c == '\t' ? ' ' : c;
  }
  return out;
}

bool EditBook::Replace(TextPosition fromPosition, TextPosition toPosition,
                       const std::string &rawText, bool typing, TextPosition &caret,
                       bool &newStep, std::string &error) {
  newStep = false;
  if (ParagraphCount() == 0) {
    error = "There's no text in this book to change";
    return false;
  }
  if (toPosition < fromPosition)
    std::swap(fromPosition, toPosition);
  Spot a = ToSpot(fromPosition), b = ToSpot(toPosition);
  a.Offset = std::max(a.Offset, m_Chapters[a.Chapter].Blocks[a.Block].Lead);
  b.Offset = std::max(b.Offset, m_Chapters[b.Chapter].Blocks[b.Block].Lead);
  const std::string text = CleanText(rawText);
  if (a == b && text.empty()) {
    caret = ToPosition(a);
    return true;
  }
  // From the end of one chapter to the start of the next, with nothing
  // between: the two become one.
  if (text.empty() && b.Chapter == a.Chapter + 1 && b.Block == 0 &&
      b.Offset == m_Chapters[b.Chapter].Blocks[0].Lead &&
      a.Block + 1 == m_Chapters[a.Chapter].Blocks.size() &&
      a.Offset >= m_Chapters[a.Chapter].Blocks[a.Block].Text.size()) {
    Begin(false, newStep);
    if (!JoinChapters(a.Chapter, error)) {
      Abandon(newStep);
      newStep = false;
      return false;
    }
    Commit(newStep);
    caret = ToPosition(a);
    return true;
  }
  if (!ChapterDoc(a.Chapter)) {
    error = "This part of the book is a picture, which can't be typed in";
    return false;
  }

  Begin(typing, newStep);
  for (uint32_t c = a.Chapter; c <= b.Chapter; ++c)
    if (ChapterDoc(c))
      Touch(m_Book.Spine()[c].Path);
  const uint32_t chapter = a.Chapter;
  if (!(a == b)) {
    // The paragraph the deletion starts in, if it's left empty, stays as a
    // blank line.
    xmlNode *first = m_Chapters[a.Chapter].Blocks[a.Block].Kind == BlockKind::Text
                         ? m_Chapters[a.Chapter].Blocks[a.Block].From.Element
                         : nullptr;
    const bool whole = first && m_Chapters[a.Chapter].Blocks[a.Block].From.Whole;
    DeleteRange(a, b);
    if (whole && text.empty() && first->parent)
      KeepBlankLine(first);
    // Read again: what was deleted is gone from it.
    for (uint32_t c = a.Chapter; c <= b.Chapter; ++c)
      if (ChapterDoc(c))
        m_Chapters[c] = ReadChapterNow(c);
  }

  auto &blocks = m_Chapters[chapter].Blocks;
  Spot at = a;
  if (blocks.empty()) {
    at = {chapter, 0, 0};
  } else if (at.Block >= blocks.size()) {
    at.Block = static_cast<uint32_t>(blocks.size()) - 1;
    at.Offset = static_cast<uint32_t>(blocks[at.Block].Text.size());
  } else if (blocks[at.Block].Kind != BlockKind::Text && a.Offset > 0) {
    at.Offset = 0;
  }

  if (!text.empty()) {
    std::vector<std::string> lines;
    size_t start = 0;
    for (size_t nl; (nl = text.find('\n', start)) != std::string::npos; start = nl + 1)
      lines.push_back(text.substr(start, nl - start));
    lines.push_back(text.substr(start));
    xmlDoc *doc = ChapterDoc(chapter);
    if (blocks.empty() || blocks[at.Block].Kind != BlockKind::Text) {
      // Before a picture, or in a chapter with nothing in it: paragraphs of
      // their own.
      xmlNode *before = blocks.empty() ? nullptr : blocks[at.Block].From.Element;
      xmlNode *body = Dom::Body(doc);
      for (const std::string &line : lines) {
        xmlNode *p = Dom::NewElement(doc, before ? before->parent : body, "p");
        Dom::Append(Dom::NewText(doc, line), p);
        if (before)
          Dom::InsertBefore(p, before);
        else
          Dom::Append(p, body);
      }
      m_Chapters[chapter] = ReadChapterNow(chapter);
      at.Block += static_cast<uint32_t>(lines.size()) - 1;
      at.Offset = static_cast<uint32_t>(lines.back().size());
    } else {
      Block &block = blocks[at.Block];
      // In a table, Enter starts a line in the cell rather than a row.
      const bool table = lines.size() > 1 && block.From.Element &&
                         InTableCell(block.From.Element);
      if (lines.size() > 1 && !table)
        Normalize(block);
      DomPoint point;
      if (!PointAt(block, at.Offset, point)) {
        Abandon(newStep);
        newStep = false;
        error = "The text couldn't be put there";
        return false;
      }
      std::string content = Dom::Content(point.Text);
      if (table) {
        // Lines joined by line breaks, in the cell.
        content.insert(point.Offset, lines.front());
        Dom::SetContent(point.Text, content);
        xmlNode *rest = Dom::SplitText(point.Text, point.Offset + lines.front().size());
        for (size_t i = 1; i < lines.size(); ++i) {
          Dom::InsertBefore(Dom::NewElement(doc, rest->parent, "br"), rest);
          if (i + 1 < lines.size())
            Dom::InsertBefore(Dom::NewText(doc, lines[i]), rest);
        }
        content = Dom::Content(rest);
        Dom::SetContent(rest, lines.back() + content);
        uint32_t offset = at.Offset;
        for (size_t i = 0; i < lines.size(); ++i)
          offset += static_cast<uint32_t>(lines[i].size()) + (i + 1 < lines.size());
        at.Offset = offset;
      } else if (lines.size() == 1) {
        content.insert(point.Offset, lines.front());
        Dom::SetContent(point.Text, content);
        at.Offset += static_cast<uint32_t>(lines.front().size());
      } else {
        content.insert(point.Offset, lines.front());
        Dom::SetContent(point.Text, content);
        xmlNode *element = block.From.Element;
        xmlNode *second =
            Dom::SplitText(point.Text, point.Offset + lines.front().size());
        xmlNode *half = Dom::SplitElement(element, second);
        const bool heading = IsHeadingTag(element);
        if (heading) {
          xmlNodeSetName(half, reinterpret_cast<const xmlChar *>("p"));
          Dom::RemoveAttribute(half, "class");
        }
        for (size_t i = 1; i + 1 < lines.size(); ++i) {
          xmlNode *p = Dom::ShallowCopy(half);
          Dom::Append(Dom::NewText(doc, lines[i]), p);
          Dom::InsertBefore(p, half);
          KeepBlankLine(p);
        }
        Dom::Prepend(Dom::NewText(doc, lines.back()), half);
        KeepBlankLine(element);
        KeepBlankLine(half);
        m_Chapters[chapter] = ReadChapterNow(chapter);
        at.Block += static_cast<uint32_t>(lines.size()) - 1;
        const auto &now = m_Chapters[chapter].Blocks;
        const uint32_t lead = at.Block < now.size() ? now[at.Block].Lead : 0;
        at.Offset = lead + static_cast<uint32_t>(lines.back().size());
      }
    }
  }

  for (uint32_t c = a.Chapter; c <= b.Chapter; ++c)
    if (ChapterDoc(c))
      Refresh(c);
  Reindex();
  Commit(newStep);
  caret = ToPosition(at);
  caret = ToPosition(ToSpot(caret)); // Kept inside its paragraph
  return true;
}

// ---------------------------------------------------------------------------
// Bold and italic

static bool IsEmphasis(const xmlNode *e, bool bold) {
  if (bold)
    return Dom::Is(e, "b") || Dom::Is(e, "strong");
  return Dom::Is(e, "i") || Dom::Is(e, "em") || Dom::Is(e, "cite") ||
         Dom::Is(e, "var") || Dom::Is(e, "dfn");
}

bool EditBook::SetEmphasis(TextPosition fromPosition, TextPosition toPosition,
                           bool bold, bool on, std::string &error) {
  if (toPosition < fromPosition)
    std::swap(fromPosition, toPosition);
  if (fromPosition == toPosition || ParagraphCount() == 0) {
    error = "Choose the text to change first";
    return false;
  }
  const Spot a = ToSpot(fromPosition), b = ToSpot(toPosition);
  bool newStep = false;
  Begin(false, newStep);
  bool any = false;
  std::vector<uint32_t> changed;
  for (uint32_t c = a.Chapter; c <= b.Chapter; ++c) {
    if (!ChapterDoc(c))
      continue;
    auto &blocks = m_Chapters[c].Blocks;
    const uint32_t first = c == a.Chapter ? a.Block : 0;
    const uint32_t last = c == b.Chapter ? b.Block
                                         : static_cast<uint32_t>(blocks.size()) - 1;
    bool touched = false;
    for (uint32_t k = first; k <= last && k < blocks.size(); ++k) {
      Block &block = blocks[k];
      if (block.Kind != BlockKind::Text)
        continue;
      uint32_t s = (c == a.Chapter && k == a.Block) ? a.Offset : 0;
      uint32_t e = (c == b.Chapter && k == b.Block)
                       ? b.Offset
                       : static_cast<uint32_t>(block.Text.size());
      s = std::max(s, block.Lead);
      if (s >= e)
        continue;
      for (const TextPiece &piece : block.Pieces) {
        if (!IsTextPiece(piece) || piece.End <= s || piece.Start >= e)
          continue;
        bool already = false;
        for (const Span &span : block.Spans)
          if (span.Start <= piece.Start && piece.Start < span.End) {
            already = bold ? span.Bold : span.Italic;
            break;
          }
        if (already == on)
          continue;
        if (!touched) {
          Touch(m_Book.Spine()[c].Path);
          touched = true;
          changed.push_back(c);
        }
        const std::vector<size_t> map = MapPiece(block, piece);
        const size_t ps = std::max(s, piece.Start) - piece.Start;
        const size_t pe = std::min(e, piece.End) - piece.Start;
        xmlNode *node = piece.Node;
        const size_t cs = map[ps], ce = map[pe];
        if (ce < Dom::Content(node).size())
          Dom::SplitText(node, ce);
        if (cs > 0)
          node = Dom::SplitText(node, cs);
        if (on) {
          Dom::Wrap(node, bold ? "b" : "i");
        } else {
          bool unwrapped = false;
          for (int guard = 0; guard < 8; ++guard) {
            xmlNode *found = nullptr;
            for (xmlNode *p = node->parent; p && p != block.From.Element; p = p->parent)
              if (IsEmphasis(p, bold)) {
                found = p;
                break;
              }
            if (!found)
              break;
            Dom::Unwrap(Dom::Isolate(node, found->parent));
            unwrapped = true;
          }
          if (!unwrapped) {
            // Bold or italic from the book's styles (a heading, a class).
            xmlNode *span = Dom::Wrap(node, "span");
            Dom::SetStyle(span, bold ? "font-weight" : "font-style", "normal");
          }
        }
        any = true;
      }
    }
  }
  if (!any) {
    Abandon(newStep);
    return true;
  }
  for (uint32_t c : changed)
    Refresh(c);
  Reindex();
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Paragraphs

ParagraphKind EditBook::KindOf(const Block &block) const {
  const xmlNode *e = block.From.Element;
  if (block.Kind != BlockKind::Text || !e)
    return ParagraphKind::Other;
  if (Dom::Is(e, "h1"))
    return ParagraphKind::Heading1;
  if (Dom::Is(e, "h2"))
    return ParagraphKind::Heading2;
  if (Dom::Is(e, "h3"))
    return ParagraphKind::Heading3;
  if (IsHeadingTag(e) || Dom::Is(e, "pre") || Dom::Is(e, "td") || Dom::Is(e, "th") ||
      Dom::Is(e, "dt") || Dom::Is(e, "dd") || Dom::Is(e, "caption"))
    return ParagraphKind::Other;
  if (Dom::Is(e, "li"))
    return Dom::Is(e->parent, "ol") ? ParagraphKind::Numbered : ParagraphKind::Bullet;
  for (const xmlNode *p = e; p && !Dom::Is(p, "body"); p = p->parent)
    if (Dom::Is(p, "blockquote"))
      return ParagraphKind::Quote;
  return ParagraphKind::Body;
}

std::vector<EditBook::Spot> EditBook::ParagraphsIn(TextPosition from,
                                                   TextPosition to) const {
  if (to < from)
    std::swap(from, to);
  std::vector<Spot> out;
  const uint32_t count = ParagraphCount();
  for (uint32_t p = from.Paragraph; p <= to.Paragraph && p < count; ++p)
    out.push_back(ToSpot({p, 0}));
  return out;
}

// Takes an element out of its parent (a list, a quotation), splitting the
// parent if there's more after it.
static void LiftOut(xmlNode *element) {
  xmlNode *parent = element->parent;
  if (!parent || Dom::Is(parent, "body"))
    return;
  bool after = false;
  for (xmlNode *n = element->next; n && !after; n = n->next) {
    const std::string text = Dom::IsText(n) ? Dom::Content(n) : std::string();
    after = n->type == XML_ELEMENT_NODE ||
            text.find_first_not_of(" \t\r\n\f") != std::string::npos;
  }
  if (after) {
    xmlNode *rest = Dom::ShallowCopy(parent);
    Dom::InsertAfter(rest, parent);
    for (xmlNode *n = element->next; n;) {
      xmlNode *next = n->next;
      Dom::Append(n, rest);
      n = next;
    }
  }
  Dom::InsertAfter(element, parent);
  Dom::RemoveEmptyAncestors(parent, nullptr);
}

static xmlNode *ElementSibling(xmlNode *n, bool next) {
  for (n = next ? n->next : n->prev; n; n = next ? n->next : n->prev)
    if (n->type == XML_ELEMENT_NODE)
      return n;
  return nullptr;
}

static bool InTable(const xmlNode *e) {
  for (; e && !Dom::Is(e, "body"); e = e->parent)
    if (Dom::Is(e, "table") || Dom::Is(e, "td") || Dom::Is(e, "th"))
      return true;
  return false;
}

bool EditBook::SetParagraphKind(TextPosition from, TextPosition to,
                                ParagraphKind kind, std::string &error) {
  const char *name = "p", *container = nullptr;
  switch (kind) {
  case ParagraphKind::Body: break;
  case ParagraphKind::Heading1: name = "h1"; break;
  case ParagraphKind::Heading2: name = "h2"; break;
  case ParagraphKind::Heading3: name = "h3"; break;
  case ParagraphKind::Quote: container = "blockquote"; break;
  case ParagraphKind::Bullet: name = "li", container = "ul"; break;
  case ParagraphKind::Numbered: name = "li", container = "ol"; break;
  default:
    error = "That kind of paragraph can't be chosen";
    return false;
  }
  const std::vector<Spot> paragraphs = ParagraphsIn(from, to);
  bool newStep = false;
  Begin(false, newStep);
  std::vector<uint32_t> changed;
  for (const Spot &spot : paragraphs) {
    if (!ChapterDoc(spot.Chapter))
      continue;
    Block &block = m_Chapters[spot.Chapter].Blocks[spot.Block];
    if (block.Kind != BlockKind::Text || !block.From.Element ||
        InTable(block.From.Element) || KindOf(block) == kind)
      continue;
    if (changed.empty() || changed.back() != spot.Chapter) {
      Touch(m_Book.Spine()[spot.Chapter].Path);
      changed.push_back(spot.Chapter);
    }
    Normalize(block);
    xmlNode *e = block.From.Element;
    xmlNode *parent = e->parent;
    const bool inList = (Dom::Is(parent, "ul") || Dom::Is(parent, "ol"));
    if (inList && !(container && Dom::Is(parent, container)))
      LiftOut(e);
    if (Dom::Is(e->parent, "blockquote") && !(container && Dom::Is(e->parent, container)))
      LiftOut(e);
    xmlNodeSetName(e, reinterpret_cast<const xmlChar *>(name));
    Dom::RemoveAttribute(e, "class");
    if (container && !Dom::Is(e->parent, container)) {
      xmlNode *before = ElementSibling(e, false), *after = ElementSibling(e, true);
      if (before && Dom::Is(before, container)) {
        Dom::Append(e, before);
        if (after && Dom::Is(after, container)) {
          Dom::MoveChildren(after, before);
          Dom::Unlink(after);
          xmlFreeNode(after);
        }
      } else if (after && Dom::Is(after, container)) {
        Dom::Prepend(e, after);
      } else {
        Dom::Wrap(e, container);
      }
    }
  }
  if (changed.empty()) {
    Abandon(newStep);
    return true;
  }
  std::sort(changed.begin(), changed.end());
  changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
  for (uint32_t c : changed)
    Refresh(c);
  Reindex();
  Commit(newStep);
  return true;
}

bool EditBook::SetAlignment(TextPosition from, TextPosition to,
                            DocumentCore::TextAlign align, std::string &error) {
  (void)error;
  const char *value = align == DocumentCore::TextAlign::Center  ? "center"
                      : align == DocumentCore::TextAlign::Right ? "right"
                      : align == DocumentCore::TextAlign::Justify ? "justify"
                                                                  : "left";
  const std::vector<Spot> paragraphs = ParagraphsIn(from, to);
  bool newStep = false;
  Begin(false, newStep);
  std::vector<uint32_t> changed;
  for (const Spot &spot : paragraphs) {
    if (!ChapterDoc(spot.Chapter))
      continue;
    Block &block = m_Chapters[spot.Chapter].Blocks[spot.Block];
    if (block.Kind != BlockKind::Text || !block.From.Element)
      continue;
    if (changed.empty() || changed.back() != spot.Chapter) {
      Touch(m_Book.Spine()[spot.Chapter].Path);
      changed.push_back(spot.Chapter);
    }
    Normalize(block);
    Dom::SetStyle(block.From.Element, "text-align", value);
  }
  if (changed.empty()) {
    Abandon(newStep);
    return true;
  }
  for (uint32_t c : changed)
    Refresh(c);
  Reindex();
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Chapters

static void CollectIds(xmlNode *root, std::set<std::string> &out) {
  std::vector<xmlNode *> all;
  Dom::Elements(root, all);
  for (xmlNode *e : all) {
    std::string id = Dom::Attribute(e, "id");
    if (id.empty() && Dom::Is(e, "a"))
      id = Dom::Attribute(e, "name");
    if (!id.empty())
      out.insert(id);
  }
}

void EditBook::RefreshPaths(const std::set<std::string> &paths) {
  for (uint32_t c = 0; c < m_Chapters.size() && c < m_Book.Spine().size(); ++c)
    if (paths.count(m_Book.Spine()[c].Path))
      Refresh(c);
}

std::set<std::string>
EditBook::RetargetLinks(const std::map<std::string, std::string> &moved) {
  std::set<std::string> changed;
  if (moved.empty())
    return changed;
  std::vector<std::string> paths;
  for (const SpineItem &item : m_Book.Spine())
    if (IsMarkup(item))
      paths.push_back(item.Path);
  if (!m_Book.NavPath().empty())
    paths.push_back(m_Book.NavPath());
  if (!m_Book.NcxPath().empty())
    paths.push_back(m_Book.NcxPath());
  std::sort(paths.begin(), paths.end());
  paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
  auto newTarget = [&](const std::string &target, std::string &out) {
    auto it = moved.find(target);
    if (it == moved.end())
      return false;
    out = it->second;
    return true;
  };
  for (const std::string &path : paths) {
    xmlDoc *doc = DocAt(path);
    if (!doc)
      continue;
    std::vector<xmlNode *> all;
    Dom::Elements(xmlDocGetRootElement(doc), all);
    bool touched = false;
    for (xmlNode *e : all) {
      const char *attribute = Dom::Is(e, "a") || Dom::Is(e, "area") ? "href"
                              : Dom::Is(e, "content")              ? "src"
                                                                    : nullptr;
      if (!attribute)
        continue;
      const std::string href = Dom::Attribute(e, attribute);
      if (href.empty() || IsExternal(href))
        continue;
      std::string target;
      if (!newTarget(ResolvePath(path, href), target))
        continue;
      if (!touched) {
        Touch(path);
        touched = true;
        changed.insert(path);
      }
      const size_t hash = target.find('#');
      const std::string file = target.substr(0, hash);
      std::string value = file == path ? std::string() : Dom::RelativeHref(path, file);
      if (hash != std::string::npos)
        value += target.substr(hash);
      Dom::SetAttribute(e, attribute, value);
    }
  }
  // The contents, as the book shows them.
  std::function<void(std::vector<TocEntry> &)> fix = [&](std::vector<TocEntry> &list) {
    for (TocEntry &entry : list) {
      std::string target;
      if (newTarget(entry.Target, target))
        entry.Target = target;
      fix(entry.Children);
    }
  };
  fix(m_Book.EditContents());
  return changed;
}

bool EditBook::StartChapter(TextPosition at, std::string &error) {
  if (ParagraphCount() == 0) {
    error = "There's no text in this book";
    return false;
  }
  Spot spot = ToSpot(at);
  const uint32_t c = spot.Chapter;
  xmlDoc *doc = ChapterDoc(c);
  if (!doc) {
    error = "A new chapter can't start in a picture";
    return false;
  }
  xmlDoc *opf = Opf();
  xmlNode *item = ManifestItemFor(m_Book.Spine()[c].Path);
  if (!opf || !item) {
    error = "The book's list of contents couldn't be changed";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchStructure();
  const std::string path = m_Book.Spine()[c].Path;
  Touch(path);
  Touch(m_Book.PackagePath());
  {
    Block &block = m_Chapters[c].Blocks[spot.Block];
    const uint32_t size = static_cast<uint32_t>(block.Text.size());
    if (block.Kind == BlockKind::Text && spot.Offset > block.Lead && spot.Offset < size) {
      SplitBlock(block, spot.Offset);
      m_Chapters[c] = ReadChapterNow(c);
      spot = {c, spot.Block + 1, 0};
    } else if (block.Kind == BlockKind::Text && spot.Offset >= size && size > block.Lead) {
      spot = {c, spot.Block + 1, 0};
    }
  }
  auto &blocks = m_Chapters[c].Blocks;
  if (spot.Block >= blocks.size()) {
    Abandon(newStep);
    error = "There's nothing after this to start a new chapter with";
    return false;
  }
  if (spot.Block == 0) {
    Abandon(newStep);
    error = "This is already the start of a chapter";
    return false;
  }
  Block &start = blocks[spot.Block];
  Normalize(start);
  xmlNode *element = start.From.Element;
  xmlNode *body = Dom::Body(doc);
  // Where it is, from the body down, to find it in a copy.
  std::vector<int> route;
  xmlNode *n = element;
  for (; n && n != body; n = n->parent) {
    int index = 0;
    for (xmlNode *p = n->prev; p; p = p->prev)
      ++index;
    route.push_back(index);
  }
  if (!element || n != body) {
    Abandon(newStep);
    error = "A new chapter can't start here";
    return false;
  }
  std::reverse(route.begin(), route.end());
  xmlDoc *copy = xmlCopyDoc(doc, 1);
  xmlNode *found = Dom::Body(copy);
  for (int index : route) {
    xmlNode *child = found->children;
    for (int i = 0; i < index && child; ++i)
      child = child->next;
    found = child;
  }
  // This file keeps what's before; the new one, the rest.
  for (xmlNode *cur = element; cur && cur != body;) {
    while (cur->next) {
      xmlNode *gone = cur->next;
      Dom::Unlink(gone);
      xmlFreeNode(gone);
    }
    xmlNode *parent = cur->parent;
    if (cur == element) {
      Dom::Unlink(cur);
      xmlFreeNode(cur);
    }
    cur = parent;
  }
  xmlNode *copyBody = Dom::Body(copy);
  for (xmlNode *cur = found; cur && cur != copyBody; cur = cur->parent)
    while (cur->prev) {
      xmlNode *gone = cur->prev;
      Dom::Unlink(gone);
      xmlFreeNode(gone);
    }

  const size_t dot = path.rfind('.');
  const std::string extension = dot == std::string::npos ? ".xhtml" : path.substr(dot);
  const std::string newPath = NewFilePath(path, extension);
  Touch(newPath); // It didn't exist: undoing takes it away
  m_Docs[newPath] = copy;
  m_Dirty.insert(newPath);
  m_Removed.erase(newPath);

  // In the package: a manifest item, and in the spine after this one.
  const std::string mediaType = m_Book.Spine()[c].MediaType.empty()
                                    ? std::string("application/xhtml+xml")
                                    : m_Book.Spine()[c].MediaType;
  const std::string id = NewManifestId("chapter");
  xmlNode *newItem = Dom::NewElement(opf, item, "item");
  Dom::SetAttribute(newItem, "id", id);
  Dom::SetAttribute(newItem, "href", Dom::RelativeHref(m_Book.PackagePath(), newPath));
  Dom::SetAttribute(newItem, "media-type", mediaType);
  Dom::InsertAfter(newItem, item);
  const std::string oldId = Dom::Attribute(item, "id");
  std::vector<xmlNode *> all;
  Dom::Elements(xmlDocGetRootElement(opf), all);
  for (xmlNode *e : all)
    if (Dom::Is(e, "itemref") && Dom::Attribute(e, "idref") == oldId) {
      xmlNode *ref = Dom::NewElement(opf, e, "itemref");
      Dom::SetAttribute(ref, "idref", id);
      Dom::InsertAfter(ref, e);
      break;
    }
  auto &spine = m_Book.EditSpine();
  spine.insert(spine.begin() + c + 1, SpineItem{newPath, mediaType});

  // Links to what moved go to the new file.
  std::set<std::string> kept, moved;
  CollectIds(Dom::Body(doc), kept);
  CollectIds(copyBody, moved);
  std::map<std::string, std::string> targets;
  for (const std::string &movedId : moved)
    if (!kept.count(movedId))
      targets[path + "#" + movedId] = newPath + "#" + movedId;
  const std::set<std::string> relinked = RetargetLinks(targets);

  m_Chapters.insert(m_Chapters.begin() + c + 1, Chapter());
  m_Laid.insert(m_Laid.begin() + c + 1, Laid());
  ForgetAllLayouts();
  Refresh(c);
  Refresh(c + 1);
  RefreshPaths(relinked);
  Reindex();
  Commit(newStep);
  return true;
}

bool EditBook::JoinChapters(uint32_t c, std::string &error) {
  xmlDoc *first = ChapterDoc(c), *second = ChapterDoc(c + 1);
  xmlDoc *opf = Opf();
  const std::string path = m_Book.Spine()[c].Path;
  const std::string secondPath = m_Book.Spine()[c + 1].Path;
  xmlNode *item = ManifestItemFor(secondPath);
  if (!first || !second || !opf || !item) {
    error = "These chapters can't be joined";
    return false;
  }
  TouchStructure();
  Touch(path);
  Touch(secondPath);
  Touch(m_Book.PackagePath());
  xmlNode *body = Dom::Body(first), *from = Dom::Body(second);
  std::set<std::string> ids;
  CollectIds(from, ids);
  for (xmlNode *child = from->children; child; child = child->next)
    Dom::Append(xmlDocCopyNode(child, first, 1), body);
  // Out of the package.
  const std::string id = Dom::Attribute(item, "id");
  std::vector<xmlNode *> all;
  Dom::Elements(xmlDocGetRootElement(opf), all);
  for (xmlNode *e : all)
    if (Dom::Is(e, "itemref") && Dom::Attribute(e, "idref") == id) {
      Dom::Unlink(e);
      xmlFreeNode(e);
    }
  Dom::Unlink(item);
  xmlFreeNode(item);
  auto &spine = m_Book.EditSpine();
  spine.erase(spine.begin() + c + 1);
  xmlFreeDoc(second);
  m_Docs.erase(secondPath);
  m_Dirty.erase(secondPath);
  m_Removed.insert(secondPath);

  std::map<std::string, std::string> targets;
  targets[secondPath] = path;
  for (const std::string &moved : ids)
    targets[secondPath + "#" + moved] = path + "#" + moved;
  const std::set<std::string> relinked = RetargetLinks(targets);

  m_Chapters.erase(m_Chapters.begin() + c + 1);
  m_Laid.erase(m_Laid.begin() + c + 1);
  ForgetAllLayouts();
  Refresh(c);
  RefreshPaths(relinked);
  Reindex();
  return true;
}

} // namespace EPUBEdit
