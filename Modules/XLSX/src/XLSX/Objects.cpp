// What's over the cells that's drawn from them: charts as the cells are
// now, histograms, and slicers' buttons.
#include "XLSX/Nodes.h"
#include "XLSX/XLSXDocument.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace XLSX {

std::vector<Area> XLSXDocument::CellsNamed(uint32_t sheet, const std::string &formula) {
  std::string of = formula;
  if (of.starts_with('('))
    of = "(" + of + ")"; // Several: one argument
  const auto v = of.empty() ? std::nullopt : m_Calc.Evaluate(of, sheet, {}, {}, true);
  return v && v->Is(Value::Kind::Cells) ? v->Where : std::vector<Area>();
}

bool XLSXDocument::ReadPoints(uint32_t sheet, const std::string &formula, std::vector<ChartPoint> &out) {
  out.clear();
  const std::vector<Area> areas = CellsNamed(sheet, formula);
  for (const Area &a : areas) {
    const Sheet &s = m_Book.Sheets[a.Sheet];
    if (uint64_t(a.Where.Row1 - a.Where.Row0 + 1) * (a.Where.Column1 - a.Where.Column0 + 1) > 100000)
      continue;
    for (uint32_t r = a.Where.Row0; r <= a.Where.Row1; ++r)
      for (uint32_t c = a.Where.Column0; c <= a.Where.Column1; ++c) {
        const Row *row = s.RowAt(r);
        if ((row && row->Hidden) || s.Along.SizeOf(c) <= 0)
          continue;
        ChartPoint p;
        p.Number = std::numeric_limits<double>::quiet_NaN();
        if (const Cell *cell = s.CellAt({r, c})) {
          p.Text = m_Book.ShownOf(s, *cell, m_Book.Looks[cell->Look]).Text;
          p.Format = m_Book.Looks[cell->Look].Format;
          p.IsNumber = cell->Kind == CellKind::Number;
          if (cell->Kind != CellKind::Empty)
            p.Number = p.IsNumber ? cell->Number : 0;
        }
        out.push_back(std::move(p));
      }
  }
  return !areas.empty();
}

// How far a slicer's buttons go, and how much of them there's room for.
static void SlicerRoom(const Object &o, double &top, double &room, double &length) {
  const Slicer &s = *o.Buttons;
  const size_t columns = static_cast<size_t>(s.Columns), rows = (s.Items.size() + columns - 1) / columns;
  top = s.Caption.empty() ? 6 : 29;
  room = o.Height - top - 6;
  length = double(rows) * (s.RowHeight + 2) - 2;
}

bool XLSXDocument::ScrollObject(uint32_t sheet, uint32_t id, double by) {
  if (sheet >= m_Book.Sheets.size())
    return false;
  for (const Object &o : m_Book.Sheets[sheet].Objects) {
    if (o.Key != id || o.Type != Object::Slicer)
      continue;
    double top = 0, room = 0, length = 0;
    SlicerRoom(o, top, room, length);
    double &at = m_Scrolled[{m_Book.Sheets[sheet].Id, id}];
    const double before = at;
    at = std::clamp(at + by, 0.0, std::max(0.0, length - room));
    return at != before;
  }
  return false;
}

// Where a slicer's buttons are: their columns' width, and how far they're
// scrolled.
struct SlicerButtons {
  double Top = 0, Room = 0, Length = 0, From = 0, Each = 0;
  bool More = false;
};
static constexpr double SlicerGap = 2, ClearSize = 16;
static SlicerButtons ButtonsOf(const Object &o, double scrolled) {
  SlicerButtons b;
  SlicerRoom(o, b.Top, b.Room, b.Length);
  b.More = b.Length > b.Room;
  b.From = b.More ? std::clamp(scrolled, 0.0, b.Length - b.Room) : 0;
  const double columns = double(o.Buttons->Columns);
  b.Each = (o.Width - 14 - (b.More ? 10 : 0) - SlicerGap * (columns - 1)) / columns;
  return b;
}

bool XLSXDocument::GetSlicer(uint32_t sheet, uint32_t id, DocumentCore::GridSlicer &out) {
  if (sheet >= m_Book.Sheets.size())
    return false;
  for (const Object &o : m_Book.Sheets[sheet].Objects)
    if (o.Key == id && o.Type == Object::Slicer) {
      out.Caption = o.Buttons->Caption;
      out.Items.clear();
      for (const Slicer::Item &i : o.Buttons->Items)
        out.Items.push_back({i.Text, i.Chosen, i.Empty});
      return true;
    }
  return false;
}

int XLSXDocument::SlicerItemAt(uint32_t sheet, uint32_t id, double x, double y) {
  if (sheet >= m_Book.Sheets.size())
    return -1;
  for (const Object &o : m_Book.Sheets[sheet].Objects) {
    if (o.Key != id || o.Type != Object::Slicer)
      continue;
    const Slicer &s = *o.Buttons;
    if (!s.Caption.empty() && x >= o.Width - 6 - ClearSize && x <= o.Width - 4 && y >= 4 && y <= 4 + ClearSize + 2)
      return SlicerClear;
    const auto scrolled = m_Scrolled.find({m_Book.Sheets[sheet].Id, id});
    const SlicerButtons b = ButtonsOf(o, scrolled == m_Scrolled.end() ? 0 : scrolled->second);
    if (b.Each <= 4 || y < b.Top || y > b.Top + b.Room || x < 7)
      return -1;
    const double column = (x - 7) / (b.Each + SlicerGap), row = (y - b.Top + b.From) / (s.RowHeight + SlicerGap);
    if (column >= double(s.Columns) || (column - std::floor(column)) * (b.Each + SlicerGap) > b.Each)
      return -1;
    const size_t at = static_cast<size_t>(row) * static_cast<size_t>(s.Columns) + static_cast<size_t>(column);
    return at < s.Items.size() ? static_cast<int>(at) : -1;
  }
  return -1;
}

std::vector<DocumentCore::GridObject> XLSXDocument::GetObjects(uint32_t sheet) {
  using DocumentCore::GridObject;
  std::vector<GridObject> out;
  if (sheet >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[sheet];
  for (const Placed &p : s.Placings) {
    GridObject g;
    switch (p.Type) {
    case Placed::Picture: g.Type = GridObject::Picture; break;
    case Placed::Chart: g.Type = GridObject::Chart; break;
    case Placed::Shape: g.Type = GridObject::Shape; break;
    case Placed::Line: g.Type = GridObject::Line; break;
    case Placed::Group: g.Type = GridObject::Group; break;
    case Placed::Slicer: g.Type = GridObject::Slicer; break;
    case Placed::Other: g.Type = GridObject::Other; break;
    }
    g.Id = p.Key;
    g.Name = p.Name;
    g.X = p.X, g.Y = p.Y, g.Width = p.Width, g.Height = p.Height;
    g.Rotation = p.Type == Placed::Group ? 0 : p.Turn;
    g.FlipH = p.FlipH, g.FlipV = p.FlipV;
    g.KeepsRatio = p.Type == Placed::Picture;
    g.Turns = p.Type == Placed::Picture || p.Type == Placed::Shape || p.Type == Placed::Line;
    const Object *first = nullptr; // With text, or the first there is
    for (size_t i = p.First; i < p.First + p.Count; ++i)
      if (const Object &o = s.Objects[i]; !first || (first->Type != Object::Shape && o.Type == Object::Shape))
        first = &o;
    if (first && first->Type == Object::Slicer) {
      double top = 0, room = 0, length = 0;
      SlicerRoom(*first, top, room, length);
      g.Scrolls = length > room;
    }
    if (first && first->Type == Object::Shape) {
      g.CanOutline = true;
      g.CanFill = p.Type != Placed::Line;
      g.CanType = p.Type == Placed::Shape;
      if (first->Fill >= 0)
        g.Look.Fill = static_cast<uint32_t>(first->Fill);
      if (first->Line >= 0)
        g.Look.Line = static_cast<uint32_t>(first->Line);
      g.Look.Opacity = first->Opacity;
      g.Look.LineWidth = first->LineWidth;
      g.Look.Dash = first->Dash;
      g.Look.ArrowStart = first->HeadAtStart, g.Look.ArrowEnd = first->HeadAtEnd;
      g.Look.Anchor = first->Anchor == 'c' ? DocumentCore::TextAnchor::Middle : first->Anchor == 'b' ? DocumentCore::TextAnchor::Bottom : DocumentCore::TextAnchor::Top;
      g.OtherFill = first->OtherFill;
      Font font;
      font.Family = m_Book.Theme.Minor;
      font.Colour = first->TextColour;
      for (size_t i = 0; i < first->Paragraphs.size(); ++i) {
        const auto &[text, align] = first->Paragraphs[i];
        g.Text += (i ? "\n" : "") + text.Text;
        if (!i)
          g.TextStyle.Align = align == 'c' ? DocumentCore::TextAlign::Center : align == 'r' ? DocumentCore::TextAlign::Right : DocumentCore::TextAlign::Left;
      }
      for (const auto &[text, align] : first->Paragraphs)
        if (!text.Runs.empty()) {
          const int32_t usual = font.Colour;
          font = text.Runs.front().Style;
          if (font.Colour < 0)
            font.Colour = usual;
          break;
        }
      g.TextStyle.Font = font.Family;
      g.TextStyle.Size = font.Size;
      g.TextStyle.Bold = font.Bold, g.TextStyle.Italic = font.Italic;
      g.TextStyle.Underline = font.Underline, g.TextStyle.Strike = font.Strike;
      g.TextStyle.Script = font.Script > 0 ? DocumentCore::TextScript::Superscript : font.Script < 0 ? DocumentCore::TextScript::Subscript : DocumentCore::TextScript::Normal;
      if (font.Colour >= 0)
        g.TextStyle.Color = static_cast<uint32_t>(font.Colour);
    }
    out.push_back(std::move(g));
  }
  return out;
}

// A triangle at each end of a line that has one.
void XLSXDocument::DrawHeads(cairo_t *cr, const Object &o) {
  std::vector<std::pair<double, double>> points;
  for (const PPTX::Outline::Path &path : o.Outline->Paths) {
    for (const PPTX::Outline::Segment &s : path.Segments) {
      if (s.Type == PPTX::Outline::Segment::Close)
        return;
      const bool curve = s.Type == PPTX::Outline::Segment::Curve;
      for (int k = 0; k < (curve ? 3 : 1); ++k)
        if (points.empty() || std::hypot(points.back().first - s.X[k], points.back().second - s.Y[k]) > 1e-6)
          points.push_back({s.X[k], s.Y[k]});
    }
    break;
  }
  if (points.size() < 2)
    return;
  const double size = 3 * std::max(2.0f, o.LineWidth);
  auto head = [&](std::pair<double, double> tip, std::pair<double, double> from) {
    const double far = std::hypot(tip.first - from.first, tip.second - from.second);
    const double dx = (tip.first - from.first) / far, dy = (tip.second - from.second) / far;
    cairo_new_path(cr);
    cairo_move_to(cr, tip.first, tip.second);
    cairo_line_to(cr, tip.first - dx * size - dy * size / 2, tip.second - dy * size + dx * size / 2);
    cairo_line_to(cr, tip.first - dx * size + dy * size / 2, tip.second - dy * size - dx * size / 2);
    cairo_close_path(cr);
    cairo_fill(cr);
  };
  if (o.HeadAtStart)
    head(points[0], points[1]);
  if (o.HeadAtEnd)
    head(points.back(), points[points.size() - 2]);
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

void XLSXDocument::DrawSlicer(const Canvas &c, uint32_t sheet, const Object &o) {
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
  const auto scrolled = m_Scrolled.find({m_Book.Sheets[sheet].Id, o.Key});
  const auto [top, room, length, from, each, more] = ButtonsOf(o, scrolled == m_Scrolled.end() ? 0 : scrolled->second);
  if (!slicer.Caption.empty()) {
    Font bold = font;
    bold.Bold = true;
    write(slicer.Caption, bold, 8, 3, o.Width - 18 - ClearSize, 20, 0x000000);
    cairo_save(cr);
    cairo_scale(cr, c.Scale, c.Scale);
    // A funnel crossed out, to take the filter off.
    if (o.Width > 60) {
      const double x = o.Width - 6 - ClearSize, y = 6;
      const bool on = slicer.Filtered();
      ink(on ? 0x404040 : 0xC8C8C8);
      cairo_set_line_width(cr, 1);
      cairo_move_to(cr, x + 1, y + 1.5);
      for (const auto &[px, py] : {std::pair(12.0, 1.5), {7.8, 6.5}, {7.8, 12.0}, {5.2, 10.0}, {5.2, 6.5}})
        cairo_line_to(cr, x + px, y + py);
      cairo_close_path(cr);
      cairo_stroke(cr);
      ink(on ? 0xC00000 : 0xC8C8C8);
      cairo_set_line_width(cr, 1.4);
      cairo_move_to(cr, x + 10, y + 8), cairo_line_to(cr, x + 14.5, y + 12.5);
      cairo_move_to(cr, x + 14.5, y + 8), cairo_line_to(cr, x + 10, y + 12.5);
      cairo_stroke(cr);
    }
    ink(Tinted(accent, 0.4));
    cairo_set_line_width(cr, 0.75);
    cairo_move_to(cr, 6, 25);
    cairo_line_to(cr, o.Width - 6, 25);
    cairo_stroke(cr);
    cairo_restore(cr);
  }
  const double gap = SlicerGap;
  const size_t columns = static_cast<size_t>(slicer.Columns);
  if (room > 4 && each > 4) {
    cairo_rectangle(cr, 0, top * c.Scale, o.Width * c.Scale, room * c.Scale);
    cairo_clip(cr);
    for (size_t i = 0; i < slicer.Items.size(); ++i) {
      const Slicer::Item &item = slicer.Items[i];
      const double x = 7 + double(i % columns) * (each + gap), y = top + double(i / columns) * (slicer.RowHeight + gap) - from;
      if (y + slicer.RowHeight < top)
        continue;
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
      const double size = std::max(12.0, room * room / length);
      cairo_rectangle(cr, o.Width - 13, top + 1 + (room - 2 - size) * from / (length - room), 6, size);
      cairo_fill(cr);
      cairo_restore(cr);
    }
  }
  cairo_restore(cr);
}

} // namespace XLSX
