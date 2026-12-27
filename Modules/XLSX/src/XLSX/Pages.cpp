// Sheets as they're printed: cut into pages of whole rows and columns, with
// their titles, headers and footers.
#include "XLSX/XLSXDocument.h"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace XLSX {

using DocumentCore::PageBitmap;

static constexpr size_t MostPages = 50000; // A sheet styled to its last cell has millions

void XLSXDocument::Paginate() {
  m_Pages.clear();
  m_PagesOld = false;
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i) {
    const Sheet &s = m_Book.Sheets[i];
    if (s.Hidden)
      continue;
    if (!s.Page.Areas.empty()) {
      // Whole rows and columns, as far as there's anything.
      for (CellRange area : s.Page.Areas) {
        area.Row1 = std::min(area.Row1, std::max(area.Row0, s.UsedRows ? s.UsedRows - 1 : 0));
        area.Column1 = std::min(area.Column1, std::max(area.Column0, s.UsedColumns ? s.UsedColumns - 1 : 0));
        PaginateSheet(i, area);
      }
    } else if (s.UsedRows && s.UsedColumns) {
      PaginateSheet(i, Printed(s));
    }
  }
  // An empty workbook is still a page.
  if (m_Pages.empty())
    m_Pages.push_back({m_Book.Active, 1, {0, 0, 0, 0}, 1});
}

// What of a sheet is printed when it doesn't say: all that's used, and as far
// as merged cells and long text go on past that.
CellRange XLSXDocument::Printed(const Sheet &s) {
  CellRange area{0, 0, s.UsedRows - 1, s.UsedColumns - 1};
  for (const CellRange &m : s.Merged)
    if (m.Row0 < s.UsedRows && m.Column0 < s.UsedColumns) {
      area.Row1 = std::max(area.Row1, std::min(m.Row1, m.Row0 + 1000));
      area.Column1 = std::max(area.Column1, std::min(m.Column1, m.Column0 + 100));
    }
  double end = s.Along.StartOf(area.Column1 + 1);
  int measured = 0;
  for (const Row &row : s.Rows) {
    if (row.Hidden)
      continue;
    // Only a row's last text has empty cells all the way.
    const auto last = std::find_if(row.Cells.rbegin(), row.Cells.rend(), [](const Cell &c) { return c.Kind != CellKind::Empty; });
    if (last == row.Cells.rend() || last->Kind != CellKind::Text || s.Along.SizeOf(last->Column) <= 0)
      continue;
    const Look &look = m_Book.Looks[last->Look];
    if (look.Wrap || look.Shrink || look.Turn != 0 || (look.H != Across::General && look.H != Across::Left))
      continue;
    const CellText &text = m_Book.Texts[last->Text];
    const double start = s.Along.StartOf(last->Column) + Pad + look.Indent * IndentStep;
    // Worth laying out only if it could get there.
    if (text.Text.size() > 4096 || start + text.Text.size() * look.Text.Size * 1.1 <= end || s.MergedAt({row.Index, last->Column}))
      continue;
    if (++measured > 5000)
      break;
    Set(text.Text, text.Runs, look.Text);
    int wide = 0;
    pango_layout_get_size(m_Layout, &wide, nullptr);
    end = std::max(end, start + double(wide) / PANGO_SCALE);
  }
  area.Column1 = std::max(area.Column1, s.Along.At(end - 0.01));
  return area;
}

void XLSXDocument::PaginateSheet(uint32_t index, const CellRange &area) {
  const Sheet &s = m_Book.Sheets[index];
  const PageSetup &p = s.Page;
  const double width = std::max(36.0f, p.Width - p.Left - p.Right), height = std::max(36.0f, p.Height - p.Top - p.Bottom);
  if (s.Chart) {
    // Its one chart, on one page.
    double w = 1, h = 1;
    for (const Object &o : s.Objects)
      w = std::max(w, o.X + o.Width), h = std::max(h, o.Y + o.Height);
    m_Pages.push_back({index, 1, area, static_cast<float>(std::clamp(std::min(width / w, height / h), 0.05, 4.0))});
    return;
  }
  auto cut = [](const DocumentCore::GridAxis &axis, uint32_t first, uint32_t last, double room,
                const std::vector<uint32_t> &breaks, const std::optional<std::pair<uint32_t, uint32_t>> &titles) {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    const double titled = titles ? axis.StartOf(titles->second + 1) - axis.StartOf(titles->first) : 0;
    uint32_t from = first;
    while (from <= last && out.size() < MostPages) {
      const double space = std::max(1.0, room - (titles && from > titles->second ? titled : 0));
      uint32_t to = axis.At(axis.StartOf(from) + space + 0.01);
      if (axis.StartOf(to + 1) > axis.StartOf(from) + space + 0.01 && to > from)
        --to;
      to = std::clamp(to, from, last);
      if (const auto it = std::upper_bound(breaks.begin(), breaks.end(), from); it != breaks.end() && *it <= to)
        to = *it - 1;
      out.emplace_back(from, to);
      from = to + 1;
    }
    return out;
  };
  static const std::vector<uint32_t> none;
  double scale = p.Scale;
  auto columnsAt = [&](double k) { return cut(s.Along, area.Column0, area.Column1, width / k, p.Fit ? none : p.ColumnBreaks, p.TitleColumns); };
  auto rowsAt = [&](double k) { return cut(s.Down, area.Row0, area.Row1, height / k, p.Fit ? none : p.RowBreaks, p.TitleRows); };
  if (p.Fit) {
    const double w = s.Along.StartOf(area.Column1 + 1) - s.Along.StartOf(area.Column0);
    const double h = s.Down.StartOf(area.Row1 + 1) - s.Down.StartOf(area.Row0);
    scale = 1;
    if (p.FitWide && w > 0)
      scale = std::min(scale, width * p.FitWide / w);
    if (p.FitTall && h > 0)
      scale = std::min(scale, height * p.FitTall / h);
    scale = std::max(0.1, std::floor(scale * 100 + 1e-9) / 100);
    while (scale > 0.105 && ((p.FitWide && columnsAt(scale).size() > static_cast<size_t>(p.FitWide)) ||
                             (p.FitTall && rowsAt(scale).size() > static_cast<size_t>(p.FitTall))))
      scale -= 0.01;
  }
  const auto columns = columnsAt(scale), rows = rowsAt(scale);
  uint32_t number = 1;
  for (const Page &page : m_Pages)
    number += page.Sheet == index;
  auto add = [&](const auto &r, const auto &c) {
    if (m_Pages.size() < MostPages)
      m_Pages.push_back({index, number++, {r.first, c.first, r.second, c.second}, static_cast<float>(scale)});
  };
  if (p.AcrossFirst) {
    for (const auto &r : rows)
      for (const auto &c : columns)
        add(r, c);
  } else {
    for (const auto &c : columns)
      for (const auto &r : rows)
        add(r, c);
  }
}

DocumentCore::PageSize XLSXDocument::GetPageSize(uint32_t index) const {
  if (index >= m_Pages.size())
    return {};
  const PageSetup &p = m_Book.Sheets[m_Pages[index].Sheet].Page;
  return {p.Width, p.Height};
}

bool XLSXDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  out.clear();
  int32_t last = -1;
  for (size_t i = 0; i < m_Pages.size(); ++i)
    if (static_cast<int32_t>(m_Pages[i].Sheet) != last) {
      last = static_cast<int32_t>(m_Pages[i].Sheet);
      out.push_back({m_Book.Sheets[m_Pages[i].Sheet].Name, {static_cast<int32_t>(i), -1.0f}, false, {}});
    }
  return true;
}

// "&L&BBudget&RPage &P of &N": up to three parts, each with codes in it.
void XLSXDocument::DrawHeaderFooter(cairo_t *cr, const Page &page, const std::string &code, bool footer) {
  if (code.empty())
    return;
  const PageSetup &p = m_Book.Sheets[page.Sheet].Page;
  struct Part {
    CellText Text;
  } parts[3];
  int now = 1;
  Font font;
  font.Family = m_Book.Looks[0].Text.Family;
  uint32_t of = 0;
  for (const Page &other : m_Pages)
    of += other.Sheet == page.Sheet;
  auto add = [&](const std::string &text) {
    if (text.empty())
      return;
    CellText &to = parts[now].Text;
    to.Text += text;
    if (!to.Runs.empty() && to.Runs.back().Style == font)
      to.Runs.back().Length += static_cast<uint32_t>(text.size());
    else
      to.Runs.push_back({static_cast<uint32_t>(text.size()), font});
  };
  const std::time_t clock = std::time(nullptr);
  std::tm today{};
  localtime_r(&clock, &today);
  for (size_t i = 0; i < code.size(); ++i) {
    if (code[i] != '&' || i + 1 >= code.size()) {
      if (code[i] != '\r')
        add(std::string(1, code[i]));
      continue;
    }
    const char what = code[++i];
    char text[32];
    switch (what) {
    case 'L':
    case 'C':
    case 'R':
      now = what == 'L' ? 0 : what == 'C' ? 1 : 2;
      font = Font{};
      font.Family = m_Book.Looks[0].Text.Family;
      break;
    case 'P':
      add(std::to_string(page.Number));
      break;
    case 'N':
      add(std::to_string(of));
      break;
    case 'D':
      std::strftime(text, sizeof text, "%x", &today);
      add(text);
      break;
    case 'T':
      std::strftime(text, sizeof text, "%H:%M", &today);
      add(text);
      break;
    case 'F':
      add(m_FileName);
      break;
    case 'A':
      add(m_Book.Sheets[page.Sheet].Name);
      break;
    case 'B':
      font.Bold = !font.Bold;
      break;
    case 'I':
      font.Italic = !font.Italic;
      break;
    case 'U':
      font.Underline = !font.Underline;
      break;
    case 'S':
      font.Strike = !font.Strike;
      break;
    case 'K': // A colour, as RRGGBB or as the theme's
      if (i + 6 < code.size() + 0) {
        const std::string hex = code.substr(i + 1, 6);
        if (hex.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
          font.Colour = static_cast<int32_t>(std::strtol(hex.c_str(), nullptr, 16));
        i += 6;
      }
      break;
    case '"': {
      const size_t end = code.find('"', i + 1);
      if (end == std::string::npos)
        break;
      const std::string name = code.substr(i + 1, end - i - 1);
      const size_t comma = name.find(',');
      if (comma > 0 && name[0] != '-')
        font.Family = name.substr(0, comma);
      const std::string style = comma == std::string::npos ? "" : name.substr(comma + 1);
      font.Bold = style.find("Bold") != std::string::npos;
      font.Italic = style.find("Italic") != std::string::npos;
      i = end;
      break;
    }
    case '&':
      add("&");
      break;
    default:
      if (what >= '0' && what <= '9') {
        int size = 0;
        for (; i < code.size() && code[i] >= '0' && code[i] <= '9' && size < 100; ++i)
          size = size * 10 + (code[i] - '0');
        --i;
        font.Size = static_cast<float>(std::clamp(size, 1, 409));
      }
    }
  }
  Canvas c;
  c.Cr = cr;
  c.Scale = 1;
  for (int k = 0; k < 3; ++k) {
    if (parts[k].Text.Text.empty())
      continue;
    Set(parts[k].Text.Text, parts[k].Text.Runs, m_Book.Looks[0].Text);
    pango_layout_set_width(m_Layout, static_cast<int>(std::max(36.0f, p.Width - p.Left - p.Right) * PANGO_SCALE));
    pango_layout_set_alignment(m_Layout, k == 0 ? PANGO_ALIGN_LEFT : k == 1 ? PANGO_ALIGN_CENTER : PANGO_ALIGN_RIGHT);
    int h = 0;
    pango_layout_get_size(m_Layout, nullptr, &h);
    Show(c, p.Left, footer ? p.Height - p.Footer - double(h) / PANGO_SCALE : p.Header, 0);
  }
}

// A page's parts: its cells, and the titles over and beside them. scale is
// the pixels to a point of the page; cr is in those.
void XLSXDocument::DrawPage(cairo_t *cr, const Page &page, double scale, std::vector<DocumentCore::TextWord> *words) {
  const Sheet &s = m_Book.Sheets[page.Sheet];
  const PageSetup &p = s.Page;
  Canvas c;
  c.Cr = cr;
  c.Scale = scale * page.Scale;
  c.Gridlines = p.Gridlines && !s.Chart;
  c.Marks = false;
  c.Words = words;
  if (s.Chart) {
    c.Width = static_cast<int>(p.Width * scale);
    c.Height = static_cast<int>(p.Height * scale);
    cairo_save(cr);
    cairo_translate(cr, p.Left * scale, p.Top * scale);
    DrawObjects(c, page.Sheet);
    cairo_restore(cr);
    return;
  }
  struct Span {
    uint32_t First, Last;
    int64_t From, Size; // Pixels of the sheet
    double At;          // Where on the page
  };
  auto spans = [&](const DocumentCore::GridAxis &axis, uint32_t first, uint32_t last,
                   const std::optional<std::pair<uint32_t, uint32_t>> &titles) {
    std::vector<Span> out;
    double at = 0;
    auto add = [&](uint32_t a, uint32_t b) {
      const int64_t from = std::llround(axis.StartOf(a) * c.Scale), to = std::llround(axis.StartOf(b + 1) * c.Scale);
      out.push_back({a, b, from, to - from, at});
      at += double(to - from);
    };
    if (titles && first > titles->second)
      add(titles->first, titles->second);
    add(first, last);
    return out;
  };
  auto rows = spans(s.Down, page.Cells.Row0, page.Cells.Row1, p.TitleRows);
  auto columns = spans(s.Along, page.Cells.Column0, page.Cells.Column1, p.TitleColumns);
  double x = std::round(p.Left * scale), y = std::round(p.Top * scale);
  if (p.CenterH)
    x += std::max(0.0, std::round(((p.Width - p.Left - p.Right) * scale - columns.back().At - double(columns.back().Size)) / 2));
  if (p.CenterV)
    y += std::max(0.0, std::round(((p.Height - p.Top - p.Bottom) * scale - rows.back().At - double(rows.back().Size)) / 2));
  for (const Span &r : rows)
    for (const Span &k : columns) {
      // (A row or column bigger than the page goes no further than it.)
      const double w = std::min<double>(double(k.Size), p.Width * scale), h = std::min<double>(double(r.Size), p.Height * scale);
      if (w <= 0 || h <= 0)
        continue;
      cairo_save(cr);
      cairo_translate(cr, x + k.At, y + r.At);
      // A pixel more, for the lines on its top and left.
      cairo_rectangle(cr, -1, -1, w + 1, h + 1);
      cairo_clip(cr);
      c.X = k.From;
      c.Y = r.From;
      c.Width = static_cast<int>(w);
      c.Height = static_cast<int>(h);
      c.Within = {r.First, k.First, r.Last, k.Last};
      Draw(c, page.Sheet);
      cairo_restore(cr);
    }
}

bool XLSXDocument::RenderPage(uint32_t index, float scale, PageBitmap &out) {
  out.Reset();
  if (index >= m_Pages.size() || !(scale > 0))
    return false;
  const Page &page = m_Pages[index];
  const PageSetup &p = m_Book.Sheets[page.Sheet].Page;
  const uint32_t w = static_cast<uint32_t>(std::max(1L, std::lround(p.Width * scale)));
  const uint32_t h = static_cast<uint32_t>(std::max(1L, std::lround(p.Height * scale)));
  cairo_surface_t *surface = SurfaceFor(out, w, h);
  if (!surface)
    return false;
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  DrawPage(cr, page, scale, nullptr);
  cairo_scale(cr, scale, scale);
  DrawHeaderFooter(cr, page, p.HeaderText, false);
  DrawHeaderFooter(cr, page, p.FooterText, true);
  cairo_destroy(cr);
  Finish(surface, out, w, h);
  return true;
}

bool XLSXDocument::GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) {
  out.clear();
  if (index >= m_Pages.size())
    return false;
  // Gone over for its text rather than drawn: on a surface of nothing.
  cairo_rectangle_t everything{-20000, -20000, 40000, 40000};
  cairo_surface_t *surface = cairo_recording_surface_create(CAIRO_CONTENT_ALPHA, &everything);
  cairo_t *cr = cairo_create(surface);
  DrawPage(cr, m_Pages[index], 1, &out);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  return true;
}

} // namespace XLSX
