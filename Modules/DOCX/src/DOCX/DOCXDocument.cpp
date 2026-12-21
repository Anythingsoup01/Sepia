#include "DOCX/DOCXDocument.h"

#include "stb_image.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace DOCX {

using DocumentCore::Destination;
using DocumentCore::OpenError;

// Pictures kept decoded for drawing, and no more than this many bytes of
// them beside the newest.
static constexpr size_t KeepPictures = 6;
static constexpr size_t KeepPictureBytes = 24u * 1024 * 1024;
static constexpr size_t KeepLayouts = 96;
// Lines shorter than this are made this wide, whatever the indents say.
static constexpr float MinWidth = 24.0f;

static float ToPoints(int units) { return static_cast<float>(units) / PANGO_SCALE; }
static int ToUnits(float points) { return static_cast<int>(std::lround(points * PANGO_SCALE)); }

// Fonts Word documents use that Linux doesn't have, and the ones that take
// their place: metric compatible where there is one. fontconfig already
// knows the usual ones (Calibri is Carlito, Arial is Liberation Sans).
static std::string Family(const std::string &font) {
  static const struct {
    const char *Font, *Instead;
  } extra[] = {
      {"Calibri Light", "Calibri Light,Carlito"},
      {"Cambria Math", "Cambria Math,Caladea,STIX Two Math,DejaVu Serif"},
      {"Segoe UI", "Segoe UI,Selawik,Noto Sans,DejaVu Sans"},
      {"Segoe UI Light", "Segoe UI Light,Selawik,Noto Sans,DejaVu Sans"},
      {"Calibri", "Calibri,Carlito"},
      {"Cambria", "Cambria,Caladea"},
  };
  for (const auto &e : extra)
    if (font == e.Font)
      return e.Instead;
  return font;
}

DOCXDocument::DOCXDocument() {
  m_FontMap = pango_cairo_font_map_new();
  m_Context = pango_font_map_create_context(m_FontMap);
  // A point is a unit, at every zoom: text is laid out once, the same for
  // every size it's drawn at, so nothing may snap to whole pixels.
  pango_cairo_context_set_resolution(m_Context, 72.0);
  cairo_font_options_t *options = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(m_Context, options);
  cairo_font_options_destroy(options);
  pango_context_set_round_glyph_positions(m_Context, FALSE);
}

DOCXDocument::~DOCXDocument() {
  ForgetLayouts();
  for (KeptPicture &kept : m_Pictures)
    if (kept.Surface)
      cairo_surface_destroy(kept.Surface);
  for (auto &[font, metrics] : m_Metrics)
    g_object_unref(font);
  g_object_unref(m_Context);
  g_object_unref(m_FontMap);
}

std::unique_ptr<DOCXDocument> DOCXDocument::Open(const std::filesystem::path &path,
                                                 OpenError &error, std::string &message) {
  std::unique_ptr<DOCXDocument> doc(new DOCXDocument());
  if (!doc->Load(path, error, message))
    return nullptr;
  return doc;
}

bool DOCXDocument::Load(const std::filesystem::path &path, OpenError &error,
                        std::string &message) {
  if (!m_Package.Open(path, error, message))
    return false;
  if (!ReadBody(m_Package, m_Body, message)) {
    error = OpenError::InvalidFormat;
    return false;
  }
  Paginate();
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  return true;
}

DocumentCore::PageSize DOCXDocument::GetPageSize(uint32_t index) const {
  if (index >= m_Pages.size())
    return {};
  const Section &s = m_Body.Sections[m_Pages[index].Section];
  return {s.Width, s.Height};
}

// ---------------------------------------------------------------------------
// Laying out paragraphs

PangoLayout *DOCXDocument::MakeLayout(uint32_t index, const Laid &laid) const {
  const Paragraph &p = m_Body.Paragraphs[index];
  const Section &s = m_Body.Sections[p.Section];
  PangoLayout *layout = pango_layout_new(m_Context);
  pango_layout_set_width(layout, ToUnits(laid.Width));
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);

  // The paragraph mark's font: an empty paragraph is a line of its height.
  PangoFontDescription *font = pango_font_description_from_string("");
  pango_font_description_set_family(font, Family(p.MarkFont).c_str());
  pango_font_description_set_size(font, ToUnits(p.MarkSize));
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);

  switch (p.Alignment) {
  case Align::Center:
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    break;
  case Align::End:
    pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
    break;
  case Align::Justify:
    pango_layout_set_justify(layout, TRUE);
    break;
  case Align::Distribute:
    pango_layout_set_justify(layout, TRUE);
    pango_layout_set_justify_last_line(layout, TRUE);
    break;
  case Align::Start:
    break;
  }
  // A positive first line indent moves the first line in; a hanging one
  // (negative) leaves it at the layout's edge and moves the rest in.
  pango_layout_set_indent(layout, ToUnits(p.FirstLine));

  // Tab stops, from the text's left margin in Word, from the layout's edge
  // here. A hanging indent is a stop of its own (where list text starts);
  // past the last stop set, they come every DefaultTab.
  const float origin = laid.X - s.Left;
  std::vector<TabStop> stops;
  for (const TabStop &t : p.Tabs)
    if (t.Kind != TabKind::Bar && t.Kind != TabKind::Clear)
      stops.push_back(t);
  if (p.FirstLine < 0) {
    const float hang = p.Left;
    const bool between = std::any_of(stops.begin(), stops.end(), [&](const TabStop &t) {
      return t.Position > origin + 0.5f && t.Position < hang - 0.5f;
    });
    if (!between)
      stops.push_back({hang, TabKind::Left, 0});
  }
  std::sort(stops.begin(), stops.end(),
            [](const TabStop &a, const TabStop &b) { return a.Position < b.Position; });
  const float last = stops.empty() ? 0 : stops.back().Position;
  const float right = origin + laid.Width + 4 * m_Body.DefaultTab;
  for (float at = (std::floor(last / m_Body.DefaultTab) + 1) * m_Body.DefaultTab; at < right;
       at += m_Body.DefaultTab)
    stops.push_back({at, TabKind::Left, 0});
  std::vector<TabStop> usable;
  for (const TabStop &t : stops)
    if (t.Position - origin > 0.1f)
      usable.push_back(t);
  if (!usable.empty()) {
    PangoTabArray *tabs = pango_tab_array_new(static_cast<int>(usable.size()), FALSE);
    for (size_t i = 0; i < usable.size(); ++i) {
      PangoTabAlign align = PANGO_TAB_LEFT;
      if (usable[i].Kind == TabKind::Right)
        align = PANGO_TAB_RIGHT;
      else if (usable[i].Kind == TabKind::Center)
        align = PANGO_TAB_CENTER;
      else if (usable[i].Kind == TabKind::Decimal)
        align = PANGO_TAB_DECIMAL;
      pango_tab_array_set_tab(tabs, static_cast<int>(i), align,
                              ToUnits(usable[i].Position - origin));
    }
    pango_layout_set_tabs(layout, tabs);
    pango_tab_array_free(tabs);
  }

  pango_layout_set_text(layout, p.Text.data(), static_cast<int>(p.Text.size()));
  PangoAttrList *attrs = pango_attr_list_new();
  auto add = [&](PangoAttribute *a, uint32_t start, uint32_t end) {
    a->start_index = start;
    a->end_index = end;
    pango_attr_list_insert(attrs, a);
  };
  auto rgb16 = [](uint32_t c, int shift) {
    return static_cast<guint16>(((c >> shift) & 0xFF) * 257);
  };
  for (const Span &sp : p.Spans) {
    const uint32_t a = sp.Start, b = sp.End;
    add(pango_attr_family_new(Family(sp.Font).c_str()), a, b);
    add(pango_attr_size_new(ToUnits(sp.Size * sp.Scale)), a, b);
    if (sp.Bold)
      add(pango_attr_weight_new(PANGO_WEIGHT_BOLD), a, b);
    if (sp.Italic)
      add(pango_attr_style_new(PANGO_STYLE_ITALIC), a, b);
    if (sp.Strike)
      add(pango_attr_strikethrough_new(TRUE), a, b);
    if (sp.SmallCaps)
      add(pango_attr_variant_new(PANGO_VARIANT_SMALL_CAPS), a, b);
    if (sp.Caps)
      add(pango_attr_text_transform_new(PANGO_TEXT_TRANSFORM_UPPERCASE), a, b);
    if (sp.Under != Underline::None) {
      PangoUnderline u = PANGO_UNDERLINE_SINGLE;
      if (sp.Under == Underline::Double)
        u = PANGO_UNDERLINE_DOUBLE;
      else if (sp.Under == Underline::Wavy)
        u = PANGO_UNDERLINE_ERROR;
      add(pango_attr_underline_new(u), a, b);
      if (sp.UnderColour >= 0) {
        const uint32_t c = static_cast<uint32_t>(sp.UnderColour);
        add(pango_attr_underline_color_new(rgb16(c, 16), rgb16(c, 8), rgb16(c, 0)), a, b);
      }
    }
    add(pango_attr_foreground_new(rgb16(sp.Colour, 16), rgb16(sp.Colour, 8),
                                  rgb16(sp.Colour, 0)),
        a, b);
    if (sp.Background >= 0) {
      const uint32_t c = static_cast<uint32_t>(sp.Background);
      add(pango_attr_background_new(rgb16(c, 16), rgb16(c, 8), rgb16(c, 0)), a, b);
    }
    if (sp.Rise != 0)
      add(pango_attr_rise_new(ToUnits(sp.Rise)), a, b);
    if (sp.Spacing != 0)
      add(pango_attr_letter_spacing_new(ToUnits(sp.Spacing)), a, b);
  }
  for (const struct Picture &pic : p.Pictures) {
    // The picture stands on the baseline, as tall as it is.
    PangoRectangle box{0, -ToUnits(pic.Height), ToUnits(pic.Width), ToUnits(pic.Height)};
    add(pango_attr_shape_new(&box, &box), pic.At, pic.At + 3);
  }
  pango_layout_set_attributes(layout, attrs);
  pango_attr_list_unref(attrs);
  return layout;
}

DOCXDocument::FontMetrics DOCXDocument::MetricsOf(PangoFont *font) {
  auto it = m_Metrics.find(font);
  if (it != m_Metrics.end())
    return it->second;
  FontMetrics m;
  if (PangoFontMetrics *pm = pango_font_get_metrics(font, nullptr)) {
    m.Ascent = ToPoints(pango_font_metrics_get_ascent(pm));
    m.Descent = ToPoints(pango_font_metrics_get_descent(pm));
    // The font's line height, with its line gap: Word's single spacing.
    m.Height = std::max(ToPoints(pango_font_metrics_get_height(pm)), m.Ascent + m.Descent);
    pango_font_metrics_unref(pm);
  }
  g_object_ref(font);
  m_Metrics[font] = m;
  return m;
}

DOCXDocument::Laid DOCXDocument::LayParagraph(uint32_t index) {
  const Paragraph &p = m_Body.Paragraphs[index];
  const Section &s = m_Body.Sections[p.Section];
  Laid laid;
  const float content = s.Width - s.Left - s.Right;
  const float hang = p.FirstLine < 0 ? -p.FirstLine : 0;
  laid.X = s.Left + p.Left - hang;
  laid.Width = std::max(content - p.Left - p.Right + hang, MinWidth);

  PangoLayout *layout = MakeLayout(index, laid);
  PangoLayoutIter *iter = pango_layout_get_iter(layout);
  float top = 0;
  do {
    PangoLayoutLine *line = pango_layout_iter_get_line_readonly(iter);
    PangoRectangle logical;
    pango_layout_iter_get_line_extents(iter, nullptr, &logical);
    int y0 = 0, y1 = 0;
    pango_layout_iter_get_line_yrange(iter, &y0, &y1);
    const float baseline = ToPoints(pango_layout_iter_get_baseline(iter));
    // What the line's own runs need (pictures make it taller), and what
    // their fonts call single spacing.
    float ascent = baseline - ToPoints(logical.y);
    float descent = ToPoints(logical.y + logical.height) - baseline;
    float natural = ascent + descent;
    bool hasFont = false;
    for (GSList *r = line->runs; r; r = r->next) {
      auto *run = static_cast<PangoGlyphItem *>(r->data);
      if (!run->item->analysis.font)
        continue;
      const FontMetrics m = MetricsOf(run->item->analysis.font);
      hasFont = true;
      descent = std::max(descent, m.Descent);
      natural = std::max(natural, m.Height);
    }
    if (!hasFont) {
      // An empty line: the paragraph mark's font.
      PangoFontDescription *desc = pango_font_description_from_string("");
      pango_font_description_set_family(desc, Family(p.MarkFont).c_str());
      pango_font_description_set_size(desc, ToUnits(p.MarkSize));
      if (PangoFont *f = pango_context_load_font(m_Context, desc)) {
        const FontMetrics m = MetricsOf(f);
        descent = std::max(descent, m.Descent);
        natural = std::max(natural, m.Height);
        g_object_unref(f);
      }
      pango_font_description_free(desc);
    }
    natural = std::max(natural, ascent + descent);

    Line l;
    l.Top = top;
    l.X = ToPoints(logical.x);
    switch (p.Rule) {
    case LineRule::Auto:
      l.Height = natural * std::max(p.Line, 0.06f);
      break;
    case LineRule::Exact:
      l.Height = p.Line;
      break;
    case LineRule::AtLeast:
      l.Height = std::max(natural, p.Line);
      break;
    }
    // Multiple spacing adds its space under the text, as Word does; a
    // line given a height in points has the text at its bottom.
    l.Baseline = p.Rule == LineRule::Auto ? natural - descent : l.Height - descent;
    laid.Lines.push_back(l);
    top += l.Height;
  } while (pango_layout_iter_next_line(iter));
  pango_layout_iter_free(iter);

  for (const struct Picture &pic : p.Pictures) {
    PicturePlace place;
    PangoRectangle pos;
    pango_layout_index_to_pos(layout, static_cast<int>(pic.At), &pos);
    int x = 0;
    pango_layout_index_to_line_x(layout, static_cast<int>(pic.At), FALSE, &place.Line, &x);
    place.X = ToPoints(std::min(pos.x, pos.x + pos.width));
    laid.Pictures.push_back(place);
  }

  // Leaders: a tab that reaches a stop with one is filled with it.
  const bool leaders = std::any_of(p.Tabs.begin(), p.Tabs.end(),
                                   [](const TabStop &t) { return t.Leader != 0; });
  if (leaders) {
    const float origin = laid.X - s.Left;
    for (size_t i = 0; i < p.Text.size(); ++i) {
      if (p.Text[i] != '\t' || i < p.Lead)
        continue;
      PangoRectangle pos;
      pango_layout_index_to_pos(layout, static_cast<int>(i), &pos);
      const float x0 = ToPoints(pos.x), x1 = ToPoints(pos.x + pos.width);
      const TabStop *stop = nullptr;
      for (const TabStop &t : p.Tabs)
        if (t.Kind != TabKind::Clear && t.Kind != TabKind::Bar &&
            t.Position - origin > x0 + 0.5f) {
          stop = &t;
          break;
        }
      if (!stop || !stop->Leader || x1 - x0 < 2)
        continue;
      Leader leader;
      int x = 0;
      pango_layout_index_to_line_x(layout, static_cast<int>(i), FALSE, &leader.Line, &x);
      leader.X0 = x0;
      leader.X1 = x1;
      leader.Kind = stop->Leader;
      for (const Span &sp : p.Spans)
        if (sp.Start <= i && i < sp.End) {
          leader.Size = sp.Size;
          leader.Colour = sp.Colour;
          break;
        }
      laid.Leaders.push_back(leader);
    }
  }
  g_object_unref(layout);
  return laid;
}

PangoLayout *DOCXDocument::LayoutOf(uint32_t para) {
  for (size_t i = 0; i < m_Layouts.size(); ++i)
    if (m_Layouts[i].Para == para) {
      std::rotate(m_Layouts.begin(), m_Layouts.begin() + static_cast<long>(i),
                  m_Layouts.begin() + static_cast<long>(i) + 1);
      return m_Layouts.front().Layout;
    }
  PangoLayout *layout = MakeLayout(para, m_Laid[para]);
  m_Layouts.insert(m_Layouts.begin(), {para, layout});
  while (m_Layouts.size() > KeepLayouts) {
    g_object_unref(m_Layouts.back().Layout);
    m_Layouts.pop_back();
  }
  return layout;
}

void DOCXDocument::ForgetLayouts() {
  for (KeptLayout &kept : m_Layouts)
    g_object_unref(kept.Layout);
  m_Layouts.clear();
}

// ---------------------------------------------------------------------------
// Pages

void DOCXDocument::Paginate() {
  ForgetLayouts();
  m_Pages.clear();
  m_Laid.clear();
  const std::vector<Paragraph> &paras = m_Body.Paragraphs;
  m_Laid.reserve(paras.size());
  for (uint32_t i = 0; i < paras.size(); ++i)
    m_Laid.push_back(LayParagraph(i));
  m_Places.assign(paras.size(), {});

  float y = 0, top = 0, bottom = 0;
  // At the top of a page that a paragraph flowed onto, space before the
  // next is left out; after a page break, it stays.
  bool flowedTop = false;
  float lastAfter = 0;
  auto newPage = [&](uint32_t section) {
    const Section &s = m_Body.Sections[section];
    m_Pages.push_back({section, {}});
    top = s.Top;
    bottom = s.Height - s.Bottom;
    y = top;
    lastAfter = 0;
  };
  auto pageEmpty = [&]() { return m_Pages.back().Items.empty(); };
  // The height of a paragraph's first n lines.
  auto linesHeight = [&](uint32_t para, size_t n) {
    const std::vector<Line> &lines = m_Laid[para].Lines;
    n = std::min(n, lines.size());
    return n == 0 ? 0.0f : lines[n - 1].Top + lines[n - 1].Height;
  };
  // What has to fit with the start of paragraph i for it to start here: its
  // first lines, or all of them if they're kept together, and, while it's
  // kept with the next, the start of that one too.
  auto needed = [&](uint32_t i) {
    float need = 0;
    for (uint32_t k = i; k < paras.size(); ++k) {
      const Paragraph &p = paras[k];
      const size_t n = m_Laid[k].Lines.size();
      if (k > i)
        need += p.Before;
      const bool last = !p.KeepNext || k + 1 >= paras.size() || k - i > 8 ||
                        paras[k + 1].PageBreakBefore;
      if (p.KeepLines || (!last && p.KeepNext))
        need += linesHeight(k, n);
      else
        need += linesHeight(k, p.WidowControl && n > 1 ? 2 : 1);
      if (last)
        break;
      need += p.After;
    }
    return need;
  };

  for (uint32_t i = 0; i < paras.size(); ++i) {
    const Paragraph &p = paras[i];
    const Laid &laid = m_Laid[i];
    bool fresh = false;
    if (i == 0) {
      newPage(p.Section);
      fresh = true;
    } else if (p.Section != paras[i - 1].Section) {
      const Section &s = m_Body.Sections[p.Section];
      if (s.Begin != Section::Start::Continuous) {
        newPage(p.Section);
        const size_t number = m_Pages.size(); // 1 based
        if ((s.Begin == Section::Start::OddPage && number % 2 == 0) ||
            (s.Begin == Section::Start::EvenPage && number % 2 == 1))
          newPage(p.Section);
        fresh = true;
      }
    }
    if (!fresh && p.PageBreakBefore && !(pageEmpty() && y == top)) {
      newPage(p.Section);
      fresh = true;
    }
    if (fresh)
      flowedTop = false;

    // Space before; none at the top of a page the text flowed onto, and
    // none between paragraphs of a style that says so.
    float before = p.Continued ? 0 : p.Before;
    if (i > 0 && paras[i - 1].Style == p.Style && !p.Continued) {
      if (p.Contextual)
        before = 0;
      if (paras[i - 1].Contextual && !pageEmpty()) {
        y -= lastAfter;
        lastAfter = 0;
      }
    }
    if (pageEmpty() && flowedTop)
      before = 0;

    // Moved to a new page when what has to start together doesn't fit, as
    // long as it would fit on an empty one.
    const float need = needed(i);
    if (!pageEmpty() && y + before + need > bottom && need <= bottom - top) {
      newPage(p.Section);
      flowedTop = true;
      before = 0;
    }
    y += before;

    const size_t n = laid.Lines.size();
    size_t k = 0;
    while (k < n) {
      // As many lines as fit; at least one on an empty page.
      size_t c = 0;
      const float startTop = laid.Lines[k].Top;
      while (k + c < n &&
             y + (laid.Lines[k + c].Top + laid.Lines[k + c].Height - startTop) <= bottom + 0.01f)
        ++c;
      if (c == 0 && pageEmpty())
        c = 1;
      if (k + c < n && p.WidowControl && n > 1) {
        // Not one line alone at the bottom of a page...
        if (k == 0 && c == 1 && !pageEmpty())
          c = 0;
        // ...nor alone at the top of the next: one more goes with it, or,
        // if that would leave the first line alone, the whole paragraph.
        else if (n - (k + c) == 1 && c >= 2 && --c == 1 && k == 0 && !pageEmpty())
          c = 0;
      }
      if (c > 0) {
        m_Places[i].push_back({static_cast<uint32_t>(m_Pages.size() - 1),
                               static_cast<uint32_t>(m_Pages.back().Items.size())});
        m_Pages.back().Items.push_back(
            {i, static_cast<uint32_t>(k), static_cast<uint32_t>(c), y});
        y += laid.Lines[k + c - 1].Top + laid.Lines[k + c - 1].Height - startTop;
        k += c;
      }
      if (k < n) {
        // The paragraph's page's section, for a continuous section that
        // started on it.
        newPage(m_Pages.back().Section);
        flowedTop = true;
      }
    }
    y += p.After;
    lastAfter = p.After;
  }
  if (m_Pages.empty()) {
    m_Pages.push_back({0, {}});
  }
}

// ---------------------------------------------------------------------------
// Pictures

cairo_surface_t *DOCXDocument::Picture(const std::string &part) {
  for (size_t i = 0; i < m_Pictures.size(); ++i)
    if (m_Pictures[i].Part == part) {
      std::rotate(m_Pictures.begin(), m_Pictures.begin() + static_cast<long>(i),
                  m_Pictures.begin() + static_cast<long>(i) + 1);
      return m_Pictures.front().Surface;
    }
  cairo_surface_t *surface = nullptr;
  if (auto bytes = m_Package.Read(part)) {
    int w = 0, h = 0, n = 0;
    stbi_uc *pixels =
        stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes->data()),
                              static_cast<int>(bytes->size()), &w, &h, &n, 4);
    if (pixels) {
      surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
      if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
        cairo_surface_flush(surface);
        uint8_t *data = cairo_image_surface_get_data(surface);
        const int stride = cairo_image_surface_get_stride(surface);
        for (int yy = 0; yy < h; ++yy) {
          auto *row = reinterpret_cast<uint32_t *>(data + size_t(yy) * size_t(stride));
          for (int xx = 0; xx < w; ++xx) {
            const stbi_uc *px = pixels + (size_t(yy) * size_t(w) + size_t(xx)) * 4;
            const uint32_t a = px[3];
            auto pm = [&](uint32_t c) { return (c * a + 127) / 255; };
            row[xx] = (a << 24) | (pm(px[0]) << 16) | (pm(px[1]) << 8) | pm(px[2]);
          }
        }
        cairo_surface_mark_dirty(surface);
      } else {
        cairo_surface_destroy(surface);
        surface = nullptr;
      }
      stbi_image_free(pixels);
    }
  }
  m_Pictures.insert(m_Pictures.begin(), {part, surface});
  // The least recently drawn let go, past a count or a size.
  auto bytesOf = [](const KeptPicture &k) -> size_t {
    return k.Surface ? size_t(cairo_image_surface_get_stride(k.Surface)) *
                           size_t(cairo_image_surface_get_height(k.Surface))
                     : 0;
  };
  size_t total = 0;
  for (const KeptPicture &k : m_Pictures)
    total += bytesOf(k);
  while (m_Pictures.size() > 1 &&
         (m_Pictures.size() > KeepPictures || total > KeepPictureBytes)) {
    total -= bytesOf(m_Pictures.back());
    if (m_Pictures.back().Surface)
      cairo_surface_destroy(m_Pictures.back().Surface);
    m_Pictures.pop_back();
  }
  return surface;
}

// Something that can't be drawn yet (a chart, or a picture in a format
// that isn't read): a box the size it takes up, saying what it is.
void DOCXDocument::DrawBox(cairo_t *cr, float x, float y, float w, float h,
                           const std::string &label) {
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_set_source_rgb(cr, 0.95, 0.95, 0.96);
  cairo_fill_preserve(cr);
  cairo_set_source_rgb(cr, 0.78, 0.78, 0.80);
  cairo_set_line_width(cr, 0.75);
  cairo_stroke(cr);
  if (!label.empty() && w > 30 && h > 14) {
    PangoLayout *layout = pango_layout_new(m_Context);
    PangoFontDescription *font = pango_font_description_from_string("Sans 9");
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_text(layout, label.c_str(), -1);
    int tw = 0, th = 0;
    pango_layout_get_size(layout, &tw, &th);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, 0.45, 0.45, 0.48);
    cairo_move_to(cr, x + (w - ToPoints(tw)) / 2, y + (h - ToPoints(th)) / 2);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
  }
  cairo_restore(cr);
}

// ---------------------------------------------------------------------------
// Drawing

float DOCXDocument::LineTopOnPage(const Placed &item, int line) const {
  const std::vector<Line> &lines = m_Laid[item.Para].Lines;
  return item.Y + lines[static_cast<size_t>(line)].Top - lines[item.First].Top;
}

bool DOCXDocument::RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) {
  out.Reset();
  if (index >= m_Pages.size() || scale <= 0.0f)
    return false;
  const Page &page = m_Pages[index];
  const Section &section = m_Body.Sections[page.Section];
  const int w = std::max(1, static_cast<int>(std::lround(section.Width * scale)));
  const int h = std::max(1, static_cast<int>(std::lround(section.Height * scale)));
  // Drawn straight into the bitmap (RGB24 rows are 4 bytes a pixel, with
  // no padding), then put in its byte order there.
  if (cairo_format_stride_for_width(CAIRO_FORMAT_RGB24, w) != w * 4)
    return false;
  out.Pixels.resize(size_t(w) * size_t(h) * 4);
  cairo_surface_t *surface = cairo_image_surface_create_for_data(
      out.Pixels.data(), CAIRO_FORMAT_RGB24, w, h, w * 4);
  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surface);
    out.Reset();
    return false;
  }
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  cairo_scale(cr, double(w) / section.Width, double(h) / section.Height);

  for (const Placed &item : page.Items) {
    const Paragraph &p = m_Body.Paragraphs[item.Para];
    const Laid &laid = m_Laid[item.Para];
    const Section &s = m_Body.Sections[p.Section];
    if (p.Shading >= 0) {
      const float y0 = LineTopOnPage(item, static_cast<int>(item.First));
      const int lastLine = static_cast<int>(item.First + item.Count - 1);
      const float y1 = LineTopOnPage(item, lastLine) +
                       laid.Lines[static_cast<size_t>(lastLine)].Height;
      const uint32_t c = static_cast<uint32_t>(p.Shading);
      cairo_set_source_rgb(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                           (c & 0xFF) / 255.0);
      const float x0 = s.Left + std::min(p.Left, p.Left + p.FirstLine);
      cairo_rectangle(cr, x0, y0, s.Width - s.Right - p.Right - x0, y1 - y0);
      cairo_fill(cr);
    }
    PangoLayout *layout = LayoutOf(item.Para);
    for (uint32_t l = item.First; l < item.First + item.Count; ++l) {
      const Line &line = laid.Lines[l];
      const float lineTop = LineTopOnPage(item, static_cast<int>(l));
      const float baseline = lineTop + line.Baseline;
      PangoLayoutLine *pl = pango_layout_get_line_readonly(layout, static_cast<int>(l));
      if (!pl)
        continue;
      cairo_save(cr);
      // Exact line spacing cuts off what doesn't fit, as Word does.
      if (p.Rule == LineRule::Exact) {
        cairo_rectangle(cr, 0, lineTop, section.Width, line.Height);
        cairo_clip(cr);
      }
      cairo_set_source_rgb(cr, 0, 0, 0);
      cairo_move_to(cr, laid.X + line.X, baseline);
      pango_cairo_show_layout_line(cr, pl);
      cairo_restore(cr);
    }
    for (size_t k = 0; k < p.Pictures.size(); ++k) {
      const PicturePlace &place = laid.Pictures[k];
      if (place.Line < static_cast<int>(item.First) ||
          place.Line >= static_cast<int>(item.First + item.Count))
        continue;
      const struct Picture &pic = p.Pictures[k];
      const Line &line = laid.Lines[static_cast<size_t>(place.Line)];
      const float x = laid.X + place.X;
      const float y = LineTopOnPage(item, place.Line) + line.Baseline - pic.Height;
      cairo_surface_t *image = pic.Part.empty() ? nullptr : Picture(pic.Part);
      if (!image) {
        DrawBox(cr, x, y, pic.Width, pic.Height, pic.Label.empty() ? "Picture" : pic.Label);
        continue;
      }
      const double pw = cairo_image_surface_get_width(image);
      const double ph = cairo_image_surface_get_height(image);
      const double cw = pw * (1.0 - pic.CropLeft - pic.CropRight);
      const double ch = ph * (1.0 - pic.CropTop - pic.CropBottom);
      if (cw <= 0 || ch <= 0)
        continue;
      cairo_save(cr);
      cairo_rectangle(cr, x, y, pic.Width, pic.Height);
      cairo_clip(cr);
      cairo_translate(cr, x, y);
      cairo_scale(cr, pic.Width / cw, pic.Height / ch);
      cairo_set_source_surface(cr, image, -pw * pic.CropLeft, -ph * pic.CropTop);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
      cairo_paint(cr);
      cairo_restore(cr);
    }
    for (const Leader &leader : laid.Leaders) {
      if (leader.Line < static_cast<int>(item.First) ||
          leader.Line >= static_cast<int>(item.First + item.Count))
        continue;
      const Line &line = laid.Lines[static_cast<size_t>(leader.Line)];
      const float baseline = LineTopOnPage(item, leader.Line) + line.Baseline;
      const uint32_t c = leader.Colour;
      cairo_set_source_rgb(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                           (c & 0xFF) / 255.0);
      const float x0 = laid.X + leader.X0 + 1, x1 = laid.X + leader.X1 - 1;
      if (leader.Kind == '.') {
        // Dots on a grid, so leaders on lines above each other line up.
        const float step = leader.Size * 0.3f;
        const float r = leader.Size * 0.045f;
        for (float x = std::ceil(x0 / step) * step; x + r <= x1; x += step) {
          cairo_arc(cr, x, baseline - r, r, 0, 2 * M_PI);
          cairo_fill(cr);
        }
      } else {
        const float yy = leader.Kind == '-' ? baseline - leader.Size * 0.3f
                                            : baseline + leader.Size * 0.1f;
        cairo_set_line_width(cr, std::max(0.5f, leader.Size * 0.05f));
        cairo_move_to(cr, x0, yy);
        cairo_line_to(cr, x1, yy);
        cairo_stroke(cr);
      }
    }
  }
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  cairo_surface_destroy(surface);
  out.Width = static_cast<uint32_t>(w);
  out.Height = static_cast<uint32_t>(h);
  // Cairo's native 0x00RRGGBB words to R, G, B, A bytes, in place.
  uint8_t *data = out.Pixels.data();
  const size_t count = size_t(w) * size_t(h);
  for (size_t i = 0; i < count; ++i) {
    uint32_t px;
    std::memcpy(&px, data + i * 4, 4);
    data[i * 4 + 0] = static_cast<uint8_t>(px >> 16);
    data[i * 4 + 1] = static_cast<uint8_t>(px >> 8);
    data[i * 4 + 2] = static_cast<uint8_t>(px);
    data[i * 4 + 3] = 255;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Text, links and the outline

// Characters between words: spaces, tabs, no-break and em spaces, line
// breaks (U+2028) and pictures (U+FFFC).
static size_t SeparatorAt(const std::string &t, size_t i) {
  const unsigned char c = static_cast<unsigned char>(t[i]);
  if (c == ' ' || c == '\t' || c == '\n')
    return 1;
  if (c == 0xC2 && i + 1 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0xA0)
    return 2;
  if (c == 0xE2 && i + 2 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0x80) {
    const unsigned char d = static_cast<unsigned char>(t[i + 2]);
    if ((d >= 0x80 && d <= 0x8A) || d == 0xA8 || d == 0xA9 || d == 0xAF)
      return 3;
  }
  if (c == 0xEF && i + 2 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0xBF &&
      static_cast<unsigned char>(t[i + 2]) == 0xBC)
    return 3;
  return 0;
}

std::vector<DOCXDocument::CharBox> DOCXDocument::CharsOf(PangoLayout *layout) {
  std::vector<CharBox> chars;
  PangoLayoutIter *iter = pango_layout_get_iter(layout);
  int line = 0;
  PangoLayoutLine *current = pango_layout_iter_get_line_readonly(iter);
  do {
    PangoLayoutLine *now = pango_layout_iter_get_line_readonly(iter);
    if (now != current) {
      current = now;
      ++line;
    }
    if (!pango_layout_iter_get_run_readonly(iter))
      continue;
    PangoRectangle r;
    pango_layout_iter_get_char_extents(iter, &r);
    const float a = ToPoints(r.x), b = ToPoints(r.x + r.width);
    chars.push_back({static_cast<size_t>(pango_layout_iter_get_index(iter)), line,
                     std::min(a, b), std::max(a, b)});
  } while (pango_layout_iter_next_char(iter));
  pango_layout_iter_free(iter);
  std::sort(chars.begin(), chars.end(),
            [](const CharBox &x, const CharBox &y) { return x.Index < y.Index; });
  return chars;
}

std::vector<DOCXDocument::Piece> DOCXDocument::Pieces(const Placed &item,
                                                      const std::vector<CharBox> &chars,
                                                      size_t from, size_t to) const {
  const Paragraph &p = m_Body.Paragraphs[item.Para];
  const Laid &laid = m_Laid[item.Para];
  std::vector<Piece> pieces;
  to = std::min(to, p.Text.size());
  auto at = std::lower_bound(chars.begin(), chars.end(), from,
                             [](const CharBox &c, size_t i) { return c.Index < i; });
  while (at != chars.end() && at->Index < to) {
    Piece piece;
    piece.Line = at->Line;
    piece.From = std::max(from, at->Index);
    float x0 = 1e9f, x1 = -1e9f;
    for (; at != chars.end() && at->Index < to && at->Line == piece.Line; ++at) {
      x0 = std::min(x0, at->X0);
      x1 = std::max(x1, at->X1);
    }
    piece.To = at != chars.end() ? std::min(at->Index, to) : to;
    const int line = piece.Line;
    if (line < static_cast<int>(item.First) ||
        line >= static_cast<int>(item.First + item.Count) ||
        line >= static_cast<int>(laid.Lines.size()))
      continue;
    const float top = LineTopOnPage(item, line);
    piece.Box = {laid.X + x0, top, laid.X + x1, top + laid.Lines[static_cast<size_t>(line)].Height};
    pieces.push_back(piece);
  }
  return pieces;
}

bool DOCXDocument::GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) {
  out.clear();
  if (index >= m_Pages.size())
    return false;
  for (const Placed &item : m_Pages[index].Items) {
    const std::string &text = m_Body.Paragraphs[item.Para].Text;
    if (text.empty())
      continue;
    const std::vector<CharBox> chars = CharsOf(LayoutOf(item.Para));
    const size_t before = out.size();
    std::vector<int> wordLines;
    size_t i = 0;
    while (i < text.size()) {
      if (size_t sep = SeparatorAt(text, i)) {
        i += sep;
        continue;
      }
      size_t end = i;
      while (end < text.size() && !SeparatorAt(text, end))
        ++end;
      for (const Piece &piece : Pieces(item, chars, i, end)) {
        DocumentCore::TextWord word;
        word.Text = text.substr(piece.From, piece.To - piece.From);
        word.Box = piece.Box;
        out.push_back(std::move(word));
        wordLines.push_back(piece.Line);
      }
      i = end;
    }
    for (size_t w = before; w + 1 < out.size(); ++w)
      out[w].SpaceAfter = wordLines[w - before] == wordLines[w + 1 - before];
    if (out.size() > before)
      out.back().SpaceAfter = false;
  }
  return true;
}

Destination DOCXDocument::Where(uint32_t para, size_t at) {
  Destination d;
  if (para >= m_Places.size() || m_Places[para].empty())
    return d;
  int line = 0;
  if (at > 0) {
    int x = 0;
    pango_layout_index_to_line_x(LayoutOf(para), static_cast<int>(at), FALSE, &line, &x);
  }
  for (const auto &[pageIndex, itemIndex] : m_Places[para]) {
    const Placed &item = m_Pages[pageIndex].Items[itemIndex];
    if (line < static_cast<int>(item.First + item.Count)) {
      d.Page = static_cast<int32_t>(pageIndex);
      d.Y = LineTopOnPage(item, std::max(line, static_cast<int>(item.First)));
      return d;
    }
  }
  const auto &[pageIndex, itemIndex] = m_Places[para].back();
  d.Page = static_cast<int32_t>(pageIndex);
  d.Y = m_Pages[pageIndex].Items[itemIndex].Y;
  return d;
}

bool DOCXDocument::GetLinks(std::vector<DocumentCore::PageLink> &out) {
  out.clear();
  std::map<std::string, std::pair<uint32_t, uint32_t>> bookmarks;
  for (uint32_t i = 0; i < m_Body.Paragraphs.size(); ++i)
    for (const Anchor &a : m_Body.Paragraphs[i].Anchors)
      bookmarks.emplace(a.Name, std::make_pair(i, a.At));
  for (uint32_t i = 0; i < m_Body.Paragraphs.size(); ++i) {
    const Paragraph &p = m_Body.Paragraphs[i];
    if (p.Links.empty())
      continue;
    const std::vector<CharBox> chars = CharsOf(LayoutOf(i));
    for (const Link &link : p.Links) {
      DocumentCore::PageLink base;
      if (!link.Target.empty() && link.Target[0] == '#') {
        auto it = bookmarks.find(link.Target.substr(1));
        if (it == bookmarks.end())
          continue;
        base.Target = Where(it->second.first, it->second.second);
      } else {
        base.Uri = link.Target;
      }
      for (const auto &[pageIndex, itemIndex] : m_Places[i]) {
        const Placed &item = m_Pages[pageIndex].Items[itemIndex];
        for (const Piece &piece : Pieces(item, chars, link.Start, link.End)) {
          DocumentCore::PageLink pl = base;
          pl.Page = pageIndex;
          pl.Area = piece.Box;
          out.push_back(pl);
        }
      }
    }
  }
  return true;
}

bool DOCXDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  out.clear();
  // Each level's latest entry, to put deeper ones under.
  std::vector<std::pair<int, DocumentCore::OutlineItem *>> open;
  for (uint32_t i = 0; i < m_Body.Paragraphs.size(); ++i) {
    const Paragraph &p = m_Body.Paragraphs[i];
    if (p.Outline < 0 || p.Continued)
      continue;
    std::string title;
    for (size_t k = 0; k < p.Text.size();) {
      if (size_t sep = SeparatorAt(p.Text, k)) {
        if (!title.empty() && title.back() != ' ')
          title += ' ';
        k += sep;
      } else {
        title += p.Text[k++];
      }
    }
    while (!title.empty() && title.back() == ' ')
      title.pop_back();
    if (title.empty())
      continue;
    DocumentCore::OutlineItem item;
    item.Title = title;
    item.Target = Where(i, 0);
    item.Open = p.Outline < 1;
    while (!open.empty() && open.back().first >= p.Outline)
      open.pop_back();
    std::vector<DocumentCore::OutlineItem> &into = open.empty() ? out : open.back().second->Children;
    into.push_back(std::move(item));
    open.push_back({p.Outline, &into.back()});
  }
  return true;
}

// ---------------------------------------------------------------------------
// The module

bool DOCXModule::CanOpen(const std::filesystem::path &path) const {
  // A zip archive (or, for a password-protected one, an OLE file, which
  // Open turns away with a message).
  std::ifstream in(path, std::ios::binary);
  char head[4] = {};
  in.read(head, sizeof(head));
  return in.gcount() == 4 && (std::memcmp(head, "PK\x03\x04", 4) == 0 ||
                              std::memcmp(head, "\xD0\xCF\x11\xE0", 4) == 0);
}

DocumentCore::OpenResult DOCXModule::Open(const std::filesystem::path &path,
                                          const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document = DOCXDocument::Open(path, result.Error, result.Message);
  if (!result.Document && result.Error == OpenError::None)
    result.Error = OpenError::Unknown;
  return result;
}

} // namespace DOCX
