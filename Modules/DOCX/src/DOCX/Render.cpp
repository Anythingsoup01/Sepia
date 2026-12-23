// Drawing a page: what's behind the text, the text with its tables and
// borders, then what's in front, each in that order.
#include "DOCX/DOCXDocument.h"
#include "DOCX/Units.h"

#include "stb_image.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace DOCX {

// Pictures kept decoded for drawing, and no more than this many bytes of
// them beside the newest.
static constexpr size_t KeepPictures = 8;
static constexpr size_t KeepPictureBytes = 32u * 1024 * 1024;

static void SetColour(cairo_t *cr, uint32_t c) {
  cairo_set_source_rgb(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                       (c & 0xFF) / 255.0);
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
  for (uint8_t layer = Behind; layer <= Front; ++layer)
    DrawLayer(cr, page, layer);
  if (m_ShowBreaks)
    DrawBreaks(cr, page);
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

void DOCXDocument::DrawLayer(cairo_t *cr, const Page &page, uint8_t layer) {
  const Frags &c = page.Content;
  auto fills = [&]() {
    for (const Fill &f : c.Fills)
      if (f.Layer == layer) {
        // On whole pixels, so fills next to each other meet without a seam.
        double x0 = f.Area.X0, y0 = f.Area.Y0, x1 = f.Area.X1, y1 = f.Area.Y1;
        cairo_user_to_device(cr, &x0, &y0);
        cairo_user_to_device(cr, &x1, &y1);
        cairo_save(cr);
        cairo_identity_matrix(cr);
        SetColour(cr, f.Colour);
        cairo_rectangle(cr, std::round(x0), std::round(y0), std::round(x1) - std::round(x0),
                        std::round(y1) - std::round(y0));
        cairo_fill(cr);
        cairo_restore(cr);
      }
  };
  auto drawings = [&]() {
    for (const Drawn &d : c.Drawings)
      if (d.Layer == layer)
        DrawFloat(cr, *d.Drawing, d.Box);
  };
  // Cells' shading under drawings in the text; a drawing's own fill under
  // the text in it.
  if (layer == Main) {
    fills();
    drawings();
  } else {
    drawings();
    fills();
  }
  for (const Placed &item : c.Items)
    if (item.Layer == layer)
      DrawItem(cr, page, item);
  for (const Rule &r : c.Rules)
    if (r.Layer == layer)
      DrawRule(cr, r);
}

bool DOCXDocument::WithFields(uint32_t para, const Page &page, Paragraph &out) const {
  const Paragraph &p = m_Body.Paragraphs[para];
  if (p.Fields.empty())
    return false;
  std::vector<PageField> fields = p.Fields;
  std::sort(fields.begin(), fields.end(),
            [](const PageField &a, const PageField &b) { return a.Start < b.Start; });
  const Section &s = m_Body.Sections[page.Section];
  std::vector<std::string> values;
  for (const PageField &f : fields) {
    if (f.Kind == FieldKind::Page) {
      values.push_back(FormatNumber(page.Number, s.PageFormat));
    } else if (f.Kind == FieldKind::NumPages) {
      values.push_back(std::to_string(m_TotalPages));
    } else {
      int count = 0;
      for (const Page &other : m_Pages)
        count += other.SectionFirst == page.SectionFirst ? 1 : 0;
      values.push_back(std::to_string(count));
    }
  }
  // Offsets after a field move by how much longer its text got.
  auto map = [&](uint32_t o, bool end) -> uint32_t {
    long delta = 0;
    for (size_t i = 0; i < fields.size(); ++i) {
      const long d = static_cast<long>(values[i].size()) -
                     static_cast<long>(fields[i].End - fields[i].Start);
      if (o >= fields[i].End)
        delta += d;
      else if (o > fields[i].Start)
        return static_cast<uint32_t>(fields[i].Start + delta +
                                     (end ? static_cast<long>(values[i].size()) : 0));
      else
        break;
    }
    return static_cast<uint32_t>(static_cast<long>(o) + delta);
  };
  out = p;
  out.Text.clear();
  uint32_t at = 0;
  for (size_t i = 0; i < fields.size(); ++i) {
    if (fields[i].Start < at)
      continue;
    out.Text += p.Text.substr(at, fields[i].Start - at) + values[i];
    at = fields[i].End;
  }
  out.Text += p.Text.substr(std::min<size_t>(at, p.Text.size()));
  for (Span &sp : out.Spans) {
    sp.Start = map(sp.Start, false);
    sp.End = map(sp.End, true);
  }
  for (struct Picture &pic : out.Pictures)
    pic.At = map(pic.At, false);
  for (Link &l : out.Links) {
    l.Start = map(l.Start, false);
    l.End = map(l.End, true);
  }
  for (NoteRef &n : out.Notes)
    n.At = map(n.At, false);
  out.Lead = map(out.Lead, false);
  out.Fields.clear();
  return true;
}

// Where the text breaks to a new page or section: under the paragraph (or
// the piece of one) before it, a dashed line across the text saying so.
void DOCXDocument::DrawBreaks(cairo_t *cr, const Page &page) {
  // What follows each of the body's paragraphs, in order.
  std::vector<const char *> after(m_Body.Paragraphs.size(), nullptr);
  int64_t previous = -1;
  auto follows = [&](uint32_t section, bool pageBreak, bool continued) {
    if (previous < 0)
      return;
    const Paragraph &p = m_Body.Paragraphs[static_cast<size_t>(previous)];
    if (section != p.Section && section < m_Body.Sections.size()) {
      switch (m_Body.Sections[section].Begin) {
      case Section::Start::Continuous: after[previous] = "Section Break (Continuous)"; break;
      case Section::Start::OddPage: after[previous] = "Section Break (Odd Page)"; break;
      case Section::Start::EvenPage: after[previous] = "Section Break (Even Page)"; break;
      default: after[previous] = "Section Break (Next Page)"; break;
      }
    } else if (pageBreak && continued) {
      after[previous] = "Page Break";
    }
  };
  for (const Block &b : m_Body.Main) {
    if (b.Kind == BlockKind::Paragraph) {
      const Paragraph &p = m_Body.Paragraphs[b.Index];
      follows(p.Section, p.PageBreakBefore, p.Continued);
      previous = b.Index;
    } else {
      follows(m_Body.Tables[b.Index].Section, false, false);
      previous = -1;
    }
  }
  const Section &s = m_Body.Sections[page.Section];
  for (const Placed &item : page.Content.Items) {
    if (item.Para >= after.size() || !after[item.Para])
      continue;
    const Laid &laid = LaidFor(item);
    if (item.Count == 0 || item.First + item.Count != laid.Lines.size())
      continue;
    const int last = static_cast<int>(item.First + item.Count) - 1;
    const float y = LineTop(item, laid, last) + laid.Lines[static_cast<size_t>(last)].Height + 3.0f;
    const float x0 = s.Left, x1 = s.Width - s.Right;
    cairo_save(cr);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 7.0);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, after[item.Para], &ext);
    const double mid = (x0 + x1) / 2.0, gap = ext.x_advance / 2.0 + 4.0;
    cairo_set_source_rgb(cr, 0.35, 0.45, 0.65);
    cairo_set_line_width(cr, 0.6);
    const double dash[] = {2.0, 2.0};
    cairo_set_dash(cr, dash, 2, 0);
    cairo_move_to(cr, x0, y);
    cairo_line_to(cr, mid - gap, y);
    cairo_move_to(cr, mid + gap, y);
    cairo_line_to(cr, x1, y);
    cairo_stroke(cr);
    cairo_move_to(cr, mid - ext.x_advance / 2.0, y + ext.height / 2.0);
    cairo_show_text(cr, after[item.Para]);
    cairo_restore(cr);
  }
}

void DOCXDocument::DrawItem(cairo_t *cr, const Page &page, const Placed &item) {
  const Paragraph *p = &m_Body.Paragraphs[item.Para];
  const Laid *laid = &LaidFor(item);
  uint32_t first = item.First, count = item.Count;
  // Page numbers: the paragraph laid out again with them in.
  Paragraph filled;
  Laid filledLaid;
  PangoLayout *own = nullptr;
  PangoLayout *layout = nullptr;
  if (WithFields(item.Para, page, filled)) {
    filledLaid = LayParagraph(filled, item.Width);
    own = MakeLayout(filled, filledLaid);
    p = &filled;
    laid = &filledLaid;
    layout = own;
    first = 0;
    count = static_cast<uint32_t>(filledLaid.Lines.size());
  } else {
    layout = LayoutOf(item.Para);
  }
  const float base = laid->Lines[first].Top;
  auto lineTop = [&](int line) {
    return item.Y + laid->Lines[static_cast<size_t>(line)].Top - base;
  };

  for (uint32_t l = first; l < first + count && l < laid->Lines.size(); ++l) {
    const Line &line = laid->Lines[l];
    PangoLayoutLine *pl = pango_layout_get_line_readonly(layout, static_cast<int>(l));
    if (!pl)
      continue;
    const float top = lineTop(static_cast<int>(l));
    cairo_save(cr);
    // Exact line spacing cuts off what doesn't fit, as Word does.
    if (p->Rule == LineRule::Exact) {
      cairo_rectangle(cr, item.X - 1000, top, 4000, line.Height);
      cairo_clip(cr);
    }
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_move_to(cr, item.X + laid->X + line.X, top + line.Baseline);
    pango_cairo_show_layout_line(cr, pl);
    cairo_restore(cr);
  }
  // Lines with tracked changes have a bar in the left margin; a comment
  // has a mark in the right one, beside the line it starts on.
  if (!p->Changes.empty() || !p->Comments.empty()) {
    const Section &section = m_Body.Sections[std::min<size_t>(page.Section, m_Body.Sections.size() - 1)];
    for (uint32_t l = first; l < first + count && l < laid->Lines.size(); ++l) {
      PangoLayoutLine *pl = pango_layout_get_line_readonly(layout, static_cast<int>(l));
      if (!pl)
        continue;
      const uint32_t a = static_cast<uint32_t>(pl->start_index);
      const uint32_t b = a + static_cast<uint32_t>(pl->length);
      const bool last = l + 1 == laid->Lines.size();
      const Line &line = laid->Lines[l];
      const float top = lineTop(static_cast<int>(l));
      bool changed = false;
      for (const Revision &r : p->Changes)
        changed = changed || (r.Start < b && r.End > a) || (r.Start == r.End && r.Start >= a && (r.Start < b || last));
      if (changed) {
        cairo_set_source_rgb(cr, 0.35, 0.35, 0.35);
        cairo_set_line_width(cr, 0.75);
        const float x = std::max(4.0f, section.Left - 10.0f);
        cairo_move_to(cr, x, top);
        cairo_line_to(cr, x, top + line.Height);
        cairo_stroke(cr);
      }
      for (const CommentRange &c : p->Comments) {
        if (c.Comment >= m_Body.Comments.size())
          continue;
        const Comment &comment = m_Body.Comments[c.Comment];
        if (comment.FromPara != item.Para || c.Start != comment.FromOffset ||
            !(c.Start >= a && (c.Start < b || last)))
          continue;
        const auto it = std::find(m_Body.Authors.begin(), m_Body.Authors.end(), comment.Author);
        SetColour(cr, AuthorColour(static_cast<uint32_t>(it - m_Body.Authors.begin())));
        // A speech bubble.
        const float x = section.Width - section.Right + 8.0f, y = top + 1.0f;
        const float w = 11.0f, h = 8.0f, r = 2.0f;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
        cairo_line_to(cr, x + 5.0f, y + h);
        cairo_line_to(cr, x + 2.0f, y + h + 3.0f);
        cairo_line_to(cr, x + 2.5f, y + h);
        cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
        cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
        cairo_close_path(cr);
        cairo_fill(cr);
      }
    }
  }
  for (size_t k = 0; k < p->Pictures.size() && k < laid->Pictures.size(); ++k) {
    const struct Picture &pic = p->Pictures[k];
    const PicturePlace &place = laid->Pictures[k];
    if (pic.Drawing >= 0 || place.Line < static_cast<int>(first) ||
        place.Line >= static_cast<int>(first + count))
      continue;
    const Line &line = laid->Lines[static_cast<size_t>(place.Line)];
    const float x = item.X + laid->X + place.X;
    const float y = lineTop(place.Line) + line.Baseline - pic.Height;
    DrawPicture(cr, pic.Part, {x, y, x + pic.Width, y + pic.Height}, pic.CropLeft, pic.CropTop,
                pic.CropRight, pic.CropBottom, pic.Label);
  }
  for (const Leader &leader : laid->Leaders) {
    if (leader.Line < static_cast<int>(first) || leader.Line >= static_cast<int>(first + count))
      continue;
    const Line &line = laid->Lines[static_cast<size_t>(leader.Line)];
    const float baseline = lineTop(leader.Line) + line.Baseline;
    SetColour(cr, leader.Colour);
    const float x0 = item.X + laid->X + leader.X0 + 1, x1 = item.X + laid->X + leader.X1 - 1;
    if (leader.Kind == '.') {
      // Dots on a grid, so leaders on lines above each other line up.
      const float step = leader.Size * 0.3f;
      const float r = leader.Size * 0.05f;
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
  if (own)
    g_object_unref(own);
}

void DOCXDocument::DrawRule(cairo_t *cr, const Rule &r) {
  if (!r.Look.Shown())
    return;
  // Drawn in pixels, at least one wide and on whole pixels, the way a
  // PDF viewer draws thin lines: a hairline stays sharp at every zoom.
  double x0 = r.X0, y0 = r.Y0, x1 = r.X1, y1 = r.Y1, scale = 1, unused = 0;
  cairo_user_to_device(cr, &x0, &y0);
  cairo_user_to_device(cr, &x1, &y1);
  cairo_user_to_device_distance(cr, &scale, &unused);
  cairo_save(cr);
  cairo_identity_matrix(cr);
  SetColour(cr, r.Look.Colour);
  const bool dbl = r.Look.Style == BorderStyle::Double;
  const double w = std::max(1.0, std::round((dbl ? r.Look.Width / 3 : r.Look.Width) * scale));
  cairo_set_line_width(cr, w);
  if (r.Look.Style == BorderStyle::Dotted) {
    const double dash[] = {w, w * 2};
    cairo_set_dash(cr, dash, 2, 0);
  } else if (r.Look.Style == BorderStyle::Dashed) {
    const double dash[] = {w * 4, w * 2};
    cairo_set_dash(cr, dash, 2, 0);
  }
  const bool across = std::fabs(y1 - y0) < 0.01, down = std::fabs(x1 - x0) < 0.01;
  // A line's middle, so that its edges are on pixel edges.
  auto snap = [&](double v) { return std::fmod(w, 2.0) == 1.0 ? std::floor(v) + 0.5 : std::round(v); };
  if (across)
    y0 = y1 = snap(y0);
  if (down)
    x0 = x1 = snap(x0);
  auto line = [&](double dx, double dy) {
    cairo_move_to(cr, x0 + dx, y0 + dy);
    cairo_line_to(cr, x1 + dx, y1 + dy);
    cairo_stroke(cr);
  };
  if (dbl) {
    // Two thin lines with a gap as wide as one between them.
    const double o = w;
    line(across ? 0 : -o, across ? -o : 0);
    line(across ? 0 : o, across ? o : 0);
  } else {
    line(0, 0);
  }
  cairo_restore(cr);
}

void DOCXDocument::DrawFloat(cairo_t *cr, const Float &f, DocumentCore::Rect box) {
  cairo_save(cr);
  const double cx = (box.X0 + box.X1) / 2, cy = (box.Y0 + box.Y1) / 2;
  if (f.Rotation != 0 || f.FlipH || f.FlipV) {
    cairo_translate(cr, cx, cy);
    cairo_rotate(cr, f.Rotation * M_PI / 180.0);
    cairo_scale(cr, f.FlipH ? -1 : 1, f.FlipV ? -1 : 1);
    cairo_translate(cr, -cx, -cy);
  }
  const double x = box.X0, y = box.Y0, w = box.Width(), h = box.Height();
  switch (f.Kind) {
  case FloatKind::Picture:
    DrawPicture(cr, f.Part, box, f.CropLeft, f.CropTop, f.CropRight, f.CropBottom, f.Label);
    break;
  case FloatKind::Box:
    if (f.Chart >= 0 && static_cast<size_t>(f.Chart) < m_Body.Charts.size())
      DrawChart(cr, m_Context, m_Body.Charts[static_cast<size_t>(f.Chart)], box.X0, box.Y0,
                box.Width(), box.Height());
    else
      DrawBox(cr, box.X0, box.Y0, box.Width(), box.Height(), f.Label);
    break;
  case FloatKind::Group:
    for (const Float &child : f.Children)
      DrawFloat(cr, child,
                {box.X0 + child.X, box.Y0 + child.Y, box.X0 + child.X + child.Width,
                 box.Y0 + child.Y + child.Height});
    break;
  case FloatKind::Shape: {
    cairo_new_path(cr);
    switch (f.Shape) {
    case Geometry::Ellipse:
      if (w > 0 && h > 0) {
        cairo_save(cr);
        cairo_translate(cr, x + w / 2, y + h / 2);
        cairo_scale(cr, w / 2, h / 2);
        cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
        cairo_restore(cr);
      }
      break;
    case Geometry::RoundRect: {
      const double r = std::min(w, h) * 0.1667;
      cairo_new_sub_path(cr);
      cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
      cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
      cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
      cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
      cairo_close_path(cr);
      break;
    }
    case Geometry::Line:
      cairo_move_to(cr, x, y);
      cairo_line_to(cr, x + w, y + h);
      break;
    case Geometry::Triangle:
      cairo_move_to(cr, x + w / 2, y);
      cairo_line_to(cr, x + w, y + h);
      cairo_line_to(cr, x, y + h);
      cairo_close_path(cr);
      break;
    case Geometry::Diamond:
      cairo_move_to(cr, x + w / 2, y);
      cairo_line_to(cr, x + w, y + h / 2);
      cairo_line_to(cr, x + w / 2, y + h);
      cairo_line_to(cr, x, y + h / 2);
      cairo_close_path(cr);
      break;
    case Geometry::RightArrow:
    case Geometry::LeftArrow:
    case Geometry::UpArrow:
    case Geometry::DownArrow: {
      // An arrow with Office's usual proportions: a shaft half as wide as
      // the arrow, a head as long as half its shorter side.
      const bool across = f.Shape == Geometry::RightArrow || f.Shape == Geometry::LeftArrow;
      const double len = across ? w : h, wide = across ? h : w;
      const double head = std::min(w, h) / 2, shaft = wide / 4;
      const double pts[7][2] = {{0, wide / 2 - shaft}, {len - head, wide / 2 - shaft},
                                {len - head, 0},       {len, wide / 2},
                                {len - head, wide},    {len - head, wide / 2 + shaft},
                                {0, wide / 2 + shaft}};
      for (int i = 0; i < 7; ++i) {
        const double u = pts[i][0], v = pts[i][1];
        double px = 0, py = 0;
        switch (f.Shape) {
        case Geometry::RightArrow: px = x + u; py = y + v; break;
        case Geometry::LeftArrow: px = x + w - u; py = y + v; break;
        case Geometry::DownArrow: px = x + v; py = y + u; break;
        default: px = x + v; py = y + h - u; break;
        }
        if (i == 0)
          cairo_move_to(cr, px, py);
        else
          cairo_line_to(cr, px, py);
      }
      cairo_close_path(cr);
      break;
    }
    case Geometry::Rect:
      cairo_rectangle(cr, x, y, w, h);
      break;
    }
    if (f.Fill >= 0 && f.Shape != Geometry::Line) {
      SetColour(cr, static_cast<uint32_t>(f.Fill));
      cairo_fill_preserve(cr);
    }
    if (f.Line >= 0) {
      SetColour(cr, static_cast<uint32_t>(f.Line));
      // At least a pixel wide, as rules are.
      double px = 1, unused = 0;
      cairo_device_to_user_distance(cr, &px, &unused);
      cairo_set_line_width(cr, std::max<double>(f.LineWidth, std::fabs(px)));
      cairo_stroke(cr);
    }
    cairo_new_path(cr);
    break;
  }
  }
  cairo_restore(cr);
}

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

void DOCXDocument::DrawPicture(cairo_t *cr, const std::string &part, DocumentCore::Rect box,
                               float cropLeft, float cropTop, float cropRight, float cropBottom,
                               const std::string &label) {
  cairo_surface_t *image = part.empty() ? nullptr : Picture(part);
  if (!image) {
    DrawBox(cr, box.X0, box.Y0, box.Width(), box.Height(), label.empty() ? "Picture" : label);
    return;
  }
  const double pw = cairo_image_surface_get_width(image);
  const double ph = cairo_image_surface_get_height(image);
  const double cw = pw * (1.0 - cropLeft - cropRight);
  const double ch = ph * (1.0 - cropTop - cropBottom);
  if (cw <= 0 || ch <= 0 || box.Width() <= 0 || box.Height() <= 0)
    return;
  cairo_save(cr);
  cairo_rectangle(cr, box.X0, box.Y0, box.Width(), box.Height());
  cairo_clip(cr);
  cairo_translate(cr, box.X0, box.Y0);
  cairo_scale(cr, box.Width() / cw, box.Height() / ch);
  cairo_set_source_surface(cr, image, -pw * cropLeft, -ph * cropTop);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_paint(cr);
  cairo_restore(cr);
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

} // namespace DOCX
