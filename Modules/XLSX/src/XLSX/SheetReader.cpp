// A sheet's part read: its cells by a scanner of its own, as there can be
// millions of them, and everything else as XML.
#include "XLSX/Nodes.h"
#include "XLSX/SheetScan.h"
#include "XLSX/Workbook.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>

namespace XLSX {

static constexpr uint32_t MostRows = 1048576, MostColumns = 16384;

namespace {

void AddUtf8(std::string &out, unsigned long code) {
  if (code < 0x80) {
    out += static_cast<char>(code);
  } else if (code < 0x800) {
    out += static_cast<char>(0xC0 | code >> 6);
    out += static_cast<char>(0x80 | (code & 63));
  } else if (code < 0x10000) {
    out += static_cast<char>(0xE0 | code >> 12);
    out += static_cast<char>(0x80 | (code >> 6 & 63));
    out += static_cast<char>(0x80 | (code & 63));
  } else if (code < 0x110000) {
    out += static_cast<char>(0xF0 | code >> 18);
    out += static_cast<char>(0x80 | (code >> 12 & 63));
    out += static_cast<char>(0x80 | (code >> 6 & 63));
    out += static_cast<char>(0x80 | (code & 63));
  }
}

std::string Decoded(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '<' && s.compare(i, 9, "<![CDATA[") == 0) { // As it is
      const size_t end = std::min(s.find("]]>", i), s.size());
      out.append(s.substr(i + 9, end - i - 9));
      i = end + 2;
      continue;
    }
    if (s[i] == '\r') {
      if (i + 1 >= s.size() || s[i + 1] != '\n')
        out += '\n';
      continue;
    }
    const size_t end = s[i] == '&' ? s.find(';', i) : std::string_view::npos;
    if (end == std::string_view::npos) {
      out += s[i];
      continue;
    }
    const std::string name(s.substr(i + 1, end - i - 1));
    if (name == "amp")
      out += '&';
    else if (name == "lt")
      out += '<';
    else if (name == "gt")
      out += '>';
    else if (name == "quot")
      out += '"';
    else if (name == "apos")
      out += '\'';
    else if (name.size() > 1 && name[0] == '#')
      AddUtf8(out, name[1] == 'x' ? std::strtoul(name.c_str() + 2, nullptr, 16) : std::strtoul(name.c_str() + 1, nullptr, 10));
    i = end;
  }
  return out;
}

double Number(std::string_view s) {
  char text[64];
  const size_t n = std::min(s.size(), sizeof text - 1);
  std::memcpy(text, s.data(), n);
  text[n] = 0;
  const double v = std::strtod(text, nullptr);
  return std::isfinite(v) ? v : 0;
}

} // namespace

// "2024-03-05T10:00:00" as Excel counts days.
double IsoDate(const std::string &s, bool from1904) {
  int y = 0, m = 0, d = 0, h = 0, min = 0;
  double sec = 0;
  if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%lf", &y, &m, &d, &h, &min, &sec) < 3 || m < 1 || m > 12 || y < 0 || y > 9999)
    return 0;
  y -= m <= 2;
  const long era = y / 400, yoe = y - era * 400, doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 693900;
  return double(days + (days >= 60 - 0 ? 1 : 0) - (from1904 ? 1462 : 0)) + (h * 3600 + min * 60 + sec) / 86400.0;
}

uint32_t Workbook::AddText(std::string text) {
  Texts.push_back({std::move(text), {}});
  return static_cast<uint32_t>(Texts.size() - 1);
}

void Workbook::ReadCells(Sheet &sheet, std::string_view xml) {
  Scanner scan(xml);
  Tag tag;
  Row *row = nullptr;
  uint32_t nextRow = 0, nextColumn = 0;
  bool rowsSorted = true, cellsSorted = true;
  std::map<uint32_t, uint32_t> shared; // By their number: the first's formula
  auto number = [](std::string_view s, long otherwise) {
    return s.empty() ? otherwise : std::atol(std::string(s.substr(0, 20)).c_str());
  };
  while (scan.Next(tag)) {
    if (tag.Closes) {
      if (tag.Name == "row")
        row = nullptr;
      continue;
    }
    if (tag.Name == "row") {
      const long r = number(tag.Get("r"), long(nextRow) + 1);
      if (r < 1 || r > long(MostRows)) {
        row = nullptr;
        continue;
      }
      nextRow = static_cast<uint32_t>(r);
      nextColumn = 0;
      rowsSorted &= sheet.Rows.empty() || sheet.Rows.back().Index < nextRow - 1;
      sheet.Rows.emplace_back();
      row = &sheet.Rows.back();
      row->Index = nextRow - 1;
      if (const std::string_view height = tag.Get("ht"); !height.empty())
        row->Height = static_cast<float>(std::clamp(Number(height), 0.0, 1000.0));
      row->Hidden = DOCX::IsTrue(std::string(tag.Get("hidden")));
      row->Fixed = DOCX::IsTrue(std::string(tag.Get("customHeight")));
      if (DOCX::IsTrue(std::string(tag.Get("customFormat"))))
        row->Look = static_cast<int32_t>(number(tag.Get("s"), -1));
      if (tag.Empty)
        row = nullptr;
      continue;
    }
    if (tag.Name != "c" || !row)
      continue;
    Cell cell;
    if (const std::string_view r = tag.Get("r"); !r.empty()) {
      const auto at = DocumentCore::ReadCellName(std::string(r));
      if (!at)
        continue;
      nextColumn = at->Column0;
    }
    if (nextColumn >= MostColumns)
      continue;
    cell.Column = static_cast<uint16_t>(nextColumn++);
    cell.Look = static_cast<uint16_t>(std::clamp<long>(number(tag.Get("s"), 0), 0, long(Looks.size()) - 1));
    const std::string_view type = tag.Get("t");
    const bool spills = !tag.Get("cm").empty();
    const long rich = number(tag.Get("vm"), 0);
    bool hasValue = false;
    std::string_view value;
    std::optional<uint32_t> inside; // An inline text's place
    if (!tag.Empty) {
      while (scan.Next(tag)) {
        if (tag.Closes && tag.Name == "c")
          break;
        if (tag.Closes || tag.Empty) {
          // A shared formula's others say nothing more than whose they are.
          if (tag.Name != "f" || tag.Closes)
            continue;
        }
        if (tag.Name == "v") {
          Tag end;
          if (!scan.Next(end))
            break;
          value = scan.Before;
          hasValue = true;
        } else if (tag.Name == "f") {
          Formula f;
          f.At = {row->Index, cell.Column};
          const bool isShared = tag.Get("t") == "shared";
          if (tag.Get("t") == "array")
            if (const auto fills = DocumentCore::ReadCellName(std::string(tag.Get("ref"))); fills && fills->Contains(f.At)) {
              f.Array = true;
              f.Spills = spills;
              f.Fills = *fills;
            }
          const uint32_t group = static_cast<uint32_t>(number(tag.Get("si"), 0));
          if (!tag.Empty) {
            Tag end;
            if (!scan.Next(end))
              break;
            f.Text = Decoded(scan.Before);
          }
          if (isShared) {
            f.Group = static_cast<int32_t>(group);
            if (!f.Text.empty())
              shared[group] = static_cast<uint32_t>(sheet.Formulas.size());
            else if (auto it = shared.find(group); it != shared.end())
              f.Shared = static_cast<int32_t>(it->second);
          }
          if (!f.Text.empty() || f.Shared >= 0) {
            cell.Formula = static_cast<uint32_t>(sheet.Formulas.size());
            sheet.Formulas.push_back(std::move(f));
          }
        } else if (tag.Name == "is") {
          const size_t start = scan.At();
          while (scan.Next(tag) && !(tag.Closes && tag.Name == "is")) {
          }
          const std::string_view in = xml.substr(start, scan.Start - start);
          CellText text;
          if (in.starts_with("<t>") && in.ends_with("</t>") && in.find("<r") == std::string_view::npos) {
            text.Text = Unmarked(Decoded(in.substr(3, in.size() - 7)));
          } else {
            // Its prefix, whatever it is, means this here too.
            std::string root = "<is xmlns=\"x\"";
            if (const size_t colon = in.find(':'), end = in.find_first_of(" >\n\r\t"); !in.empty() && in[0] == '<' && colon < end)
              root += " xmlns:" + std::string(in.substr(1, colon - 1)) + "=\"x\"";
            if (xmlDoc *doc = DOCX::Parse(root + ">" + std::string(in) + "</is>")) {
              text = RichText(xmlDocGetRootElement(doc));
              xmlFreeDoc(doc);
            }
          }
          Texts.push_back(std::move(text));
          inside = static_cast<uint32_t>(Texts.size() - 1);
        }
      }
    }
    if (inside) {
      cell.Kind = CellKind::Text;
      cell.Text = *inside;
    } else if (rich > 0 && static_cast<size_t>(rich) <= m_RichValues.size() && !m_RichValues[static_cast<size_t>(rich) - 1].first.empty()) {
      cell.Kind = CellKind::Text;
      cell.Text = AddText(m_RichValues[static_cast<size_t>(rich) - 1].first);
      Rich[cell.Text] = m_RichValues[static_cast<size_t>(rich) - 1].second;
    } else if (hasValue) {
      if (type == "s") {
        const long i = number(value, -1);
        if (i >= 0 && static_cast<size_t>(i) < Texts.size()) {
          cell.Kind = CellKind::Text;
          cell.Text = static_cast<uint32_t>(i);
        }
      } else if (type == "str" || type == "inlineStr") {
        cell.Kind = CellKind::Text;
        cell.Text = AddText(Unmarked(Decoded(value)));
      } else if (type == "e") {
        const auto [it, isNew] = m_Errors.emplace(Decoded(value), 0);
        if (isNew)
          it->second = AddText(it->first);
        cell.Kind = CellKind::Error;
        cell.Text = it->second;
      } else if (type == "b") {
        cell.Kind = CellKind::Bool;
        cell.Number = DOCX::IsTrue(std::string(value));
      } else if (type == "d") {
        cell.Kind = CellKind::Number;
        cell.Number = IsoDate(std::string(value), From1904);
      } else if (value.find_first_of("0123456789") != std::string_view::npos) {
        cell.Kind = CellKind::Number;
        cell.Number = Number(value);
      }
    }
    cellsSorted &= row->Cells.empty() || row->Cells.back().Column < cell.Column;
    row->Cells.push_back(cell);
  }
  auto tidy = [](auto &list, auto key) {
    std::stable_sort(list.begin(), list.end(), [&](const auto &a, const auto &b) { return key(a) < key(b); });
    list.erase(std::unique(list.begin(), list.end(), [&](const auto &a, const auto &b) { return key(a) == key(b); }),
               list.end());
  };
  if (!cellsSorted)
    for (Row &r : sheet.Rows)
      tidy(r.Cells, [](const Cell &c) { return c.Column; });
  if (!rowsSorted)
    tidy(sheet.Rows, [](const Row &r) { return r.Index; });
}

// "A1:B2 D4": every range in a list.
static std::vector<CellRange> RangesOf(const std::string &text) {
  std::vector<CellRange> out;
  for (size_t i = 0; i < text.size();) {
    const size_t end = std::min(text.find(' ', i), text.size());
    if (auto r = DocumentCore::ReadCellName(text.substr(i, end - i)))
      out.push_back(*r);
    i = end + 1;
  }
  return out;
}

void Workbook::ReadSettings(Sheet &sheet, const xmlNode *root) {
  sheet.TabColour = ColourOf(Sub(Sub(root, "sheetPr"), "tabColor"));
  if (const xmlNode *view = Sub(Sub(root, "sheetViews"), "sheetView")) {
    sheet.Gridlines = Flag(view, "showGridLines", true);
    sheet.Headings = Flag(view, "showRowColHeaders", true);
    sheet.Zeros = Flag(view, "showZeros", true);
    sheet.ShowFormulas = Flag(view, "showFormulas", false);
    // (In page layout or page break view, zoomScale is that view's.)
    const bool normal = Text(view, "view").value_or("normal") == "normal";
    const double zoom = Real(view, normal ? "zoomScale" : "zoomScaleNormal").value_or(100);
    sheet.Zoom = static_cast<float>(std::clamp(zoom <= 0 ? 100 : zoom, 10.0, 400.0) / 100);
    if (const xmlNode *pane = Sub(view, "pane")) {
      const double x = std::max(0.0, Real(pane, "xSplit").value_or(0)), y = std::max(0.0, Real(pane, "ySplit").value_or(0));
      if (Text(pane, "state").value_or("split").rfind("frozen", 0) == 0) {
        sheet.FrozenColumns = static_cast<uint32_t>(std::min(x, 1000.0));
        sheet.FrozenRows = static_cast<uint32_t>(std::min(y, 1000.0));
      } else {
        // In twentieths of a point, from the window's edge: with the headings.
        sheet.SplitX = static_cast<float>(x > 0 ? std::clamp(x / 20 - SplitHeadingX, 1.0, 5000.0) : 0);
        sheet.SplitY = static_cast<float>(y > 0 ? std::clamp(y / 20 - SplitHeadingY, 1.0, 5000.0) : 0);
        const auto first = DocumentCore::ReadCellName(Text(view, "topLeftCell").value_or("")),
                   last = DocumentCore::ReadCellName(Text(pane, "topLeftCell").value_or(""));
        if (first)
          sheet.First = {first->Row0, first->Column0};
        if (last)
          sheet.Last = {last->Row0, last->Column0};
        // (What isn't split goes by the first.)
        if (sheet.SplitX <= 0)
          sheet.Last.Column = sheet.First.Column;
        if (sheet.SplitY <= 0)
          sheet.Last.Row = sheet.First.Row;
      }
    }
    for (const xmlNode *s = Sub(view, "selection"); s; s = After(s, "selection"))
      if (auto ranges = RangesOf(Text(s, "sqref").value_or("A1")); !ranges.empty())
        sheet.Selected = ranges[0];
  }
  const xmlNode *format = Sub(root, "sheetFormatPr");
  auto pixels = [&](double characters) {
    return std::floor((256 * characters + std::floor(128 / DigitWidth)) / 256 * DigitWidth);
  };
  if (const auto height = Real(format, "defaultRowHeight"); height && *height >= 0)
    sheet.DefaultHeight = static_cast<float>(std::min(*height, 409.0));
  if (Flag(format, "zeroHeight", false))
    sheet.DefaultHeight = 0;
  if (const auto width = Real(format, "defaultColWidth"); width && *width >= 0 && *width < 256)
    sheet.DefaultWidth = static_cast<float>(pixels(*width) * 0.75);
  else // As many digits, and a little, up to a multiple of 8
    sheet.DefaultWidth = static_cast<float>(
        std::ceil((std::clamp<long>(Whole(format, "baseColWidth").value_or(8), 0, 255) * DigitWidth + 5) / 8) * 8 * 0.75);

  sheet.Along = DocumentCore::GridAxis(MostColumns, sheet.DefaultWidth);
  struct Wide {
    uint32_t First, Last;
    float Width;
  };
  std::vector<Wide> widths;
  for (const xmlNode *cols = Sub(root, "cols"); cols; cols = After(cols, "cols"))
    for (const xmlNode *c = Sub(cols, "col"); c; c = After(c, "col")) {
      const long first = Whole(c, "min").value_or(0), last = Whole(c, "max").value_or(first);
      if (first < 1 || last < first || first > long(MostColumns))
        continue;
      Wide w{static_cast<uint32_t>(first - 1), static_cast<uint32_t>(std::min(last, long(MostColumns)) - 1),
             sheet.DefaultWidth};
      if (const auto width = Real(c, "width"); width && *width >= 0 && *width <= 256)
        w.Width = static_cast<float>(pixels(*width) * 0.75);
      if (Flag(c, "customWidth", false) || Flag(c, "hidden", false))
        sheet.FixedColumns.emplace_back(w.First, w.Last);
      if (Flag(c, "hidden", false)) {
        sheet.Unseen.push_back({w.First, w.Last, w.Width > 0 ? w.Width : sheet.DefaultWidth});
        w.Width = 0;
      }
      widths.push_back(w);
      if (const auto look = Whole(c, "style"); look && *look > 0)
        sheet.Columns.push_back({w.First, w.Last, static_cast<int32_t>(*look)});
    }
  std::sort(widths.begin(), widths.end(), [](const Wide &a, const Wide &b) { return a.First < b.First; });
  std::sort(sheet.Unseen.begin(), sheet.Unseen.end(), [](const HiddenColumns &a, const HiddenColumns &b) { return a.First < b.First; });
  std::sort(sheet.Columns.begin(), sheet.Columns.end(),
            [](const ColumnLook &a, const ColumnLook &b) { return a.First < b.First; });
  uint32_t next = 0;
  for (const Wide &w : widths) {
    if (w.First < next)
      continue;
    sheet.Along.SizeFrom(next, sheet.DefaultWidth);
    sheet.Along.SizeFrom(w.First, w.Width);
    next = w.Last + 1;
  }
  sheet.Along.SizeFrom(next, sheet.DefaultWidth);

  for (const xmlNode *m = Sub(Sub(root, "mergeCells"), "mergeCell"); m; m = After(m, "mergeCell"))
    if (const auto r = DocumentCore::ReadCellName(Text(m, "ref").value_or("")); r && (r->Row0 != r->Row1 || r->Column0 != r->Column1))
      sheet.Merged.push_back(*r);
  sheet.IndexMerged();

  // Printing.
  PageSetup &page = sheet.Page;
  auto inches = [](const xmlNode *n, const char *name, float &to) {
    if (const auto v = Real(n, name); v && *v >= 0 && *v < 50)
      to = static_cast<float>(*v * 72);
  };
  if (const xmlNode *m = Sub(root, "pageMargins")) {
    inches(m, "left", page.Left);
    inches(m, "right", page.Right);
    inches(m, "top", page.Top);
    inches(m, "bottom", page.Bottom);
    inches(m, "header", page.Header);
    inches(m, "footer", page.Footer);
  }
  if (const xmlNode *p = Sub(root, "pageSetup")) {
    static const struct {
      int Id;
      float Width, Height;
    } papers[] = {{1, 612, 792},  {3, 792, 1224}, {5, 612, 1008}, {7, 522, 756},  {8, 842, 1191}, {9, 595, 842},
                  {11, 420, 595}, {12, 709, 1001}, {13, 499, 709}, {66, 1191, 1684}, {70, 298, 420}};
    for (const auto &paper : papers)
      if (paper.Id == Whole(p, "paperSize").value_or(1))
        page.Width = paper.Width, page.Height = paper.Height;
    if (Text(p, "orientation") == "landscape")
      std::swap(page.Width, page.Height);
    page.Scale = static_cast<float>(std::clamp(Real(p, "scale").value_or(100), 10.0, 400.0) / 100);
    page.FitWide = static_cast<int>(std::clamp<long>(Whole(p, "fitToWidth").value_or(1), 0, 10000));
    page.FitTall = static_cast<int>(std::clamp<long>(Whole(p, "fitToHeight").value_or(1), 0, 10000));
    page.AcrossFirst = Text(p, "pageOrder") == "overThenDown";
  }
  page.Fit = Flag(Sub(Sub(root, "sheetPr"), "pageSetUpPr"), "fitToPage", false);
  if (const xmlNode *o = Sub(root, "printOptions")) {
    page.Gridlines = Flag(o, "gridLines", false);
    page.Headings = Flag(o, "headings", false);
    page.CenterH = Flag(o, "horizontalCentered", false);
    page.CenterV = Flag(o, "verticalCentered", false);
  }
  if (const xmlNode *h = Sub(root, "headerFooter")) {
    page.HeaderText = DOCX::TextOf(Sub(h, "oddHeader"));
    page.FooterText = DOCX::TextOf(Sub(h, "oddFooter"));
  }
  auto breaks = [&](const char *name, std::vector<uint32_t> &to) {
    for (const xmlNode *b = Sub(Sub(root, name), "brk"); b; b = After(b, "brk"))
      if (const long id = Whole(b, "id").value_or(0); id > 0 && id < long(MostRows))
        to.push_back(static_cast<uint32_t>(id));
    std::sort(to.begin(), to.end());
  };
  breaks("rowBreaks", page.RowBreaks);
  breaks("colBreaks", page.ColumnBreaks);
}

void Workbook::ReadRules(Sheet &sheet, const xmlNode *root) {
  for (const xmlNode *f = Sub(root, "conditionalFormatting"); f; f = After(f, "conditionalFormatting")) {
    RuleSet set;
    set.Where = RangesOf(Text(f, "sqref").value_or(""));
    if (set.Where.empty())
      continue;
    for (const xmlNode *r = Sub(f, "cfRule"); r; r = After(r, "cfRule")) {
      Rule rule;
      rule.Type = Text(r, "type").value_or("");
      rule.Operator = Text(r, "operator").value_or("");
      rule.Text = Text(r, "text").value_or("");
      rule.Priority = static_cast<int>(Whole(r, "priority").value_or(0));
      rule.Stop = Flag(r, "stopIfTrue", false);
      rule.Rank = static_cast<int>(std::clamp<long>(Whole(r, "rank").value_or(10), 1, 1000));
      rule.Percent = Flag(r, "percent", false);
      rule.Bottom = Flag(r, "bottom", false);
      rule.Above = Flag(r, "aboveAverage", true);
      rule.Equal = Flag(r, "equalAverage", false);
      rule.Deviations = static_cast<int>(Whole(r, "stdDev").value_or(0));
      if (const auto dxf = Whole(r, "dxfId"); dxf && *dxf >= 0 && static_cast<size_t>(*dxf) < Changes.size())
        rule.Change = Changes[static_cast<size_t>(*dxf)];
      for (const xmlNode *e = Sub(r, "formula"); e; e = After(e, "formula"))
        rule.Formulas.push_back(DOCX::TextOf(e));
      const xmlNode *scale = Sub(r, "colorScale");
      if (!scale)
        scale = Sub(r, "dataBar");
      if (!scale)
        scale = Sub(r, "iconSet");
      if (scale) {
        for (const xmlNode *v = Sub(scale, "cfvo"); v; v = After(v, "cfvo"))
          rule.Steps.push_back({Text(v, "type").value_or("num"), Real(v, "val").value_or(0), 0, Flag(v, "gte", true)});
        size_t i = 0;
        for (const xmlNode *c = Sub(scale, "color"); c && i < rule.Steps.size(); c = After(c, "color"))
          rule.Steps[i++].Colour = std::max(0, ColourOf(c));
        rule.Icons = Text(scale, "iconSet").value_or("3TrafficLights1");
        rule.ShowValue = Flag(scale, "showValue", true);
        rule.Reversed = Flag(scale, "reverse", false);
      }
      set.Rules.push_back(std::move(rule));
    }
    sheet.Rules.push_back(std::move(set));
  }
}

void MakeUtf8(std::string &xml) {
  if (xml.size() < 2)
    return;
  bool other = static_cast<unsigned char>(xml[0]) >= 0xFE || xml[1] == 0;
  // Said at its start: <?xml version="1.0" encoding="ISO-8859-1"?>
  if (const size_t end = xml.compare(0, 5, "<?xml") == 0 ? xml.find("?>") : std::string::npos; end != std::string::npos) {
    if (size_t at = xml.find("encoding", 5); at < end && (at = xml.find_first_of("\"'", at)) < end) {
      std::string name = xml.substr(at + 1, xml.find(xml[at], at + 1) - at - 1);
      std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
      other |= name != "UTF-8" && name != "UTF8" && name != "US-ASCII";
    }
  }
  if (!other)
    return;
  if (xmlDoc *doc = DOCX::Parse(xml)) {
    xmlChar *out = nullptr;
    int size = 0;
    xmlDocDumpMemoryEnc(doc, &out, &size, "UTF-8");
    if (out)
      xml.assign(reinterpret_cast<const char *>(out), static_cast<size_t>(size));
    xmlFree(out);
    xmlFreeDoc(doc);
  }
}

std::optional<std::string> Workbook::SheetXml(const Sheet &sheet) const {
  auto bytes = Package.Read(sheet.Part);
  if (bytes)
    MakeUtf8(*bytes);
  return bytes;
}

void Workbook::ReadSheet(Sheet &sheet, const Measuring &measured) {
  sheet.Along = DocumentCore::GridAxis(MostColumns, sheet.DefaultWidth);
  sheet.Down = DocumentCore::GridAxis(MostRows, sheet.DefaultHeight);
  auto bytes = SheetXml(sheet);
  if (!bytes)
    return;
  // The cells apart from the rest.
  size_t start = std::string::npos, end = 0;
  for (size_t at = 0; (at = bytes->find("sheetData", at)) != std::string::npos; at += 9)
    if (at > 0 && ((*bytes)[at - 1] == '<' || (*bytes)[at - 1] == ':')) {
      start = bytes->find('>', at);
      break;
    }
  if (start != std::string::npos && (*bytes)[start - 1] != '/') {
    end = bytes->rfind("sheetData>");
    end = end == std::string::npos || end < start ? bytes->size() : bytes->rfind('<', end);
    ReadCells(sheet, std::string_view(*bytes).substr(start + 1, end - start - 1));
    bytes->erase(start + 1, end - start - 1);
  }
  if (xmlDoc *doc = DOCX::Parse(*bytes)) {
    const xmlNode *root = xmlDocGetRootElement(doc);
    ReadSettings(sheet, root);
    ReadRules(sheet, root);
    ReadValidations(sheet, root);
    sheet.Protected = Flag(Sub(root, "sheetProtection"), "sheet", false);
    sheet.KeepsObjects = sheet.Protected && Flag(Sub(root, "sheetProtection"), "objects", false);
    ReadFilter(sheet, Sub(root, "autoFilter"));
    Measure(sheet, measured);
    for (const xmlNode *l = Sub(Sub(root, "hyperlinks"), "hyperlink"); l; l = After(l, "hyperlink")) {
      const auto where = DocumentCore::ReadCellName(Text(l, "ref").value_or(""));
      if (!where)
        continue;
      Link link{*where, "", Text(l, "location").value_or("")};
      if (const auto id = DOCX::Attr(l, DOCX::Ns::R, "id")) {
        const DOCX::Relationships &rels = Package.RelationshipsOf(sheet.Part);
        if (const auto it = rels.find(*id); it != rels.end() && it->second.External)
          link.Uri = it->second.Target + (link.Place.empty() ? "" : "#" + link.Place);
      }
      sheet.Links.push_back(std::move(link));
    }
    xmlFreeDoc(doc);
  } else {
    Measure(sheet, measured);
  }
  ReadExtras(sheet);
}

// Data validation: in the sheet itself, or for lists on other sheets among
// its extensions, spelled another way.
void Workbook::ReadValidations(Sheet &sheet, const xmlNode *root) {
  auto read = [&](const xmlNode *list) {
    for (const xmlNode *v = Sub(list, "dataValidation"); v; v = After(v, "dataValidation")) {
      Validation out;
      const xmlNode *first = Sub(v, "formula1"), *second = Sub(v, "formula2"), *where = Sub(v, "sqref");
      out.Where = RangesOf(where ? DOCX::TextOf(where) : Text(v, "sqref").value_or(""));
      out.First = DOCX::TextOf(Sub(first, "f") ? Sub(first, "f") : first);
      out.Second = DOCX::TextOf(Sub(second, "f") ? Sub(second, "f") : second);
      out.Type = Text(v, "type").value_or("none");
      out.Operator = Text(v, "operator").value_or("between");
      out.Blank = Flag(v, "allowBlank", false);
      out.Shown = !Flag(v, "showDropDown", false); // (It says the opposite of its name.)
      out.Stops = Flag(v, "showErrorMessage", false) && Text(v, "errorStyle").value_or("stop") == "stop";
      out.Title = Text(v, "errorTitle").value_or("");
      out.Message = Text(v, "error").value_or("");
      if (!out.Where.empty() && out.Type != "none")
        sheet.Validations.push_back(std::move(out));
    }
  };
  read(Sub(root, "dataValidations"));
  for (const xmlNode *e = Sub(Sub(root, "extLst"), "ext"); e; e = After(e, "ext"))
    read(Sub(e, "dataValidations"));
}

bool Workbook::MeasureRow(Sheet &sheet, Row &row, const Measuring &measured) {
  if (row.Height >= 0 && !row.Measured)
    return false;
  if (m_Lines.size() < Looks.size())
    m_Lines.resize(Looks.size(), -1);
  float height = sheet.DefaultHeight;
  for (const Cell &cell : row.Cells) {
    if (cell.Kind == CellKind::Empty)
      continue;
    const Look &look = Looks[cell.Look];
    float &line = m_Lines[cell.Look];
    if (line < 0)
      line = look.Text.Size == Looks[0].Text.Size ? 0 : measured.Height({"0", {}}, look, 0) + 1.5f;
    const float one = std::max(line, sheet.DefaultHeight);
    height = std::max(height, one);
    if (cell.Kind != CellKind::Text || (!look.Wrap && look.Turn == 0) || sheet.MergedAt({row.Index, cell.Column}))
      continue;
    const CellText &text = Texts[cell.Text];
    const float width = sheet.Along.SizeOf(cell.Column);
    // Worth laying out only if it can't fit on a line; and in a sheet
    // of very many, reckoned instead.
    const bool longer = text.Text.size() * look.Text.Size * 0.35f > width || text.Text.find('\n') != std::string::npos;
    if (look.Turn == 0 && !longer)
      continue;
    // (The same texts come again and again, in columns as wide.)
    const auto known = m_Heights.find({cell.Text, cell.Look, width});
    if (known != m_Heights.end())
      height = std::max(height, known->second);
    else if (m_Heights.size() < 20000)
      height = std::max(height, m_Heights[{cell.Text, cell.Look, width}] = measured.Height(text, look, width) + 1.5f);
    else
      height = std::max(height, std::ceil(text.Text.size() * look.Text.Size * 0.5f / std::max(width, 6.0f)) * one);
  }
  height = std::min(height, 409.0f);
  const bool changed = height != row.Height;
  row.Height = height;
  row.Measured = true;
  return changed;
}

void Workbook::PlaceRows(Sheet &sheet) {
  sheet.Down = DocumentCore::GridAxis(MostRows, sheet.DefaultHeight);
  uint32_t next = 0;
  for (const Row &row : sheet.Rows) {
    sheet.Down.SizeFrom(next, sheet.DefaultHeight);
    sheet.Down.SizeFrom(row.Index, row.Hidden ? 0 : row.Height);
    next = row.Index + 1;
    for (const Cell &cell : row.Cells) {
      const Look &look = Looks[cell.Look];
      if (cell.Kind == CellKind::Empty && look.Back.Colour < 0 && look.Back.Ink < 0 && !look.Edges.Any())
        continue;
      sheet.UsedRows = std::max(sheet.UsedRows, row.Index + 1);
      sheet.UsedColumns = std::max<uint32_t>(sheet.UsedColumns, cell.Column + 1);
    }
  }
  sheet.Down.SizeFrom(next, sheet.DefaultHeight);
}

void Workbook::ReadFilter(Sheet &sheet, const xmlNode *filter) {
  const auto where = DocumentCore::ReadCellName(Text(filter, "ref").value_or(""));
  if (!where)
    return;
  FilteredRows rows{*where, {}};
  for (const xmlNode *f = Sub(filter, "filterColumn"); f; f = After(f, "filterColumn"))
    if (xmlFirstElementChild(const_cast<xmlNode *>(f))) // (Else only its button is hidden.)
      rows.Columns.push_back(where->Column0 + static_cast<uint32_t>(std::max(0l, Whole(f, "colId").value_or(0))));
  if (rows.Columns.empty())
    return;
  sheet.Filtered.push_back(std::move(rows));
}

void Workbook::PlaceAll(Sheet &sheet) {
  sheet.UsedRows = sheet.UsedColumns = 0;
  PlaceRows(sheet);
  for (const Table &t : sheet.Tables) {
    sheet.UsedRows = std::max(sheet.UsedRows, t.Where.Row1 + 1);
    sheet.UsedColumns = std::max(sheet.UsedColumns, t.Where.Column1 + 1);
  }
  PlaceObjects(sheet);
}

void Workbook::PlaceObjects(Sheet &sheet) {
  sheet.Objects.clear();
  sheet.Placings.clear();
  const std::string part = Package.Related(sheet.Part, "drawing");
  if (!part.empty() || DrawingOf)
    ReadDrawing(sheet, part);
}

// Where the rows are, those with no height of their own as tall as what's
// in them, and how much of the sheet is used.
void Workbook::Measure(Sheet &sheet, const Measuring &measured) {
  for (Row &row : sheet.Rows)
    MeasureRow(sheet, row, measured);
  PlaceRows(sheet);
}

} // namespace XLSX
