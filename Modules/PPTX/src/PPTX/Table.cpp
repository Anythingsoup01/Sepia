// Tables (a:tbl in a graphic frame): their grid, merged cells, the table
// style's parts (the whole table, banded rows and columns, first and last
// rows and columns) under each cell's own fill and borders, rows grown to
// fit their text.
#include "PPTX/PPTXDocument.h"

#include "DOCX/Xml.h"

#include <cairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PPTX {

using DOCX::Child;
using DOCX::Ns;

namespace {

#include "PPTX/TableStyles.inc"

// PowerPoint's built-in table styles, by their ids, which a table may name
// without the presentation having them written out.
static const struct {
  const char *Id, *Family, *A, *B;
} BuiltInTableStyles[] = {
    {"{2D5ABB26-0587-4C30-8999-92F81FD0307C}", "Themed1None", "", ""},
    {"{3C2FFA5D-87B4-456A-9821-1D502468CF0F}", "Themed1", "accent1", ""},
    {"{284E427A-3D55-4303-BF80-6455036E1DE7}", "Themed1", "accent2", ""},
    {"{69C7853C-536D-4A76-A0AE-DD22124D55A5}", "Themed1", "accent3", ""},
    {"{775DCB02-9BB8-47FD-8907-85C794F793BA}", "Themed1", "accent4", ""},
    {"{35758FB7-9AC5-4552-8A53-C91805E547FA}", "Themed1", "accent5", ""},
    {"{08FB837D-C827-4EFA-A057-4D05807E0F7C}", "Themed1", "accent6", ""},
    {"{5940675A-B579-460E-94D1-54222C63F5DA}", "Themed2None", "", ""},
    {"{D113A9D2-9D6B-4929-AA2D-F23B5EE8CBE7}", "Themed2", "accent1", ""},
    {"{18603FDC-E32A-4AB5-989C-0864C3EAD2B8}", "Themed2", "accent2", ""},
    {"{306799F8-075E-4A3A-A7F6-7FBC6576F1A4}", "Themed2", "accent3", ""},
    {"{E269D01E-BC32-4049-B463-5C60D7B0CCD2}", "Themed2", "accent4", ""},
    {"{327F97BB-C833-4FB7-BDE5-3F7075034690}", "Themed2", "accent5", ""},
    {"{638B1855-1B75-4FBE-930C-398BA8C253C6}", "Themed2", "accent6", ""},
    {"{9D7B26C5-4107-4FEC-AEDC-1716B250A1EF}", "Light1", "tx1", ""},
    {"{3B4B98B0-60AC-42C2-AFA5-B58CD77FA1E5}", "Light1", "accent1", ""},
    {"{0E3FDE45-AF77-4B5C-9715-49D594BDF05E}", "Light1", "accent2", ""},
    {"{C083E6E3-FA7D-4D7B-A595-EF9225AFEA82}", "Light1", "accent3", ""},
    {"{D27102A9-8310-4765-A935-A1911B00CA55}", "Light1", "accent4", ""},
    {"{5FD0F851-EC5A-4D38-B0AD-8093EC10F338}", "Light1", "accent5", ""},
    {"{68D230F3-CF80-4859-8CE7-A43EE81993B5}", "Light1", "accent6", ""},
    {"{7E9639D4-E3E2-4D34-9284-5A2195B3D0D7}", "Light2", "tx1", ""},
    {"{69012ECD-51FC-41F1-AA8D-1B2483CD663E}", "Light2", "accent1", ""},
    {"{72833802-FEF1-4C79-8D5D-14CF1EAF98D9}", "Light2", "accent2", ""},
    {"{F2DE63D5-997A-4646-A377-4702673A728D}", "Light2", "accent3", ""},
    {"{17292A2E-F333-43FB-9621-5CBBE7FDCDCB}", "Light2", "accent4", ""},
    {"{5A111915-BE36-4E01-A7E5-04B1672EAD32}", "Light2", "accent5", ""},
    {"{912C8C85-51F0-491E-9774-3900AFEF0FD7}", "Light2", "accent6", ""},
    {"{616DA210-FB5B-4158-B5E0-FEB733F419BA}", "Light3", "tx1", ""},
    {"{BC89EF96-8CEA-46FF-86C4-4CE0E7609802}", "Light3", "accent1", ""},
    {"{5DA37D80-6434-44D0-A028-1B22A696006F}", "Light3", "accent2", ""},
    {"{8799B23B-EC83-4686-B30A-512413B5E67A}", "Light3", "accent3", ""},
    {"{ED083AE6-46FA-4A59-8FB0-9F97EB10719F}", "Light3", "accent4", ""},
    {"{BDBED569-4797-4DF1-A0F4-6AAB3CD982D8}", "Light3", "accent5", ""},
    {"{E8B1032C-EA38-4F05-BA0D-38AFFFC7BED3}", "Light3", "accent6", ""},
    {"{793D81CF-94F2-401A-BA57-92F5A7B2D0C5}", "Medium1", "dk1", ""},
    {"{B301B821-A1FF-4177-AEE7-76D212191A09}", "Medium1", "accent1", ""},
    {"{9DCAF9ED-07DC-4A11-8D7F-57B35C25682E}", "Medium1", "accent2", ""},
    {"{1FECB4D8-DB02-4DC6-A0A2-4F2EBAE1DC90}", "Medium1", "accent3", ""},
    {"{1E171933-4619-4E11-9A3F-F7608DF75F80}", "Medium1", "accent4", ""},
    {"{FABFCF23-3B69-468F-B69F-88F6DE6A72F2}", "Medium1", "accent5", ""},
    {"{10A1B5D5-9B99-4C35-A422-299274C87663}", "Medium1", "accent6", ""},
    {"{073A0DAA-6AF3-43AB-8588-CEC1D06C72B9}", "Medium2", "dk1", ""},
    {"{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}", "Medium2", "accent1", ""},
    {"{21E4AEA4-8DFA-4A89-87EB-49C32662AFE0}", "Medium2", "accent2", ""},
    {"{F5AB1C69-6EDB-4FF4-983F-18BD219EF322}", "Medium2", "accent3", ""},
    {"{00A15C55-8517-42AA-B614-E9B94910E393}", "Medium2", "accent4", ""},
    {"{7DF18680-E054-41AD-8BC1-D1AEF772440D}", "Medium2", "accent5", ""},
    {"{93296810-A885-4BE3-A3E7-6D5BEEA58F35}", "Medium2", "accent6", ""},
    {"{8EC20E35-A176-4012-BC5E-935CFFF8708E}", "Medium3", "dk1", ""},
    {"{6E25E649-3F16-4E02-A733-19D2CDBF48F0}", "Medium3", "accent1", ""},
    {"{85BE263C-DBD7-4A20-BB59-AAB30ACAA65A}", "Medium3", "accent2", ""},
    {"{EB344D84-9AFB-497E-A393-DC336BA19D2E}", "Medium3", "accent3", ""},
    {"{EB9631B5-78F2-41C9-869B-9F39066F8104}", "Medium3", "accent4", ""},
    {"{74C1A8A3-306A-4EB7-A6B1-4F7E0EB9C5D6}", "Medium3", "accent5", ""},
    {"{2A488322-F2BA-4B5B-9748-0D474271808F}", "Medium3", "accent6", ""},
    {"{D7AC3CCA-C797-4891-BE02-D94E43425B78}", "Medium4", "dk1", ""},
    {"{69CF1AB2-1976-4502-BF36-3FF5EA218861}", "Medium4", "accent1", ""},
    {"{8A107856-5554-42FB-B03E-39F5DBC370BA}", "Medium4", "accent2", ""},
    {"{0505E3EF-67EA-436B-97B2-0124C06EBD24}", "Medium4", "accent3", ""},
    {"{C4B1156A-380E-4F78-BDF5-A606A8083BF9}", "Medium4", "accent4", ""},
    {"{22838BEF-8BB2-4498-84A7-C5851F593DF1}", "Medium4", "accent5", ""},
    {"{16D9F66E-5EB9-4882-86FB-DCBF35E3C3E4}", "Medium4", "accent6", ""},
    {"{E8034E78-7F5D-4C2E-B375-FC64B27BC917}", "Dark1", "dk1", ""},
    {"{125E5076-3810-47DD-B79F-674D7AD40C01}", "Dark1", "accent1", ""},
    {"{37CE84F3-28C3-443E-9E96-99CF82512B78}", "Dark1", "accent2", ""},
    {"{D03447BB-5D67-496B-8E87-E561075AD55C}", "Dark1", "accent3", ""},
    {"{E929F9F4-4A8F-4326-A1B4-22849713DDAB}", "Dark1", "accent4", ""},
    {"{8FD4443E-F989-4FC4-A0C8-D5A2AF1F390B}", "Dark1", "accent5", ""},
    {"{AF606853-7671-496A-8E4F-DF71F8EC918B}", "Dark1", "accent6", ""},
    {"{5202B0CA-FC54-4496-8BCA-5EF66A818D29}", "Dark2", "dk1", "dk1"},
    {"{0660B408-B3CF-4A94-85FC-2B1E0A45F4A2}", "Dark2", "accent1", "accent2"},
    {"{91EBBBCC-DAD2-459C-BE2E-F6DE35CF9A28}", "Dark2", "accent3", "accent4"},
    {"{46F890A9-2807-4EBB-B81D-B2AA78EC7F39}", "Dark2", "accent5", "accent6"},
};

struct CellLook {
  PPTX::Fill Paint;
  Line Left, Right, Top, Bottom;
  std::optional<Rgba> TextColour;
  std::optional<bool> Bold, Italic;
  std::string FontRef;
};

} // namespace

const xmlNode *PPTXDocument::BuiltInTableStyle(const std::string &id) {
  if (auto it = m_BuiltInStyles.find(id); it != m_BuiltInStyles.end())
    return it->second ? xmlDocGetRootElement(it->second)->children : nullptr;
  xmlDoc *doc = nullptr;
  for (const auto &style : BuiltInTableStyles) {
    if (id != style.Id)
      continue;
    for (const auto &t : BuiltInTableTemplates) {
      if (std::strcmp(t.Family, style.Family) != 0)
        continue;
      std::string body = t.Xml;
      auto put = [&](const std::string &token, const std::string &value) {
        for (size_t at; (at = body.find(token)) != std::string::npos;)
          body.replace(at, token.size(), value);
      };
      put("{A}", style.A);
      put("{B}", style.B);
      // Dark Style 1 without an accent is tints of dark, not shades.
      if (std::strcmp(style.Family, "Dark1") == 0 && std::strcmp(style.A, "dk1") == 0)
        put("<a:shade ", "<a:tint ");
      doc = DOCX::Parse("<a:tblStyleLst xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
                        "<a:tblStyle styleId=\"" + id + "\">" + body + "</a:tblStyle></a:tblStyleLst>");
      break;
    }
    break;
  }
  m_BuiltInStyles[id] = doc;
  return doc ? xmlDocGetRootElement(doc)->children : nullptr;
}

void PPTXDocument::DrawTable(cairo_t *cr, const xmlNode *tbl, double w, double h, const Scope &scope,
                             Collect *collect) {
  (void)w;
  (void)h;
  std::vector<double> columns;
  for (const xmlNode *g = Child(Child(tbl, Ns::A, "tblGrid"), Ns::A, "gridCol"); g; g = DOCX::Next(g, Ns::A, "gridCol"))
    columns.push_back(Emu(Long(g, "w").value_or(0)));
  std::vector<const xmlNode *> rows;
  for (const xmlNode *r = Child(tbl, Ns::A, "tr"); r; r = DOCX::Next(r, Ns::A, "tr"))
    rows.push_back(r);
  if (columns.empty() || rows.empty())
    return;
  const size_t nc = columns.size(), nr = rows.size();
  std::vector<double> colX(nc + 1, 0);
  for (size_t c = 0; c < nc; ++c)
    colX[c + 1] = colX[c] + columns[c];

  // The cells, by grid position; covered ones are null.
  std::vector<std::vector<const xmlNode *>> cells(nr, std::vector<const xmlNode *>(nc, nullptr));
  std::vector<std::vector<std::pair<int, int>>> spans(nr, std::vector<std::pair<int, int>>(nc, {1, 1}));
  for (size_t r = 0; r < nr; ++r) {
    size_t c = 0;
    for (const xmlNode *tc = Child(rows[r], Ns::A, "tc"); tc && c < nc; tc = DOCX::Next(tc, Ns::A, "tc"), ++c) {
      if (Flag(tc, "hMerge", false) || Flag(tc, "vMerge", false))
        continue;
      cells[r][c] = tc;
      spans[r][c] = {static_cast<int>(std::clamp<long>(Long(tc, "gridSpan").value_or(1), 1, long(nc - c))),
                     static_cast<int>(std::clamp<long>(Long(tc, "rowSpan").value_or(1), 1, long(nr - r)))};
    }
  }

  // The table style.
  const xmlNode *props = Child(tbl, Ns::A, "tblPr");
  const bool firstRow = Flag(props, "firstRow", false), lastRow = Flag(props, "lastRow", false);
  const bool firstCol = Flag(props, "firstCol", false), lastCol = Flag(props, "lastCol", false);
  const bool bandRow = Flag(props, "bandRow", false), bandCol = Flag(props, "bandCol", false);
  const xmlNode *style = nullptr;
  {
    const xmlNode *list = m_TableStyles ? xmlDocGetRootElement(m_TableStyles) : nullptr;
    std::string id;
    if (const xmlNode *sid = Child(props, Ns::A, "tableStyleId"))
      id = DOCX::TextOf(sid);
    else if (const xmlNode *own = Child(props, Ns::A, "tableStyle"))
      style = own;
    // Without a style id a table has no style: tableStyles.xml's "def" is
    // only what new tables get.
    if (!style && list && !id.empty()) {
      for (const xmlNode *s = Child(list, Ns::A, "tblStyle"); s; s = DOCX::Next(s, Ns::A, "tblStyle"))
        if (Text(s, "styleId").value_or("") == id)
          style = s;
    }
    if (!style && !id.empty())
      style = BuiltInTableStyle(id);
  }
  const Theme *theme = scope.Colours.Palette;
  auto partLine = [&](const xmlNode *border, Line &line) {
    if (!border)
      return;
    if (const xmlNode *ln = Child(border, Ns::A, "ln")) {
      line = Line{};
      ReadLine(ln, scope.Colours, line);
      line.Has = true;
    } else if (const xmlNode *ref = Child(border, Ns::A, "lnRef"); ref && theme) {
      ColourContext c = scope.Colours;
      c.Placeholder = ReadColour(ref, scope.Colours);
      line = ThemeLine(*theme, static_cast<int>(Long(ref, "idx").value_or(1)), c);
      line.Has = true;
    }
  };
  auto applyPart = [&](const char *name, CellLook &look, bool left, bool right, bool top, bool bottom) {
    const xmlNode *part = style ? Child(style, Ns::A, name) : nullptr;
    if (!part)
      return;
    if (const xmlNode *tx = Child(part, Ns::A, "tcTxStyle")) {
      if (auto b = Text(tx, "b"))
        look.Bold = *b == "on";
      if (auto i = Text(tx, "i"))
        look.Italic = *i == "on";
      if (const xmlNode *ref = Child(tx, Ns::A, "fontRef")) {
        look.FontRef = Text(ref, "idx").value_or("");
        if (auto c = ReadColour(ref, scope.Colours))
          look.TextColour = c;
      }
      if (auto c = ReadColour(tx, scope.Colours))
        look.TextColour = c;
    }
    const xmlNode *tcStyle = Child(part, Ns::A, "tcStyle");
    if (const xmlNode *fill = Child(tcStyle, Ns::A, "fill")) {
      Fill f = ReadFill(fill, scope.Colours, *scope.Rels);
      if (f.Set())
        look.Paint = f;
    } else if (const xmlNode *ref = Child(tcStyle, Ns::A, "fillRef"); ref && theme) {
      ColourContext c = scope.Colours;
      c.Placeholder = ReadColour(ref, scope.Colours);
      look.Paint = ThemeFill(*theme, static_cast<int>(Long(ref, "idx").value_or(1)), c,
                             scope.MasterPart ? m_Package.RelationshipsOf(scope.MasterPart->ThemePart) : *scope.Rels);
    }
    const xmlNode *borders = Child(tcStyle, Ns::A, "tcBdr");
    partLine(Child(borders, Ns::A, left ? "left" : "insideV"), look.Left);
    partLine(Child(borders, Ns::A, right ? "right" : "insideV"), look.Right);
    partLine(Child(borders, Ns::A, top ? "top" : "insideH"), look.Top);
    partLine(Child(borders, Ns::A, bottom ? "bottom" : "insideH"), look.Bottom);
  };

  std::vector<std::vector<CellLook>> looks(nr, std::vector<CellLook>(nc));
  for (size_t r = 0; r < nr; ++r)
    for (size_t c = 0; c < nc; ++c) {
      const xmlNode *tc = cells[r][c];
      if (!tc)
        continue;
      const size_t lastR = r + spans[r][c].second - 1, lastC = c + spans[r][c].first - 1;
      CellLook &look = looks[r][c];
      // A part's edges are its own region's: the table's for wholeTbl, a
      // row's for a row part (band1H, firstRow...), a column's for a column
      // part.
      const bool L = c == 0, R = lastC == nc - 1, T = r == 0, B = lastR == nr - 1;
      auto rowPart = [&](const char *name) { applyPart(name, look, L, R, true, true); };
      auto colPart = [&](const char *name) { applyPart(name, look, true, true, T, B); };
      applyPart("wholeTbl", look, L, R, T, B);
      const size_t bandR = r - (firstRow ? 1 : 0), bandC = c - (firstCol ? 1 : 0);
      const bool inRowBand = !(firstRow && r == 0) && !(lastRow && lastR == nr - 1);
      const bool inColBand = !(firstCol && c == 0) && !(lastCol && lastC == nc - 1);
      if (bandCol && inColBand)
        colPart(bandC % 2 == 0 ? "band1V" : "band2V");
      if (bandRow && inRowBand)
        rowPart(bandR % 2 == 0 ? "band1H" : "band2H");
      if (lastCol && lastC == nc - 1)
        colPart("lastCol");
      if (firstCol && c == 0)
        colPart("firstCol");
      if (lastRow && lastR == nr - 1)
        rowPart("lastRow");
      if (firstRow && r == 0)
        rowPart("firstRow");
      // The cell's own.
      const xmlNode *tcPr = Child(tc, Ns::A, "tcPr");
      Fill own = ReadFill(tcPr, scope.Colours, *scope.Rels);
      if (own.Set())
        look.Paint = own;
      auto ownLine = [&](const char *name, Line &line) {
        if (const xmlNode *ln = Child(tcPr, Ns::A, name)) {
          Line l;
          ReadLine(ln, scope.Colours, l);
          // An a:lnX with nothing in it but a width keeps the style's paint.
          if (l.Paint.Type == Fill::Unset)
            l.Paint = line.Has ? line.Paint : Fill{};
          if (l.Paint.Type == Fill::Unset) {
            l.Paint.Type = Fill::Solid;
          }
          l.Has = true;
          line = l;
        }
      };
      ownLine("lnL", look.Left);
      ownLine("lnR", look.Right);
      ownLine("lnT", look.Top);
      ownLine("lnB", look.Bottom);
    }

  // Each cell's text box, and the rows' heights: at least as tall as the
  // table says, taller for text that needs it.
  std::vector<double> heights(nr);
  for (size_t r = 0; r < nr; ++r)
    heights[r] = Emu(Long(rows[r], "h").value_or(0));
  const xmlNode *defaults = m_Presentation ? Child(xmlDocGetRootElement(m_Presentation), Ns::P, "defaultTextStyle") : nullptr;
  auto boxOf = [&](size_t r, size_t c) {
    const xmlNode *tc = cells[r][c];
    const CellLook &look = looks[r][c];
    TextBox box;
    box.Body = Child(tc, Ns::A, "txBody");
    box.BodyProps.push_back(Child(box.Body, Ns::A, "bodyPr"));
    box.ListStyles = {defaults, Child(box.Body, Ns::A, "lstStyle")};
    box.FontColour = look.TextColour;
    box.FontRef = look.FontRef;
    box.Bold = look.Bold;
    box.Italic = look.Italic;
    box.CellInsets = true;
    const xmlNode *tcPr = Child(tc, Ns::A, "tcPr");
    box.Insets[0] = Emu(Long(tcPr, "marL").value_or(91440));
    box.Insets[1] = Emu(Long(tcPr, "marT").value_or(45720));
    box.Insets[2] = Emu(Long(tcPr, "marR").value_or(91440));
    box.Insets[3] = Emu(Long(tcPr, "marB").value_or(45720));
    const std::string anchor = Text(tcPr, "anchor").value_or("t");
    box.Anchor = anchor == "ctr" ? 'c' : anchor == "b" ? 'b' : 't';
    box.X = colX[c];
    box.W = colX[c + spans[r][c].first] - colX[c];
    return box;
  };
  for (size_t r = 0; r < nr; ++r)
    for (size_t c = 0; c < nc; ++c)
      if (cells[r][c] && spans[r][c].second == 1) {
        TextBox box = boxOf(r, c);
        box.H = 0;
        heights[r] = std::max(heights[r], DrawText(nullptr, box, scope, nullptr));
      }
  std::vector<double> rowY(nr + 1, 0);
  for (size_t r = 0; r < nr; ++r)
    rowY[r + 1] = rowY[r] + heights[r];

  // Fills, then text, then borders over them.
  if (!collect)
    for (size_t r = 0; r < nr; ++r)
      for (size_t c = 0; c < nc; ++c) {
        if (!cells[r][c])
          continue;
        const Fill &fill = looks[r][c].Paint;
        if (!fill.Set() || fill.Type == Fill::None)
          continue;
        const double x0 = colX[c], x1 = colX[c + spans[r][c].first];
        const double y0 = rowY[r], y1 = rowY[r + spans[r][c].second];
        cairo_save(cr);
        cairo_translate(cr, x0, y0);
        cairo_new_path(cr);
        cairo_rectangle(cr, 0, 0, x1 - x0, y1 - y0);
        PaintFill(cr, fill, x1 - x0, y1 - y0, 0);
        cairo_new_path(cr);
        cairo_restore(cr);
      }
  for (size_t r = 0; r < nr; ++r)
    for (size_t c = 0; c < nc; ++c) {
      if (!cells[r][c])
        continue;
      TextBox box = boxOf(r, c);
      box.Y = rowY[r];
      box.H = rowY[r + spans[r][c].second] - rowY[r];
      DrawText(cr, box, scope, collect);
    }
  if (collect)
    return;
  auto stroke = [&](const Line &line, double x0, double y0, double x1, double y1) {
    if (!line.Has || line.Paint.Type == Fill::None || line.Paint.Type == Fill::Unset || line.Width <= 0)
      return;
    const Rgba &c = line.Paint.Colour;
    cairo_set_source_rgba(cr, c.R, c.G, c.B, c.A);
    cairo_set_line_width(cr, line.Width);
    cairo_set_line_cap(cr, line.Dashes.empty() ? CAIRO_LINE_CAP_SQUARE : CAIRO_LINE_CAP_BUTT);
    if (!line.Dashes.empty()) {
      std::vector<double> dashes;
      for (double d : line.Dashes)
        dashes.push_back(std::max(0.01, d * line.Width));
      cairo_set_dash(cr, dashes.data(), static_cast<int>(dashes.size()), 0);
    }
    cairo_move_to(cr, x0, y0);
    cairo_line_to(cr, x1, y1);
    cairo_stroke(cr);
    cairo_set_dash(cr, nullptr, 0, 0);
  };
  for (size_t r = 0; r < nr; ++r)
    for (size_t c = 0; c < nc; ++c) {
      if (!cells[r][c])
        continue;
      const CellLook &look = looks[r][c];
      const double x0 = colX[c], x1 = colX[c + spans[r][c].first];
      const double y0 = rowY[r], y1 = rowY[r + spans[r][c].second];
      stroke(look.Top, x0, y0, x1, y0);
      stroke(look.Bottom, x0, y1, x1, y1);
      stroke(look.Left, x0, y0, x0, y1);
      stroke(look.Right, x1, y0, x1, y1);
    }
}

} // namespace PPTX
