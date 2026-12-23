// Laying out without pages: paragraphs into lines, tables into rows and
// cells, and whole stories (a cell's text, a header, a text box).
#include "DOCX/DOCXDocument.h"
#include "DOCX/Units.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>

namespace DOCX {

// Paragraphs kept laid out: a few pages' worth.
static constexpr size_t KeepLayouts = 96;
// Lines shorter than this are made this wide, whatever the indents say.
static constexpr float MinWidth = 24.0f;

std::string Family(const std::string &font) {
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

PangoLayout *DOCXDocument::MakeLayout(const Paragraph &p, const Laid &laid) const {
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

  // Tab stops, from the left of the column (or cell) in Word, from the
  // layout's edge here. A hanging indent is a stop of its own (where list text starts);
  // past the last stop set, they come every DefaultTab.
  const float origin = laid.X;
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
  // Text comments are on, lightly in their author's colour; tracked
  // changes in it, underlined if inserted, struck through if deleted.
  for (const CommentRange &c : p.Comments)
    if (c.End > c.Start && c.Comment < m_Body.Comments.size()) {
      const auto &authors = m_Body.Authors;
      const auto it = std::find(authors.begin(), authors.end(), m_Body.Comments[c.Comment].Author);
      const uint32_t tint = AuthorTint(static_cast<uint32_t>(it - authors.begin()));
      add(pango_attr_background_new(rgb16(tint, 16), rgb16(tint, 8), rgb16(tint, 0)), c.Start, c.End);
    }
  for (const Span &sp : p.Spans) {
    if (sp.Change == 0)
      continue;
    const uint32_t c = AuthorColour(sp.ChangeAuthor);
    add(pango_attr_foreground_new(rgb16(c, 16), rgb16(c, 8), rgb16(c, 0)), sp.Start, sp.End);
    if (sp.Change > 0) {
      add(pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), sp.Start, sp.End);
      add(pango_attr_underline_color_new(rgb16(c, 16), rgb16(c, 8), rgb16(c, 0)), sp.Start, sp.End);
    } else {
      add(pango_attr_strikethrough_new(TRUE), sp.Start, sp.End);
      add(pango_attr_strikethrough_color_new(rgb16(c, 16), rgb16(c, 8), rgb16(c, 0)), sp.Start, sp.End);
    }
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

DOCXDocument::Laid DOCXDocument::LayParagraph(const Paragraph &p, float content) {
  Laid laid;
  const float hang = p.FirstLine < 0 ? -p.FirstLine : 0;
  laid.X = p.Left - hang;
  laid.Width = std::max(content - p.Left - p.Right + hang, MinWidth);

  PangoLayout *layout = MakeLayout(p, laid);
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
    const float origin = laid.X;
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
  for (const NoteRef &note : p.Notes) {
    int line = 0, x = 0;
    pango_layout_index_to_line_x(layout, static_cast<int>(note.At), FALSE, &line, &x);
    laid.NoteLines.push_back(line);
  }
  g_object_unref(layout);
  return laid;
}


const DOCXDocument::Laid &DOCXDocument::Lay(uint32_t para, float width) {
  Laid &laid = m_Laid[para];
  if (laid.For < 0 || std::fabs(laid.For - width) > 0.01f) {
    // Laid out again at a new width: its kept layout is no good.
    for (size_t i = 0; i < m_Layouts.size(); ++i)
      if (m_Layouts[i].Para == para) {
        g_object_unref(m_Layouts[i].Layout);
        m_Layouts.erase(m_Layouts.begin() + static_cast<long>(i));
        break;
      }
    laid = LayParagraph(m_Body.Paragraphs[para], width);
    laid.For = width;
  }
  return laid;
}

PangoLayout *DOCXDocument::LayoutOf(uint32_t para) {
  for (size_t i = 0; i < m_Layouts.size(); ++i)
    if (m_Layouts[i].Para == para) {
      std::rotate(m_Layouts.begin(), m_Layouts.begin() + static_cast<long>(i),
                  m_Layouts.begin() + static_cast<long>(i) + 1);
      return m_Layouts.front().Layout;
    }
  PangoLayout *layout = MakeLayout(m_Body.Paragraphs[para], m_Laid[para]);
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
// Pieces of pages

void DOCXDocument::Frags::Add(const Frags &o, float dx, float dy, int layer) {
  auto lay = [&](uint8_t own) { return layer < 0 ? own : static_cast<uint8_t>(layer); };
  for (Placed p : o.Items) {
    p.X += dx;
    p.Y += dy;
    p.Layer = lay(p.Layer);
    Items.push_back(p);
  }
  for (Fill f : o.Fills) {
    f.Area = {f.Area.X0 + dx, f.Area.Y0 + dy, f.Area.X1 + dx, f.Area.Y1 + dy};
    f.Layer = lay(f.Layer);
    Fills.push_back(f);
  }
  for (Rule r : o.Rules) {
    r.X0 += dx;
    r.X1 += dx;
    r.Y0 += dy;
    r.Y1 += dy;
    r.Layer = lay(r.Layer);
    Rules.push_back(r);
  }
  for (Drawn d : o.Drawings) {
    d.Box = {d.Box.X0 + dx, d.Box.Y0 + dy, d.Box.X1 + dx, d.Box.Y1 + dy};
    if (layer >= 0 && d.Layer == Main)
      d.Layer = static_cast<uint8_t>(layer);
    Drawings.push_back(d);
  }
  for (Anchored a : o.Floats) {
    a.ParaY += dy;
    a.X += dx;
    Floats.push_back(a);
  }
}

static bool SameBorder(const std::optional<Border> &a, const std::optional<Border> &b) {
  if (!a || !b)
    return !a && !b;
  return a->Style == b->Style && a->Width == b->Width && a->Colour == b->Colour;
}

bool DOCXDocument::SameBorders(uint32_t a, uint32_t b) const {
  const Paragraph &p = m_Body.Paragraphs[a], &q = m_Body.Paragraphs[b];
  // Shaded or bordered alike: one block, the space between them in it.
  if ((!p.Borders.Any() && p.Shading < 0) || p.Shading != q.Shading)
    return false;
  return SameBorder(p.Borders.Top, q.Borders.Top) &&
         SameBorder(p.Borders.Bottom, q.Borders.Bottom) &&
         SameBorder(p.Borders.Left, q.Borders.Left) &&
         SameBorder(p.Borders.Right, q.Borders.Right) && p.Left == q.Left && p.Right == q.Right;
}

float DOCXDocument::BorderSpace(uint32_t para, bool top) const {
  const std::optional<Border> &b =
      top ? m_Body.Paragraphs[para].Borders.Top : m_Body.Paragraphs[para].Borders.Bottom;
  return b ? b->Width + b->Space : 0;
}

void DOCXDocument::AddParagraph(Frags &to, uint32_t para, uint32_t from, uint32_t count,
                                float x, float y, bool top, bool bottom) {
  if (count == 0)
    return;
  const Paragraph &p = m_Body.Paragraphs[para];
  const Laid &laid = m_Laid[para];
  to.Items.push_back({para, from, count, x, y, Main, laid.For});

  // Inline drawings on these lines.
  for (size_t k = 0; k < p.Pictures.size() && k < laid.Pictures.size(); ++k) {
    const struct Picture &pic = p.Pictures[k];
    const PicturePlace &place = laid.Pictures[k];
    if (pic.Drawing < 0 || place.Line < static_cast<int>(from) ||
        place.Line >= static_cast<int>(from + count))
      continue;
    const Line &line = laid.Lines[static_cast<size_t>(place.Line)];
    const float px = x + laid.X + place.X;
    const float py = y + line.Top - laid.Lines[from].Top + line.Baseline - pic.Height;
    AddDrawing(to, m_Body.Floats[static_cast<size_t>(pic.Drawing)],
               {px, py, px + pic.Width, py + pic.Height}, Main);
  }

  if (p.Shading < 0 && !p.Borders.Any())
    return;
  const Line &last = laid.Lines[from + count - 1];
  float y0 = y, y1 = y + last.Top + last.Height - laid.Lines[from].Top;
  // In a box of several paragraphs, the space between them is inside it.
  if (!top)
    y0 -= p.Before;
  if (!bottom)
    y1 += p.After;
  const float x0 = x + p.Left + std::min(0.0f, p.FirstLine);
  const float x1 = x + laid.X + laid.Width;
  const auto &b = p.Borders;
  if (p.Shading >= 0) {
    const float l = b.Left ? b.Left->Space : 0, r = b.Right ? b.Right->Space : 0;
    const float t = top && b.Top ? b.Top->Space : 0, bt = bottom && b.Bottom ? b.Bottom->Space : 0;
    to.Fills.push_back({{x0 - l, y0 - t, x1 + r, y1 + bt}, static_cast<uint32_t>(p.Shading), Main});
  }
  const float yTop = top && b.Top ? y0 - b.Top->Space - b.Top->Width : y0;
  const float yBottom = bottom && b.Bottom ? y1 + b.Bottom->Space + b.Bottom->Width : y1;
  if (top && b.Top)
    to.Rules.push_back({x0 - (b.Left ? b.Left->Space : 0), y0 - b.Top->Space - b.Top->Width / 2,
                        x1 + (b.Right ? b.Right->Space : 0), y0 - b.Top->Space - b.Top->Width / 2,
                        *b.Top, Main});
  if (bottom && b.Bottom)
    to.Rules.push_back({x0 - (b.Left ? b.Left->Space : 0), y1 + b.Bottom->Space + b.Bottom->Width / 2,
                        x1 + (b.Right ? b.Right->Space : 0), y1 + b.Bottom->Space + b.Bottom->Width / 2,
                        *b.Bottom, Main});
  if (b.Left) {
    const float lx = x0 - b.Left->Space - b.Left->Width / 2;
    to.Rules.push_back({lx, yTop, lx, yBottom, *b.Left, Main});
  }
  if (b.Right) {
    const float rx = x1 + b.Right->Space + b.Right->Width / 2;
    to.Rules.push_back({rx, yTop, rx, yBottom, *b.Right, Main});
  }
}

// ---------------------------------------------------------------------------
// Stories without pages: a cell's, a header's, a note's, a text box's

DOCXDocument::Frags DOCXDocument::LayBlocks(const Blocks &blocks, float width, int depth) {
  Frags out;
  float y = 0, lastAfter = 0;
  int prev = -1; // The previous block's paragraph, if it was one
  for (size_t b = 0; b < blocks.size(); ++b) {
    const Block &block = blocks[b];
    if (block.Kind == BlockKind::Table) {
      if (depth > 8)
        continue;
      const LaidTable laid = LayTable(block.Index, width, depth + 1);
      for (size_t r = 0; r < laid.Rows.size(); ++r) {
        AddRow(out, block.Index, laid, r, 0, y, laid.Rows[r].Height, true, true);
        y += laid.Rows[r].Height;
      }
      prev = -1;
      lastAfter = 0;
      continue;
    }
    const uint32_t i = block.Index;
    const Paragraph &p = m_Body.Paragraphs[i];
    const Laid &laid = Lay(i, width);
    float before = p.Before;
    if (prev >= 0 && m_Body.Paragraphs[static_cast<size_t>(prev)].Style == p.Style) {
      if (p.Contextual)
        before = 0;
      if (m_Body.Paragraphs[static_cast<size_t>(prev)].Contextual) {
        y -= lastAfter;
        lastAfter = 0;
      }
    }
    const bool top = prev < 0 || !SameBorders(static_cast<uint32_t>(prev), i);
    const int nextPara = b + 1 < blocks.size() && blocks[b + 1].Kind == BlockKind::Paragraph
                             ? static_cast<int>(blocks[b + 1].Index)
                             : -1;
    const bool bottom = nextPara < 0 || !SameBorders(i, static_cast<uint32_t>(nextPara));
    if (top)
      y += BorderSpace(i, true);
    y += before;
    AddParagraph(out, i, 0, static_cast<uint32_t>(laid.Lines.size()), 0, y, top, bottom);
    for (uint32_t f : p.Floats)
      out.Floats.push_back({f, y, 0});
    y += laid.Height();
    if (bottom)
      y += BorderSpace(i, false);
    y += p.After;
    lastAfter = p.After;
    prev = static_cast<int>(i);
  }
  out.Height = y;
  return out;
}

const DOCXDocument::Frags &DOCXDocument::StoryFrags(uint32_t story, float width) {
  const auto key = std::make_pair(story, static_cast<int>(std::lround(width * 10)));
  auto it = m_Stories.find(key);
  if (it != m_Stories.end())
    return it->second;
  Frags frags;
  if (story < m_Body.Stories.size())
    frags = LayBlocks(m_Body.Stories[story].Content, width, 1);
  return m_Stories[key] = std::move(frags);
}

// ---------------------------------------------------------------------------
// Tables

DOCXDocument::LaidTable DOCXDocument::LayTable(uint32_t index, float width, int depth) {
  const struct Table &t = m_Body.Tables[index];
  LaidTable laid;
  // Column edges, from the grid Word saved; columns it doesn't give a
  // width share what's left.
  uint32_t columns = static_cast<uint32_t>(t.Grid.size());
  for (const Row &row : t.Rows)
    for (const Cell &cell : row.Cells)
      columns = std::max(columns, cell.Column + cell.Span);
  std::vector<float> grid = t.Grid;
  grid.resize(columns, 0);
  float known = 0;
  uint32_t unknown = 0;
  for (float g : grid) {
    known += g;
    unknown += g <= 0 ? 1 : 0;
  }
  if (unknown > 0) {
    const float share = std::max((width - known) / static_cast<float>(unknown), 24.0f);
    for (float &g : grid)
      if (g <= 0)
        g = share;
  }
  std::vector<float> edges(columns + 1, 0);
  for (uint32_t c = 0; c < columns; ++c)
    edges[c + 1] = edges[c] + grid[c];
  laid.Width = edges[columns];

  laid.X = t.Indent;
  // Before Word 2013, a table's text lined up with the margin and its
  // borders stood out into it.
  if (m_Body.Compatibility < 15 && !t.Rows.empty() && !t.Rows[0].Cells.empty())
    laid.X -= t.Rows[0].Cells[0].MarginLeft;
  if (t.Alignment == Align::Center)
    laid.X = (width - laid.Width) / 2;
  else if (t.Alignment == Align::End)
    laid.X = width - laid.Width;

  std::vector<std::vector<float>> needs(t.Rows.size()); // Merged cells' heights
  for (size_t r = 0; r < t.Rows.size(); ++r) {
    const Row &row = t.Rows[r];
    LaidRow lr;
    float height = 0;
    for (uint32_t c = 0; c < row.Cells.size(); ++c) {
      const Cell &cell = row.Cells[c];
      LaidCell lc;
      lc.Cell = c;
      const uint32_t end = std::min(cell.Column + cell.Span, columns);
      lc.X = edges[std::min(cell.Column, columns)];
      lc.Width = edges[end] - lc.X;
      if (cell.Vertical == Cell::Merge::Continue) {
        lc.Rows = 0;
      } else {
        const float inner = std::max(lc.Width - cell.MarginLeft - cell.MarginRight, 1.0f);
        lc.Content = LayBlocks(cell.Content, inner, depth);
        if (cell.Vertical == Cell::Merge::Start)
          for (size_t below = r + 1; below < t.Rows.size(); ++below) {
            bool merged = false;
            for (const Cell &other : t.Rows[below].Cells)
              if (other.Column == cell.Column && other.Vertical == Cell::Merge::Continue)
                merged = true;
            if (!merged)
              break;
            ++lc.Rows;
          }
        const float need = lc.Content.Height + cell.MarginTop + cell.MarginBottom;
        if (lc.Rows == 1)
          height = std::max(height, need);
        else
          needs[r + lc.Rows - 1].push_back(need);
      }
      lr.Cells.push_back(std::move(lc));
    }
    if (row.Exact && row.Height > 0)
      height = row.Height;
    else
      height = std::max({height, row.Height, 1.0f});
    lr.Height = height;
    laid.Rows.push_back(std::move(lr));
  }
  // A merged cell taller than its rows makes the last of them taller.
  for (size_t r = 0; r < laid.Rows.size(); ++r)
    for (size_t c = 0; c < laid.Rows[r].Cells.size(); ++c) {
      const LaidCell &lc = laid.Rows[r].Cells[c];
      if (lc.Rows <= 1)
        continue;
      const Cell &cell = t.Rows[r].Cells[lc.Cell];
      float total = 0;
      for (uint32_t k = 0; k < lc.Rows; ++k)
        total += laid.Rows[r + k].Height;
      const float need = lc.Content.Height + cell.MarginTop + cell.MarginBottom;
      if (need > total)
        laid.Rows[r + lc.Rows - 1].Height += need - total;
    }
  return laid;
}

void DOCXDocument::AddRow(Frags &to, uint32_t table, const LaidTable &laid, size_t r, float x,
                          float y, float h, bool firstPiece, bool lastPiece) {
  const struct Table &t = m_Body.Tables[table];
  const Row &row = t.Rows[r];
  const LaidRow &lr = laid.Rows[r];
  // Whether the cell at a column carries on into the next row.
  auto mergedBelow = [&](uint32_t column) {
    if (r + 1 >= t.Rows.size())
      return false;
    for (const Cell &other : t.Rows[r + 1].Cells)
      if (other.Column == column)
        return other.Vertical == Cell::Merge::Continue;
    return false;
  };
  for (const LaidCell &lc : lr.Cells) {
    const Cell &cell = row.Cells[lc.Cell];
    const float cx = x + laid.X + lc.X, w = lc.Width;
    if (cell.Shading >= 0)
      to.Fills.push_back({{cx, y, cx + w, y + h}, static_cast<uint32_t>(cell.Shading), Main});
    if (lc.Rows >= 1) {
      float dy = 0;
      if (firstPiece && lastPiece) {
        // A merged cell's text is placed in all its rows.
        float height = h;
        for (uint32_t k = 1; k < lc.Rows && r + k < laid.Rows.size(); ++k)
          height += laid.Rows[r + k].Height;
        const float free = height - cell.MarginTop - cell.MarginBottom - lc.Content.Height;
        if (free > 0)
          dy = cell.Valign == VAlign::Center ? free / 2 : cell.Valign == VAlign::Bottom ? free : 0;
      }
      to.Add(lc.Content, cx + cell.MarginLeft, y + (firstPiece ? cell.MarginTop : 0) + dy);
    }
    const bool above = cell.Vertical == Cell::Merge::Continue;
    const bool below = mergedBelow(cell.Column);
    if (cell.Top.Shown() && !(above && firstPiece))
      to.Rules.push_back({cx, y, cx + w, y, cell.Top, Main});
    if (cell.Bottom.Shown() && !(below && lastPiece))
      to.Rules.push_back({cx, y + h, cx + w, y + h, cell.Bottom, Main});
    if (cell.Left.Shown())
      to.Rules.push_back({cx, y, cx, y + h, cell.Left, Main});
    if (cell.Right.Shown())
      to.Rules.push_back({cx + w, y, cx + w, y + h, cell.Right, Main});
  }
}

void DOCXDocument::Split(const Frags &all, float cut, Frags &head, Frags &tail) const {
  head = Frags();
  tail = Frags();
  for (const Placed &item : all.Items) {
    const std::vector<Line> &lines = m_Laid[item.Para].Lines;
    const float base = lines[item.First].Top;
    uint32_t k = 0;
    while (k < item.Count) {
      const Line &l = lines[item.First + k];
      if (item.Y + l.Top - base + l.Height > cut + 0.01f)
        break;
      ++k;
    }
    if (k > 0) {
      Placed h = item;
      h.Count = k;
      head.Items.push_back(h);
    }
    if (k < item.Count) {
      Placed t = item;
      t.First = item.First + k;
      t.Count = item.Count - k;
      t.Y = item.Y + lines[t.First].Top - base;
      tail.Items.push_back(t);
    }
  }
  for (const Fill &f : all.Fills)
    (f.Area.Y0 < cut ? head : tail).Fills.push_back(f);
  for (const Rule &r : all.Rules)
    (std::min(r.Y0, r.Y1) < cut ? head : tail).Rules.push_back(r);
  for (const Drawn &d : all.Drawings)
    (d.Box.Y0 < cut ? head : tail).Drawings.push_back(d);
  for (const Anchored &a : all.Floats)
    (a.ParaY < cut ? head : tail).Floats.push_back(a);
  // What's left starts at the top.
  float shift = 1e9f;
  for (const Placed &p : tail.Items)
    shift = std::min(shift, p.Y);
  for (const Fill &f : tail.Fills)
    shift = std::min(shift, f.Area.Y0);
  for (const Rule &r : tail.Rules)
    shift = std::min(shift, std::min(r.Y0, r.Y1));
  if (shift > 1e8f)
    shift = cut;
  Frags moved;
  moved.Add(tail, 0, -shift);
  moved.Height = std::max(0.0f, all.Height - shift);
  tail = std::move(moved);
  head.Height = cut;
}

// ---------------------------------------------------------------------------
// Drawings

void DOCXDocument::PlaceFloat(Frags &to, uint32_t index, const Page &page, float paraY,
                              float columnX) {
  const Float &f = m_Body.Floats[index];
  const Section &s = m_Body.Sections[page.Section];
  float refX = 0, refW = s.Width;
  switch (f.RelH) {
  case HRelative::Page:
    break;
  case HRelative::Margin:
    refX = s.Left;
    refW = s.Width - s.Left - s.Right;
    break;
  case HRelative::Column:
  case HRelative::Character:
    refX = columnX;
    refW = s.Width - s.Right - columnX;
    break;
  case HRelative::LeftMargin:
    refW = s.Left;
    break;
  case HRelative::RightMargin:
    refX = s.Width - s.Right;
    refW = s.Right;
    break;
  }
  float refY = 0, refH = s.Height;
  switch (f.RelV) {
  case VRelative::Page:
    break;
  case VRelative::Margin:
    refY = s.Top;
    refH = s.Height - s.Top - s.Bottom;
    break;
  case VRelative::Paragraph:
  case VRelative::Line:
    refY = paraY;
    refH = 0;
    break;
  case VRelative::TopMargin:
    refH = s.Top;
    break;
  case VRelative::BottomMargin:
    refY = s.Height - s.Bottom;
    refH = s.Bottom;
    break;
  }
  const float x = f.AlignH < 0   ? refX + f.X
                  : f.AlignH == 0 ? refX
                  : f.AlignH == 1 ? refX + (refW - f.Width) / 2
                                  : refX + refW - f.Width;
  const float y = f.AlignV < 0   ? refY + f.Y
                  : f.AlignV == 0 ? refY
                  : f.AlignV == 1 ? refY + (refH - f.Height) / 2
                                  : refY + refH - f.Height;
  AddDrawing(to, f, {x, y, x + f.Width, y + f.Height}, f.Behind ? Behind : Front);
}

void DOCXDocument::AddDrawing(Frags &to, const Float &f, DocumentCore::Rect box, uint8_t layer) {
  to.Drawings.push_back({&f, box, layer});
  // Text in it, and in the shapes of a group, on top of it.
  std::vector<std::pair<const Float *, DocumentCore::Rect>> todo{{&f, box}};
  for (size_t i = 0; i < todo.size(); ++i) {
    const Float &g = *todo[i].first;
    const DocumentCore::Rect b = todo[i].second;
    for (const Float &child : g.Children)
      todo.push_back({&child,
                      {b.X0 + child.X, b.Y0 + child.Y, b.X0 + child.X + child.Width,
                       b.Y0 + child.Y + child.Height}});
    if (g.Story < 0)
      continue;
    const float inner = std::max(b.Width() - g.InsetLeft - g.InsetRight, 1.0f);
    const Frags &text = StoryFrags(static_cast<uint32_t>(g.Story), inner);
    const float free = b.Height() - g.InsetTop - g.InsetBottom - text.Height;
    const float dy = free <= 0                         ? 0
                     : g.TextAnchor == VAlign::Center ? free / 2
                     : g.TextAnchor == VAlign::Bottom ? free
                                                      : 0;
    to.Add(text, b.X0 + g.InsetLeft, b.Y0 + g.InsetTop + dy, layer);
  }
}

} // namespace DOCX
