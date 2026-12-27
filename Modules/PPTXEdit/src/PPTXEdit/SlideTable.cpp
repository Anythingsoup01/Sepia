// Tables on slides: an a:tbl with its columns' widths (a:tblGrid), rows
// (a:tr, with their heights) and in every row a cell (a:tc) for each
// column, merged ones too: the first of a merged block says how many
// columns and rows it covers (gridSpan, rowSpan), and those it covers are
// there with hMerge and vMerge. A change is worked out on the grid and its
// blocks, and those marks written again from them.
#include "PPTXEdit/Nodes.h"
#include "PPTXEdit/SlideText.h"

#include "DOCX/Xml.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace PPTXEdit {

using DocumentCore::TableCell;
using DocumentCore::TableEdit;
using DOCX::Child;
using DOCX::Ns;

namespace {

bool IsA(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::A, name); }
bool Flag(const xmlNode *n, const char *name) { return DOCX::IsTrue(DOCX::Plain(n, name).value_or("0")); }
long GetLong(const xmlNode *n, const char *name) { return DOCX::Number(DOCX::Plain(n, name)).value_or(0); }
void SetLong(xmlNode *n, const char *name, long value) { xmlSetProp(n, X(name), X(std::to_string(value))); }

// Cells that are one: a merged block, or a single cell.
struct Block {
  uint32_t Row = 0, Column = 0, Rows = 1, Columns = 1;
  uint32_t Bottom() const { return Row + Rows; } // Past its last
  uint32_t Right() const { return Column + Columns; }
  bool Has(uint32_t r, uint32_t c) const { return r >= Row && r < Bottom() && c >= Column && c < Right(); }
  bool Meets(const Block &o) const {
    return Row < o.Bottom() && o.Row < Bottom() && Column < o.Right() && o.Column < Right();
  }
  bool operator==(const Block &) const = default;
};

struct Grid {
  std::vector<xmlNode *> Columns, Rows;
  std::vector<std::vector<xmlNode *>> Cells; // By row
  std::vector<Block> Merged;

  // Every row has a cell for every column.
  bool Even() const {
    return !Columns.empty() && !Rows.empty() &&
           std::all_of(Cells.begin(), Cells.end(), [&](const auto &row) { return row.size() == Columns.size(); });
  }
  Block At(uint32_t row, uint32_t column) const {
    for (const Block &b : Merged)
      if (b.Has(row, column))
        return b;
    return {row, column, 1, 1};
  }
  bool Find(const xmlNode *cell, Block &out) const {
    for (uint32_t r = 0; r < Cells.size(); ++r)
      for (uint32_t c = 0; c < Cells[r].size(); ++c)
        if (Cells[r][c] == cell) {
          out = At(r, c);
          return true;
        }
    return false;
  }
  // The smallest rectangle with a and b that cuts through no block.
  Block Around(const Block &a, const Block &b) const {
    Block out = a;
    auto take = [&](const Block &o) {
      const uint32_t bottom = std::max(out.Bottom(), o.Bottom()), right = std::max(out.Right(), o.Right());
      out.Row = std::min(out.Row, o.Row);
      out.Column = std::min(out.Column, o.Column);
      out.Rows = bottom - out.Row;
      out.Columns = right - out.Column;
    };
    take(b);
    for (Block was; !(was == out);) {
      was = out;
      for (const Block &m : Merged)
        if (m.Meets(out))
          take(m);
    }
    return out;
  }
};

Grid GridOf(xmlNode *table) {
  Grid g;
  for (xmlNode *c = Child(Child(table, Ns::A, "tblGrid"), Ns::A, "gridCol"); c; c = DOCX::Next(c, Ns::A, "gridCol"))
    g.Columns.push_back(c);
  for (xmlNode *r = Child(table, Ns::A, "tr"); r; r = DOCX::Next(r, Ns::A, "tr")) {
    g.Rows.push_back(r);
    g.Cells.emplace_back();
    for (xmlNode *c = Child(r, Ns::A, "tc"); c && g.Cells.back().size() < g.Columns.size(); c = DOCX::Next(c, Ns::A, "tc"))
      g.Cells.back().push_back(c);
  }
  const uint32_t rows = static_cast<uint32_t>(g.Rows.size()), columns = static_cast<uint32_t>(g.Columns.size());
  for (uint32_t r = 0; r < rows; ++r)
    for (uint32_t c = 0; c < g.Cells[r].size(); ++c) {
      const xmlNode *cell = g.Cells[r][c];
      if (Flag(cell, "hMerge") || Flag(cell, "vMerge"))
        continue;
      const Block b{r, c, static_cast<uint32_t>(std::clamp(GetLong(cell, "rowSpan"), 1L, long(rows - r))),
                    static_cast<uint32_t>(std::clamp(GetLong(cell, "gridSpan"), 1L, long(columns - c)))};
      if ((b.Rows > 1 || b.Columns > 1) &&
          std::none_of(g.Merged.begin(), g.Merged.end(), [&](const Block &m) { return m.Meets(b); }))
        g.Merged.push_back(b);
    }
  return g;
}

// The marks that say which cells are merged, as g has them.
void WriteMerged(const Grid &g) {
  for (const auto &row : g.Cells)
    for (xmlNode *cell : row)
      for (const char *name : {"gridSpan", "rowSpan", "hMerge", "vMerge"})
        xmlUnsetProp(cell, X(name));
  for (const Block &b : g.Merged)
    for (uint32_t r = b.Row; r < b.Bottom(); ++r)
      for (uint32_t c = b.Column; c < b.Right(); ++c) {
        xmlNode *cell = g.Cells[r][c];
        if (r == b.Row && b.Rows > 1)
          SetLong(cell, "rowSpan", b.Rows);
        if (c == b.Column && b.Columns > 1)
          SetLong(cell, "gridSpan", b.Columns);
        if (c > b.Column)
          SetLong(cell, "hMerge", 1);
        if (r > b.Row)
          SetLong(cell, "vMerge", 1);
      }
}

xmlNode *New(const xmlNode *near, const char *name) { return xmlNewDocNode(near->doc, near->ns, X(name), nullptr); }

// A cell's text body, made if it has none.
xmlNode *BodyOf(xmlNode *cell) {
  xmlNode *body = Child(cell, Ns::A, "txBody");
  if (!body) {
    body = New(cell, "txBody");
    xmlAddChild(body, New(cell, "bodyPr"));
    if (cell->children)
      xmlAddPrevSibling(cell->children, body);
    else
      xmlAddChild(cell, body);
  }
  if (!Child(body, Ns::A, "p"))
    xmlAddChild(body, New(cell, "p"));
  return body;
}

// A copy of a row, column or cell, without the ids that are its own.
xmlNode *CopyOf(xmlNode *n) {
  xmlNode *copy = xmlDocCopyNode(n, n->doc, 1);
  DropChildren(copy, {"extLst"});
  return copy;
}

bool HasText(xmlNode *cell, uint32_t slide) {
  const xmlNode *body = Child(cell, Ns::A, "txBody");
  uint32_t count = 0;
  for (const xmlNode *p = Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p"), ++count) {
    std::string text;
    PPTX::PiecesOf(p, slide, text);
    if (!text.empty())
      return true;
  }
  return count > 1;
}

xmlNode *FrameOf(xmlNode *table) {
  xmlNode *n = table;
  while (n && !DOCX::Is(n, Ns::P, "graphicFrame"))
    n = n->parent;
  return n;
}

} // namespace

// ---------------------------------------------------------------------------
// Finding

xmlNode *SlideText::CellOf(uint32_t paragraph) {
  const uint32_t slide = SlideOf(paragraph);
  const uint32_t body = IndexOf(slide).Body[paragraph - m_Starts[slide]];
  xmlNode *cell = m_Slides.TextBodies(slide)[body]->parent;
  return IsA(cell, "tc") && IsA(cell->parent, "tr") && IsA(cell->parent->parent, "tbl") ? cell : nullptr;
}

SlideText::Stretch SlideText::TextIn(uint32_t slide, const xmlNode *cell) {
  const std::vector<xmlNode *> bodies = m_Slides.TextBodies(slide);
  const Index &index = IndexOf(slide);
  for (uint32_t b = 0; b < bodies.size(); ++b)
    if (bodies[b]->parent == cell) {
      const uint32_t last = index.BodyStart[b + 1] - 1;
      return {{m_Starts[slide] + index.BodyStart[b], 0},
              {m_Starts[slide] + last, static_cast<uint32_t>(index.Texts[last].size())}};
    }
  return {{~0u, 0}, {~0u, 0}};
}

std::vector<SlideText::Stretch> SlideText::CellsBetween(Position from, Position to) {
  if (from.Paragraph == to.Paragraph || from.Paragraph >= Total() || to.Paragraph >= Total())
    return {};
  const uint32_t slide = SlideOf(from.Paragraph);
  if (SlideOf(to.Paragraph) != slide)
    return {};
  xmlNode *a = CellOf(from.Paragraph), *b = a ? CellOf(to.Paragraph) : nullptr;
  if (!b || a == b || a->parent->parent != b->parent->parent)
    return {};
  const Grid g = GridOf(a->parent->parent);
  Block first, last;
  if (!g.Find(a, first) || !g.Find(b, last))
    return {};
  const Block all = g.Around(first, last);
  std::vector<Stretch> out;
  for (uint32_t r = all.Row; r < all.Bottom(); ++r)
    for (uint32_t c = all.Column; c < all.Right() && c < g.Cells[r].size(); ++c)
      if (const Block own = g.At(r, c); own.Row == r && own.Column == c)
        if (const Stretch text = TextIn(slide, g.Cells[r][c]); text.first.Paragraph != ~0u)
          out.push_back(text);
  return out;
}

std::vector<SlideText::Stretch> SlideText::StretchesOf(Position from, Position to) {
  std::vector<Stretch> out = CellsBetween(from, to);
  if (out.empty() && Order(from, to))
    out.emplace_back(from, to);
  return out;
}

bool SlideText::TableAt(Position at, TableCell &out) {
  if (Total() == 0)
    return false;
  xmlNode *cell = CellOf(Clamp(at).Paragraph);
  if (!cell)
    return false;
  const Grid g = GridOf(cell->parent->parent);
  Block b;
  if (!g.Find(cell, b))
    return false;
  out.Row = b.Row;
  out.Column = b.Column;
  out.Span = b.Columns;
  out.Rows = static_cast<uint32_t>(g.Rows.size());
  out.Columns = static_cast<uint32_t>(g.Columns.size());
  return true;
}

bool SlideText::CellText(Position at, int step, Position &start, Position &end) {
  if (Total() == 0)
    return false;
  at = Clamp(at);
  xmlNode *cell = CellOf(at.Paragraph);
  if (!cell)
    return false;
  // Merged cells are one: those with text of their own, in reading order.
  const uint32_t slide = SlideOf(at.Paragraph);
  std::vector<xmlNode *> cells;
  for (xmlNode *body : m_Slides.TextBodies(slide))
    if (IsA(body->parent, "tc") && body->parent->parent && body->parent->parent->parent == cell->parent->parent)
      cells.push_back(body->parent);
  const long to = std::find(cells.begin(), cells.end(), cell) - cells.begin() + step;
  if (to < 0 || to >= static_cast<long>(cells.size()))
    return false;
  std::tie(start, end) = TextIn(slide, cells[static_cast<size_t>(to)]);
  return true;
}

// ---------------------------------------------------------------------------
// Changing

void SlideText::FitTable(uint32_t slide, xmlNode *table) {
  Forget(slide);
  const Grid g = GridOf(table);
  std::map<const xmlNode *, const PPTX::LaidBody *> laid;
  for (const PPTX::LaidBody &body : ViewOf(slide).Bodies)
    laid[body.Element->parent] = &body;
  double width = 0, height = 0; // EMUs
  bool changed = false;
  for (const xmlNode *c : g.Columns)
    width += static_cast<double>(GetLong(c, "w"));
  for (uint32_t r = 0; r < g.Rows.size(); ++r) {
    const long was = GetLong(g.Rows[r], "h");
    double h = static_cast<double>(was);
    for (uint32_t c = 0; c < g.Cells[r].size(); ++c)
      if (auto it = laid.find(g.Cells[r][c]); it != laid.end() && g.At(r, c).Rows == 1)
        h = std::max(h, it->second->H * 12700);
    if (h - static_cast<double>(was) > 635) { // A twentieth of a point
      SetLong(g.Rows[r], "h", std::lround(h));
      changed = true;
    }
    height += static_cast<double>(GetLong(g.Rows[r], "h"));
  }
  if (xmlNode *ext = Child(Child(FrameOf(table), Ns::P, "xfrm"), Ns::A, "ext"); ext && width < 2e9 && height < 2e9) {
    for (const auto &[name, value] : {std::pair{"cx", width}, {"cy", height}})
      if (std::fabs(static_cast<double>(GetLong(ext, name)) - value) > 635) {
        SetLong(ext, name, std::lround(value));
        changed = true;
      }
  }
  if (changed)
    Forget(slide);
}

bool SlideText::EditTable(Position from, Position to, TableEdit what, Position &caret, std::string &error) {
  if (Total() == 0) {
    error = "There's no table here";
    return false;
  }
  from = Clamp(from);
  to = Clamp(to);
  caret = from;
  const uint32_t slide = SlideOf(from.Paragraph);
  xmlNode *cell = CellOf(from.Paragraph), *other = SlideOf(to.Paragraph) == slide ? CellOf(to.Paragraph) : nullptr;
  if (!cell) {
    error = "The caret isn't in a table";
    return false;
  }
  xmlNode *table = cell->parent->parent;
  if (!other || other->parent->parent != table)
    other = cell;
  Grid g = GridOf(table);
  Block a, b;
  if (!g.Even() || !g.Find(cell, a) || !g.Find(other, b)) {
    error = "This table's rows are uneven, so it can't be changed";
    return false;
  }
  const Block chosen = g.Around(a, b);
  const uint32_t rows = static_cast<uint32_t>(g.Rows.size()), columns = static_cast<uint32_t>(g.Columns.size());
  if ((what == TableEdit::DeleteRows && chosen.Rows == rows) ||
      (what == TableEdit::DeleteColumns && chosen.Columns == columns))
    what = TableEdit::DeleteTable;

  uint32_t row = chosen.Row, column = chosen.Column; // Where the caret goes
  switch (what) {
  case TableEdit::RowAbove:
  case TableEdit::RowBelow: {
    const bool above = what == TableEdit::RowAbove;
    const uint32_t like = above ? chosen.Row : chosen.Bottom() - 1, at = above ? chosen.Row : chosen.Bottom();
    xmlNode *made = CopyOf(g.Rows[like]);
    if (above)
      xmlAddPrevSibling(g.Rows[like], made);
    else
      xmlAddNextSibling(g.Rows[like], made);
    Tidy(made);
    std::vector<xmlNode *> cells;
    for (xmlNode *c = Child(made, Ns::A, "tc"); c; c = DOCX::Next(c, Ns::A, "tc"))
      cells.push_back(c);
    cells.resize(columns); // (Even: it has them all)
    for (xmlNode *c : cells)
      EmptyBody(BodyOf(c), slide);
    std::vector<Block> across;
    for (Block &m : g.Merged) {
      if (m.Rows == 1 && m.Row == like)
        across.push_back({at, m.Column, 1, m.Columns}); // Cells merged as the row's are
      if (m.Row >= at)
        ++m.Row;
      else if (m.Bottom() > at)
        ++m.Rows;
    }
    g.Merged.insert(g.Merged.end(), across.begin(), across.end());
    g.Rows.insert(g.Rows.begin() + at, made);
    g.Cells.insert(g.Cells.begin() + at, std::move(cells));
    row = at;
    column = a.Column;
    break;
  }
  case TableEdit::ColumnLeft:
  case TableEdit::ColumnRight: {
    const bool left = what == TableEdit::ColumnLeft;
    const uint32_t like = left ? chosen.Column : chosen.Right() - 1, at = left ? chosen.Column : chosen.Right();
    double total = 0;
    for (const xmlNode *c : g.Columns)
      total += static_cast<double>(GetLong(c, "w"));
    auto put = [&](xmlNode *next, xmlNode *n) { left ? xmlAddPrevSibling(next, n) : xmlAddNextSibling(next, n); };
    xmlNode *made = CopyOf(g.Columns[like]);
    put(g.Columns[like], made);
    Tidy(made);
    g.Columns.insert(g.Columns.begin() + at, made);
    for (auto &cells : g.Cells) {
      xmlNode *c = CopyOf(cells[like]);
      put(cells[like], c);
      Tidy(c);
      EmptyBody(BodyOf(c), slide);
      cells.insert(cells.begin() + at, c);
    }
    std::vector<Block> down;
    for (Block &m : g.Merged) {
      if (m.Columns == 1 && m.Column == like)
        down.push_back({m.Row, at, m.Rows, 1});
      if (m.Column >= at)
        ++m.Column;
      else if (m.Right() > at)
        ++m.Columns;
    }
    g.Merged.insert(g.Merged.end(), down.begin(), down.end());
    // As wide as the slide has room for: past that, every column gives.
    const double now = total + static_cast<double>(GetLong(made, "w"));
    const double x = static_cast<double>(GetLong(Child(Child(FrameOf(table), Ns::P, "xfrm"), Ns::A, "off"), "x"));
    const double room = std::max(total, m_Slides.GetPageSize(slide).Width * 12700.0 - x);
    if (now > room && now > 0)
      for (xmlNode *c : g.Columns)
        SetLong(c, "w", std::max(1L, std::lround(static_cast<double>(GetLong(c, "w")) * room / now)));
    row = a.Row;
    column = at;
    break;
  }
  case TableEdit::DeleteRows:
  case TableEdit::DeleteColumns: {
    const bool isRows = what == TableEdit::DeleteRows;
    const uint32_t first = isRows ? chosen.Row : chosen.Column, count = isRows ? chosen.Rows : chosen.Columns;
    // (Around cut through no block the chosen cells are in, but others
    // reach across the same rows or columns.)
    for (Block &m : g.Merged) {
      uint32_t &start = isRows ? m.Row : m.Column, &size = isRows ? m.Rows : m.Columns;
      const uint32_t lo = std::max(start, first), hi = std::min(start + size, first + count);
      if (lo < hi && hi - lo < size && start >= first) {
        // Its first cell, with its text, goes where the block now starts.
        xmlNode *&from = g.Cells[m.Row][m.Column];
        xmlNode *&into = isRows ? g.Cells[first + count][m.Column] : g.Cells[m.Row][first + count];
        xmlNode *mark = xmlNewDocComment(table->doc, X(""));
        xmlAddPrevSibling(from, mark);
        xmlReplaceNode(into, from);
        xmlReplaceNode(mark, into);
        xmlFreeNode(mark);
        Settle(from);
        Settle(into);
        std::swap(from, into);
      }
      const uint32_t gone = lo < hi ? hi - lo : 0;
      if (start >= first + count)
        start -= count;
      else if (start >= first)
        start = first;
      size -= gone;
    }
    std::erase_if(g.Merged, [](const Block &m) { return m.Rows * m.Columns <= 1; });
    if (isRows) {
      for (uint32_t r = first; r < first + count; ++r)
        Remove(g.Rows[r]);
      g.Rows.erase(g.Rows.begin() + first, g.Rows.begin() + first + count);
      g.Cells.erase(g.Cells.begin() + first, g.Cells.begin() + first + count);
      row = std::min(first, rows - count - 1);
      column = a.Column;
    } else {
      for (auto &cells : g.Cells) {
        for (uint32_t c = first; c < first + count; ++c)
          Remove(cells[c]);
        cells.erase(cells.begin() + first, cells.begin() + first + count);
      }
      for (uint32_t c = first; c < first + count; ++c)
        Remove(g.Columns[c]);
      g.Columns.erase(g.Columns.begin() + first, g.Columns.begin() + first + count);
      row = a.Row;
      column = std::min(first, columns - count - 1);
    }
    break;
  }
  case TableEdit::DeleteTable: {
    xmlNode *frame = FrameOf(table);
    if (!frame || !RemoveFrame) {
      error = "This table can't be deleted";
      return false;
    }
    if (!RemoveFrame(slide, frame, error))
      return false;
    caret = Clamp(from);
    return true;
  }
  case TableEdit::MergeCells: {
    if (chosen == a)
      return true;
    xmlNode *body = BodyOf(g.Cells[chosen.Row][chosen.Column]);
    bool empty = !HasText(g.Cells[chosen.Row][chosen.Column], slide);
    for (uint32_t r = chosen.Row; r < chosen.Bottom(); ++r)
      for (uint32_t c = chosen.Column; c < chosen.Right(); ++c) {
        xmlNode *from = g.Cells[r][c];
        if ((r == chosen.Row && c == chosen.Column) || !HasText(from, slide))
          continue;
        if (std::exchange(empty, false))
          DropChildren(body, {"p"});
        for (xmlNode *p = Child(BodyOf(from), Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
          xmlNode *copy = xmlDocCopyNode(p, p->doc, 1);
          xmlAddChild(body, copy);
          Tidy(copy);
        }
        EmptyBody(BodyOf(from), slide);
      }
    std::erase_if(g.Merged, [&](const Block &m) { return m.Meets(chosen); });
    g.Merged.push_back(chosen);
    break;
  }
  case TableEdit::SplitCells: {
    bool any = false;
    for (const Block &m : g.Merged) {
      if (!m.Meets(chosen))
        continue;
      any = true;
      // Text left in the cells that were covered was never seen.
      for (uint32_t r = m.Row; r < m.Bottom(); ++r)
        for (uint32_t c = m.Column; c < m.Right(); ++c)
          if (r != m.Row || c != m.Column)
            EmptyBody(BodyOf(g.Cells[r][c]), slide);
    }
    if (!any)
      return true;
    std::erase_if(g.Merged, [&](const Block &m) { return m.Meets(chosen); });
    break;
  }
  }

  WriteMerged(g);
  FitTable(slide, table);
  const Block target = g.At(row, column);
  bool newStep = false;
  if (!Finish({slide}, false, false, newStep, error))
    return false;
  caret = TextIn(slide, g.Cells[target.Row][target.Column]).first;
  if (caret.Paragraph == ~0u)
    caret = Clamp(from);
  return true;
}

bool SlideText::SetCellShading(Position from, Position to, std::optional<uint32_t> color, std::string &error) {
  const std::vector<Stretch> stretches = StretchesOf(from, to);
  std::vector<xmlNode *> cells;
  for (const Stretch &s : stretches)
    if (xmlNode *cell = CellOf(s.first.Paragraph))
      cells.push_back(cell);
  if (cells.empty()) {
    error = "The caret isn't in a table";
    return false;
  }
  const uint32_t slide = SlideOf(stretches.front().first.Paragraph);
  const Palette theme = m_Slides.ThemeColours(slide);
  for (xmlNode *cell : cells) {
    xmlNode *props = Child(cell, Ns::A, "tcPr");
    if (!props) {
      props = New(cell, "tcPr");
      PutBefore(cell, props, {"extLst"});
    }
    DropChildren(props, {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"});
    PutBefore(props, ColourElement(props, "solidFill", color, theme), {"headers", "extLst"});
  }
  bool newStep = false;
  return Finish({slide}, false, false, newStep, error);
}

} // namespace PPTXEdit
