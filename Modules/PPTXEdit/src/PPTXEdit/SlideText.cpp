// Where text is on slides: the caret's place, moving it, and what's
// selected.
#include "PPTXEdit/SlideText.h"

#include "DOCX/Xml.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>

namespace PPTXEdit {

using DocumentCore::CaretMove;
using DocumentCore::ParagraphKind;
using DocumentCore::Rect;
using DocumentCore::TextAlign;
using DOCX::Ns;
using PPTX::LaidBody;
using PPTX::LaidParagraph;

namespace {

constexpr size_t KeptIndexes = 8, KeptViews = 6;
// How far outside a text box a click still goes in it, in points.
constexpr double Near = 10.0;

double Points(int units) { return static_cast<double>(units) / PANGO_SCALE; }

bool Continues(const std::string &s, size_t i) {
  return i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80;
}

// A box in a body's space, on the page.
Rect OnPage(const LaidBody &b, double x0, double y0, double x1, double y1) {
  const double *m = b.Matrix;
  const double xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
  Rect r{1e9f, 1e9f, -1e9f, -1e9f};
  for (int k = 0; k < 4; ++k) {
    const float x = static_cast<float>(m[0] * xs[k] + m[2] * ys[k] + m[4]);
    const float y = static_cast<float>(m[1] * xs[k] + m[3] * ys[k] + m[5]);
    r.X0 = std::min(r.X0, x);
    r.Y0 = std::min(r.Y0, y);
    r.X1 = std::max(r.X1, x);
    r.Y1 = std::max(r.Y1, y);
  }
  return r;
}

bool FromPage(const LaidBody &b, double px, double py, double &x, double &y) {
  const double *m = b.Matrix;
  const double det = m[0] * m[3] - m[1] * m[2];
  if (std::fabs(det) < 1e-9)
    return false;
  px -= m[4];
  py -= m[5];
  x = (m[3] * px - m[2] * py) / det;
  y = (m[0] * py - m[1] * px) / det;
  return true;
}

struct LineBox {
  double Left = 0, Right = 0, Top = 0, Bottom = 0;
  int Start = 0, End = 0; // Its bytes
};

LineBox BoxOf(const LaidParagraph &p, int line) {
  LineBox out;
  PangoLayoutLine *l = pango_layout_get_line_readonly(p.Layout.get(), line);
  if (!l || line >= static_cast<int>(p.Baselines.size()))
    return out;
  PangoRectangle about, where;
  pango_layout_line_get_extents(l, nullptr, &about);
  PangoLayoutIter *it = pango_layout_get_iter(p.Layout.get());
  for (int k = 0; k < line; ++k)
    pango_layout_iter_next_line(it);
  pango_layout_iter_get_line_extents(it, nullptr, &where);
  pango_layout_iter_free(it);
  out.Left = p.X + p.Shifts[line] + Points(where.x);
  out.Right = out.Left + Points(where.width);
  out.Top = p.Baselines[line] + Points(about.y);
  out.Bottom = out.Top + Points(about.height);
  out.Start = l->start_index;
  out.End = l->start_index + l->length;
  return out;
}

int LinesOf(const LaidParagraph &p) {
  return std::min(pango_layout_get_line_count(p.Layout.get()), static_cast<int>(p.Baselines.size()));
}

int LineAt(const LaidParagraph &p, uint32_t offset) {
  int line = 0, x = 0;
  pango_layout_index_to_line_x(p.Layout.get(), static_cast<int>(offset), FALSE, &line, &x);
  return std::clamp(line, 0, std::max(0, LinesOf(p) - 1));
}

// Across, where the caret at offset is.
double XAt(const LaidParagraph &p, uint32_t offset) {
  PangoRectangle pos;
  pango_layout_index_to_pos(p.Layout.get(), static_cast<int>(offset), &pos);
  return p.X + p.Shifts[LineAt(p, offset)] + Points(pos.x);
}

} // namespace

// ---------------------------------------------------------------------------
// Paragraphs

SlideText::SlideText(PPTX::PPTXDocument &slides) : m_Slides(slides) {
  CountAll();
}

// Counted through the presentation once; a slide's are again when it's
// changed.
void SlideText::CountAll() {
  m_Starts.assign(1, 0);
  for (uint32_t i = 0; i < m_Slides.GetPageCount(); ++i) {
    auto [it, isNew] = m_Counts.emplace(m_Slides.SlidePart(i), 0);
    if (isNew)
      for (const xmlNode *body : m_Slides.TextBodies(i))
        for (const xmlNode *p = DOCX::Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p"))
          ++it->second;
    m_Starts.push_back(m_Starts.back() + it->second);
  }
}

const SlideText::Index &SlideText::IndexOf(uint32_t slide) {
  for (auto it = m_Indexes.begin(); it != m_Indexes.end(); ++it)
    if (it->Slide == slide) {
      m_Indexes.splice(m_Indexes.begin(), m_Indexes, it);
      return m_Indexes.front();
    }
  Index index;
  index.Slide = slide;
  for (const xmlNode *body : m_Slides.TextBodies(slide)) {
    index.BodyStart.push_back(static_cast<uint32_t>(index.Texts.size()));
    for (const xmlNode *p = DOCX::Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
      std::string text;
      PPTX::PiecesOf(p, slide, text);
      index.Texts.push_back(std::move(text));
      index.Body.push_back(static_cast<uint32_t>(index.BodyStart.size() - 1));
    }
  }
  index.BodyStart.push_back(static_cast<uint32_t>(index.Texts.size()));
  m_Indexes.push_front(std::move(index));
  if (m_Indexes.size() > KeptIndexes)
    m_Indexes.pop_back();
  return m_Indexes.front();
}

const SlideText::View &SlideText::ViewOf(uint32_t slide) {
  for (auto it = m_Views.begin(); it != m_Views.end(); ++it)
    if (it->Slide == slide) {
      m_Views.splice(m_Views.begin(), m_Views, it);
      return m_Views.front();
    }
  View view;
  view.Slide = slide;
  m_Slides.LayOutText(slide, view.Bodies);
  std::map<const xmlNode *, std::pair<int, int>> where;
  for (size_t b = 0; b < view.Bodies.size(); ++b)
    for (size_t p = 0; p < view.Bodies[b].Paragraphs.size(); ++p)
      where[view.Bodies[b].Paragraphs[p].Element] = {static_cast<int>(b), static_cast<int>(p)};
  for (const xmlNode *body : m_Slides.TextBodies(slide))
    for (const xmlNode *p = DOCX::Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
      auto it = where.find(p);
      view.Paragraphs.push_back(it == where.end() ? std::pair<int, int>{-1, -1} : it->second);
    }
  m_Views.push_front(std::move(view));
  if (m_Views.size() > KeptViews)
    m_Views.pop_back();
  return m_Views.front();
}

void SlideText::Forget(uint32_t slide) {
  m_Indexes.remove_if([&](const Index &i) { return i.Slide == slide; });
  m_Views.remove_if([&](const View &v) { return v.Slide == slide; });
}

void SlideText::Recount(uint32_t slide) {
  const uint32_t now = static_cast<uint32_t>(IndexOf(slide).Texts.size());
  const uint32_t was = m_Starts[slide + 1] - m_Starts[slide];
  m_Counts[m_Slides.SlidePart(slide)] = now;
  if (now != was)
    for (size_t i = slide + 1; i < m_Starts.size(); ++i)
      m_Starts[i] = m_Starts[i] - was + now;
}

uint32_t SlideText::SlideOf(uint32_t paragraph) const {
  // The last slide starting at or before it (one with no text starts where
  // the next does).
  auto it = std::upper_bound(m_Starts.begin(), m_Starts.end(), paragraph);
  return static_cast<uint32_t>(it - m_Starts.begin()) - 1;
}

const std::string &SlideText::TextOf(uint32_t paragraph) {
  const uint32_t slide = SlideOf(paragraph);
  return IndexOf(slide).Texts[paragraph - m_Starts[slide]];
}

std::pair<uint32_t, uint32_t> SlideText::StoryOf(uint32_t paragraph) {
  const uint32_t slide = SlideOf(paragraph), start = m_Starts[slide];
  const Index &index = IndexOf(slide);
  const uint32_t body = index.Body[paragraph - start];
  return {start + index.BodyStart[body], start + index.BodyStart[body + 1] - 1};
}

SlideText::Position SlideText::Clamp(Position at, bool forward) {
  if (Total() == 0)
    return {};
  if (at.Paragraph >= Total())
    at = {Total() - 1, ~0u};
  const std::string &text = TextOf(at.Paragraph);
  at.Offset = std::min(at.Offset, static_cast<uint32_t>(text.size()));
  while (at.Offset > 0 && Continues(text, at.Offset))
    --at.Offset;
  // A field is all one: not inside it.
  if (at.Offset > 0 && at.Offset < text.size()) {
    std::string own;
    for (const PPTX::TextPiece &piece : PPTX::PiecesOf(Element(at.Paragraph), SlideOf(at.Paragraph), own))
      if (piece.Is != PPTX::TextPiece::Run && piece.From < at.Offset && at.Offset < piece.To)
        at.Offset = forward ? piece.To : piece.From;
  }
  return at;
}

bool SlideText::Order(Position &from, Position &to) {
  if (Total() == 0)
    return false;
  const auto [first, last] = StoryOf(std::min(from.Paragraph, Total() - 1));
  if (to.Paragraph < first)
    to = {first, 0};
  else if (to.Paragraph > last)
    to = {last, ~0u};
  if (to < from)
    std::swap(from, to);
  from = Clamp(from);
  to = Clamp(to, true);
  return true;
}

const LaidParagraph *SlideText::LaidOf(uint32_t paragraph, const LaidBody **body) {
  const uint32_t slide = SlideOf(paragraph);
  const View &view = ViewOf(slide);
  const auto [b, p] = view.Paragraphs[paragraph - m_Starts[slide]];
  if (b < 0 || view.Bodies[b].Paragraphs[p].Baselines.empty())
    return nullptr;
  if (body)
    *body = &view.Bodies[b];
  return &view.Bodies[b].Paragraphs[p];
}

// ---------------------------------------------------------------------------
// Places

uint32_t SlideText::OffsetOn(const LaidParagraph &p, int line, double x) {
  PangoLayoutLine *l = pango_layout_get_line_readonly(p.Layout.get(), line);
  const LineBox box = BoxOf(p, line);
  int index = box.Start, trailing = 0;
  pango_layout_line_x_to_index(l, static_cast<int>(std::lround((x - box.Left) * PANGO_SCALE)), &index, &trailing);
  size_t at = static_cast<size_t>(std::clamp(index, box.Start, box.End));
  for (; trailing > 0 && at < p.Text.size(); --trailing)
    do
      ++at;
    while (Continues(p.Text, at));
  // The end of a line that was wrapped is the start of the next: the caret
  // stays on this one, before its last character (its space).
  if (line + 1 < LinesOf(p) && static_cast<int>(at) >= box.End && box.End > box.Start &&
      LineAt(p, static_cast<uint32_t>(at)) != line) {
    at = static_cast<size_t>(box.End);
    do
      --at;
    while (at > static_cast<size_t>(box.Start) && Continues(p.Text, at));
  }
  return static_cast<uint32_t>(at);
}

bool SlideText::PositionAt(uint32_t page, DocumentCore::Point point, Position &out) {
  if (page + 1 >= m_Starts.size() || m_Starts[page] == m_Starts[page + 1])
    return false;
  const View &view = ViewOf(page);
  // The box the point is in (the one on top), or else the nearest close by.
  int best = -1;
  double nearest = Near;
  for (size_t b = 0; b < view.Bodies.size(); ++b) {
    const LaidBody &body = view.Bodies[b];
    if (std::none_of(view.Paragraphs.begin(), view.Paragraphs.end(),
                     [&](const auto &p) { return p.first == static_cast<int>(b); }))
      continue;
    double x = 0, y = 0;
    if (!FromPage(body, point.X, point.Y, x, y))
      continue;
    // Text can be past its box: that counts too.
    double top = body.Y, bottom = body.Y + body.H;
    if (!body.Paragraphs.empty() && !body.Paragraphs.front().Baselines.empty() &&
        !body.Paragraphs.back().Baselines.empty()) {
      top = std::min(top, BoxOf(body.Paragraphs.front(), 0).Top);
      bottom = std::max(bottom, BoxOf(body.Paragraphs.back(), LinesOf(body.Paragraphs.back()) - 1).Bottom);
    }
    const double dx = std::max({body.X - x, 0.0, x - body.X - body.W});
    const double dy = std::max({top - y, 0.0, y - bottom});
    const double distance = std::hypot(dx, dy);
    if (distance == 0 || distance < nearest) {
      nearest = distance;
      best = static_cast<int>(b);
    }
  }
  if (best < 0)
    return false;
  const LaidBody &body = view.Bodies[best];
  double x = 0, y = 0;
  FromPage(body, point.X, point.Y, x, y);
  // Its nearest line (beside the point, where there are columns).
  double closest = 1e18;
  bool found = false;
  Position at;
  for (uint32_t k = 0; k < view.Paragraphs.size(); ++k) {
    if (view.Paragraphs[k].first != best)
      continue;
    const LaidParagraph &p = body.Paragraphs[view.Paragraphs[k].second];
    for (int line = 0; line < LinesOf(p); ++line) {
      const LineBox box = BoxOf(p, line);
      const double dy = std::max({box.Top - y, 0.0, y - box.Bottom});
      const double dx = std::max({box.Left - x, 0.0, x - box.Right});
      const double score = dy + dx * 0.01;
      if (score < closest) {
        closest = score;
        at = {m_Starts[page] + k, OffsetOn(p, line, x)};
        found = true;
      }
    }
  }
  if (found)
    out = Clamp(at);
  return found;
}

bool SlideText::CaretAt(Position at, uint32_t &page, Rect &caret) {
  if (Total() == 0)
    return false;
  at = Clamp(at);
  const LaidBody *body = nullptr;
  const LaidParagraph *p = LaidOf(at.Paragraph, &body);
  if (!p)
    return false;
  page = SlideOf(at.Paragraph);
  const LineBox line = BoxOf(*p, LineAt(*p, at.Offset));
  const double x = XAt(*p, at.Offset);
  caret = OnPage(*body, x - 0.5, line.Top, x + 0.5, line.Bottom);
  return true;
}

uint32_t SlideText::Step(uint32_t paragraph, uint32_t offset, bool forward, bool word) {
  const std::string text = TextOf(paragraph);
  const uint32_t size = static_cast<uint32_t>(text.size());
  const LaidParagraph *p = LaidOf(paragraph);
  int count = 0;
  const PangoLogAttr *attrs = p ? pango_layout_get_log_attrs_readonly(p->Layout.get(), &count) : nullptr;
  long at = g_utf8_pointer_to_offset(text.c_str(), text.c_str() + offset);
  uint32_t to = offset;
  while (forward ? to < size : to > 0) {
    if (forward)
      do
        ++to;
      while (Continues(text, to));
    else
      do
        --to;
      while (Continues(text, to));
    at += forward ? 1 : -1;
    if (!attrs || at < 0 || at >= count || (word ? attrs[at].is_word_start : attrs[at].is_cursor_position))
      break;
  }
  return Clamp({paragraph, to}, forward).Offset;
}

SlideText::Position SlideText::Move(Position from, CaretMove move, float x) {
  if (Total() == 0)
    return {};
  from = Clamp(from);
  const auto [first, last] = StoryOf(from.Paragraph);
  const uint32_t size = static_cast<uint32_t>(TextOf(from.Paragraph).size());
  switch (move) {
  case CaretMove::Left:
  case CaretMove::WordLeft:
    if (from.Offset > 0)
      return {from.Paragraph, Step(from.Paragraph, from.Offset, false, move == CaretMove::WordLeft)};
    return from.Paragraph > first ? Clamp({from.Paragraph - 1, ~0u}) : from;
  case CaretMove::Right:
  case CaretMove::WordRight:
    if (from.Offset < size)
      return {from.Paragraph, Step(from.Paragraph, from.Offset, true, move == CaretMove::WordRight)};
    return from.Paragraph < last ? Position{from.Paragraph + 1, 0} : from;
  case CaretMove::ParagraphStart:
    return {from.Paragraph, 0};
  case CaretMove::ParagraphEnd:
    return {from.Paragraph, size};
  case CaretMove::Start:
    return {first, 0};
  case CaretMove::End:
    return Clamp({last, ~0u});
  case CaretMove::LineStart:
  case CaretMove::LineEnd: {
    const LaidParagraph *p = LaidOf(from.Paragraph);
    if (!p)
      return {from.Paragraph, move == CaretMove::LineStart ? 0 : size};
    const int line = LineAt(*p, from.Offset);
    if (move == CaretMove::LineStart)
      return Clamp({from.Paragraph, static_cast<uint32_t>(BoxOf(*p, line).Start)});
    return Clamp({from.Paragraph, OffsetOn(*p, line, 1e6)});
  }
  case CaretMove::Up:
  case CaretMove::Down: {
    const bool down = move == CaretMove::Down;
    const LaidBody *body = nullptr;
    const LaidParagraph *p = LaidOf(from.Paragraph, &body);
    if (!p)
      return from;
    const int line = LineAt(*p, from.Offset);
    // x is on the page: across the text, for a turned box, is what it is
    // where the caret's line is.
    const LineBox box = BoxOf(*p, line);
    const double middle = (box.Top + box.Bottom) / 2;
    const Rect here = OnPage(*body, XAt(*p, from.Offset), middle, XAt(*p, from.Offset), middle);
    double across = 0, ignored = 0;
    const bool upright = std::fabs(body->Matrix[1]) < 0.01 && body->Matrix[0] > 0;
    if (!upright || !FromPage(*body, x, here.Y0, across, ignored))
      across = XAt(*p, from.Offset);
    across -= p->Shifts[line];
    uint32_t paragraph = from.Paragraph;
    int to = line + (down ? 1 : -1);
    if (to < 0 || to >= LinesOf(*p)) {
      if (down ? paragraph >= last : paragraph <= first)
        return down ? Position{paragraph, size} : Position{paragraph, 0};
      paragraph += down ? 1 : -1;
      p = LaidOf(paragraph);
      if (!p)
        return {paragraph, 0};
      to = down ? 0 : LinesOf(*p) - 1;
    }
    return Clamp({paragraph, OffsetOn(*p, to, across + p->Shifts[to])});
  }
  }
  return from;
}

void SlideText::RangeRects(Position from, Position to, std::vector<DocumentCore::PageRect> &out) {
  out.clear();
  if (const std::vector<Stretch> cells = CellsBetween(from, to); !cells.empty()) {
    for (const auto &[start, end] : cells) {
      const LaidBody *body = nullptr;
      if (LaidOf(start.Paragraph, &body))
        out.push_back({SlideOf(start.Paragraph), OnPage(*body, body->X, body->Y, body->X + body->W, body->Y + body->H)});
    }
    return;
  }
  if (!Order(from, to) || from == to)
    return;
  const uint32_t page = SlideOf(from.Paragraph);
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    const LaidBody *body = nullptr;
    const LaidParagraph *p = LaidOf(k, &body);
    if (!p)
      continue;
    const int a = k == from.Paragraph ? static_cast<int>(from.Offset) : 0;
    const int b = k == to.Paragraph ? static_cast<int>(to.Offset) : static_cast<int>(p->Text.size());
    const int lines = LinesOf(*p);
    for (int line = 0; line < lines; ++line) {
      const LineBox box = BoxOf(*p, line);
      const int s = std::max(a, box.Start), e = std::min(b, box.End);
      double left = 1e18, right = -1e18;
      if (s < e) {
        int *ranges = nullptr, count = 0;
        pango_layout_line_get_x_ranges(pango_layout_get_line_readonly(p->Layout.get(), line), s, e, &ranges, &count);
        for (int r = 0; r < count; ++r) {
          left = std::min(left, p->X + p->Shifts[line] + Points(ranges[r * 2]));
          right = std::max(right, p->X + p->Shifts[line] + Points(ranges[r * 2 + 1]));
        }
        g_free(ranges);
      }
      // The paragraph's end, selected with it, shows as a sliver.
      if (line + 1 == lines && k < to.Paragraph) {
        if (left > right)
          left = right = box.Right;
        right += 4;
      }
      if (left <= right)
        out.push_back({page, OnPage(*body, left, box.Top, right, box.Bottom)});
    }
  }
}

std::string SlideText::GetText(Position from, Position to) {
  if (const std::vector<Stretch> cells = CellsBetween(from, to); !cells.empty()) {
    // As a spreadsheet's are copied.
    std::string out;
    DocumentCore::TableCell last;
    for (const auto &[start, end] : cells) {
      DocumentCore::TableCell cell;
      TableAt(start, cell);
      if (&start != &cells.front().first)
        out += cell.Row != last.Row ? '\n' : '\t';
      out += GetText(start, end);
      last = cell;
    }
    return out;
  }
  if (!Order(from, to))
    return {};
  std::string out;
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    const std::string &text = TextOf(k);
    const size_t a = k == from.Paragraph ? from.Offset : 0, b = k == to.Paragraph ? to.Offset : text.size();
    if (k > from.Paragraph)
      out += '\n';
    out += text.substr(a, b - a);
  }
  return out;
}

DocumentCore::FlowStyle SlideText::StyleAt(Position at) {
  DocumentCore::FlowStyle style;
  if (Total() == 0)
    return style;
  at = Clamp(at);
  const LaidParagraph *p = LaidOf(at.Paragraph);
  if (!p)
    return style;
  // What's before the caret, or at a paragraph's start what's after it.
  const PPTX::LaidRun *run = &p->Mark;
  for (const PPTX::LaidRun &r : p->Runs)
    if (r.To > r.From && (at.Offset == 0 || r.From < at.Offset)) {
      run = &r;
      if (at.Offset <= r.To)
        break;
    }
  style.Kind = p->Bullet == 2   ? ParagraphKind::Numbered
               : p->Bullet == 1 ? ParagraphKind::Bullet
                                : ParagraphKind::Body;
  style.Align = p->Align == 'c'                      ? TextAlign::Center
                : p->Align == 'r'                    ? TextAlign::Right
                : p->Align == 'j' || p->Align == 'd' ? TextAlign::Justify
                                                     : TextAlign::Left;
  style.Bold = run->Bold;
  style.Italic = run->Italic;
  style.Font = run->Font;
  style.Size = static_cast<float>(run->Size);
  style.ListLevel = p->Level;
  style.Underline = run->Underline;
  style.Strike = run->Strike;
  style.Script = run->Baseline > 0   ? DocumentCore::TextScript::Superscript
                 : run->Baseline < 0 ? DocumentCore::TextScript::Subscript
                                     : DocumentCore::TextScript::Normal;
  style.Color = run->Colour;
  style.Highlight = run->Highlight;
  style.LineSpacing = static_cast<float>(p->Spacing);
  style.SpaceBefore = static_cast<float>(p->Before);
  style.SpaceAfter = static_cast<float>(p->After);
  if (m_Pending && m_Pending->At != at)
    m_Pending.reset();
  if (m_Pending) {
    using DocumentCore::TextFormat;
    const TextFormat &f = m_Pending->Format;
    if (f.Set & TextFormat::SetBold)
      style.Bold = f.Bold;
    if (f.Set & TextFormat::SetItalic)
      style.Italic = f.Italic;
    if (f.Set & TextFormat::SetUnderline)
      style.Underline = f.Underline;
    if (f.Set & TextFormat::SetStrike)
      style.Strike = f.Strike;
    if (f.Set & TextFormat::SetScript)
      style.Script = f.Script;
    if (f.Set & TextFormat::SetFont)
      style.Font = f.Font;
    if (f.Set & TextFormat::SetSize)
      style.Size = f.Size;
    if (f.Set & TextFormat::SetColor)
      style.Color = f.Color;
    if (f.Set & TextFormat::SetHighlight)
      style.Highlight = f.Highlight;
  }
  return style;
}

std::vector<SlideText::TextPlace> SlideText::PlacesOf(uint32_t slide) {
  std::vector<TextPlace> out;
  const View &view = ViewOf(slide);
  uint32_t k = 0;
  for (const xmlNode *body : m_Slides.TextBodies(slide)) {
    TextPlace place;
    place.Body = body;
    place.Start = {m_Starts[slide] + k, 0};
    const LaidBody *laid = nullptr;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool any = false;
    for (const xmlNode *p = DOCX::Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p"), ++k) {
      place.End = {m_Starts[slide] + k, 0};
      const auto [b, q] = k < view.Paragraphs.size() ? view.Paragraphs[k] : std::pair<int, int>{-1, -1};
      if (b < 0)
        continue;
      laid = &view.Bodies[b];
      const LaidParagraph &lines = laid->Paragraphs[q];
      place.End.Offset = static_cast<uint32_t>(lines.Text.size());
      place.Empty = place.Empty && lines.Text.empty();
      for (int line = 0; line < LinesOf(lines); ++line) {
        const LineBox box = BoxOf(lines, line);
        x0 = any ? std::min(x0, box.Left) : box.Left;
        y0 = any ? std::min(y0, box.Top) : box.Top;
        x1 = any ? std::max(x1, box.Right) : box.Right;
        y1 = any ? std::max(y1, box.Bottom) : box.Bottom;
        any = true;
      }
    }
    if (!laid)
      continue; // Not drawn: not somewhere to click
    place.Lines = OnPage(*laid, x0, y0, x1, y1);
    place.Box = OnPage(*laid, laid->X, laid->Y, laid->X + laid->W, laid->Y + laid->H);
    out.push_back(place);
  }
  return out;
}

void SlideText::GetPrompts(uint32_t page, std::vector<DocumentCore::FlowPrompt> &out) {
  out.clear();
  if (page + 1 >= m_Starts.size() || m_Starts[page] == m_Starts[page + 1])
    return;
  const View &view = ViewOf(page);
  for (size_t b = 0; b < view.Bodies.size(); ++b) {
    const LaidBody &body = view.Bodies[b];
    const std::string &type = body.Placeholder;
    if (type.empty() || type == "dt" || type == "ftr" || type == "sldNum" || type == "hdr")
      continue;
    // One that can be typed in, with nothing in it.
    if (std::none_of(view.Paragraphs.begin(), view.Paragraphs.end(),
                     [&](const auto &p) { return p.first == static_cast<int>(b); }) ||
        std::any_of(body.Paragraphs.begin(), body.Paragraphs.end(),
                    [](const LaidParagraph &p) { return !p.Text.empty(); }))
      continue;
    out.push_back({page, OnPage(body, body.X, body.Y, body.X + body.W, body.Y + body.H),
                   type == "title" || type == "ctrTitle" ? "Click to add title"
                   : type == "subTitle"                  ? "Click to add subtitle"
                                                         : "Click to add text"});
  }
}

} // namespace PPTXEdit
