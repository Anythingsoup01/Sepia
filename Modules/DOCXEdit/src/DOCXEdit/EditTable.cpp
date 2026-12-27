// Tables, as Word writes them: a w:tbl with its grid of column widths
// (w:tblGrid), rows (w:tr) and cells (w:tc), each cell as wide as the grid
// columns it spans (w:gridSpan), and merged down with w:vMerge. Rows and
// columns are added by copying their neighbours' formatting, without their
// text; the grid and the cells' widths are kept in step.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace DOCXEdit {

using DocumentCore::TableCell;
using DocumentCore::TableEdit;
using DOCX::Paragraph;

namespace {

// A table as its grid: its rows, and its cells in reading order with the
// grid columns they cover.
struct Grid {
  struct Cell {
    xmlNode *Node = nullptr;
    uint32_t Row = 0, Column = 0, Span = 1;
  };
  xmlNode *Table = nullptr;
  std::vector<xmlNode *> Rows;
  std::vector<Cell> Cells;
  std::vector<long> Widths; // Twips

  const Cell *Find(const xmlNode *tc) const {
    for (const Cell &c : Cells)
      if (c.Node == tc)
        return &c;
    return nullptr;
  }
  // The cell in a row covering a grid column.
  const Cell *At(uint32_t row, uint32_t column) const {
    for (const Cell &c : Cells)
      if (c.Row == row && c.Column <= column && column < c.Column + c.Span)
        return &c;
    return nullptr;
  }
  uint32_t Columns() const {
    uint32_t n = static_cast<uint32_t>(Widths.size());
    for (const Cell &c : Cells)
      n = std::max(n, c.Column + c.Span);
    return n;
  }
};

long Number(const std::string &s, long otherwise) {
  if (s.empty())
    return otherwise;
  char *end = nullptr;
  const long v = std::strtol(s.c_str(), &end, 10);
  return end == s.c_str() ? otherwise : v;
}

Grid GridOf(xmlNode *tbl) {
  Grid g;
  g.Table = tbl;
  for (xmlNode *col = Wml::FirstElement(Wml::Child(tbl, "tblGrid")); col; col = Wml::NextElement(col))
    if (Wml::Is(col, "gridCol"))
      g.Widths.push_back(Number(Wml::Val(col, "w"), 0));
  for (xmlNode *tr = Wml::FirstElement(tbl); tr; tr = Wml::NextElement(tr)) {
    if (!Wml::Is(tr, "tr"))
      continue;
    const uint32_t row = static_cast<uint32_t>(g.Rows.size());
    g.Rows.push_back(tr);
    uint32_t column = static_cast<uint32_t>(
        std::max(0L, Number(Wml::Val(Wml::Child(Wml::Child(tr, "trPr"), "gridBefore")), 0)));
    for (xmlNode *tc = Wml::FirstElement(tr); tc; tc = Wml::NextElement(tc)) {
      if (!Wml::Is(tc, "tc"))
        continue;
      const uint32_t span = static_cast<uint32_t>(std::clamp(
          Number(Wml::Val(Wml::Child(Wml::Child(tc, "tcPr"), "gridSpan")), 1), 1L, 63L));
      g.Cells.push_back({tc, row, column, span});
      column += span;
    }
  }
  return g;
}

// Merged into the cell above it (w:vMerge without "restart").
bool Continues(const xmlNode *tc) {
  xmlNode *v = Wml::Child(Wml::Child(const_cast<xmlNode *>(tc), "tcPr"), "vMerge");
  return v && Wml::Val(v) != "restart";
}

bool Inside(const xmlNode *n, const xmlNode *outer) {
  for (; n; n = n->parent)
    if (n == outer)
      return true;
  return false;
}

xmlNode *FirstParagraph(xmlNode *n) {
  for (xmlNode *c = n ? n->children : nullptr; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE)
      continue;
    if (Wml::Is(c, "p"))
      return c;
    if (Wml::Is(c, "tcPr") || Wml::Is(c, "tblPr") || Wml::Is(c, "trPr") || Wml::Is(c, "tblGrid"))
      continue;
    if (xmlNode *found = FirstParagraph(c))
      return found;
  }
  return nullptr;
}

void RemoveIds(xmlNode *n) {
  for (xmlAttr *a = n->properties; a;) {
    xmlAttr *next = a->next;
    const char *name = reinterpret_cast<const char *>(a->name);
    if (!std::strcmp(name, "paraId") || !std::strcmp(name, "textId"))
      xmlRemoveProp(a);
    a = next;
  }
}

// A cell with only its properties and one empty paragraph, formatted as
// its first paragraph was; change tracking taken out.
void EmptyCell(xmlNode *tc) {
  xmlNode *first = FirstParagraph(tc);
  xmlNode *shell = first ? Wml::Shell(first) : Wml::New(tc, "p");
  if (xmlNode *pPr = Wml::Child(shell, "pPr")) {
    Wml::RemoveProperty(pPr, "pPrChange");
    Wml::RemoveProperty(pPr, "sectPr");
    if (xmlNode *mark = Wml::Child(pPr, "rPr"))
      for (const char *name : {"ins", "del", "moveFrom", "moveTo", "rPrChange"})
        Wml::RemoveProperty(mark, name);
  }
  for (xmlNode *c = tc->children; c;) {
    xmlNode *next = c->next;
    if (!Wml::Is(c, "tcPr"))
      Wml::Remove(c);
    c = next;
  }
  if (xmlNode *tcPr = Wml::Child(tc, "tcPr"))
    for (const char *name : {"cellIns", "cellDel", "cellMerge", "tcPrChange"})
      Wml::RemoveProperty(tcPr, name);
  Wml::Append(shell, tc);
}

// A cell holding one paragraph with nothing in it.
bool IsEmptyCell(xmlNode *tc) {
  int blocks = 0;
  for (xmlNode *c = Wml::FirstElement(tc); c; c = Wml::NextElement(c)) {
    if (Wml::Is(c, "tcPr"))
      continue;
    if (!Wml::Is(c, "p") || !Wml::IsEmpty(c))
      return false;
    ++blocks;
  }
  return blocks <= 1;
}

// Moves a cell's paragraphs and tables to the end of another's.
void MoveContent(xmlNode *from, xmlNode *to) {
  if (IsEmptyCell(from))
    return;
  if (IsEmptyCell(to))
    for (xmlNode *c = to->children; c;) {
      xmlNode *next = c->next;
      if (!Wml::Is(c, "tcPr"))
        Wml::Remove(c);
      c = next;
    }
  for (xmlNode *c = from->children; c;) {
    xmlNode *next = c->next;
    if (c->type == XML_ELEMENT_NODE && !Wml::Is(c, "tcPr"))
      Wml::Append(c, to);
    c = next;
  }
  Wml::Append(Wml::New(from, "p"), from);
}

void SetSpan(xmlNode *tc, uint32_t span) {
  xmlNode *tcPr = Wml::Properties(tc, true);
  if (span <= 1)
    Wml::RemoveProperty(tcPr, "gridSpan");
  else
    Wml::SetVal(Wml::Property(tcPr, "gridSpan"), std::to_string(span));
}

// Each cell as wide as the grid columns it spans, and the table as wide as
// its grid if its width is set in twips.
void FitCells(xmlNode *tbl) {
  const Grid g = GridOf(tbl);
  long total = 0;
  for (long w : g.Widths)
    total += w;
  for (const Grid::Cell &c : g.Cells) {
    long w = 0;
    for (uint32_t i = c.Column; i < c.Column + c.Span && i < g.Widths.size(); ++i)
      w += g.Widths[i];
    xmlNode *tcW = Wml::Property(Wml::Properties(c.Node, true), "tcW");
    Wml::SetVal(tcW, std::to_string(w), "w");
    Wml::SetVal(tcW, "dxa", "type");
  }
  xmlNode *tblW = Wml::Child(Wml::Child(tbl, "tblPr"), "tblW");
  if (tblW && Wml::Val(tblW, "type") == "dxa")
    Wml::SetVal(tblW, std::to_string(total), "w");
}

// The grid narrowed to a width if it's wider.
void FitWidth(xmlNode *tbl, long width) {
  std::vector<xmlNode *> cols;
  long total = 0;
  for (xmlNode *col = Wml::FirstElement(Wml::Child(tbl, "tblGrid")); col; col = Wml::NextElement(col))
    if (Wml::Is(col, "gridCol")) {
      cols.push_back(col);
      total += Number(Wml::Val(col, "w"), 0);
    }
  if (width <= 0 || total <= width)
    return;
  for (xmlNode *col : cols)
    Wml::SetVal(col, std::to_string(Number(Wml::Val(col, "w"), 0) * width / total), "w");
}

// An element from Word XML, in near's document (not linked in yet).
xmlNode *Fragment(xmlNode *near, const std::string &xml) {
  xmlNode *root = xmlDocGetRootElement(near->doc);
  if (!root || !root->ns || !root->ns->href)
    return nullptr;
  const std::string wrapped = "<w:x xmlns:w=\"" +
                              std::string(reinterpret_cast<const char *>(root->ns->href)) +
                              "\">" + xml + "</w:x>";
  xmlDoc *tmp = xmlReadMemory(wrapped.c_str(), static_cast<int>(wrapped.size()), nullptr,
                              nullptr, XML_PARSE_NONET);
  if (!tmp)
    return nullptr;
  xmlNode *n = xmlDocCopyNode(Wml::FirstElement(xmlDocGetRootElement(tmp)), near->doc, 1);
  xmlFreeDoc(tmp);
  return n;
}

bool IsStrictWord(const xmlNode *n) {
  return n && n->ns && n->ns->href &&
         !std::strcmp(reinterpret_cast<const char *>(n->ns->href),
                      "http://purl.oclc.org/ooxml/wordprocessingml/main");
}

} // namespace

// ---------------------------------------------------------------------------
// Positions

TextPosition EditDocument::StartOf(xmlNode *element) {
  for (uint32_t k = 0; k < Count(); ++k)
    if (Inside(Para(k).Element, element))
      return {k, Para(k).Lead};
  return {0, 0};
}

TextPosition EditDocument::EndOf(xmlNode *element) {
  for (uint32_t k = Count(); k-- > 0;)
    if (Inside(Para(k).Element, element))
      return {k, static_cast<uint32_t>(Para(k).Text.size())};
  return {0, 0};
}

long EditDocument::TextWidth(uint32_t k) { return WidthAround(Para(k).Element, k); }

long EditDocument::WidthAround(xmlNode *n, uint32_t k) {
  const Paragraph &p = Para(k);
  if (xmlNode *tc = Wml::Ancestor(n, "tc")) {
    xmlNode *tcW = Wml::Child(Wml::Child(tc, "tcPr"), "tcW");
    const std::string type = Wml::Val(tcW, "type");
    const long w = Number(Wml::Val(tcW, "w"), 0);
    if (w > 0 && (type.empty() || type == "dxa"))
      return std::max(w - 216, 720L);
  }
  const DOCX::Section &s = m_Body.Sections[std::min<size_t>(p.Section, m_Body.Sections.size() - 1)];
  return std::max(static_cast<long>((s.Width - s.Left - s.Right) * 20.0f), 1440L);
}

bool EditDocument::TableAt(TextPosition at, TableCell &out) {
  if (m_Editable.empty())
    return false;
  at = Clamp(at);
  xmlNode *tc = Wml::Ancestor(Para(at.Paragraph).Element, "tc");
  xmlNode *tbl = Wml::Ancestor(tc, "tbl");
  if (!tbl)
    return false;
  const Grid g = GridOf(tbl);
  const Grid::Cell *c = g.Find(tc);
  if (!c)
    return false;
  out.Row = c->Row;
  out.Column = c->Column;
  out.Span = c->Span;
  out.Rows = static_cast<uint32_t>(g.Rows.size());
  out.Columns = g.Columns();
  return true;
}

bool EditDocument::CellText(TextPosition at, int step, TextPosition &start, TextPosition &end) {
  if (m_Editable.empty())
    return false;
  at = Clamp(at);
  xmlNode *tc = Wml::Ancestor(Para(at.Paragraph).Element, "tc");
  xmlNode *tbl = Wml::Ancestor(tc, "tbl");
  if (!tbl)
    return false;
  const Grid g = GridOf(tbl);
  int index = -1;
  for (size_t i = 0; i < g.Cells.size(); ++i)
    if (g.Cells[i].Node == tc)
      index = static_cast<int>(i);
  if (index < 0)
    return false;
  // Cells merged into the one above are passed over, as in Word.
  const int direction = step < 0 ? -1 : 1;
  for (int left = std::abs(step); left > 0;) {
    index += direction;
    if (index < 0 || index >= static_cast<int>(g.Cells.size()))
      return false;
    if (!Continues(g.Cells[index].Node))
      --left;
  }
  start = StartOf(g.Cells[index].Node);
  end = EndOf(g.Cells[index].Node);
  return true;
}

// ---------------------------------------------------------------------------
// Making tables

std::string EditDocument::TableGridStyle(std::string &error) {
  const std::string part = StylesPart(error);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  if (!doc)
    return {};
  xmlNode *root = xmlDocGetRootElement(doc);
  std::set<std::string> ids;
  for (xmlNode *s = Wml::FirstElement(root); s; s = Wml::NextElement(s)) {
    if (!Wml::Is(s, "style"))
      continue;
    ids.insert(Wml::Val(s, "styleId"));
    std::string name = Wml::Val(Wml::Child(s, "name"));
    std::transform(name.begin(), name.end(), name.begin(), ::tolower);
    if (Wml::Val(s, "type") == "table" && name == "table grid")
      return Wml::Val(s, "styleId");
  }
  // Word's, as Word 2013 and later write it: lines round every cell, no
  // space after its paragraphs.
  std::string id = "TableGrid";
  while (ids.count(id))
    id += "1";
  const bool strict = IsStrictWord(root);
  std::string borders;
  for (const char *side : {"top", strict ? "start" : "left", "bottom", strict ? "end" : "right",
                           "insideH", "insideV"})
    borders += std::string("<w:") + side +
               " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>";
  const std::string xml =
      "<w:style w:type=\"table\" w:styleId=\"" + id +
      "\"><w:name w:val=\"Table Grid\"/><w:uiPriority w:val=\"39\"/>"
      "<w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
      "<w:tblPr><w:tblBorders>" +
      borders + "</w:tblBorders><w:tblCellMar><w:" + (strict ? "start" : "left") +
      " w:w=\"108\" w:type=\"dxa\"/><w:" + (strict ? "end" : "right") +
      " w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr></w:style>";
  xmlNode *style = Fragment(root, xml);
  if (!style) {
    error = "A style for the table couldn't be made";
    return {};
  }
  Touch(part);
  Wml::Append(style, root);
  xmlReconciliateNs(doc, style);
  return id;
}

bool EditDocument::InsertTable(TextPosition at, uint32_t rows, uint32_t columns,
                               TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  at = Clamp(at);
  caret = at;
  rows = std::clamp(rows, 1u, 500u);
  columns = std::clamp(columns, 1u, 63u); // Word's most
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(at, at);
  std::string styleError;
  const std::string style = TableGridStyle(styleError);
  const uint32_t k = at.Paragraph;
  Paragraph &p = Para(k);
  xmlNode *e = p.Element;
  m_Changed.insert(e);
  const long width = TextWidth(k);
  const long column = std::max(width / static_cast<long>(columns), 144L);

  std::string xml = "<w:tbl><w:tblPr>";
  if (!style.empty())
    xml += "<w:tblStyle w:val=\"" + style + "\"/>";
  xml += "<w:tblW w:w=\"0\" w:type=\"auto\"/>";
  if (style.empty()) {
    xml += "<w:tblBorders>";
    for (const char *side : {"top", "left", "bottom", "right", "insideH", "insideV"})
      xml += std::string("<w:") + side + " w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>";
    xml += "</w:tblBorders>";
  }
  xml += "<w:tblLook w:val=\"04A0\" w:firstRow=\"1\" w:lastRow=\"0\" w:firstColumn=\"1\" "
         "w:lastColumn=\"0\" w:noHBand=\"0\" w:noVBand=\"1\"/></w:tblPr><w:tblGrid>";
  for (uint32_t c = 0; c < columns; ++c)
    xml += "<w:gridCol w:w=\"" + std::to_string(column) + "\"/>";
  xml += "</w:tblGrid>";
  std::string row = "<w:tr>";
  for (uint32_t c = 0; c < columns; ++c)
    row += "<w:tc><w:tcPr><w:tcW w:w=\"" + std::to_string(column) +
           "\" w:type=\"dxa\"/></w:tcPr><w:p/></w:tc>";
  row += "</w:tr>";
  for (uint32_t r = 0; r < rows; ++r)
    xml += row;
  xml += "</w:tbl>";
  xmlNode *tbl = Fragment(e, xml);
  if (!tbl) {
    Abandon(newStep);
    error = "The table couldn't be made";
    return false;
  }

  // Before the paragraph, after it, or between its halves.
  const bool lastPiece = k + 1 >= Count() || Para(k + 1).Element != e;
  if (at.Offset <= p.Lead && !p.BreakBefore) {
    Wml::InsertBefore(tbl, e);
  } else {
    if (!(at.Offset >= p.Text.size() && lastPiece))
      SplitAt(k, at.Offset);
    Wml::InsertAfter(tbl, e);
    // A table is followed by a paragraph, in a cell and at the end.
    xmlNode *next = Wml::NextElement(tbl);
    if (!next || !Wml::Is(next, "p")) {
      xmlNode *after = Wml::Shell(e);
      if (xmlNode *pPr = Wml::Child(after, "pPr")) {
        Wml::RemoveProperty(pPr, "sectPr");
        Wml::RemoveProperty(pPr, "numPr");
      }
      Wml::InsertAfter(after, tbl);
    }
  }
  xmlNode *first = FirstParagraph(tbl);
  Commit(newStep);
  caret = StartOf(first);
  return true;
}

// ---------------------------------------------------------------------------
// Changing them

bool EditDocument::EditTable(TextPosition from, TextPosition to, TableEdit what,
                             TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  caret = from;
  xmlNode *c1 = Wml::Ancestor(Para(from.Paragraph).Element, "tc");
  xmlNode *tbl = Wml::Ancestor(c1, "tbl");
  if (!tbl) {
    error = "The caret isn't in a table";
    return false;
  }
  // The selection's end, in the same table (it may be in a table in one of
  // its cells).
  xmlNode *c2 = Wml::Ancestor(Para(to.Paragraph).Element, "tc");
  while (c2 && Wml::Ancestor(c2, "tbl") != tbl)
    c2 = Wml::Ancestor(c2->parent, "tc");
  if (!c2)
    c2 = c1;
  Grid g = GridOf(tbl);
  const Grid::Cell *a = g.Find(c1), *b = g.Find(c2);
  if (!a || !b) {
    error = "This table can't be changed here";
    return false;
  }
  const uint32_t r1 = std::min(a->Row, b->Row), r2 = std::max(a->Row, b->Row);
  const uint32_t g1 = std::min(a->Column, b->Column);
  const uint32_t g2 = std::max(a->Column + a->Span, b->Column + b->Span) - 1;
  const uint32_t rows = static_cast<uint32_t>(g.Rows.size()), columns = g.Columns();
  if (what == TableEdit::DeleteRows && r1 == 0 && r2 + 1 >= rows)
    what = TableEdit::DeleteTable;
  if (what == TableEdit::DeleteColumns && g1 == 0 && g2 + 1 >= columns)
    what = TableEdit::DeleteTable;
  if (what == TableEdit::MergeCells && a == b)
    return true;
  if (what == TableEdit::SplitCells) {
    error = "Merged cells can't be split in Word documents yet";
    return false;
  }

  // Checked before anything changes.
  if (what == TableEdit::MergeCells) {
    for (uint32_t r = r1; r <= r2; ++r) {
      bool any = false;
      for (const Grid::Cell &c : g.Cells) {
        if (c.Row != r || c.Column + c.Span <= g1 || c.Column > g2)
          continue;
        any = true;
        if (c.Column < g1 || c.Column + c.Span - 1 > g2) {
          error = "Only whole cells can be merged: choose cells that make a rectangle";
          return false;
        }
        if (Wml::Child(Wml::Child(c.Node, "tcPr"), "vMerge")) {
          error = "Cells already merged down can't be merged again";
          return false;
        }
      }
      if (!any) {
        error = "The cells don't make a rectangle";
        return false;
      }
    }
  }

  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  // Cells change width: every paragraph in the table is laid out again.
  for (uint32_t k = 0; k < Count(); ++k)
    if (Inside(Para(k).Element, tbl))
      m_Changed.insert(Para(k).Element);
  xmlNode *target = nullptr; // Where the caret goes: a cell or a paragraph
  // The width the table has to fit in: its page's, or the cell it's in.
  const long width = WidthAround(tbl->parent, StartOf(tbl).Paragraph);

  switch (what) {
  case TableEdit::RowAbove:
  case TableEdit::RowBelow: {
    xmlNode *source = g.Rows[what == TableEdit::RowAbove ? r1 : r2];
    xmlNode *row = xmlDocCopyNode(source, source->doc, 1);
    RemoveIds(row);
    if (xmlNode *trPr = Wml::Child(row, "trPr"))
      for (const char *name : {"ins", "del", "trPrChange"})
        Wml::RemoveProperty(trPr, name);
    for (xmlNode *tc = Wml::FirstElement(row); tc; tc = Wml::NextElement(tc)) {
      if (!Wml::Is(tc, "tc"))
        continue;
      EmptyCell(tc);
      Wml::RemoveProperty(Wml::Properties(tc, true), "vMerge");
    }
    if (what == TableEdit::RowAbove)
      Wml::InsertBefore(row, source);
    else
      Wml::InsertAfter(row, source);
    // The caret: the new row's cell under it.
    const Grid h = GridOf(tbl);
    const uint32_t r = what == TableEdit::RowAbove ? r1 : r2 + 1;
    const Grid::Cell *c = h.At(r, a->Column);
    target = c ? c->Node : FirstParagraph(row);
    break;
  }
  case TableEdit::ColumnLeft:
  case TableEdit::ColumnRight: {
    const bool left = what == TableEdit::ColumnLeft;
    const uint32_t col = left ? g1 : g2;
    const long w = col < g.Widths.size() && g.Widths[col] > 0 ? g.Widths[col] : 1440;
    std::vector<xmlNode *> made(g.Rows.size(), nullptr);
    for (uint32_t r = 0; r < g.Rows.size(); ++r) {
      const Grid::Cell *c = g.At(r, col);
      if (!c)
        continue;
      // Inside a cell merged across it: that cell gets wider.
      if ((left && c->Column < col) || (!left && c->Column + c->Span - 1 > col)) {
        SetSpan(c->Node, c->Span + 1);
        continue;
      }
      xmlNode *cell = xmlDocCopyNode(c->Node, c->Node->doc, 1);
      EmptyCell(cell);
      xmlNode *tcPr = Wml::Properties(cell, true);
      Wml::RemoveProperty(tcPr, "gridSpan");
      Wml::RemoveProperty(tcPr, "vMerge");
      if (left)
        Wml::InsertBefore(cell, c->Node);
      else
        Wml::InsertAfter(cell, c->Node);
      made[r] = cell;
    }
    xmlNode *gridDef = Wml::Child(tbl, "tblGrid");
    if (!gridDef) {
      gridDef = Wml::New(tbl, "tblGrid");
      Wml::InsertAfter(gridDef, Wml::Properties(tbl, true));
    }
    xmlNode *at = nullptr;
    uint32_t i = 0;
    for (xmlNode *c = Wml::FirstElement(gridDef); c; c = Wml::NextElement(c))
      if (Wml::Is(c, "gridCol") && i++ == col)
        at = c;
    xmlNode *newCol = Wml::New(gridDef, "gridCol");
    Wml::SetVal(newCol, std::to_string(w), "w");
    if (at && left)
      Wml::InsertBefore(newCol, at);
    else if (at)
      Wml::InsertAfter(newCol, at);
    else
      Wml::Append(newCol, gridDef);
    FitWidth(tbl, width);
    FitCells(tbl);
    target = made[a->Row] ? made[a->Row] : c1;
    break;
  }
  case TableEdit::DeleteRows: {
    // A merge started in a row that goes starts in the row after instead.
    if (r2 + 1 < g.Rows.size())
      for (const Grid::Cell &c : g.Cells) {
        if (c.Row != r2 + 1 || !Continues(c.Node))
          continue;
        const Grid::Cell *above = r1 > 0 ? g.At(r1 - 1, c.Column) : nullptr;
        if (!above || !Wml::Child(Wml::Child(above->Node, "tcPr"), "vMerge"))
          Wml::SetVal(Wml::Child(Wml::Child(c.Node, "tcPr"), "vMerge"), "restart");
      }
    const uint32_t after = r2 + 1 < g.Rows.size() ? r2 + 1 : r1 - 1;
    const Grid::Cell *c = g.At(after, a->Column);
    target = c ? c->Node : g.Rows[after];
    for (uint32_t r = r1; r <= r2; ++r)
      Wml::Remove(g.Rows[r]);
    break;
  }
  case TableEdit::DeleteColumns: {
    for (const Grid::Cell &c : g.Cells) {
      const uint32_t lo = std::max(c.Column, g1), hi = std::min(c.Column + c.Span - 1, g2);
      if (lo > hi)
        continue;
      const uint32_t overlap = hi - lo + 1;
      if (overlap >= c.Span)
        Wml::Remove(c.Node);
      else
        SetSpan(c.Node, c.Span - overlap);
    }
    // Rows left with no cells go too.
    for (xmlNode *tr : g.Rows)
      if (!Wml::Child(tr, "tc"))
        Wml::Remove(tr);
    uint32_t i = 0;
    std::vector<xmlNode *> gone;
    for (xmlNode *c = Wml::FirstElement(Wml::Child(tbl, "tblGrid")); c; c = Wml::NextElement(c))
      if (Wml::Is(c, "gridCol")) {
        if (i >= g1 && i <= g2)
          gone.push_back(c);
        ++i;
      }
    for (xmlNode *c : gone)
      Wml::Remove(c);
    FitCells(tbl);
    const Grid h = GridOf(tbl);
    const Grid::Cell *c = h.At(std::min<uint32_t>(a->Row, static_cast<uint32_t>(h.Rows.size()) - 1),
                               g1 > 0 ? g1 - 1 : 0);
    target = c ? c->Node : tbl;
    break;
  }
  case TableEdit::DeleteTable: {
    xmlNode *next = Wml::NextElement(tbl);
    if (!next || !Wml::Is(next, "p")) {
      // Something has to hold the caret: an empty paragraph in its place.
      xmlNode *p = Wml::New(tbl, "p");
      Wml::InsertAfter(p, tbl);
      next = p;
    }
    Wml::Remove(tbl);
    target = next;
    break;
  }
  case TableEdit::SplitCells: // Refused above
    break;
  case TableEdit::MergeCells: {
    xmlNode *top = nullptr;
    for (uint32_t r = r1; r <= r2; ++r) {
      xmlNode *first = nullptr;
      uint32_t span = 0;
      for (const Grid::Cell &c : g.Cells) {
        if (c.Row != r || c.Column + c.Span <= g1 || c.Column > g2)
          continue;
        span += c.Span;
        if (!first) {
          first = c.Node;
          continue;
        }
        MoveContent(c.Node, first);
        Wml::Remove(c.Node);
      }
      SetSpan(first, span);
      if (r2 > r1) {
        xmlNode *v = Wml::Property(Wml::Properties(first, true), "vMerge");
        if (!top) {
          top = first;
          Wml::SetVal(v, "restart");
        } else {
          MoveContent(first, top);
          Wml::RemoveVal(v);
        }
      } else {
        top = first;
      }
    }
    FitCells(tbl);
    target = top;
    break;
  }
  }
  Commit(newStep);
  caret = target ? StartOf(target) : from;
  return true;
}

bool EditDocument::SetCellShading(TextPosition from, TextPosition to,
                                  std::optional<uint32_t> color, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  xmlNode *c1 = Wml::Ancestor(Para(from.Paragraph).Element, "tc");
  xmlNode *tbl = Wml::Ancestor(c1, "tbl");
  if (!tbl) {
    error = "The caret isn't in a table";
    return false;
  }
  xmlNode *c2 = Wml::Ancestor(Para(to.Paragraph).Element, "tc");
  while (c2 && Wml::Ancestor(c2, "tbl") != tbl)
    c2 = Wml::Ancestor(c2->parent, "tc");
  if (!c2)
    c2 = c1;
  const Grid g = GridOf(tbl);
  const Grid::Cell *a = g.Find(c1), *b = g.Find(c2);
  if (!a || !b) {
    error = "This table can't be changed here";
    return false;
  }
  const uint32_t r1 = std::min(a->Row, b->Row), r2 = std::max(a->Row, b->Row);
  const uint32_t g1 = std::min(a->Column, b->Column);
  const uint32_t g2 = std::max(a->Column + a->Span, b->Column + b->Span) - 1;
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  char hex[8];
  if (color)
    std::snprintf(hex, sizeof(hex), "%06X", *color & 0xFFFFFF);
  for (const Grid::Cell &c : g.Cells) {
    if (c.Row < r1 || c.Row > r2 || c.Column + c.Span <= g1 || c.Column > g2)
      continue;
    for (uint32_t k = 0; k < Count(); ++k)
      if (Inside(Para(k).Element, c.Node))
        m_Changed.insert(Para(k).Element);
    xmlNode *tcPr = Wml::Properties(c.Node, true);
    if (!color) {
      Wml::RemoveProperty(tcPr, "shd");
      continue;
    }
    xmlNode *shd = Wml::Property(tcPr, "shd");
    Wml::SetVal(shd, "clear");
    Wml::SetVal(shd, "auto", "color");
    Wml::SetVal(shd, hex, "fill");
    for (const char *name : {"themeFill", "themeFillTint", "themeFillShade"})
      Wml::RemoveVal(shd, name);
  }
  Commit(newStep);
  return true;
}

} // namespace DOCXEdit
