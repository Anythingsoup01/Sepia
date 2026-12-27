// What goes with a sheet in parts of its own: tables, comments, and the
// pictures, charts and shapes over its cells.
#include "XLSX/Nodes.h"
#include "XLSX/Workbook.h"

#include <algorithm>
#include <cmath>

namespace XLSX {

void Workbook::ReadExtras(Sheet &sheet) {
  const DOCX::Relationships &rels = Package.RelationshipsOf(sheet.Part);
  std::vector<Comment> threads;
  for (const auto &[id, rel] : rels) {
    if (rel.External)
      continue;
    if (rel.Type == "drawing") {
      ReadDrawing(sheet, rel.Target);
      continue;
    }
    const bool table = rel.Type == "table", thread = rel.Type == "threadedComment";
    if (!table && !thread && rel.Type != "comments")
      continue;
    const DOCX::ParsedPart parsed(Package, rel.Target);
    const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
    if (!root)
      continue;
    if (table) {
      const auto where = DocumentCore::ReadCellName(Text(root, "ref").value_or(""));
      if (!where)
        continue;
      Table t;
      t.Where = *where;
      t.Header = Whole(root, "headerRowCount").value_or(1) > 0;
      t.Totals = Whole(root, "totalsRowCount").value_or(0) > 0;
      const xmlNode *style = Sub(root, "tableStyleInfo");
      t.Style = Text(style, "name").value_or("");
      t.RowBands = Flag(style, "showRowStripes", false);
      t.ColumnBands = Flag(style, "showColumnStripes", false);
      t.First = Flag(style, "showFirstColumn", false);
      t.Last = Flag(style, "showLastColumn", false);
      sheet.UsedRows = std::max(sheet.UsedRows, where->Row1 + 1);
      sheet.UsedColumns = std::max(sheet.UsedColumns, where->Column1 + 1);
      sheet.Tables.push_back(std::move(t));
    } else if (thread) {
      // Newer comments: a conversation, a line to each.
      for (const xmlNode *c = Sub(root, "threadedComment"); c; c = After(c, "threadedComment"))
        if (const auto at = DocumentCore::ReadCellName(Text(c, "ref").value_or(""))) {
          const std::string text = DOCX::TextOf(Sub(c, "text"));
          const CellRef cell{at->Row0, at->Column0};
          auto it = std::find_if(threads.begin(), threads.end(), [&](const Comment &t) { return t.At == cell; });
          if (it == threads.end())
            threads.push_back({cell, text});
          else
            it->Text += "\n" + text;
        }
    } else {
      for (const xmlNode *c = Sub(Sub(root, "commentList"), "comment"); c; c = After(c, "comment"))
        if (const auto at = DocumentCore::ReadCellName(Text(c, "ref").value_or("")))
          sheet.Comments.push_back({{at->Row0, at->Column0}, RichText(Sub(c, "text")).Text});
    }
  }
  // (They're in the old kind too, with a note saying so.)
  for (Comment &t : threads) {
    auto it = std::find_if(sheet.Comments.begin(), sheet.Comments.end(), [&](const Comment &c) { return c.At == t.At; });
    if (it == sheet.Comments.end())
      sheet.Comments.push_back(std::move(t));
    else
      it->Text = std::move(t.Text);
  }
}

static double Points(const std::optional<long> &emu) { return emu.value_or(0) / 12700.0; }

void Workbook::ReadDrawing(Sheet &sheet, const std::string &part) {
  const DOCX::ParsedPart parsed(Package, part);
  const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
  if (!root)
    return;
  const DOCX::Relationships &rels = Package.RelationshipsOf(part);
  auto target = [&](const xmlNode *n, const char *attribute) -> std::string {
    const auto id = n ? DOCX::Attr(n, DOCX::Ns::R, attribute) : std::nullopt;
    const auto it = id ? rels.find(*id) : rels.end();
    return it == rels.end() || it->second.External ? "" : it->second.Target;
  };
  auto place = [&](const xmlNode *marker, double &x, double &y) {
    auto number = [&](const char *name) { return DOCX::Number(DOCX::TextOf(Sub(marker, name))).value_or(0); };
    const uint32_t column = static_cast<uint32_t>(std::clamp<long>(number("col"), 0, 16383));
    const uint32_t row = static_cast<uint32_t>(std::clamp<long>(number("row"), 0, 1048575));
    x = sheet.Along.StartOf(column) + std::clamp<double>(number("colOff") / 12700.0, 0, sheet.Along.SizeOf(column));
    y = sheet.Down.StartOf(row) + std::clamp<double>(number("rowOff") / 12700.0, 0, sheet.Down.SizeOf(row));
    return CellRef{row, column};
  };

  // What's in an anchor, at its box; a group's in their share of it.
  auto add = [&](auto &self, const xmlNode *n, Object box, int depth) -> void {
    const std::string name = reinterpret_cast<const char *>(n->name);
    const xmlNode *props = Sub(n, "spPr");
    const xmlNode *xfrm = Sub(props, "xfrm");
    if (name == "grpSp" && depth < 8) {
      const xmlNode *g = Sub(Sub(n, "grpSpPr"), "xfrm");
      const xmlNode *off = Sub(g, "chOff"), *ext = Sub(g, "chExt");
      const double w = Points(Whole(ext, "cx")), h = Points(Whole(ext, "cy"));
      for (const xmlNode *c = n->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
          continue;
        const xmlNode *own = Sub(Sub(c, Named(c, "grpSp") ? "grpSpPr" : "spPr"), "xfrm");
        if (!own)
          own = Sub(c, "xfrm");
        if (!own || w <= 0 || h <= 0)
          continue;
        const xmlNode *o = Sub(own, "off"), *e = Sub(own, "ext");
        Object in;
        in.X = box.X + (Points(Whole(o, "x")) - Points(Whole(off, "x"))) / w * box.Width;
        in.Y = box.Y + (Points(Whole(o, "y")) - Points(Whole(off, "y"))) / h * box.Height;
        in.Width = Points(Whole(e, "cx")) / w * box.Width;
        in.Height = Points(Whole(e, "cy")) / h * box.Height;
        self(self, c, in, depth + 1);
      }
      return;
    }
    box.Turn = static_cast<float>(Whole(xfrm, "rot").value_or(0) / 60000.0);
    box.FlipH = Flag(xfrm, "flipH", false);
    box.FlipV = Flag(xfrm, "flipV", false);
    if (name == "pic") {
      const xmlNode *fill = Sub(n, "blipFill");
      box.Type = Object::Picture;
      box.Part = target(Sub(fill, "blip"), "embed");
      if (const xmlNode *crop = Sub(fill, "srcRect")) {
        int i = 0;
        for (const char *side : {"l", "t", "r", "b"})
          box.Crop[i++] = static_cast<float>(std::clamp(Whole(crop, side).value_or(0) / 100000.0, 0.0, 0.99));
      }
      if (!box.Part.empty())
        sheet.Objects.push_back(std::move(box));
    } else if (name == "graphicFrame") {
      const xmlNode *data = Sub(Sub(n, "graphic"), "graphicData");
      box.Type = Object::Chart;
      box.Part = target(Sub(data, "chart"), "id");
      if (!box.Part.empty())
        sheet.Objects.push_back(std::move(box));
    } else if (name == "sp" || name == "cxnSp") {
      box.Type = Object::Shape;
      box.Outline = std::make_shared<PPTX::Outline>();
      const xmlNode *preset = Sub(props, "prstGeom"), *custom = Sub(props, "custGeom");
      if (!(custom && PPTX::CustomOutline(custom, box.Width, box.Height, *box.Outline)) &&
          !PPTX::PresetOutline(Text(preset, "prst").value_or(name == "sp" ? "rect" : "line"), Sub(preset, "avLst"),
                               box.Width, box.Height, *box.Outline))
        PPTX::RectOutline(box.Width, box.Height, *box.Outline);
      const xmlNode *style = Sub(n, "style"), *line = Sub(props, "ln");
      auto ink = [&](const xmlNode *own, const char *reference) {
        if (Sub(own, "noFill"))
          return -1;
        if (const xmlNode *solid = Sub(own, "solidFill"))
          return DOCX::ReadColour(solid, Theme);
        const xmlNode *r = Sub(style, reference);
        return r && Whole(r, "idx").value_or(0) > 0 ? DOCX::ReadColour(r, Theme) : -1;
      };
      box.Fill = name == "sp" ? ink(props, "fillRef") : -1;
      box.Line = ink(line, "lnRef");
      if (const auto width = Whole(line, "w"))
        box.LineWidth = static_cast<float>(std::clamp(*width / 12700.0, 0.0, 100.0));
      if (const xmlNode *font = Sub(style, "fontRef"))
        box.TextColour = std::max(0, DOCX::ReadColour(font, Theme));
      const xmlNode *body = Sub(n, "txBody");
      box.Anchor = Text(Sub(body, "bodyPr"), "anchor").value_or("t")[0];
      for (const xmlNode *p = Sub(body, "p"); p; p = After(p, "p")) {
        CellText text;
        for (const xmlNode *r = p->children; r; r = r->next) {
          if (Named(r, "br")) {
            text.Text += "\n";
            text.Runs.push_back({1, Font{}});
          }
          if (!Named(r, "r") && !Named(r, "fld"))
            continue;
          const xmlNode *look = Sub(r, "rPr");
          Font font;
          font.Family = Theme.Minor;
          if (const auto face = Text(Sub(look, "latin"), "typeface"); face && !face->empty() && (*face)[0] != '+')
            font.Family = *face;
          font.Size = static_cast<float>(std::clamp(Whole(look, "sz").value_or(1100) / 100.0, 1.0, 400.0));
          font.Bold = Flag(look, "b", false);
          font.Italic = Flag(look, "i", false);
          font.Underline = Text(look, "u").value_or("none") != "none";
          if (const xmlNode *solid = Sub(look, "solidFill"))
            font.Colour = DOCX::ReadColour(solid, Theme);
          const std::string words = DOCX::TextOf(Sub(r, "t"));
          if (!words.empty())
            text.Runs.push_back({static_cast<uint32_t>(words.size()), font});
          text.Text += words;
        }
        const std::string align = Text(Sub(p, "pPr"), "algn").value_or("l");
        box.Paragraphs.emplace_back(std::move(text), align == "ctr" ? 'c' : align == "r" ? 'r' : 'l');
      }
      sheet.Objects.push_back(std::move(box));
    }
  };

  for (const xmlNode *a = root->children; a; a = a->next) {
    if (a->type != XML_ELEMENT_NODE)
      continue;
    Object box;
    const xmlNode *from = Sub(a, "from"), *to = Sub(a, "to"), *ext = Sub(a, "ext");
    CellRef last;
    if (from)
      last = place(from, box.X, box.Y);
    else if (const xmlNode *pos = Sub(a, "pos"))
      box.X = Points(Whole(pos, "x")), box.Y = Points(Whole(pos, "y"));
    if (to) {
      double x = 0, y = 0;
      last = place(to, x, y);
      box.Width = x - box.X;
      box.Height = y - box.Y;
    } else {
      box.Width = Points(Whole(ext, "cx"));
      box.Height = Points(Whole(ext, "cy"));
      last = {sheet.Down.At(box.Y + box.Height), sheet.Along.At(box.X + box.Width)};
    }
    if (box.Width < 0 || box.Height < 0 || box.Width > 1e6 || box.Height > 1e6)
      continue;
    const size_t before = sheet.Objects.size();
    for (const xmlNode *n = a->children; n; n = n->next) {
      const xmlNode *what = n;
      // Newer things have an older one beside them: the first known.
      if (Named(n, "AlternateContent")) {
        what = Sub(Sub(n, "Choice"), "graphicFrame");
        if (!what || target(Sub(Sub(Sub(what, "graphic"), "graphicData"), "chart"), "id").empty() ||
            DOCX::NamespaceOf(Sub(Sub(Sub(what, "graphic"), "graphicData"), "chart")) != DOCX::Ns::C)
          what = Sub(n, "Fallback") ? Sub(n, "Fallback")->children : nullptr;
        while (what && what->type != XML_ELEMENT_NODE)
          what = what->next;
      }
      if (what && what->type == XML_ELEMENT_NODE && !Named(what, "from") && !Named(what, "to"))
        add(add, what, box, 0);
    }
    if (sheet.Objects.size() > before) {
      sheet.UsedRows = std::max(sheet.UsedRows, last.Row + 1);
      sheet.UsedColumns = std::max(sheet.UsedColumns, last.Column + 1);
    }
  }
}

} // namespace XLSX
