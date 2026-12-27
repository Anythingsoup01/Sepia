// Sheets drawn: fills, gridlines, borders, what's in the cells, and what's
// over them. In pixels, a cell's edges on the pixel nearest them, so a
// sheet drawn in pieces has no seams.
#include "XLSX/XLSXDocument.h"

#include "DOCX/Xml.h"
#include "XLSX/Nodes.h"

#include <algorithm>
#include <cmath>

namespace XLSX {


static void Ink(cairo_t *cr, int32_t colour, double alpha = 1) {
  colour = std::max(0, colour);
  cairo_set_source_rgba(cr, ((colour >> 16) & 255) / 255.0, ((colour >> 8) & 255) / 255.0, (colour & 255) / 255.0,
                        alpha);
}

// ---------------------------------------------------------------------------
// Text

// Office's fonts and the ones Linux has in their place.
static const char *FamilyFor(const std::string &font) {
  static const std::map<std::string, const char *> instead = {
      {"Calibri", "Calibri,Carlito"},
      {"Calibri Light", "Calibri Light,Carlito"},
      {"Cambria", "Cambria,Caladea"},
      {"Aptos", "Aptos,Carlito,Noto Sans"},
      {"Aptos Narrow", "Aptos Narrow,Carlito,Noto Sans"},
      {"Aptos Display", "Aptos Display,Carlito,Noto Sans"},
      {"Segoe UI", "Segoe UI,Selawik,Noto Sans,DejaVu Sans"},
      {"Tahoma", "Tahoma,Wine Tahoma,DejaVu Sans Condensed,Noto Sans"},
      {"Verdana", "Verdana,DejaVu Sans,Noto Sans"},
      {"Trebuchet MS", "Trebuchet MS,Ubuntu,Noto Sans"},
      {"Century Gothic", "Century Gothic,URW Gothic,TeX Gyre Adventor"},
      {"Garamond", "Garamond,EB Garamond,Noto Serif"},
      {"Book Antiqua", "Book Antiqua,TeX Gyre Pagella,Noto Serif"},
      {"Wingdings", "Wingdings,OpenSymbol,DejaVu Sans"},
      {"Symbol", "Symbol,OpenSymbol,DejaVu Sans"},
  };
  const auto it = instead.find(font);
  return it == instead.end() ? font.c_str() : it->second;
}

static PangoFontDescription *Describe(const Font &font, double size) {
  PangoFontDescription *d = pango_font_description_new();
  pango_font_description_set_family(d, FamilyFor(font.Family));
  pango_font_description_set_size(d, std::max(1, static_cast<int>(font.Size * size * (font.Script ? 0.66 : 1) * PANGO_SCALE)));
  pango_font_description_set_weight(d, font.Bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_style(d, font.Italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
  return d;
}

void XLSXDocument::Set(const std::string &text, const std::vector<TextRun> &runs, const Font &font, double size) {
  pango_layout_set_width(m_Layout, -1);
  pango_layout_set_alignment(m_Layout, PANGO_ALIGN_LEFT);
  pango_layout_set_justify(m_Layout, FALSE);
  pango_layout_set_wrap(m_Layout, PANGO_WRAP_WORD_CHAR);
  // (Pango minds text that isn't UTF-8.)
  if (g_utf8_validate(text.c_str(), static_cast<gssize>(text.size()), nullptr)) {
    pango_layout_set_text(m_Layout, text.c_str(), static_cast<int>(text.size()));
  } else {
    char *valid = g_utf8_make_valid(text.c_str(), static_cast<gssize>(text.size()));
    pango_layout_set_text(m_Layout, valid, -1);
    g_free(valid);
  }
  PangoFontDescription *d = Describe(font, size);
  pango_layout_set_font_description(m_Layout, d);
  pango_font_description_free(d);
  PangoAttrList *list = pango_attr_list_new();
  auto add = [&](const Font &f, uint32_t from, uint32_t to, bool own) {
    auto put = [&](PangoAttribute *a) {
      a->start_index = from;
      a->end_index = to;
      pango_attr_list_insert(list, a);
    };
    if (own) {
      PangoFontDescription *look = Describe(f, size);
      put(pango_attr_font_desc_new(look));
      pango_font_description_free(look);
      if (f.Colour >= 0)
        put(pango_attr_foreground_new(static_cast<guint16>(((f.Colour >> 16) & 255) * 257),
                                      static_cast<guint16>(((f.Colour >> 8) & 255) * 257),
                                      static_cast<guint16>((f.Colour & 255) * 257)));
    }
    if (f.Underline)
      put(pango_attr_underline_new(f.Underline > 1 ? PANGO_UNDERLINE_DOUBLE : PANGO_UNDERLINE_SINGLE));
    if (f.Strike)
      put(pango_attr_strikethrough_new(TRUE));
    if (f.Script)
      put(pango_attr_rise_new(static_cast<int>(f.Size * size * (f.Script > 0 ? 0.35 : -0.15) * PANGO_SCALE)));
  };
  if (runs.empty())
    add(font, 0, PANGO_ATTR_INDEX_TO_TEXT_END, false);
  uint32_t at = 0;
  for (const TextRun &run : runs) {
    const bool own = !run.Style.Family.empty();
    add(own ? run.Style : font, at, at + run.Length, own);
    at += run.Length;
  }
  pango_layout_set_attributes(m_Layout, list);
  pango_attr_list_unref(list);
}

static double WidthOf(PangoLayout *layout) {
  int w = 0;
  pango_layout_get_size(layout, &w, nullptr);
  return double(w) / PANGO_SCALE;
}
static double HeightOf(PangoLayout *layout) {
  int h = 0;
  pango_layout_get_size(layout, nullptr, &h);
  return double(h) / PANGO_SCALE;
}

float XLSXDocument::HeightOf(const CellText &text, const Look &look, float width) {
  Set(text.Text, text.Runs, look.Text);
  if (look.Turn == 255) {
    glong letters = g_utf8_strlen(text.Text.c_str(), -1);
    return static_cast<float>(XLSX::HeightOf(m_Layout) * double(std::max<glong>(1, letters)));
  }
  if (look.Turn != 0) {
    const double a = std::abs(look.Turn) * G_PI / 180;
    return static_cast<float>(WidthOf(m_Layout) * std::sin(a) + XLSX::HeightOf(m_Layout) * std::cos(a));
  }
  if (width > 0 && look.Wrap)
    pango_layout_set_width(m_Layout,
                           static_cast<int>(std::max(4.0, width - 2 * Pad - look.Indent * IndentStep) * PANGO_SCALE));
  return static_cast<float>(XLSX::HeightOf(m_Layout));
}

float XLSXDocument::DigitWidth(const Font &font) {
  double widest = 0;
  for (char c = '0'; c <= '9'; ++c) {
    Set(std::string(1, c), {}, font);
    widest = std::max(widest, WidthOf(m_Layout));
  }
  return static_cast<float>(std::lround(widest * 96 / 72));
}

// The layout at (x, y), in pixels (its context is left as it is, not fitted
// to cr, so that text measures the same whatever was drawn before); or, when words are being collected, its
// words' places.
void XLSXDocument::Show(const Canvas &c, double x, double y, int32_t colour) {
  cairo_t *cr = c.Cr;
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, c.Scale, c.Scale);
  if (!c.Words) {
    Ink(cr, colour);
    cairo_move_to(cr, 0, 0);
    pango_cairo_show_layout(cr, m_Layout);
    cairo_restore(cr);
    return;
  }
  double cx0, cy0, cx1, cy1; // What shows
  cairo_clip_extents(cr, &cx0, &cy0, &cx1, &cy1);
  const char *text = pango_layout_get_text(m_Layout);
  for (const char *p = text; *p;) {
    while (*p == ' ' || *p == '\n' || *p == '\t')
      ++p;
    const char *end = p;
    while (*end && *end != ' ' && *end != '\n' && *end != '\t')
      ++end;
    if (end == p)
      break;
    PangoRectangle a, b;
    pango_layout_index_to_pos(m_Layout, static_cast<int>(p - text), &a);
    pango_layout_index_to_pos(m_Layout, static_cast<int>(g_utf8_prev_char(end) - text), &b);
    double x0 = double(std::min(a.x, b.x + b.width)) / PANGO_SCALE, x1 = double(std::max(b.x + b.width, a.x)) / PANGO_SCALE;
    double y0 = double(a.y) / PANGO_SCALE, y1 = double(b.y + b.height) / PANGO_SCALE;
    if (x1 > cx0 && x0 < cx1 && y1 > cy0 && y0 < cy1) {
      x0 = std::max(x0, cx0), x1 = std::min(x1, cx1), y0 = std::max(y0, cy0), y1 = std::min(y1, cy1);
      double xs[4] = {x0, x1, x0, x1}, ys[4] = {y0, y0, y1, y1};
      for (int i = 0; i < 4; ++i)
        cairo_user_to_device(cr, &xs[i], &ys[i]);
      DocumentCore::TextWord word;
      word.Text.assign(p, end);
      word.Box = {static_cast<float>(*std::min_element(xs, xs + 4)), static_cast<float>(*std::min_element(ys, ys + 4)),
                  static_cast<float>(*std::max_element(xs, xs + 4)), static_cast<float>(*std::max_element(ys, ys + 4))};
      word.SpaceAfter = *end == ' ';
      c.Words->push_back(std::move(word));
    }
    p = end;
  }
  cairo_restore(cr);
}

bool XLSXDocument::IsFree(const Sheet &s, const Row *row, CellRef at) const {
  if (row) {
    auto it = std::lower_bound(row->Cells.begin(), row->Cells.end(), at.Column,
                               [](const Cell &c, uint32_t i) { return c.Column < i; });
    if (it != row->Cells.end() && it->Column == at.Column && it->Kind != CellKind::Empty)
      return false;
  }
  return s.Merged.empty() || !s.MergedAt(at);
}

void XLSXDocument::DrawText(const Canvas &c, const Sheet &s, CellRef at, const Row *row, const Seen &seen,
                            const Box &box, bool merged) {
  if (!seen.What || seen.What->Kind == CellKind::Empty || box.Width() <= 0 || box.Height() <= 0 || seen.HideValue)
    return;
  const Look &own = *seen.Own;
  const Cell &cell = *seen.What;
  Look changed;
  const Look *look = &own;
  if (seen.Change.Format) {
    changed = own;
    changed.Format = *seen.Change.Format;
    look = &changed;
  }
  Shown shown = m_Book.ShownOf(s, cell, *look);
  if (shown.Text.empty() && !shown.Impossible)
    return;
  Font font = own.Text;
  if (seen.Change.Bold)
    font.Bold = *seen.Change.Bold;
  if (seen.Change.Italic)
    font.Italic = *seen.Change.Italic;
  if (seen.Change.Strike)
    font.Strike = *seen.Change.Strike;
  if (seen.Change.Underline)
    font.Underline = *seen.Change.Underline;
  int32_t colour = seen.Change.Colour ? *seen.Change.Colour : font.Colour;
  if (shown.Colour >= 0)
    colour = shown.Colour;

  const bool isText = cell.Kind == CellKind::Text || (s.ShowFormulas && cell.Formula);
  Across h = own.H;
  if (h == Across::General)
    h = isText ? Across::Left : cell.Kind == CellKind::Number ? Across::Right : Across::Center;
  static const std::vector<TextRun> plain;
  const std::vector<TextRun> *runs = &plain;
  if (cell.Kind == CellKind::Text && m_Book.Texts[cell.Text].Text.size() == shown.Text.size())
    runs = &m_Book.Texts[cell.Text].Runs;

  cairo_t *cr = c.Cr;
  const double scale = c.Scale;
  const double indent = own.Indent * IndentStep;
  // The room there is, in points.
  double icon = seen.Icon >= 0 ? std::min(box.Height() / scale, 14.0) : 0;
  const double room = box.Width() / scale - 2 * Pad - icon - (h == Across::Center ? 0 : indent);

  if (own.Turn != 0 && isText) {
    double tw, th, a = 0;
    if (own.Turn == 255) {
      std::string stacked;
      for (const char *p = shown.Text.c_str(); *p; p = g_utf8_next_char(p))
        stacked.append(stacked.empty() ? "" : "\n").append(p, g_utf8_next_char(p));
      Set(stacked, plain, font);
      pango_layout_set_alignment(m_Layout, PANGO_ALIGN_CENTER);
      tw = WidthOf(m_Layout), th = XLSX::HeightOf(m_Layout);
    } else {
      a = own.Turn * G_PI / 180;
      Set(shown.Text, *runs, font);
      if (own.Wrap && std::abs(own.Turn) == 90)
        pango_layout_set_width(m_Layout, static_cast<int>(std::max(4.0, box.Height() / scale - 2 * Pad) * PANGO_SCALE));
      tw = WidthOf(m_Layout), th = XLSX::HeightOf(m_Layout);
    }
    const double w = tw * std::abs(std::cos(a)) + th * std::abs(std::sin(a));
    const double t = tw * std::abs(std::sin(a)) + th * std::abs(std::cos(a));
    const double x = h == Across::Center || own.Turn == 255 ? (box.X0 + box.X1) / 2 - w * scale / 2
                     : h == Across::Right                   ? box.X1 - (Pad + w + indent) * scale
                                                            : box.X0 + (Pad + indent) * scale;
    const double y = own.V == Down::Center ? (box.Y0 + box.Y1) / 2 - t * scale / 2
                     : own.V == Down::Top  ? box.Y0 + scale
                                           : box.Y1 - (1 + t) * scale;
    cairo_save(cr);
    // Slanted text goes on over the cells beside it.
    const bool slanted = std::abs(own.Turn) != 90 && own.Turn != 255 && !merged;
    const double over = slanted ? w * scale : 0;
    cairo_rectangle(cr, box.X0 - over, box.Y0, box.Width() + 2 * over, box.Height());
    cairo_clip(cr);
    cairo_translate(cr, x + w * scale / 2, y + t * scale / 2);
    cairo_rotate(cr, -a);
    Show(c, -tw * scale / 2, -th * scale / 2, colour);
    cairo_restore(cr);
    return;
  }

  double size = 1;
  const bool wrap = own.Wrap && isText;
  if (!wrap && isText) {
    // Lines run together, and as much as could ever show.
    std::replace(shown.Text.begin(), shown.Text.end(), '\n', ' ');
    if (runs->empty() && h == Across::Left && shown.Text.size() > 4096)
      shown.Text.resize(static_cast<size_t>(g_utf8_find_prev_char(shown.Text.c_str(), shown.Text.c_str() + 4096) - shown.Text.c_str()));
  }
  Set(shown.Text, *runs, font);
  if (wrap)
    pango_layout_set_width(m_Layout, static_cast<int>(std::max(4.0, room) * PANGO_SCALE));
  double w = WidthOf(m_Layout);

  // A number that doesn't fit isn't cut, which would make it another one.
  // (Columns made to fit by Excel are for its own, slightly narrower text.)
  const double fits = room + 1 + (shown.General ? 0 : 2 * Pad);
  if (!isText && (shown.Impossible || w > fits)) {
    if (own.Shrink && w > 0 && !shown.Impossible) {
      size = std::max(0.1, room / w);
      Set(shown.Text, plain, font, size);
    } else {
      if (shown.General && cell.Kind == CellKind::Number && !shown.Impossible)
        for (int digits = 10; digits > 0 && w > fits; --digits) {
          const std::string fewer = General(cell.Number, digits);
          // Digits before the point can't be dropped.
          if (std::abs(cell.Number) >= 1 && fewer.find('E') == std::string::npos &&
              std::abs(std::strtod(fewer.c_str(), nullptr) - cell.Number) > 0.5000001)
            break;
          shown.Text = fewer;
          Set(shown.Text, plain, font);
          w = WidthOf(m_Layout);
        }
      if (shown.Impossible || w > fits) {
        Set("#", plain, font);
        const double one = std::max(1.0, WidthOf(m_Layout));
        shown.Text.assign(static_cast<size_t>(std::clamp(room / one, 0.0, 300.0)), '#');
        shown.Fill = std::string::npos;
        if (shown.Text.empty())
          return;
        Set(shown.Text, plain, font);
      }
    }
    w = WidthOf(m_Layout);
  } else if (isText && own.Shrink && !wrap && w > room && w > 0) {
    size = std::max(0.1, room / w);
    Set(shown.Text, *runs, font, size);
    w = WidthOf(m_Layout);
  }
  const double t = XLSX::HeightOf(m_Layout);
  double y = own.V == Down::Top || own.V == Down::Justify ? box.Y0 + 0.5 * scale
             : own.V == Down::Center                      ? (box.Y0 + box.Y1) / 2 - t * scale / 2
                                                          : box.Y1 - (t + 0.75) * scale;
  // Lines that don't all fit show from the first.
  if (wrap && t * scale > box.Height() && pango_layout_get_line_count(m_Layout) > 1)
    y = box.Y0 + 0.5 * scale;

  double left = box.X0 + (Pad + icon) * scale, right = box.X1 - Pad * scale;
  Box clip = box;

  if (shown.Fill != std::string::npos && !isText && w <= fits) {
    // "$    12.00": its two parts at either side.
    const std::string before = shown.Text.substr(0, shown.Fill), after = shown.Text.substr(shown.Fill);
    cairo_save(cr);
    cairo_rectangle(cr, clip.X0, clip.Y0, clip.Width(), clip.Height());
    cairo_clip(cr);
    Set(after, plain, font, size);
    const double end = WidthOf(m_Layout);
    Show(c, right - end * scale, y, colour);
    Set(before, plain, font, size);
    const double start = WidthOf(m_Layout);
    Show(c, left, y, colour);
    if (shown.FillWith != " " && !shown.FillWith.empty()) {
      Set(shown.FillWith, plain, font, size);
      const double one = std::max(0.5, WidthOf(m_Layout));
      std::string many;
      for (int n = static_cast<int>(std::min(1000.0, (room - start - end) / one)); n > 0; --n)
        many += shown.FillWith;
      Set(many, plain, font, size);
      Show(c, left + start * scale, y, colour);
    }
    cairo_restore(cr);
    return;
  }
  if (h == Across::Fill && w > 0 && w * 2 <= room) {
    std::string many;
    for (int n = static_cast<int>(room / w); n > 0; --n)
      many += shown.Text;
    Set(many, plain, font, size);
    w = WidthOf(m_Layout);
  }

  double x = left + indent * scale;
  if (wrap) {
    pango_layout_set_alignment(m_Layout, h == Across::Right    ? PANGO_ALIGN_RIGHT
                                         : h == Across::Center || h == Across::Continuous ? PANGO_ALIGN_CENTER
                                                                                          : PANGO_ALIGN_LEFT);
    pango_layout_set_justify(m_Layout, h == Across::Justify);
    if (h == Across::Center || h == Across::Right)
      x = left;
  } else if (h == Across::Right) {
    x = right - (w + indent) * scale;
  } else if (h == Across::Center) {
    x = (left + right) / 2 - w * scale / 2;
  } else if (h == Across::Continuous) {
    // Across the empty cells after it that are the same.
    double to = box.X1;
    for (uint32_t next = at.Column + 1; next < s.Along.GetCount(); ++next) {
      if (!IsFree(s, row, {at.Row, next}))
        break;
      const auto it = row ? std::lower_bound(row->Cells.begin(), row->Cells.end(), next,
                                             [](const Cell &k, uint32_t i) { return k.Column < i; })
                          : std::vector<Cell>::const_iterator{};
      const Cell *there = row && it != row->Cells.end() && it->Column == next ? &*it : nullptr;
      if (m_Book.LookAt(s, {at.Row, next}, row, there).H != Across::Continuous)
        break;
      to = PixelX(s, c, next + 1);
    }
    clip.X1 = to;
    x = (box.X0 + to) / 2 - w * scale / 2;
  }

  // Text too long goes on over empty cells beside it.
  if (isText && !wrap && !merged && h != Across::Fill && (x < clip.X0 || x + w * scale > clip.X1)) {
    const bool lines = c.Gridlines && !c.Words;
    auto hide = [&](uint32_t edge) { // The gridline the text crosses
      const double px = PixelX(s, c, edge);
      if (lines && seen.Back() < 0) {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, px - 1, box.Y0, 1, box.Height() - 1);
        cairo_fill(cr);
      }
    };
    for (uint32_t next = at.Column + 1; x + w * scale > clip.X1 && next < s.Along.GetCount(); ++next) {
      if (clip.X1 > c.Width || !IsFree(s, row, {at.Row, next}))
        break;
      hide(next);
      clip.X1 = PixelX(s, c, next + 1);
    }
    for (uint32_t next = at.Column; x < clip.X0 && next > 0; --next) {
      if (clip.X0 < 0 || !IsFree(s, row, {at.Row, next - 1}))
        break;
      hide(next);
      clip.X0 = PixelX(s, c, next - 1);
    }
  }
  cairo_save(cr);
  cairo_rectangle(cr, clip.X0, clip.Y0, clip.Width() - (clip.X1 < x + w * scale ? 1 : 0), clip.Height());
  cairo_clip(cr);
  Show(c, x, y, colour);
  cairo_restore(cr);
}

// ---------------------------------------------------------------------------
// Fills, borders, icons

void XLSXDocument::DrawFill(const Canvas &c, const Seen &seen, const Box &box) {
  cairo_t *cr = c.Cr;
  const Fill &own = seen.Own->Back;
  const int32_t back = seen.Back();
  if (box.Width() <= 0 || box.Height() <= 0)
    return;
  // Over the gridlines on every side of it.
  auto area = [&] { cairo_rectangle(cr, box.X0 - 1, box.Y0 - 1, box.Width() + 1, box.Height() + 1); };
  if (!seen.Change.Back && !own.Stops.empty()) {
    const double a = own.Angle * G_PI / 180, cx = (box.X0 + box.X1) / 2, cy = (box.Y0 + box.Y1) / 2;
    const double reach = (std::abs(std::cos(a)) * box.Width() + std::abs(std::sin(a)) * box.Height()) / 2;
    cairo_pattern_t *g = cairo_pattern_create_linear(cx - std::cos(a) * reach, cy - std::sin(a) * reach,
                                                     cx + std::cos(a) * reach, cy + std::sin(a) * reach);
    for (const auto &[at, colour] : own.Stops)
      cairo_pattern_add_color_stop_rgb(g, at, ((colour >> 16) & 255) / 255.0, ((colour >> 8) & 255) / 255.0,
                                       (colour & 255) / 255.0);
    area();
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
  } else if (back >= 0) {
    Ink(cr, back);
    area();
    cairo_fill(cr);
  }
  if (!seen.Change.Back && own.Ink >= 0) {
    if (back < 0) {
      cairo_set_source_rgb(cr, 1, 1, 1);
      area();
      cairo_fill(cr);
    }
    Ink(cr, own.Ink, own.Density);
    area();
    cairo_fill(cr);
  }
  if (seen.Bar >= 0) {
    const double x = box.X0 + 2, w = (box.Width() - 5) * seen.Bar, y = box.Y0 + 1, h = box.Height() - 3;
    if (w > 0 && h > 0) {
      cairo_pattern_t *g = cairo_pattern_create_linear(x, 0, x + w, 0);
      const double r = ((seen.BarColour >> 16) & 255) / 255.0, gr = ((seen.BarColour >> 8) & 255) / 255.0,
                   b = (seen.BarColour & 255) / 255.0;
      cairo_pattern_add_color_stop_rgb(g, 0, r, gr, b);
      cairo_pattern_add_color_stop_rgb(g, 1, 0.75 + r / 4, 0.75 + gr / 4, 0.75 + b / 4);
      cairo_rectangle(cr, x, y, w, h);
      cairo_set_source(cr, g);
      cairo_fill(cr);
      cairo_pattern_destroy(g);
    }
  }
}

void XLSXDocument::DrawEdge(const Canvas &c, const Edge &edge, double x0, double y0, double x1, double y1) {
  if (edge.Style == Line::None)
    return;
  cairo_t *cr = c.Cr;
  const double thin = std::max(1.0, std::round(c.Scale * 0.75));
  const double t = edge.Style == Line::Medium ? std::max(2.0, std::round(c.Scale * 1.5))
                   : edge.Style == Line::Thick || edge.Style == Line::Double ? std::max(3.0, std::round(c.Scale * 2.25))
                                                                             : thin;
  const bool across = y0 == y1;
  // Around the last pixel of the cell before it, where gridlines are; and
  // long enough to meet the lines at its ends.
  const double from = (across ? y0 : x0) - 1 - std::floor((t - 1) / 2);
  const double start = (across ? x0 : y0) - 1, length = (across ? x1 - x0 : y1 - y0) + 1;
  auto bar = [&](double at, double width) {
    if (across)
      cairo_rectangle(cr, start, at, length, width);
    else
      cairo_rectangle(cr, at, start, width, length);
  };
  Ink(cr, edge.Colour);
  if (edge.Style == Line::Double) {
    const double part = std::max(1.0, std::floor(t / 3));
    bar(from, part);
    bar(from + t - part, part);
    cairo_fill(cr);
  } else if (edge.Style == Line::Dashed || edge.Style == Line::Dotted || edge.Style == Line::Hair) {
    const double on = edge.Style == Line::Dashed ? 4 * t : t, off = edge.Style == Line::Dashed ? 2 * t : t;
    // In step with the sheet, not with the piece of it being drawn.
    const double origin = across ? double(c.X) : double(c.Y);
    const double period = on + off;
    for (double p = std::floor((start + origin) / period) * period - origin; p < start + length; p += period) {
      const double a = std::max(p, start), b = std::min(p + on, start + length);
      if (b <= a || b < -1 || a > (across ? c.Width : c.Height))
        continue;
      if (across)
        cairo_rectangle(cr, a, from, b - a, t);
      else
        cairo_rectangle(cr, from, a, t, b - a);
    }
    cairo_fill(cr);
  } else {
    bar(from, t);
    cairo_fill(cr);
  }
}

void XLSXDocument::DrawIcon(const Canvas &c, const Seen &seen, const Box &box) {
  if (seen.Icon < 0 || c.Words)
    return;
  cairo_t *cr = c.Cr;
  const double size = std::min(box.Height(), 13 * c.Scale) * 0.86;
  if (size < 2 || box.Width() < size / 2)
    return;
  cairo_save(cr);
  cairo_rectangle(cr, box.X0, box.Y0, box.Width(), box.Height());
  cairo_clip(cr);
  cairo_translate(cr, box.X0 + c.Scale * Pad + size / 2, box.Y1 - size / 2 - c.Scale);
  cairo_scale(cr, size / 2, size / 2); // From -1 to 1
  const double share = double(seen.Icon) / std::max(1, seen.Icons - 1);
  static constexpr int32_t red = 0xD65532, yellow = 0xE8B730, green = 0x55A868;
  const int32_t colour = share < 0.3 ? red : share > 0.7 ? green : yellow;
  switch (seen.IconKind) {
  case 'a':
  case 'g':
    // From down to up, those between slanted.
    cairo_rotate(cr, (0.5 - share) * G_PI);
    Ink(cr, seen.IconKind == 'g' ? 0x7F7F7F : colour);
    for (const auto &[x, y] : {std::pair{0.85, 0.0}, {0.05, -0.8}, {0.05, -0.32}, {-0.8, -0.32}, {-0.8, 0.32}, {0.05, 0.32}, {0.05, 0.8}})
      cairo_line_to(cr, x, y);
    cairo_fill(cr);
    break;
  case 'f':
    Ink(cr, 0x7F7F7F);
    cairo_rectangle(cr, -0.7, -0.85, 0.2, 1.7);
    cairo_fill(cr);
    Ink(cr, colour);
    cairo_move_to(cr, -0.5, -0.8);
    cairo_line_to(cr, 0.8, -0.3);
    cairo_line_to(cr, -0.5, 0.2);
    cairo_fill(cr);
    break;
  case 's':
    Ink(cr, colour);
    cairo_arc(cr, 0, 0, 0.9, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 0.26);
    if (colour == green) {
      cairo_move_to(cr, -0.45, 0.02);
      cairo_line_to(cr, -0.12, 0.38);
      cairo_line_to(cr, 0.48, -0.38);
    } else if (colour == red) {
      cairo_move_to(cr, -0.36, -0.36);
      cairo_line_to(cr, 0.36, 0.36);
      cairo_move_to(cr, 0.36, -0.36);
      cairo_line_to(cr, -0.36, 0.36);
    } else {
      cairo_move_to(cr, 0, -0.55);
      cairo_line_to(cr, 0, 0.14);
      cairo_move_to(cr, 0, 0.3);
      cairo_line_to(cr, 0, 0.55);
    }
    cairo_stroke(cr);
    break;
  case 'r':
    for (int i = 0; i < 4; ++i) {
      Ink(cr, i < seen.Icon + (seen.Icons == 4) ? 0x4472C4 : 0xC9C9C9);
      const double h = 0.45 + i * 0.4;
      cairo_rectangle(cr, -0.85 + i * 0.44, 0.85 - h, 0.34, h);
      cairo_fill(cr);
    }
    break;
  case 'q':
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_arc(cr, 0, 0, 0.85, 0, 2 * G_PI);
    cairo_fill_preserve(cr);
    Ink(cr, 0x595959);
    cairo_set_line_width(cr, 0.12);
    cairo_stroke(cr);
    if (share < 1) {
      cairo_move_to(cr, 0, 0);
      cairo_arc(cr, 0, 0, 0.85, -G_PI / 2 + share * 2 * G_PI, 1.5 * G_PI);
      cairo_fill(cr);
    }
    break;
  default:
    Ink(cr, seen.Icons == 4 && seen.Icon == 0 ? 0x404040 : seen.Icons == 4 && seen.Icon == 1 ? red : colour);
    cairo_arc(cr, 0, 0, 0.82, 0, 2 * G_PI);
    cairo_fill(cr);
  }
  cairo_restore(cr);
}

// ---------------------------------------------------------------------------
// A piece of a sheet

void XLSXDocument::Draw(const Canvas &c, uint32_t sheet) {
  const Sheet &s = m_Book.Sheets[sheet];
  cairo_t *cr = c.Cr;
  // The rows and columns in it that aren't hidden, and one past either end
  // whose edges reach in.
  auto visible = [](const DocumentCore::GridAxis &axis, double from, double to, uint32_t first, uint32_t last) {
    std::vector<uint32_t> out;
    if (to < 0)
      return out;
    uint32_t i = std::max(first, axis.At(std::max(0.0, from)));
    for (; i > first; --i) // The one before
      if (axis.SizeOf(i - 1) > 0) {
        --i;
        break;
      } else if (axis.StartOf(i) <= 0) {
        break;
      }
    while (i <= last) {
      if (axis.SizeOf(i) > 0)
        out.push_back(i);
      if (axis.StartOf(i) > to || i + 1 >= axis.GetCount())
        break;
      const uint32_t next = axis.At(axis.StartOf(i + 1) + 1e-6);
      if (next <= i && axis.SizeOf(i + 1) <= 0)
        break; // Only hidden ones are left
      i = std::max(i + 1, next);
    }
    return out;
  };
  const std::vector<uint32_t> rows =
      visible(s.Down, double(c.Y - 1) / c.Scale, double(c.Y + c.Height + 1) / c.Scale, c.Within.Row0, c.Within.Row1);
  const std::vector<uint32_t> columns =
      visible(s.Along, double(c.X - 1) / c.Scale, double(c.X + c.Width + 1) / c.Scale, c.Within.Column0, c.Within.Column1);
  if (!rows.empty() && !columns.empty()) {
    const CellRange here{rows.front(), columns.front(), rows.back(), columns.back()};
    FindRules(sheet, {here.Row0, 0, here.Row1, s.Along.GetCount() - 1});
    std::vector<uint32_t> merged;
    for (uint32_t i : s.MergedByRow) {
      if (s.Merged[i].Row0 > here.Row1)
        break;
      if (s.Merged[i].Meets(here))
        merged.push_back(i);
    }
    auto mergedAt = [&](CellRef at) -> const CellRange * {
      for (uint32_t i : merged)
        if (s.Merged[i].Contains(at))
          return &s.Merged[i];
      return nullptr;
    };

    if (!c.Words && c.Gridlines) {
      Ink(cr, 0xD9D9D9);
      const double x0 = PixelX(s, c, here.Column0), y0 = PixelY(s, c, here.Row0);
      const double x1 = PixelX(s, c, here.Column1 + 1), y1 = PixelY(s, c, here.Row1 + 1);
      for (uint32_t row : rows)
        cairo_rectangle(cr, x0, PixelY(s, c, row + 1) - 1, x1 - x0, 1);
      for (uint32_t column : columns)
        cairo_rectangle(cr, PixelX(s, c, column + 1) - 1, y0, 1, y1 - y0);
      cairo_fill(cr);
    }

    // What every cell looks like, once.
    struct Placed {
      CellRef At;
      Box Where;
      const Row *Line;
      const CellRange *Merged;
      Seen Look;
    };
    std::vector<Placed> placed;
    std::vector<const Row *> lines;
    placed.reserve(rows.size() * columns.size());
    for (uint32_t r : rows) {
      const Row *row = s.RowAt(r);
      lines.push_back(row);
      size_t next = 0;
      for (uint32_t column : columns) {
        const Cell *cell = nullptr;
        if (row) {
          while (next < row->Cells.size() && row->Cells[next].Column < column)
            ++next;
          if (next < row->Cells.size() && row->Cells[next].Column == column)
            cell = &row->Cells[next];
        }
        const CellRef at{r, column};
        placed.push_back({at, BoxOf(s, c, {r, column, r, column}), row, merged.empty() ? nullptr : mergedAt(at),
                          See(sheet, at, row, cell)});
      }
    }
    auto firstOf = [&](const CellRange &m) {
      const CellRef at{m.Row0, m.Column0};
      const Row *row = s.RowAt(at.Row);
      return See(sheet, at, row, s.CellAt(at));
    };
    if (!c.Words) {
      for (const Placed &p : placed)
        if (!p.Merged)
          DrawFill(c, p.Look, p.Where);
      for (uint32_t i : merged) {
        const Box box = BoxOf(s, c, s.Merged[i]);
        // No lines inside it.
        if (box.Width() > 1 && box.Height() > 1) {
          cairo_set_source_rgb(cr, 1, 1, 1);
          cairo_rectangle(cr, box.X0, box.Y0, box.Width() - 1, box.Height() - 1);
          cairo_fill(cr);
        }
        DrawFill(c, firstOf(s.Merged[i]), box);
      }
      for (const Placed &p : placed) {
        const Borders &e = p.Look.Own->Edges;
        const LookChange &over = p.Look.Change;
        if (!e.Any() && !over.Left && !over.Right && !over.Top && !over.Bottom)
          continue;
        const Box &b = p.Where;
        const CellRange *m = p.Merged;
        if (!m || p.At.Column == m->Column0)
          DrawEdge(c, over.Left ? *over.Left : e.Left, b.X0, b.Y0, b.X0, b.Y1);
        if (!m || p.At.Column == m->Column1)
          DrawEdge(c, over.Right ? *over.Right : e.Right, b.X1, b.Y0, b.X1, b.Y1);
        if (!m || p.At.Row == m->Row0)
          DrawEdge(c, over.Top ? *over.Top : e.Top, b.X0, b.Y0, b.X1, b.Y0);
        if (!m || p.At.Row == m->Row1)
          DrawEdge(c, over.Bottom ? *over.Bottom : e.Bottom, b.X0, b.Y1, b.X1, b.Y1);
        if (e.Diagonal.Style != Line::None && !m) {
          Ink(cr, e.Diagonal.Colour);
          cairo_set_line_width(cr, std::max(1.0, c.Scale * (e.Diagonal.Style == Line::Medium ? 1.5 : 0.75)));
          if (e.Down) {
            cairo_move_to(cr, b.X0, b.Y0);
            cairo_line_to(cr, b.X1, b.Y1);
          }
          if (e.Up) {
            cairo_move_to(cr, b.X0, b.Y1);
            cairo_line_to(cr, b.X1, b.Y0);
          }
          cairo_stroke(cr);
        }
      }
    }
    // Texts, and those of the nearest cells to either side, which may come
    // in from there.
    size_t at = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
      const Row *row = lines[i];
      auto beside = [&](const Cell &cell) {
        const CellRef ref{rows[i], cell.Column};
        const Look &look = m_Book.Looks[cell.Look];
        if (cell.Kind != CellKind::Text || (look.Wrap && look.Turn == 0) || s.Along.SizeOf(cell.Column) <= 0 ||
            s.MergedAt(ref))
          return;
        DrawText(c, s, ref, row, See(sheet, ref, row, &cell), BoxOf(s, c, {ref.Row, ref.Column, ref.Row, ref.Column}),
                 false);
      };
      if (row && !row->Cells.empty()) {
        auto first = std::lower_bound(row->Cells.begin(), row->Cells.end(), here.Column0,
                                      [](const Cell &k, uint32_t n) { return k.Column < n; });
        for (auto it = first; it != row->Cells.begin();)
          if ((--it)->Kind != CellKind::Empty) {
            beside(*it);
            break;
          }
        for (auto it = first; it != row->Cells.end(); ++it)
          if (it->Column > here.Column1 && it->Kind != CellKind::Empty) {
            beside(*it);
            break;
          }
      }
      for (size_t k = 0; k < columns.size(); ++k, ++at) {
        const Placed &p = placed[at];
        if (p.Merged || !p.Look.What)
          continue;
        DrawIcon(c, p.Look, p.Where);
        DrawText(c, s, p.At, row, p.Look, p.Where, false);
      }
    }
    for (uint32_t i : merged) {
      const CellRange &m = s.Merged[i];
      const Seen seen = firstOf(m);
      const Box box = BoxOf(s, c, m);
      DrawIcon(c, seen, box);
      DrawText(c, s, {m.Row0, m.Column0}, s.RowAt(m.Row0), seen, box, true);
    }
    if (c.Marks && !c.Words)
      for (const Comment &comment : s.Comments) {
        if (!here.Contains(comment.At) || s.Along.SizeOf(comment.At.Column) <= 0 || s.Down.SizeOf(comment.At.Row) <= 0)
          continue;
        const CellRange *m = mergedAt(comment.At);
        const Box b = BoxOf(s, c, m ? *m : CellRange{comment.At.Row, comment.At.Column, comment.At.Row, comment.At.Column});
        const double size = 4.5 * c.Scale;
        Ink(cr, 0xE03C31);
        cairo_move_to(cr, b.X1 - 1 - size, b.Y0);
        cairo_line_to(cr, b.X1 - 1, b.Y0);
        cairo_line_to(cr, b.X1 - 1, b.Y0 + size);
        cairo_fill(cr);
      }
  }
  DrawObjects(c, sheet);
}

// ---------------------------------------------------------------------------
// Over the cells

const XLSXDocument::KeptChart &XLSXDocument::ChartIn(uint32_t sheet, const std::string &part) {
  const auto [it, isNew] = m_Charts.try_emplace(std::to_string(m_Book.Sheets[sheet].Id) + "/" + part);
  KeptChart &kept = it->second;
  if (!isNew)
    return kept;
  // (As it is now, if it was changed or names cells that moved.)
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> now(nullptr, xmlFreeDoc);
  if (m_Book.ChartOf)
    if (const auto bytes = m_Book.ChartOf(m_Book.Sheets[sheet], part))
      now.reset(DOCX::Parse(*bytes));
  const DOCX::ParsedPart stored(m_Book.Package, now ? std::string() : part);
  xmlDoc *const doc = now ? now.get() : stored.Doc();
  if (!doc)
    return kept;
  auto chart = std::make_unique<DOCX::Chart>();
  if (DOCX::ReadChart(doc, m_Book.Theme, *chart)) {
    if (!chart->Pivot)
      FollowCells(sheet, *chart);
    kept.Drawn = std::move(chart);
  } else if (ReadHistogram(sheet, xmlDocGetRootElement(doc), *chart)) {
    kept.Drawn = std::move(chart);
  }
  const xmlNode *look = Sub(xmlDocGetRootElement(doc), "spPr");
  auto ink = [&](const xmlNode *from, int32_t &to) {
    if (Sub(from, "noFill"))
      to = -1;
    else if (const xmlNode *solid = Sub(from, "solidFill"))
      if (const int32_t colour = DOCX::ReadColour(solid, m_Book.Theme); colour >= 0)
        to = colour;
  };
  ink(look, kept.Back);
  ink(Sub(look, "ln"), kept.Line);
  return kept;
}

void XLSXDocument::DrawObjects(const Canvas &c, uint32_t sheet) {
  const Sheet &s = m_Book.Sheets[sheet];
  cairo_t *cr = c.Cr;
  for (const Object &o : s.Objects) {
    const double x = o.X * c.Scale - double(c.X), y = o.Y * c.Scale - double(c.Y);
    const double w = o.Width * c.Scale, h = o.Height * c.Scale;
    const double spare = o.Turn != 0 ? w + h : 40 * c.Scale; // Turned, or a line's width
    if (x > c.Width + spare || y > c.Height + spare || x + w < -spare || y + h < -spare)
      continue;
    if (c.Words && o.Type != Object::Shape)
      continue;
    cairo_save(cr);
    cairo_translate(cr, x, y);
    if (o.Turn != 0 || o.FlipH || o.FlipV) {
      cairo_translate(cr, w / 2, h / 2);
      cairo_rotate(cr, o.Turn * G_PI / 180);
      // (Text isn't turned over with its shape.)
      if (o.Type != Object::Shape)
        cairo_scale(cr, o.FlipH ? -1 : 1, o.FlipV ? -1 : 1);
      cairo_translate(cr, -w / 2, -h / 2);
    }
    if (o.Type == Object::Picture) {
      cairo_surface_t *picture = w > 0 && h > 0 ? Picture(o.Part) : nullptr;
      if (picture) {
        const double pw = cairo_image_surface_get_width(picture), ph = cairo_image_surface_get_height(picture);
        const double cw = std::max(0.01, 1.0 - o.Crop[0] - o.Crop[2]) * pw, ch = std::max(0.01, 1.0 - o.Crop[1] - o.Crop[3]) * ph;
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_clip(cr);
        cairo_scale(cr, w / cw, h / ch);
        cairo_set_source_surface(cr, picture, -o.Crop[0] * pw, -o.Crop[1] * ph);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
      }
    } else if (o.Type == Object::Chart) {
      const KeptChart &chart = ChartIn(sheet, o.Part);
      cairo_scale(cr, c.Scale, c.Scale);
      cairo_rectangle(cr, 0, 0, o.Width, o.Height);
      if (chart.Back >= 0) {
        Ink(cr, chart.Back);
        cairo_fill_preserve(cr);
      }
      if (chart.Line >= 0) {
        Ink(cr, chart.Line);
        cairo_set_line_width(cr, 0.75);
        cairo_stroke(cr);
      }
      cairo_new_path(cr);
      if (chart.Drawn && o.Width > 10 && o.Height > 10)
        DOCX::DrawChart(cr, m_ChartContext, *chart.Drawn, 0, 0, o.Width, o.Height);
    } else if (o.Type == Object::Slicer) {
      DrawSlicer(c, sheet, o);
    } else {
      cairo_save(cr);
      cairo_scale(cr, c.Scale, c.Scale);
      if (o.FlipH || o.FlipV) {
        cairo_translate(cr, o.Width / 2, o.Height / 2);
        cairo_scale(cr, o.FlipH ? -1 : 1, o.FlipV ? -1 : 1);
        cairo_translate(cr, -o.Width / 2, -o.Height / 2);
      }
      if (!c.Words)
        for (const PPTX::Outline::Path &path : o.Outline->Paths) {
          cairo_new_path(cr);
          PPTX::AddPath(cr, path);
          if (o.Fill >= 0 && path.Fill != PPTX::Outline::Path::None) {
            using Path = PPTX::Outline::Path;
            const double tint = path.Fill == Path::Lighten       ? 0.4
                                : path.Fill == Path::LightenLess ? 0.2
                                : path.Fill == Path::Darken      ? -0.4
                                : path.Fill == Path::DarkenLess  ? -0.2
                                                                 : 0;
            Ink(cr, Tinted(o.Fill, tint));
            if (o.Opacity < 1) {
              double r = 0, g = 0, b = 0;
              cairo_pattern_get_rgba(cairo_get_source(cr), &r, &g, &b, nullptr);
              cairo_set_source_rgba(cr, r, g, b, o.Opacity);
            }
            cairo_fill_preserve(cr);
          }
          if (o.Line >= 0 && path.Stroke) {
            Ink(cr, o.Line);
            const double wide = std::max(0.5f, o.LineWidth);
            cairo_set_line_width(cr, wide);
            using DocumentCore::LineDash;
            const std::vector<double> dash = o.Dash == LineDash::Dots         ? std::vector<double>{wide, wide}
                                             : o.Dash == LineDash::Dashes     ? std::vector<double>{4 * wide, 3 * wide}
                                             : o.Dash == LineDash::DashDot    ? std::vector<double>{4 * wide, 3 * wide, wide, 3 * wide}
                                             : o.Dash == LineDash::LongDashes ? std::vector<double>{8 * wide, 3 * wide}
                                                                              : std::vector<double>();
            cairo_set_dash(cr, dash.data(), static_cast<int>(dash.size()), 0);
            cairo_stroke_preserve(cr);
            cairo_set_dash(cr, nullptr, 0, 0);
          }
        }
      if (!c.Words && o.Line >= 0 && (o.HeadAtStart || o.HeadAtEnd)) {
        Ink(cr, o.Line);
        DrawHeads(cr, o);
      }
      cairo_new_path(cr);
      cairo_restore(cr);
      // Its text, a paragraph under another.
      const double left = o.Outline->TextL + 7.2, width = std::max(4.0, o.Outline->TextR - o.Outline->TextL - 14.4);
      double total = 0;
      Font usual;
      usual.Family = m_Book.Theme.Minor;
      auto lay = [&](const auto &p) {
        Set(p.first.Text, p.first.Runs, usual);
        pango_layout_set_width(m_Layout, static_cast<int>(width * PANGO_SCALE));
        pango_layout_set_alignment(m_Layout, p.second == 'c'   ? PANGO_ALIGN_CENTER
                                             : p.second == 'r' ? PANGO_ALIGN_RIGHT
                                                               : PANGO_ALIGN_LEFT);
        return XLSX::HeightOf(m_Layout);
      };
      if (!o.Paragraphs.empty() && o.Width > 4) {
        for (const auto &p : o.Paragraphs)
          total += lay(p);
        const double space = o.Outline->TextB - o.Outline->TextT;
        double top = o.Outline->TextT + (o.Anchor == 'c' ? (space - total) / 2 : o.Anchor == 'b' ? space - total - 3.6 : 3.6);
        for (const auto &p : o.Paragraphs) {
          const double height = lay(p);
          Show(c, left * c.Scale, top * c.Scale, o.TextColour);
          top += height;
        }
      }
    }
    cairo_restore(cr);
  }
}

} // namespace XLSX
