// What's over the cells that's drawn from them: charts as the cells are
// now, histograms, and slicers' buttons.
#include "XLSX/Nodes.h"
#include "XLSX/XLSXDocument.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace XLSX {

std::vector<Area> XLSXDocument::CellsNamed(uint32_t sheet, const std::string &formula) {
  std::string of = m_Book.FormulaNow && sheet < m_Book.Sheets.size() ? m_Book.FormulaNow(m_Book.Sheets[sheet], formula) : formula;
  if (of.starts_with('('))
    of = "(" + of + ")"; // Several: one argument
  const auto v = of.empty() ? std::nullopt : m_Calc.Evaluate(of, sheet, {}, {}, true);
  return v && v->Is(Value::Kind::Cells) ? v->Where : std::vector<Area>();
}

void XLSXDocument::FollowCells(uint32_t sheet, DOCX::Chart &chart) {
  // Every cell of some, hidden ones left out as Excel does.
  auto each = [&](const std::string &from, auto &&take) {
    const std::vector<Area> areas = CellsNamed(sheet, from);
    for (const Area &a : areas) {
      const Sheet &s = m_Book.Sheets[a.Sheet];
      if (uint64_t(a.Where.Row1 - a.Where.Row0 + 1) * (a.Where.Column1 - a.Where.Column0 + 1) > 100000)
        continue;
      for (uint32_t r = a.Where.Row0; r <= a.Where.Row1; ++r) {
        const Row *row = s.RowAt(r);
        if (row && row->Hidden)
          continue;
        for (uint32_t c = a.Where.Column0; c <= a.Where.Column1; ++c)
          if (s.Along.SizeOf(c) > 0)
            take(s, s.CellAt({r, c}));
      }
    }
    return !areas.empty();
  };
  auto text = [&](const Sheet &s, const Cell *cell) {
    return cell ? m_Book.ShownOf(s, *cell, m_Book.Looks[cell->Look]).Text : std::string();
  };
  auto numbers = [&](const std::string &from, std::vector<double> &to) {
    std::vector<double> found;
    if (each(from, [&](const Sheet &, const Cell *cell) {
          found.push_back(!cell || cell->Kind == CellKind::Empty ? std::numeric_limits<double>::quiet_NaN()
                          : cell->Kind == CellKind::Number       ? cell->Number
                                                                 : 0);
        }))
      to = std::move(found);
  };
  auto words = [&](const std::string &from, std::string &to) {
    std::string found;
    if (each(from, [&](const Sheet &s, const Cell *cell) {
          const std::string one = text(s, cell);
          found += (found.empty() || one.empty() ? "" : " ") + one;
        }))
      to = std::move(found);
  };
  std::vector<std::string> categories;
  const std::vector<Area> named = CellsNamed(sheet, chart.CategoriesFrom);
  if (named.size() == 1 && named[0].Where.Column1 > named[0].Where.Column0 && named[0].Where.Row1 > named[0].Where.Row0) {
    // Labels in levels: the innermost, as they're drawn.
  } else if (each(chart.CategoriesFrom, [&](const Sheet &s, const Cell *cell) { categories.push_back(text(s, cell)); })) {
    chart.Categories = std::move(categories);
  }
  for (DOCX::ChartPlot &plot : chart.Plots)
    for (DOCX::ChartSeries &s : plot.Series) {
      words(s.NameFrom, s.Name);
      numbers(s.ValuesFrom, s.Values);
      if (!s.XFrom.empty()) {
        numbers(s.XFrom, s.X);
        // Texts along the bottom: counted instead.
        bool any = false;
        each(s.XFrom, [&](const Sheet &, const Cell *cell) { any |= cell && cell->Kind == CellKind::Text; });
        for (size_t i = 0; any && i < s.X.size(); ++i)
          s.X[i] = double(i + 1);
      }
    }
  words(chart.TitleFrom, chart.Title);
  if (chart.TitleIsName && !chart.Plots.empty() && !chart.Plots[0].Series.empty())
    chart.Title = chart.Plots[0].Series[0].Name;
}

bool XLSXDocument::ReadHistogram(uint32_t sheet, const xmlNode *root, DOCX::Chart &out) {
  const xmlNode *chart = Sub(root, "chart"), *plot = Sub(chart, "plotArea");
  const xmlNode *series = Sub(Sub(plot, "plotAreaRegion"), "series");
  const xmlNode *binning = Sub(Sub(series, "layoutPr"), "binning");
  if (!binning)
    return false;
  out = DOCX::Chart();
  // Its numbers: the series' data, by its number.
  const xmlNode *data = Sub(Sub(root, "chartData"), "data");
  const std::string wanted = Text(Sub(series, "dataId"), "val").value_or("0");
  while (data && Text(data, "id").value_or("0") != wanted)
    data = After(data, "data");
  std::vector<double> values;
  const NumberFormat *format = nullptr;
  if (const xmlNode *numbers = Sub(data, "numDim")) {
    const std::vector<Area> areas = CellsNamed(sheet, DOCX::TextOf(Sub(numbers, "f")));
    for (const Area &a : areas)
      m_Calc.EachCell(a, [&](CellRef at, const Value &v) {
        if (!v.Is(Value::Kind::Number))
          return;
        const Sheet &s = m_Book.Sheets[a.Sheet];
        if (!format)
          if (const Cell *cell = s.CellAt(at))
            format = &m_Book.Formats[m_Book.Looks[cell->Look].Format];
        values.push_back(v.Number);
      });
    if (areas.empty())
      for (const xmlNode *pt = Sub(Sub(numbers, "lvl"), "pt"); pt; pt = After(pt, "pt"))
        if (const auto v = DOCX::Real(DOCX::TextOf(pt)))
          values.push_back(*v);
  }
  if (values.empty())
    return false;
  // The bins: as wide, or as many, as it says; else as Scott's rule has it.
  const auto [least, most] = std::minmax_element(values.begin(), values.end());
  const auto under = Real(binning, "underflow"), over = Real(binning, "overflow");
  const double low = under ? *under : *least, high = over ? *over : *most;
  double width = Real(Sub(binning, "binSize"), "val").value_or(0);
  const double count = Real(Sub(binning, "binCount"), "val").value_or(0);
  if (!(width > 0) && count >= 1)
    width = (high - low) / std::floor(count);
  if (!(width > 0)) {
    double mean = 0, square = 0;
    for (double v : values)
      mean += v / double(values.size());
    for (double v : values)
      square += (v - mean) * (v - mean);
    width = 3.49 * std::sqrt(square / std::max(1.0, double(values.size()) - 1)) / std::cbrt(double(values.size()));
    // (To two figures.)
    if (width > 0) {
      const double unit = std::pow(10, std::floor(std::log10(width)) - 1);
      width = std::ceil(width / unit) * unit;
    }
  }
  if (!(width > 0))
    width = 1;
  const size_t bins = static_cast<size_t>(std::clamp(std::ceil((high - low) / width - 1e-9), 1.0, 1000.0));
  const bool right = Text(binning, "intervalClosed").value_or("r") != "l";
  std::vector<double> counts(bins + 2, 0); // And what's under, and over
  for (double v : values) {
    if (under && (right ? v <= low : v < low)) {
      ++counts[0];
    } else if (over && (right ? v > high : v >= high)) {
      ++counts[bins + 1];
    } else {
      const double at = (v - low) / width;
      const double bin = right ? std::ceil(at - 1e-9) - 1 : std::floor(at + 1e-9);
      ++counts[1 + static_cast<size_t>(std::clamp(bin, 0.0, double(bins - 1)))];
    }
  }
  auto text = [&](double v) {
    const Shown shown = format ? format->Number(v, m_Book.From1904) : Shown{General(v)};
    return shown.Impossible || shown.Text.empty() ? General(v) : shown.Text;
  };
  DOCX::ChartSeries bars;
  if (under) {
    out.Categories.push_back((right ? "\u2264 " : "< ") + text(low));
    bars.Values.push_back(counts[0]);
  }
  for (size_t i = 0; i < bins; ++i) {
    const double from = low + width * double(i);
    const bool closed = right ? i == 0 && !under : true, end = right || (i + 1 == bins && !over);
    out.Categories.push_back((closed ? "[" : "(") + text(from) + ", " + text(from + width) + (end ? "]" : ")"));
    bars.Values.push_back(counts[i + 1]);
  }
  if (over) {
    out.Categories.push_back((right ? "> " : "\u2265 ") + text(high));
    bars.Values.push_back(counts[bins + 1]);
  }
  const xmlNode *look = Sub(Sub(series, "spPr"), "solidFill");
  bars.Colour = look ? DOCX::ReadColour(look, m_Book.Theme) : -1;
  if (bars.Colour < 0)
    bars.Colour = m_Book.ThemeColour(4);
  DOCX::ChartPlot of;
  of.GapWidth = 0.02f; // (A line of white between them.)
  of.ShowValues = Sub(series, "dataLabels") != nullptr;
  of.Series.push_back(std::move(bars));
  out.Plots.push_back(std::move(of));
  out.Gridlines = false;
  for (const xmlNode *axis = Sub(plot, "axis"); axis; axis = After(axis, "axis")) {
    if (Sub(axis, "valScaling"))
      out.Gridlines = Sub(axis, "majorGridlines") != nullptr;
    if (const auto size = Whole(Sub(Sub(Sub(Sub(axis, "txPr"), "p"), "pPr"), "defRPr"), "sz"))
      out.AxisSize = static_cast<float>(std::clamp(*size / 100.0, 4.0, 40.0));
  }
  if (const xmlNode *title = Sub(chart, "title")) {
    const xmlNode *tx = Sub(Sub(title, "tx"), "txData");
    out.HasTitle = true;
    out.Title = DOCX::TextOf(Sub(tx, "v"));
    if (out.Title.empty())
      for (const xmlNode *p = Sub(Sub(Sub(title, "tx"), "rich"), "p"); p; p = After(p, "p"))
        for (const xmlNode *r = Sub(p, "r"); r; r = After(r, "r"))
          out.Title += DOCX::TextOf(Sub(r, "t"));
    if (out.Title.empty())
      out.Title = "Chart Title";
  }
  return true;
}

void XLSXDocument::DrawSlicer(const Canvas &c, const Object &o) {
  const Slicer &slicer = *o.Buttons;
  cairo_t *cr = c.Cr;
  auto ink = [&](int32_t colour) {
    cairo_set_source_rgb(cr, (colour >> 16 & 255) / 255.0, (colour >> 8 & 255) / 255.0, (colour & 255) / 255.0);
  };
  const int32_t accent = m_Book.ThemeColour(4);
  Font font;
  font.Family = m_Book.Theme.Minor;
  cairo_save(cr);
  cairo_rectangle(cr, 0, 0, o.Width * c.Scale, o.Height * c.Scale);
  cairo_clip(cr);
  cairo_save(cr);
  cairo_scale(cr, c.Scale, c.Scale);
  cairo_rectangle(cr, 0.4, 0.4, o.Width - 0.8, o.Height - 0.8);
  ink(0xFFFFFF);
  cairo_fill_preserve(cr);
  ink(0xBFBFBF);
  cairo_set_line_width(cr, 0.75);
  cairo_stroke(cr);
  cairo_restore(cr);
  auto write = [&](const std::string &text, const Font &look, double x, double y, double width, double height, int32_t colour) {
    Set(text, {}, look);
    pango_layout_set_width(m_Layout, static_cast<int>(std::max(4.0, width) * PANGO_SCALE));
    pango_layout_set_ellipsize(m_Layout, PANGO_ELLIPSIZE_END);
    int w = 0, h = 0;
    pango_layout_get_size(m_Layout, &w, &h);
    Show(c, x * c.Scale, (y + (height - double(h) / PANGO_SCALE) / 2) * c.Scale, colour);
    pango_layout_set_ellipsize(m_Layout, PANGO_ELLIPSIZE_NONE);
  };
  double top = 6;
  if (!slicer.Caption.empty()) {
    Font bold = font;
    bold.Bold = true;
    write(slicer.Caption, bold, 8, 3, o.Width - 16, 20, 0x000000);
    cairo_save(cr);
    cairo_scale(cr, c.Scale, c.Scale);
    ink(Tinted(accent, 0.4));
    cairo_set_line_width(cr, 0.75);
    cairo_move_to(cr, 6, 25);
    cairo_line_to(cr, o.Width - 6, 25);
    cairo_stroke(cr);
    cairo_restore(cr);
    top = 29;
  }
  const double room = o.Height - top - 6, gap = 2;
  const size_t columns = static_cast<size_t>(slicer.Columns), rows = (slicer.Items.size() + columns - 1) / columns;
  const bool more = double(rows) * (slicer.RowHeight + gap) - gap > room; // Scrolled, in Excel
  const double width = o.Width - 14 - (more ? 10 : 0), each = (width - gap * double(columns - 1)) / double(columns);
  if (room > 4 && each > 4) {
    cairo_rectangle(cr, 0, top * c.Scale, o.Width * c.Scale, room * c.Scale);
    cairo_clip(cr);
    for (size_t i = 0; i < slicer.Items.size(); ++i) {
      const Slicer::Item &item = slicer.Items[i];
      const double x = 7 + double(i % columns) * (each + gap), y = top + double(i / columns) * (slicer.RowHeight + gap);
      if (y > top + room)
        break;
      cairo_save(cr);
      cairo_scale(cr, c.Scale, c.Scale);
      cairo_rectangle(cr, x + 0.4, y + 0.4, each - 0.8, slicer.RowHeight - 0.8);
      ink(item.Chosen ? Tinted(accent, 0.8) : 0xFFFFFF);
      cairo_fill_preserve(cr);
      ink(item.Chosen ? Tinted(accent, 0.6) : 0xCCCCCC);
      cairo_set_line_width(cr, 0.75);
      cairo_stroke(cr);
      cairo_restore(cr);
      write(item.Text, font, x + 5, y, each - 8, slicer.RowHeight, item.Empty ? 0x959595 : item.Chosen ? 0x000000 : 0x595959);
    }
    if (more) {
      cairo_save(cr);
      cairo_scale(cr, c.Scale, c.Scale);
      ink(0xEDEDED);
      cairo_rectangle(cr, o.Width - 14, top, 8, room);
      cairo_fill(cr);
      ink(0xC1C1C1);
      cairo_rectangle(cr, o.Width - 13, top + 1, 6, std::max(12.0, room * room / (double(rows) * (slicer.RowHeight + gap))));
      cairo_fill(cr);
      cairo_restore(cr);
    }
  }
  cairo_restore(cr);
}

} // namespace XLSX
