#include "EPUB/EPUBDocument.h"

#include "stb_image.h"

#include <cairo.h>
#include <librsvg/rsvg.h>
#include <nlohmann/json.hpp>
#include <pango/pangocairo.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <unordered_map>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sys/stat.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace EPUB {

using DocumentCore::Destination;
using DocumentCore::OpenError;
using DocumentCore::PageRect;
using DocumentCore::TextPosition;
using json = nlohmann::json;

// Pictures kept decoded for drawing.
static constexpr size_t KeepPictures = 4;
// And no more than this many bytes of them unpacked, beside the newest (a
// cover can be a dozen megabytes).
static constexpr size_t KeepPictureBytes = 16u * 1024 * 1024;
// Paragraphs kept laid out: a page's worth or two, and the one being edited.
static constexpr size_t KeepLayouts = 48;
// Distance between lines, as a multiple of the font's own line height.
static constexpr double LineSpacing = 1.15;
// Text and link colours.
static constexpr double Ink[3] = {0.10, 0.10, 0.11};
static constexpr uint16_t LinkInk[3] = {0x1C1C, 0x4F4F, 0x9C9C};
// How much text either side of an annotation is kept, to find it again.
static constexpr size_t ContextBytes = 32;
// A note's icon, in points, as the app draws it.
static constexpr float NoteIcon = 22.0f;

static float ToPoints(int units) { return static_cast<float>(units) / PANGO_SCALE; }

PangoContext *EPUBDocument::NewContext(PangoFontMap *fontMap) {
  PangoContext *context = pango_font_map_create_context(fontMap);
  // A point is a unit, at every zoom: text is laid out once, the same for
  // every size it's drawn at, so nothing may snap to whole pixels.
  pango_cairo_context_set_resolution(context, 72.0);
  cairo_font_options_t *options = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(context, options);
  cairo_font_options_destroy(options);
  pango_context_set_round_glyph_positions(context, FALSE);
  return context;
}

EPUBDocument::EPUBDocument() {
  m_FontMap = pango_cairo_font_map_new();
  m_Context = NewContext(m_FontMap);
  m_Metrics.ContentWidth = m_PageWidth - 2 * m_Margin;
}

EPUBDocument::~EPUBDocument() {
  ForgetAllLayouts();
  for (Kept &kept : m_Pictures) {
    if (kept.Surface)
      cairo_surface_destroy(kept.Surface);
    if (kept.Svg)
      g_object_unref(kept.Svg);
  }
  g_object_unref(m_Context);
  g_object_unref(m_FontMap);
}

static bool ReadWhole(const std::filesystem::path &path, std::string &out) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in)
    return false;
  const std::streamoff size = in.tellg();
  if (size < 0)
    return false;
  out.resize(static_cast<size_t>(size));
  in.seekg(0);
  in.read(out.data(), size);
  return static_cast<bool>(in);
}

std::unique_ptr<EPUBDocument>
EPUBDocument::Open(const std::filesystem::path &path,
                   const std::filesystem::path &dataFolder, OpenError &error,
                   std::string &message) {
  std::unique_ptr<EPUBDocument> doc(new EPUBDocument());
  if (!doc->Load(path, dataFolder, error, message))
    return nullptr;
  return doc;
}

bool EPUBDocument::Load(const std::filesystem::path &path,
                        const std::filesystem::path &dataFolder, OpenError &error,
                        std::string &message) {
  if (!m_Book.Open(path, error, message))
    return false;
  m_DataFolder = dataFolder;
  m_Key = m_Book.Key();
  if (!ReadChapters(message))
    return false;
  Paginate();
#ifdef __GLIBC__
  // Reading and laying out the book freed a lot more than it kept: give it
  // back.
  malloc_trim(0);
#endif
  return true;
}

bool EPUBDocument::ReadChapters(std::string &message) {
  (void)message;
  m_Chapters.clear();
  for (const SpineItem &item : m_Book.Spine())
    m_Chapters.push_back(ReadChapter(m_Book, item, m_Metrics));
  return true;
}

DocumentCore::PageSize EPUBDocument::GetPageSize(uint32_t index) const {
  if (index >= GetPageCount())
    return {};
  return {m_PageWidth, m_PageHeight};
}

const EPUBDocument::Page &EPUBDocument::PageAt(uint32_t index) const {
  if (index >= m_PageIndex.size() || m_PageIndex[index].first >= m_Laid.size())
    return m_Empty;
  const auto [chapter, page] = m_PageIndex[index];
  return m_Laid[chapter].Pages[page];
}

float EPUBDocument::LeftOf(const Block &block) const {
  return m_Margin + std::clamp(block.Left + std::min(block.Indent, 0.0f),
                               -m_Margin / 2, m_Metrics.ContentWidth / 2);
}

PangoLayout *EPUBDocument::MakeLayout(const Block &block, PangoContext *context) const {
  PangoLayout *layout = pango_layout_new(context ? context : m_Context);
  const float left = LeftOf(block) - m_Margin;
  const float right = std::clamp(block.Right, 0.0f, m_Metrics.ContentWidth / 2);
  const float width = std::max(m_Metrics.ContentWidth - left - right, 48.0f);
  pango_layout_set_width(layout, static_cast<int>(width * PANGO_SCALE));
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_line_spacing(layout, LineSpacing);

  PangoFontDescription *font = pango_font_description_from_string("Serif");
  pango_font_description_set_size(
      font, static_cast<int>(m_Metrics.TextSize * block.Scale * PANGO_SCALE));
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);

  switch (block.TextAlign) {
  case Align::Center:
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    break;
  case Align::End:
    pango_layout_set_alignment(layout, PANGO_ALIGN_RIGHT);
    break;
  case Align::Justify:
    pango_layout_set_justify(layout, TRUE);
    break;
  case Align::Start:
    break;
  }
  pango_layout_set_indent(layout, static_cast<int>(block.Indent * PANGO_SCALE));
  if (block.Tab > 0) {
    // "\tII.\tText": the marker ends a little before the text starts.
    const float gap = m_Metrics.TextSize * block.Scale * 0.5f;
    PangoTabArray *tabs = pango_tab_array_new_with_positions(
        2, FALSE, PANGO_TAB_RIGHT, static_cast<int>((block.Tab - gap) * PANGO_SCALE),
        PANGO_TAB_LEFT, static_cast<int>(block.Tab * PANGO_SCALE));
    pango_layout_set_tabs(layout, tabs);
    pango_tab_array_free(tabs);
  }

  pango_layout_set_text(layout, block.Text.data(), static_cast<int>(block.Text.size()));
  PangoAttrList *attrs = pango_attr_list_new();
  auto add = [&](PangoAttribute *a, const Span &s) {
    a->start_index = s.Start;
    a->end_index = s.End;
    pango_attr_list_insert(attrs, a);
  };
  for (const Span &s : block.Spans) {
    add(pango_attr_size_new(
            static_cast<int>(m_Metrics.TextSize * s.Scale * PANGO_SCALE)),
        s);
    if (s.Face != Family::Serif)
      add(pango_attr_family_new(s.Face == Family::Mono ? "Monospace" : "Sans"), s);
    if (s.Bold)
      add(pango_attr_weight_new(PANGO_WEIGHT_BOLD), s);
    if (s.Italic)
      add(pango_attr_style_new(PANGO_STYLE_ITALIC), s);
    if (s.Underline)
      add(pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), s);
    if (s.Strike)
      add(pango_attr_strikethrough_new(TRUE), s);
    if (s.SmallCaps)
      add(pango_attr_variant_new(PANGO_VARIANT_SMALL_CAPS), s);
    if (s.Shift)
      add(pango_attr_rise_new(static_cast<int>(s.Shift * m_Metrics.TextSize *
                                               (s.Shift > 0 ? 0.4f : 0.2f) *
                                               PANGO_SCALE)),
          s);
    if (s.Link)
      add(pango_attr_foreground_new(LinkInk[0], LinkInk[1], LinkInk[2]), s);
  }
  pango_layout_set_attributes(layout, attrs);
  pango_attr_list_unref(attrs);
  return layout;
}

std::vector<EPUBDocument::LineBox> EPUBDocument::Lines(PangoLayout *layout) {
  std::vector<LineBox> lines;
  PangoLayoutIter *iter = pango_layout_get_iter(layout);
  do {
    int y0 = 0, y1 = 0;
    pango_layout_iter_get_line_yrange(iter, &y0, &y1);
    lines.push_back({ToPoints(y0), ToPoints(y1)});
  } while (pango_layout_iter_next_line(iter));
  pango_layout_iter_free(iter);
  return lines;
}

PangoLayout *EPUBDocument::LayoutOf(uint32_t chapter, uint32_t block) {
  for (size_t i = 0; i < m_Layouts.size(); ++i)
    if (m_Layouts[i].Chapter == chapter && m_Layouts[i].Block == block) {
      if (i > 0)
        std::rotate(m_Layouts.begin(), m_Layouts.begin() + i,
                    m_Layouts.begin() + i + 1);
      return m_Layouts.front().Layout;
    }
  PangoLayout *layout = MakeLayout(m_Chapters[chapter].Blocks[block]);
  m_Layouts.insert(m_Layouts.begin(), {chapter, block, layout});
  if (m_Layouts.size() > KeepLayouts) {
    g_object_unref(m_Layouts.back().Layout);
    m_Layouts.pop_back();
  }
  return layout;
}

void EPUBDocument::ForgetLayouts(uint32_t chapter) {
  std::erase_if(m_Layouts, [&](const KeptLayout &kept) {
    if (kept.Chapter != chapter)
      return false;
    g_object_unref(kept.Layout);
    return true;
  });
}

void EPUBDocument::ForgetAllLayouts() {
  for (const KeptLayout &kept : m_Layouts)
    g_object_unref(kept.Layout);
  m_Layouts.clear();
}

EPUBDocument::BlockLines EPUBDocument::BreakLines(const Block &block,
                                                  PangoContext *context) const {
  BlockLines broken;
  broken.Key = LayoutKey(block);
  PangoLayout *layout = MakeLayout(block, context);
  broken.Lines = Lines(layout);
  for (const Anchor &a : block.Anchors) {
    int line = 0, x = 0;
    pango_layout_index_to_line_x(layout, std::min<int>(a.At, int(block.Text.size())),
                                 FALSE, &line, &x);
    broken.AnchorLines.push_back(line);
  }
  g_object_unref(layout);
  return broken;
}

void EPUBDocument::BreakAllLines() {
  // The work, a text block each, biggest chapters' first doesn't matter:
  // blocks are handed out one at a time.
  std::vector<std::pair<uint32_t, uint32_t>> work;
  size_t bytes = 0;
  for (uint32_t c = 0; c < m_Chapters.size(); ++c) {
    m_Laid[c].Blocks.resize(m_Chapters[c].Blocks.size());
    for (uint32_t b = 0; b < m_Chapters[c].Blocks.size(); ++b)
      if (m_Chapters[c].Blocks[b].Kind == BlockKind::Text) {
        work.push_back({c, b});
        bytes += m_Chapters[c].Blocks[b].Text.size();
      }
  }
  // Each thread costs a font map of its own (some milliseconds): a short
  // book isn't worth more than one or two.
  const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
  const unsigned threads =
      std::clamp<unsigned>(static_cast<unsigned>(bytes / 40000), 1u, std::min(cores, 8u));
  std::atomic<size_t> next{0};
  auto run = [&](PangoContext *context) {
    for (size_t i; (i = next.fetch_add(1)) < work.size();) {
      const auto [c, b] = work[i];
      m_Laid[c].Blocks[b] = BreakLines(m_Chapters[c].Blocks[b], context);
    }
  };
  std::vector<std::thread> pool;
  for (unsigned t = 1; t < threads; ++t)
    pool.emplace_back([&]() {
      // Pango's font maps aren't shared between threads.
      PangoFontMap *fontMap = pango_cairo_font_map_new();
      PangoContext *context = NewContext(fontMap);
      run(context);
      g_object_unref(context);
      g_object_unref(fontMap);
    });
  run(m_Context);
  for (std::thread &t : pool)
    t.join();
#ifdef __GLIBC__
  // What the threads' font maps used is free now, but kept by the allocator
  // for threads that are gone: give it back.
  if (!pool.empty())
    malloc_trim(0);
#endif
}

void EPUBDocument::Paginate() {
  ForgetAllLayouts();
  m_Laid.assign(m_Chapters.size(), {});
  BreakAllLines();
  for (uint32_t c = 0; c < m_Chapters.size(); ++c)
    LayChapter(c);
  Reindex();
}

uint64_t EPUBDocument::LayoutKey(const Block &block) const {
  // FNV-1a over everything MakeLayout uses, and the anchors' places.
  uint64_t h = 1469598103934665603ull;
  auto mix = [&h](const void *data, size_t size) {
    const unsigned char *p = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < size; ++i) {
      h ^= p[i];
      h *= 1099511628211ull;
    }
  };
  auto number = [&](auto v) { mix(&v, sizeof(v)); };
  mix(block.Text.data(), block.Text.size());
  number(block.Scale), number(block.TextAlign), number(block.Indent);
  number(block.Tab), number(block.Left), number(block.Right);
  number(m_Metrics.TextSize), number(m_Metrics.ContentWidth);
  for (const Span &s : block.Spans) {
    number(s.Start), number(s.End), number(s.Scale), number(s.Face);
    number(s.Bold), number(s.Italic), number(s.Underline), number(s.Strike);
    number(s.SmallCaps), number(s.Link), number(s.Shift);
  }
  for (const Anchor &a : block.Anchors)
    number(a.At);
  return h;
}

void EPUBDocument::LayChapter(uint32_t c) {
  ForgetLayouts(c);
  if (m_Laid.size() < m_Chapters.size())
    m_Laid.resize(m_Chapters.size());
  Laid &laid = m_Laid[c];
  // Lines broken before, by what they were broken from.
  std::unordered_map<uint64_t, BlockLines> before;
  for (BlockLines &kept : laid.Blocks)
    if (kept.Key)
      before.emplace(kept.Key, std::move(kept));
  laid = Laid();
  laid.Blocks.resize(m_Chapters[c].Blocks.size());
  const Chapter &chapter = m_Chapters[c];
  if (chapter.Blocks.empty())
    return;
  const float bottom = m_PageHeight - m_Bottom;
  const float contentHeight = bottom - m_Top;
  const float width = m_Metrics.ContentWidth;
  const float lineHeight = m_Metrics.TextSize * 1.4f;
  laid.Pages.emplace_back();
  float y = m_Top;
  // Nothing on the page yet but blank lines, which aren't shown at the top
  // of a page (as space isn't).
  bool top = true;
  auto newPage = [&]() {
    laid.Pages.emplace_back();
    y = m_Top;
    top = true;
  };
  auto here = [&]() { return static_cast<int32_t>(laid.Pages.size() - 1); };

  // A page with only a picture (a cover, a map): as big as the page lets
  // it be, in the middle.
  size_t pictures = 0, text = 0;
  for (const Block &b : chapter.Blocks)
    b.Kind == BlockKind::Image ? ++pictures : text += b.Text.size();
  const bool wholePage = pictures == 1 && text < 40;

  for (uint32_t b = 0; b < chapter.Blocks.size(); ++b) {
    const Block &block = chapter.Blocks[b];
    Page *page = &laid.Pages.back();
    if (block.BreakBefore && !top) {
      newPage();
      page = &laid.Pages.back();
    }
    float space = top ? 0.0f : std::max(block.SpaceBefore, 0.0f);
    auto anchorsAt = [&](float at) {
      for (const Anchor &a : block.Anchors)
        laid.Ids[a.Id] = {here(), at};
    };

    if (block.Kind == BlockKind::Image || block.Kind == BlockKind::Rule) {
      Placed item;
      item.Chapter = c, item.Block = b;
      const float left = LeftOf(block);
      const float avail =
          std::max(width - (left - m_Margin) - std::max(block.Right, 0.0f), 48.0f);
      if (block.Kind == BlockKind::Rule) {
        item.X = left, item.Width = avail, item.Height = 0.75f;
      } else {
        const float iw = static_cast<float>(std::max(block.ImageWidth, 1u));
        const float ih = static_cast<float>(std::max(block.ImageHeight, 1u));
        float w = block.Width < 0   ? avail * -block.Width
                  : block.Width > 0 ? block.Width
                                    : iw * 0.75f;
        if (wholePage)
          w = std::min(avail, contentHeight * iw / ih);
        w = std::min(w, avail);
        float h = w * ih / iw;
        if (h > contentHeight)
          h = contentHeight, w = h * iw / ih;
        item.Width = w, item.Height = h;
        item.X = block.TextAlign == Align::End      ? left + avail - w
                 : block.TextAlign == Align::Center ? left + (avail - w) / 2
                                                    : left;
        if (wholePage) {
          if (!top) {
            newPage();
            page = &laid.Pages.back();
          }
          space = (contentHeight - h) / 2;
        }
      }
      if (y + space + item.Height > bottom && !top) {
        newPage();
        page = &laid.Pages.back();
        space = 0;
      }
      item.Y = y + space;
      anchorsAt(item.Y);
      page->Items.push_back(item);
      y = item.Y + item.Height;
      top = false;
      continue;
    }

    BlockLines &broken = laid.Blocks[b];
    broken.Key = LayoutKey(block);
    if (auto it = before.find(broken.Key); it != before.end()) {
      broken.Lines = it->second.Lines;
      broken.AnchorLines = it->second.AnchorLines;
    } else {
      broken = BreakLines(block);
    }
    const std::vector<LineBox> &lines = broken.Lines;
    const uint32_t n = static_cast<uint32_t>(lines.size());
    // A blank line: nothing at the top of a page, and never the start of
    // one; at the bottom of a page, if it doesn't fit, it takes no room.
    if (block.Text.empty() && !lines.empty()) {
      Placed item;
      item.Chapter = c, item.Block = b;
      item.First = 0, item.Count = 1;
      item.Top = lines[0].Top, item.Bottom = lines[0].Bottom;
      item.X = LeftOf(block);
      const float height = lines[0].Bottom - lines[0].Top;
      const bool room = !top && y + space + height <= bottom + 0.01f;
      item.Y = top ? y : std::min(y + space, bottom);
      item.Height = room ? height : 0.0f;
      item.Bottom = item.Top + item.Height;
      anchorsAt(item.Y);
      page->Items.push_back(item);
      y = item.Y + item.Height;
      continue;
    }
    // A heading isn't left at the bottom of a page without some of what
    // it heads.
    if (block.KeepWithNext && !top &&
        y + space + (lines.back().Bottom - lines.front().Top) + 2 * lineHeight >
            bottom) {
      newPage();
      page = &laid.Pages.back();
      space = 0;
    }
    uint32_t i = 0;
    while (i < n) {
      page = &laid.Pages.back();
      const bool empty = top;
      if (empty)
        space = 0;
      const float avail = bottom - y - space;
      uint32_t k = i;
      while (k < n && lines[k].Bottom - lines[i].Top <= avail + 0.01f)
        ++k;
      uint32_t fit = k - i;
      if (fit == 0) {
        if (!empty) {
          newPage();
          continue;
        }
        fit = 1;
      }
      if (fit < n - i) {
        // Not one line of a paragraph alone at the bottom of a page, nor
        // one alone at the top of the next.
        if (fit == 1 && i == 0 && !empty && n > 1) {
          newPage();
          continue;
        }
        if (n - i - fit == 1 && fit > 2)
          --fit;
      }
      Placed item;
      item.Chapter = c, item.Block = b;
      item.First = i, item.Count = fit;
      item.Top = lines[i].Top, item.Bottom = lines[i + fit - 1].Bottom;
      item.X = LeftOf(block), item.Y = y + space;
      item.Height = item.Bottom - item.Top;
      page->Items.push_back(item);
      top = false;
      // Where its ids are, by the line each is on.
      for (size_t k = 0; k < block.Anchors.size(); ++k) {
        const Anchor &a = block.Anchors[k];
        const int line = broken.AnchorLines[k];
        if (line >= int(i) && line < int(i + fit))
          laid.Ids[a.Id] = {here(), item.Y + lines[line].Top - item.Top};
      }
      y = item.Y + item.Height;
      space = 0;
      i += fit;
      if (i < n)
        newPage();
    }
  }
  if (laid.Pages.back().Items.empty())
    laid.Pages.pop_back();
}

void EPUBDocument::Reindex() {
  m_PageIndex.clear();
  m_FirstPage.assign(m_Chapters.size(), 0);
  m_FirstBlock.assign(m_Chapters.size(), 0);
  uint32_t blocks = 0;
  for (uint32_t c = 0; c < m_Chapters.size(); ++c) {
    m_FirstPage[c] = static_cast<uint32_t>(m_PageIndex.size());
    m_FirstBlock[c] = blocks;
    blocks += static_cast<uint32_t>(m_Chapters[c].Blocks.size());
    for (uint32_t p = 0; c < m_Laid.size() && p < m_Laid[c].Pages.size(); ++p)
      m_PageIndex.push_back({c, p});
  }
  // A book with nothing in it still has a page, an empty one.
  if (m_PageIndex.empty())
    m_PageIndex.push_back({UINT32_MAX, 0});
}

// ---------------------------------------------------------------------------
// Positions

uint32_t EPUBDocument::ParagraphCount() const {
  return m_Chapters.empty() ? 0
                            : m_FirstBlock.back() +
                                  static_cast<uint32_t>(m_Chapters.back().Blocks.size());
}

TextPosition EPUBDocument::ToPosition(const Spot &spot) const {
  return {m_FirstBlock.empty() ? 0 : m_FirstBlock[spot.Chapter] + spot.Block,
          spot.Offset};
}

EPUBDocument::Spot EPUBDocument::ToSpot(TextPosition position) const {
  Spot spot;
  if (m_Chapters.empty())
    return spot;
  const uint32_t count = ParagraphCount();
  if (count == 0)
    return spot;
  const uint32_t p = std::min(position.Paragraph, count - 1);
  // The last chapter starting at or before p that has blocks.
  auto it = std::upper_bound(m_FirstBlock.begin(), m_FirstBlock.end(), p);
  uint32_t c = static_cast<uint32_t>(it - m_FirstBlock.begin()) - 1;
  while (c > 0 && m_Chapters[c].Blocks.empty())
    --c;
  spot.Chapter = c;
  spot.Block = p - m_FirstBlock[c];
  const Block &block = m_Chapters[c].Blocks[spot.Block];
  spot.Offset = std::min<uint32_t>(position.Offset,
                                   static_cast<uint32_t>(block.Text.size()) + block.Trailing);
  return spot;
}

bool EPUBDocument::Locate(const Spot &spot, Where &out) {
  if (spot.Chapter >= m_Laid.size())
    return false;
  const Laid &laid = m_Laid[spot.Chapter];
  if (spot.Block >= m_Chapters[spot.Chapter].Blocks.size())
    return false;
  const Block &block = m_Chapters[spot.Chapter].Blocks[spot.Block];
  PangoLayout *layout = nullptr;
  std::vector<LineBox> lines;
  int line = 0, x = 0;
  if (block.Kind == BlockKind::Text) {
    layout = LayoutOf(spot.Chapter, spot.Block);
    lines = Lines(layout);
    const int index = std::min<int>(spot.Offset, int(block.Text.size()));
    pango_layout_index_to_line_x(layout, index, FALSE, &line, &x);
    // Where on the line, from the layout's left: index_to_line_x's x is from
    // the line's start, which leaves out centring, right alignment and
    // indents.
    PangoRectangle strong;
    pango_layout_get_cursor_pos(layout, index, &strong, nullptr);
    x = strong.x;
  }
  for (uint32_t p = 0; p < laid.Pages.size(); ++p)
    for (const Placed &item : laid.Pages[p].Items) {
      if (item.Block != spot.Block)
        continue;
      out.Page = m_FirstPage[spot.Chapter] + p;
      out.Item = &item;
      if (!layout) {
        out.Line = 0;
        out.X = item.X;
        out.Top = item.Y, out.Bottom = item.Y + item.Height;
        return true;
      }
      if (line < int(item.First) || line >= int(item.First + item.Count) ||
          line >= int(lines.size()))
        continue;
      out.Line = line;
      out.X = item.X + ToPoints(x);
      out.Top = item.Y + lines[line].Top - item.Top;
      out.Bottom = item.Y + lines[line].Bottom - item.Top;
      return true;
    }
  return false;
}

bool EPUBDocument::SpotAt(uint32_t page, DocumentCore::Point point, Spot &out) {
  if (page >= GetPageCount())
    return false;
  const Placed *best = nullptr;
  float bestDistance = 1e9f;
  for (const Placed &item : PageAt(page).Items) {
    if (m_Chapters[item.Chapter].Blocks[item.Block].Kind != BlockKind::Text)
      continue;
    const float distance = point.Y < item.Y ? item.Y - point.Y
                           : point.Y > item.Y + item.Height
                               ? point.Y - (item.Y + item.Height)
                               : 0.0f;
    if (distance < bestDistance)
      bestDistance = distance, best = &item;
  }
  if (!best)
    return false;
  PangoLayout *layout = LayoutOf(best->Chapter, best->Block);
  // Into the layout, kept to this part of it.
  const float ly = std::clamp(point.Y - best->Y + best->Top, best->Top + 0.01f,
                              best->Bottom - 0.01f);
  const float lx = point.X - best->X;
  int index = 0, trailing = 0;
  pango_layout_xy_to_index(layout, static_cast<int>(lx * PANGO_SCALE),
                           static_cast<int>(ly * PANGO_SCALE), &index, &trailing);
  const std::string &text = m_Chapters[best->Chapter].Blocks[best->Block].Text;
  size_t offset = static_cast<size_t>(std::clamp(index, 0, int(text.size())));
  for (int t = 0; t < trailing && offset < text.size(); ++t)
    offset = static_cast<size_t>(g_utf8_next_char(text.data() + offset) - text.data());
  // At the end of a line that wrapped, the caret is before the space it
  // wrapped at, not on the next line.
  int line = 0, x = 0, lineAfter = 0;
  pango_layout_index_to_line_x(layout, int(offset), FALSE, &lineAfter, &x);
  pango_layout_xy_to_index(layout, 0, static_cast<int>(ly * PANGO_SCALE), &index,
                           &trailing);
  pango_layout_index_to_line_x(layout, index, FALSE, &line, &x);
  if (lineAfter > line && offset > 0)
    offset = static_cast<size_t>(g_utf8_prev_char(text.data() + offset) - text.data());
  out = {best->Chapter, best->Block, static_cast<uint32_t>(offset)};
  return true;
}

void EPUBDocument::RangeRects(const Spot &from, const Spot &to,
                              std::vector<PageRect> &out) {
  out.clear();
  if (to < from || m_Chapters.empty())
    return;
  for (uint32_t c = from.Chapter; c <= to.Chapter && c < m_Chapters.size(); ++c) {
    const Laid &laid = m_Laid[c];
    const uint32_t firstBlock = c == from.Chapter ? from.Block : 0;
    const uint32_t lastBlock =
        c == to.Chapter ? to.Block
                        : static_cast<uint32_t>(m_Chapters[c].Blocks.size()) - 1;
    for (uint32_t p = 0; p < laid.Pages.size(); ++p)
      for (const Placed &item : laid.Pages[p].Items) {
        if (item.Block < firstBlock || item.Block > lastBlock ||
            m_Chapters[c].Blocks.empty())
          continue;
        const Block &block = m_Chapters[c].Blocks[item.Block];
        const uint32_t page = m_FirstPage[c] + p;
        if (block.Kind != BlockKind::Text) {
          out.push_back({page, {item.X, item.Y, item.X + item.Width,
                                item.Y + std::max(item.Height, 2.0f)}});
          continue;
        }
        const bool first = c == from.Chapter && item.Block == from.Block;
        const bool last = c == to.Chapter && item.Block == to.Block;
        const size_t s = first ? from.Offset : 0;
        const size_t e = last ? to.Offset : block.Text.size();
        const Geometry geometry = GeometryOf(LayoutOf(c, item.Block));
        for (const Piece &piece : Pieces(item, geometry, s, e))
          out.push_back({page, piece.Box});
      }
  }
}

std::string EPUBDocument::TextBetween(const Spot &from, const Spot &to) const {
  std::string out;
  if (to < from)
    return out;
  bool first = true;
  for (uint32_t c = from.Chapter; c <= to.Chapter && c < m_Chapters.size(); ++c) {
    const auto &blocks = m_Chapters[c].Blocks;
    const uint32_t b0 = c == from.Chapter ? from.Block : 0;
    const uint32_t b1 = c == to.Chapter ? to.Block
                                        : static_cast<uint32_t>(blocks.size()) - 1;
    for (uint32_t b = b0; b <= b1 && b < blocks.size(); ++b) {
      if (blocks[b].Kind != BlockKind::Text)
        continue;
      const std::string &text = blocks[b].Text;
      const size_t s = (c == from.Chapter && b == from.Block)
                           ? std::min<size_t>(from.Offset, text.size())
                           : 0;
      const size_t e = (c == to.Chapter && b == to.Block)
                           ? std::min<size_t>(to.Offset, text.size())
                           : text.size();
      if (!std::exchange(first, false))
        out += '\n';
      if (e > s)
        out += text.substr(s, e - s);
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// Pictures

void EPUBDocument::TrimPictures() {
  auto bytesOf = [](const Kept &kept) -> size_t {
    if (!kept.Surface)
      return 0;
    return static_cast<size_t>(cairo_image_surface_get_stride(kept.Surface)) *
           static_cast<size_t>(cairo_image_surface_get_height(kept.Surface));
  };
  size_t bytes = 0;
  for (const Kept &kept : m_Pictures)
    bytes += bytesOf(kept);
  while (m_Pictures.size() > 1 &&
         (m_Pictures.size() > KeepPictures || bytes > KeepPictureBytes)) {
    Kept &old = m_Pictures.back();
    bytes -= bytesOf(old);
    if (old.Surface)
      cairo_surface_destroy(old.Surface);
    if (old.Svg)
      g_object_unref(old.Svg);
    m_Pictures.pop_back();
  }
}

cairo_surface_t *EPUBDocument::Picture(const std::string &path) {
  for (size_t i = 0; i < m_Pictures.size(); ++i)
    if (m_Pictures[i].Path == path && m_Pictures[i].Surface) {
      std::rotate(m_Pictures.begin(), m_Pictures.begin() + i,
                  m_Pictures.begin() + i + 1);
      return m_Pictures.front().Surface;
    }
  auto bytes = m_Book.Files().Read(path);
  if (!bytes)
    return nullptr;
  int w = 0, h = 0, n = 0;
  stbi_uc *pixels = stbi_load_from_memory(
      reinterpret_cast<const stbi_uc *>(bytes->data()),
      static_cast<int>(bytes->size()), &w, &h, &n, 4);
  if (!pixels)
    return nullptr;
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    stbi_image_free(pixels);
    cairo_surface_destroy(surface);
    return nullptr;
  }
  cairo_surface_flush(surface);
  uint8_t *data = cairo_image_surface_get_data(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  for (int y = 0; y < h; ++y) {
    auto *row = reinterpret_cast<uint32_t *>(data + size_t(y) * stride);
    for (int x = 0; x < w; ++x) {
      const stbi_uc *p = pixels + (size_t(y) * w + x) * 4;
      const uint32_t a = p[3];
      auto pm = [&](uint32_t c) { return (c * a + 127) / 255; };
      row[x] = (a << 24) | (pm(p[0]) << 16) | (pm(p[1]) << 8) | pm(p[2]);
    }
  }
  cairo_surface_mark_dirty(surface);
  stbi_image_free(pixels);
  m_Pictures.insert(m_Pictures.begin(), {path, surface, nullptr});
  TrimPictures();
  return surface;
}

void *EPUBDocument::SvgPicture(const std::string &path) {
  for (const Kept &kept : m_Pictures)
    if (kept.Path == path && kept.Svg)
      return kept.Svg;
  auto bytes = m_Book.Files().Read(path);
  if (!bytes || !IsSvg(*bytes))
    return nullptr;
  GError *error = nullptr;
  RsvgHandle *svg = rsvg_handle_new_from_data(
      reinterpret_cast<const guint8 *>(bytes->data()), bytes->size(), &error);
  if (error)
    g_error_free(error);
  if (!svg)
    return nullptr;
  m_Pictures.insert(m_Pictures.begin(), {path, nullptr, svg});
  TrimPictures();
  return svg;
}

// ---------------------------------------------------------------------------
// Drawing

bool EPUBDocument::RenderPage(uint32_t index, float scale,
                              DocumentCore::PageBitmap &out) {
  out.Reset();
  if (index >= GetPageCount() || scale <= 0.0f)
    return false;
  const int w = std::max(1, static_cast<int>(std::lround(m_PageWidth * scale)));
  const int h = std::max(1, static_cast<int>(std::lround(m_PageHeight * scale)));
  // Drawn straight into the bitmap (RGB24 rows are 4 bytes a pixel, with
  // no padding), then put in its byte order there.
  if (cairo_format_stride_for_width(CAIRO_FORMAT_RGB24, w) != w * 4)
    return false;
  out.Pixels.resize(size_t(w) * h * 4);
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
  cairo_scale(cr, double(w) / m_PageWidth, double(h) / m_PageHeight);

  for (const Placed &item : PageAt(index).Items) {
    const Block &block = m_Chapters[item.Chapter].Blocks[item.Block];
    if (block.Kind == BlockKind::Rule) {
      cairo_set_source_rgb(cr, 0.55, 0.55, 0.58);
      cairo_rectangle(cr, item.X, item.Y, item.Width, item.Height);
      cairo_fill(cr);
    } else if (block.Kind == BlockKind::Image) {
      cairo_save(cr);
      if (cairo_surface_t *picture = Picture(block.Image)) {
        const int pw = cairo_image_surface_get_width(picture);
        const int ph = cairo_image_surface_get_height(picture);
        cairo_translate(cr, item.X, item.Y);
        cairo_scale(cr, item.Width / pw, item.Height / ph);
        cairo_set_source_surface(cr, picture, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_rectangle(cr, 0, 0, pw, ph);
        cairo_fill(cr);
      } else if (void *svg = SvgPicture(block.Image)) {
        RsvgRectangle viewport{item.X, item.Y, item.Width, item.Height};
        rsvg_handle_render_document(static_cast<RsvgHandle *>(svg), cr, &viewport,
                                    nullptr);
      }
      cairo_restore(cr);
    } else {
      PangoLayout *layout = LayoutOf(item.Chapter, item.Block);
      cairo_save(cr);
      // Only this page's lines of it.
      cairo_rectangle(cr, 0, item.Y, m_PageWidth, item.Height);
      cairo_clip(cr);
      cairo_set_source_rgb(cr, Ink[0], Ink[1], Ink[2]);
      cairo_move_to(cr, item.X, item.Y - item.Top);
      pango_cairo_show_layout(cr, layout);
      cairo_restore(cr);
    }
  }
  cairo_destroy(cr);
  cairo_surface_flush(surface);

  cairo_surface_destroy(surface);
  out.Width = static_cast<uint32_t>(w);
  out.Height = static_cast<uint32_t>(h);
  // Cairo's native 0x00RRGGBB words to R, G, B, A bytes, in place.
  uint8_t *data = out.Pixels.data();
  const size_t count = size_t(w) * h;
  for (size_t i = 0; i < count; ++i) {
    uint32_t p;
    std::memcpy(&p, data + i * 4, 4);
    data[i * 4 + 0] = static_cast<uint8_t>(p >> 16);
    data[i * 4 + 1] = static_cast<uint8_t>(p >> 8);
    data[i * 4 + 2] = static_cast<uint8_t>(p);
    data[i * 4 + 3] = 255;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Text and links

// Characters between words: spaces, tabs, line breaks, no-break and em
// spaces.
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
  return 0;
}

EPUBDocument::Geometry EPUBDocument::GeometryOf(PangoLayout *layout) {
  Geometry geometry;
  geometry.Lines = Lines(layout);
  PangoLayoutIter *iter = pango_layout_get_iter(layout);
  int line = 0;
  PangoLayoutLine *current = pango_layout_iter_get_line_readonly(iter);
  do {
    PangoLayoutLine *now = pango_layout_iter_get_line_readonly(iter);
    if (now != current) {
      current = now;
      ++line;
    }
    // Line ends have no run: they aren't characters.
    if (!pango_layout_iter_get_run_readonly(iter))
      continue;
    PangoRectangle r;
    pango_layout_iter_get_char_extents(iter, &r);
    // Right to left text can have negative widths.
    const float a = ToPoints(r.x), b = ToPoints(r.x + r.width);
    geometry.Chars.push_back({static_cast<size_t>(pango_layout_iter_get_index(iter)),
                              line, std::min(a, b), std::max(a, b)});
  } while (pango_layout_iter_next_char(iter));
  pango_layout_iter_free(iter);
  // The iterator goes in visual order: right to left runs come backwards.
  std::sort(geometry.Chars.begin(), geometry.Chars.end(),
            [](const CharBox &x, const CharBox &y) { return x.Index < y.Index; });
  return geometry;
}

std::vector<EPUBDocument::Piece>
EPUBDocument::Pieces(const Placed &item, const Geometry &geometry, size_t from,
                     size_t to) const {
  const std::string &text = m_Chapters[item.Chapter].Blocks[item.Block].Text;
  std::vector<Piece> pieces;
  const float dy = item.Y - item.Top;
  to = std::min(to, text.size());
  const std::vector<CharBox> &chars = geometry.Chars;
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
    if (line < int(item.First) || line >= int(item.First + item.Count) ||
        line >= int(geometry.Lines.size()))
      continue;
    piece.Box = {item.X + x0, dy + geometry.Lines[line].Top, item.X + x1,
                 dy + geometry.Lines[line].Bottom};
    pieces.push_back(piece);
  }
  return pieces;
}

void EPUBDocument::Words(const Placed &item, PangoLayout *layout,
                         std::vector<DocumentCore::TextWord> &out) const {
  const std::string &text = m_Chapters[item.Chapter].Blocks[item.Block].Text;
  const Geometry geometry = GeometryOf(layout);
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
    // A word broken across lines is a word on each.
    for (const Piece &piece : Pieces(item, geometry, i, end)) {
      DocumentCore::TextWord word;
      word.Text = text.substr(piece.From, piece.To - piece.From);
      word.Box = piece.Box;
      out.push_back(word);
      wordLines.push_back(piece.Line);
    }
    i = end;
  }
  // A space after a word, when the next is on the same line.
  for (size_t w = before; w + 1 < out.size(); ++w)
    out[w].SpaceAfter = wordLines[w - before] == wordLines[w + 1 - before];
}

bool EPUBDocument::GetPageText(uint32_t index,
                               std::vector<DocumentCore::TextWord> &out) {
  out.clear();
  if (index >= GetPageCount())
    return false;
  for (const Placed &item : PageAt(index).Items) {
    const Block &block = m_Chapters[item.Chapter].Blocks[item.Block];
    if (block.Kind != BlockKind::Text)
      continue;
    const size_t before = out.size();
    Words(item, LayoutOf(item.Chapter, item.Block), out);
    // Paragraphs apart: the last word of one isn't joined to the next's.
    if (out.size() > before)
      out.back().SpaceAfter = false;
  }
  return true;
}

int EPUBDocument::ChapterByPath(const std::string &path) const {
  for (size_t c = 0; c < m_Chapters.size(); ++c)
    if (m_Chapters[c].Path == path)
      return static_cast<int>(c);
  return -1;
}

Destination EPUBDocument::Find(const std::string &target) const {
  const size_t hash = target.find('#');
  const int c = ChapterByPath(target.substr(0, hash));
  if (c < 0)
    return {};
  const uint32_t last = GetPageCount() - 1;
  const uint32_t first = std::min(m_FirstPage[c], last);
  if (hash != std::string::npos) {
    auto it = m_Laid[c].Ids.find(target.substr(hash + 1));
    if (it != m_Laid[c].Ids.end())
      return {static_cast<int32_t>(std::min(first + it->second.Page, last)),
              it->second.Y};
  }
  return {static_cast<int32_t>(first), -1.0f};
}

bool EPUBDocument::GetLinks(std::vector<DocumentCore::PageLink> &out) {
  out.clear();
  for (uint32_t c = 0; c < m_Laid.size(); ++c)
    for (uint32_t p = 0; p < m_Laid[c].Pages.size(); ++p)
      for (const Placed &item : m_Laid[c].Pages[p].Items) {
        const Block &block = m_Chapters[c].Blocks[item.Block];
        if (block.Links.empty())
          continue;
        const Geometry geometry = GeometryOf(LayoutOf(c, item.Block));
        for (const Link &link : block.Links) {
          DocumentCore::PageLink page;
          page.Page = m_FirstPage[c] + p;
          if (IsExternal(link.Target))
            page.Uri = link.Target;
          else
            page.Target = Find(link.Target);
          if (page.Uri.empty() && page.Target.Page < 0)
            continue;
          // An area for each line it's on.
          for (const Piece &piece : Pieces(item, geometry, link.Start, link.End)) {
            page.Area = piece.Box;
            out.push_back(page);
          }
        }
      }
  return true;
}

void EPUBDocument::Convert(const std::vector<TocEntry> &from,
                           std::vector<DocumentCore::OutlineItem> &to) const {
  for (const TocEntry &entry : from) {
    DocumentCore::OutlineItem item;
    item.Title = entry.Title;
    item.Target = Find(entry.Target);
    Convert(entry.Children, item.Children);
    to.push_back(std::move(item));
  }
}

bool EPUBDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  out.clear();
  Convert(m_Book.Contents(), out);
  return true;
}

// ---------------------------------------------------------------------------
// Annotations, kept as a file of the app's for each book

static uint64_t Fnv(const std::string &s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}

std::filesystem::path EPUBDocument::AnnotationFile() const {
  char name[32];
  std::snprintf(name, sizeof(name), "%016llx.json",
                static_cast<unsigned long long>(Fnv(m_Key)));
  return m_DataFolder / name;
}

static const char *const TypeNames[] = {
    "highlight", "note",    "underline", "strikeout", "squiggly",
    "rectangle", "ellipse", "line",      "ink",       "redact"};

static json ToJson(const DocumentCore::Annotation &a) {
  json j;
  const size_t type = static_cast<size_t>(a.Type);
  j["type"] = type < std::size(TypeNames) ? TypeNames[type] : "highlight";
  j["page"] = a.Page;
  j["color"] = a.Color;
  if (!a.Rects.empty()) {
    json rects = json::array();
    for (const auto &r : a.Rects)
      rects.push_back({r.X0, r.Y0, r.X1, r.Y1});
    j["rects"] = rects;
  }
  if (!a.Strokes.empty()) {
    json strokes = json::array();
    for (const auto &stroke : a.Strokes) {
      json points = json::array();
      for (const auto &p : stroke)
        points.push_back({p.X, p.Y});
      strokes.push_back(points);
    }
    j["strokes"] = strokes;
  }
  if (a.Width > 0)
    j["width"] = a.Width;
  if (a.Arrow)
    j["arrow"] = true;
  if (a.Type == DocumentCore::AnnotationType::Note) {
    j["x"] = a.X;
    j["y"] = a.Y;
  }
  if (!a.Quote.empty())
    j["quote"] = a.Quote;
  if (!a.Text.empty())
    j["text"] = a.Text;
  if (!a.Anchor.empty())
    j["anchor"] = a.Anchor;
  return j;
}

static bool FromJson(const json &j, DocumentCore::Annotation &a) {
  if (!j.is_object())
    return false;
  const std::string type = j.value("type", "");
  size_t index = 0;
  while (index < std::size(TypeNames) && type != TypeNames[index])
    ++index;
  if (index == std::size(TypeNames))
    return false;
  a.Type = static_cast<DocumentCore::AnnotationType>(index);
  a.Page = j.value("page", 0u);
  a.Color = j.value("color", 0xFFE066u);
  if (j.contains("rects"))
    for (const auto &r : j["rects"])
      if (r.is_array() && r.size() == 4)
        a.Rects.push_back({r[0].get<float>(), r[1].get<float>(), r[2].get<float>(),
                           r[3].get<float>()});
  if (j.contains("strokes"))
    for (const auto &stroke : j["strokes"]) {
      std::vector<DocumentCore::Point> points;
      for (const auto &p : stroke)
        if (p.is_array() && p.size() == 2)
          points.push_back({p[0].get<float>(), p[1].get<float>()});
      a.Strokes.push_back(points);
    }
  a.Width = j.value("width", 0.0f);
  a.Arrow = j.value("arrow", false);
  a.X = j.value("x", 0.0f);
  a.Y = j.value("y", 0.0f);
  a.Quote = j.value("quote", "");
  a.Text = j.value("text", "");
  a.Anchor = j.value("anchor", "");
  return true;
}

bool EPUBDocument::LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                                   std::string &error) {
  out.clear();
  if (m_DataFolder.empty())
    return true;
  std::string bytes;
  if (!ReadWhole(AnnotationFile(), bytes))
    return true; // None yet
  try {
    const json j = json::parse(bytes);
    for (const auto &item : j.at("annotations")) {
      DocumentCore::Annotation a;
      if (FromJson(item, a))
        out.push_back(std::move(a));
    }
  } catch (const std::exception &) {
    error = "This book's highlights and notes couldn't be read";
    out.clear();
    return false;
  }
  PlaceAnnotations(out);
  return true;
}

bool EPUBDocument::SaveAnnotations(
    const std::vector<DocumentCore::Annotation> &annotations, std::string &error) {
  if (m_DataFolder.empty()) {
    error = "There's nowhere to keep this book's highlights and notes";
    return false;
  }
  const std::filesystem::path file = AnnotationFile();
  std::error_code ec;
  if (annotations.empty()) {
    std::filesystem::remove(file, ec);
    return true;
  }
  // Private: what someone writes in a book is theirs.
  std::filesystem::create_directories(m_DataFolder, ec);
  ::chmod(m_DataFolder.c_str(), 0700);
  json j;
  j["format"] = "DocumentViewer e-book annotations";
  j["version"] = 1;
  j["book"] = {{"title", m_Book.Title()}, {"identifier", m_Book.Identifier()}};
  json list = json::array();
  for (const auto &a : annotations)
    list.push_back(ToJson(a));
  j["annotations"] = list;
  const std::string text = j.dump(1, '\t');
  // Written beside it, then put in its place: never half written.
  const std::filesystem::path temp = file.string() + ".new";
  {
    std::ofstream outFile(temp, std::ios::binary | std::ios::trunc);
    outFile.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!outFile) {
      error = "The highlights and notes couldn't be saved: " + ec.message();
      return false;
    }
  }
  ::chmod(temp.c_str(), 0600);
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    error = "The highlights and notes couldn't be saved: " + ec.message();
    return false;
  }
  return true;
}

void EPUBDocument::PlaceAnnotations(std::vector<DocumentCore::Annotation> &annotations) {
  for (DocumentCore::Annotation &a : annotations) {
    if (a.Anchor.empty() && !AnchorAnnotation(a))
      continue;
    PlaceAnnotation(a);
  }
}

// Up to n bytes of text before (or after) a place, not splitting a
// character.
static std::string Before(const std::string &text, size_t at, size_t n) {
  size_t start = at > n ? at - n : 0;
  while (start < at && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80)
    ++start;
  return text.substr(start, at - start);
}
static std::string After(const std::string &text, size_t at, size_t n) {
  size_t end = std::min(text.size(), at + n);
  while (end > at && end < text.size() &&
         (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
    --end;
  return text.substr(at, end - at);
}

bool EPUBDocument::AnchorAnnotation(DocumentCore::Annotation &a) {
  if (a.Page >= GetPageCount())
    return false;
  json anchor;
  anchor["v"] = 1;
  if (a.Type == DocumentCore::AnnotationType::Note) {
    // The text beside the icon, and how far below its line's top it is.
    Spot spot;
    if (!SpotAt(a.Page, {a.X + NoteIcon / 2, a.Y + NoteIcon / 2}, spot))
      return false;
    Where where;
    if (!Locate(spot, where))
      return false;
    const std::string &text = m_Chapters[spot.Chapter].Blocks[spot.Block].Text;
    anchor["c"] = m_Chapters[spot.Chapter].Path;
    anchor["b"] = spot.Block;
    anchor["o"] = spot.Offset;
    anchor["t"] = After(text, spot.Offset, ContextBytes);
    anchor["p"] = Before(text, spot.Offset, ContextBytes);
    anchor["dy"] = a.Y - where.Top;
    a.Anchor = anchor.dump();
    return true;
  }
  if (!DocumentCore::IsTextMarkup(a.Type) || a.Rects.empty())
    return false;
  // The text under its rectangles: from the first character in any of them
  // to the last.
  std::optional<Spot> from, to;
  for (const Placed &item : PageAt(a.Page).Items) {
    const Block &block = m_Chapters[item.Chapter].Blocks[item.Block];
    if (block.Kind != BlockKind::Text)
      continue;
    PangoLayout *layout = LayoutOf(item.Chapter, item.Block);
    const std::vector<LineBox> lines = Lines(layout);
    for (uint32_t l = item.First; l < item.First + item.Count && l < lines.size(); ++l) {
      const float top = item.Y + lines[l].Top - item.Top;
      const float bottom = item.Y + lines[l].Bottom - item.Top;
      const float middle = (top + bottom) / 2;
      for (const DocumentCore::Rect &r : a.Rects) {
        if (middle < r.Y0 || middle > r.Y1)
          continue;
        auto indexAt = [&](float x, bool end) {
          int index = 0, trailing = 0;
          pango_layout_xy_to_index(layout, static_cast<int>((x - item.X) * PANGO_SCALE),
                                   static_cast<int>(((top + bottom) / 2 - item.Y +
                                                     item.Top) *
                                                    PANGO_SCALE),
                                   &index, &trailing);
          size_t offset = static_cast<size_t>(index);
          if (end || trailing > 0)
            for (int t = 0; t < std::max(trailing, end ? 1 : 0) &&
                            offset < block.Text.size();
                 ++t)
              offset = static_cast<size_t>(
                  g_utf8_next_char(block.Text.data() + offset) - block.Text.data());
          (void)end;
          return static_cast<uint32_t>(offset);
        };
        // Characters whose middle is inside: a little in from each edge.
        const Spot s{item.Chapter, item.Block, indexAt(r.X0 + 1.0f, false)};
        const Spot e{item.Chapter, item.Block, indexAt(r.X1 - 1.0f, true)};
        if (!from || s < *from)
          from = s;
        if (!to || *to < e)
          to = e;
      }
    }
  }
  if (!from || !to || !(*from < *to))
    return false;
  const Block &first = m_Chapters[from->Chapter].Blocks[from->Block];
  const Block &last = m_Chapters[to->Chapter].Blocks[to->Block];
  anchor["c"] = m_Chapters[from->Chapter].Path;
  anchor["b"] = from->Block;
  anchor["o"] = from->Offset;
  anchor["c1"] = m_Chapters[to->Chapter].Path;
  anchor["b1"] = to->Block;
  anchor["o1"] = to->Offset;
  anchor["t"] = TextBetween(*from, *to);
  anchor["p"] = Before(first.Text, from->Offset, ContextBytes);
  anchor["s"] = After(last.Text, to->Offset, ContextBytes);
  a.Anchor = anchor.dump();
  return true;
}

bool EPUBDocument::FindQuote(const std::string &path, uint32_t hint,
                             const std::string &exact, const std::string &prefix,
                             const std::string &suffix, Spot &from, Spot &to) const {
  // The quote by its lines, each a block's text, or part of one.
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    const size_t nl = exact.find('\n', start);
    parts.push_back(exact.substr(start, nl == std::string::npos ? std::string::npos
                                                                : nl - start));
    if (nl == std::string::npos)
      break;
    start = nl + 1;
  }
  auto search = [&](uint32_t c, bool &found, long &bestScore) {
    const auto &blocks = m_Chapters[c].Blocks;
    std::vector<uint32_t> text; // Indices of text blocks
    for (uint32_t b = 0; b < blocks.size(); ++b)
      if (blocks[b].Kind == BlockKind::Text)
        text.push_back(b);
    for (size_t t = 0; t < text.size(); ++t) {
      const std::string &body = blocks[text[t]].Text;
      std::vector<size_t> starts;
      if (parts.size() == 1) {
        if (exact.empty()) {
          // Only what came before: the place right after it.
          for (size_t at = body.find(prefix); !prefix.empty() && at != std::string::npos;
               at = body.find(prefix, at + 1))
            starts.push_back(at + prefix.size());
        } else {
          for (size_t at = body.find(exact); at != std::string::npos;
               at = body.find(exact, at + 1))
            starts.push_back(at);
        }
      } else if (body.size() >= parts[0].size() &&
                 body.compare(body.size() - parts[0].size(), parts[0].size(),
                              parts[0]) == 0) {
        // Ends this block, fills the next ones, starts the last.
        bool rest = t + parts.size() - 1 < text.size();
        for (size_t k = 1; rest && k + 1 < parts.size(); ++k)
          rest = blocks[text[t + k]].Text == parts[k];
        if (rest) {
          const std::string &end = blocks[text[t + parts.size() - 1]].Text;
          rest = end.compare(0, parts.back().size(), parts.back()) == 0;
        }
        if (rest)
          starts.push_back(body.size() - parts[0].size());
      }
      for (size_t at : starts) {
        long score = std::labs(long(text[t]) - long(hint));
        if (!prefix.empty() && !exact.empty() &&
            (at < prefix.size() ||
             body.compare(at - prefix.size(), prefix.size(), prefix) != 0))
          score += 1000;
        Spot s{c, text[t], static_cast<uint32_t>(at)}, e;
        if (parts.size() == 1) {
          e = {c, text[t], static_cast<uint32_t>(at + exact.size())};
        } else {
          e = {c, text[t + parts.size() - 1],
               static_cast<uint32_t>(parts.back().size())};
        }
        const std::string &tail = blocks[e.Block].Text;
        if (!suffix.empty() && tail.compare(e.Offset, suffix.size(), suffix) != 0)
          score += 1000;
        if (!found || score < bestScore) {
          found = true;
          bestScore = score;
          from = s, to = e;
        }
      }
    }
  };
  bool found = false;
  long best = 0;
  const int chapter = ChapterByPath(path);
  if (chapter >= 0)
    search(static_cast<uint32_t>(chapter), found, best);
  if (!found)
    for (uint32_t c = 0; c < m_Chapters.size(); ++c)
      if (int(c) != chapter)
        search(c, found, best);
  return found;
}

bool EPUBDocument::PlaceAnnotation(DocumentCore::Annotation &a) {
  json anchor;
  try {
    anchor = json::parse(a.Anchor);
  } catch (const std::exception &) {
    return false;
  }
  const std::string path = anchor.value("c", "");
  const uint32_t block = anchor.value("b", 0u);
  const std::string exact = anchor.value("t", "");
  const std::string prefix = anchor.value("p", "");
  const std::string suffix = anchor.value("s", "");
  const int chapter = ChapterByPath(path);

  if (a.Type == DocumentCore::AnnotationType::Note) {
    Spot spot{chapter >= 0 ? uint32_t(chapter) : 0u, block, anchor.value("o", 0u)};
    const bool same = chapter >= 0 &&
                      block < m_Chapters[chapter].Blocks.size() &&
                      After(m_Chapters[chapter].Blocks[block].Text, spot.Offset,
                            ContextBytes) == exact &&
                      Before(m_Chapters[chapter].Blocks[block].Text, spot.Offset,
                             ContextBytes) == prefix;
    Spot end;
    if (!same && !FindQuote(path, block, exact, exact.empty() ? prefix : prefix,
                            {}, spot, end))
      return false;
    Where where;
    if (!Locate(spot, where))
      return false;
    a.Page = where.Page;
    a.Y = std::clamp(where.Top + anchor.value("dy", 0.0f), 0.0f,
                     m_PageHeight - NoteIcon);
    a.X = std::clamp(a.X, 0.0f, m_PageWidth - NoteIcon);
    anchor["c"] = m_Chapters[spot.Chapter].Path;
    anchor["b"] = spot.Block;
    anchor["o"] = spot.Offset;
    a.Anchor = anchor.dump();
    return true;
  }

  // Where the anchor says, if the text there is still the same.
  Spot from, to;
  bool found = false;
  const int chapter1 = ChapterByPath(anchor.value("c1", path));
  if (chapter >= 0 && chapter1 >= 0) {
    from = {uint32_t(chapter), block, anchor.value("o", 0u)};
    to = {uint32_t(chapter1), anchor.value("b1", block), anchor.value("o1", 0u)};
    found = from.Block < m_Chapters[from.Chapter].Blocks.size() &&
            to.Block < m_Chapters[to.Chapter].Blocks.size() &&
            from.Offset <= m_Chapters[from.Chapter].Blocks[from.Block].Text.size() &&
            to.Offset <= m_Chapters[to.Chapter].Blocks[to.Block].Text.size() &&
            from < to && TextBetween(from, to) == exact;
  }
  if (!found && !FindQuote(path, block, exact, prefix, suffix, from, to))
    return false;
  std::vector<PageRect> rects;
  RangeRects(from, to, rects);
  if (rects.empty())
    return false;
  // On the page it starts on (a mark is on one page).
  a.Page = rects.front().Page;
  a.Rects.clear();
  for (const PageRect &r : rects)
    if (r.Page == a.Page)
      a.Rects.push_back(r.Box);
  anchor["c"] = m_Chapters[from.Chapter].Path;
  anchor["b"] = from.Block;
  anchor["o"] = from.Offset;
  anchor["c1"] = m_Chapters[to.Chapter].Path;
  anchor["b1"] = to.Block;
  anchor["o1"] = to.Offset;
  a.Anchor = anchor.dump();
  return true;
}

// ---------------------------------------------------------------------------

bool EPUBModule::LooksLikeEpub(const std::filesystem::path &path) {
  // A zip archive whose first file says it's an e-book; some books leave
  // that out, so the name says it too.
  std::ifstream in(path, std::ios::binary);
  char head[58] = {};
  in.read(head, sizeof(head));
  if (in.gcount() < 4 || std::memcmp(head, "PK\x03\x04", 4) != 0)
    return false;
  if (in.gcount() == sizeof(head) &&
      std::memcmp(head + 30, "mimetypeapplication/epub+zip", 28) == 0)
    return true;
  std::string ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  return ext == ".epub";
}

bool EPUBModule::CanOpen(const std::filesystem::path &path) const {
  return LooksLikeEpub(path);
}

DocumentCore::OpenResult EPUBModule::Open(const std::filesystem::path &path,
                                          const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document =
      EPUBDocument::Open(path, m_DataFolder, result.Error, result.Message);
  return result;
}

} // namespace EPUB
