#include "DOCX/DOCXDocument.h"
#include "DOCX/Units.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace DOCX {

using DocumentCore::Destination;
using DocumentCore::OpenError;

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
// Text, links and the outline

// Characters between words: spaces, tabs, no-break and em spaces, line
// breaks (U+2028) and pictures (U+FFFC).
size_t SeparatorAt(const std::string &t, size_t i) {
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

float DOCXDocument::LineTop(const Placed &item, const Laid &laid, int line) const {
  const std::vector<Line> &lines = laid.Lines;
  return item.Y + lines[static_cast<size_t>(line)].Top - lines[item.First].Top;
}

std::vector<DOCXDocument::Piece> DOCXDocument::Pieces(const Placed &item, const Laid &laid,
                                                      const std::vector<CharBox> &chars,
                                                      size_t from, size_t to) const {
  std::vector<Piece> pieces;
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
    const float top = LineTop(item, laid, line);
    const float left = item.X + laid.X;
    piece.Box = {left + x0, top, left + x1, top + laid.Lines[static_cast<size_t>(line)].Height};
    pieces.push_back(piece);
  }
  return pieces;
}

bool DOCXDocument::GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) {
  out.clear();
  if (index >= m_Pages.size())
    return false;
  const Page &page = m_Pages[index];
  for (const Placed &item : page.Content.Items) {
    if (m_Body.Paragraphs[item.Para].Text.empty())
      continue;
    LaidFor(item);
    // Page numbers as they're shown on this page.
    Paragraph filled;
    Laid filledLaid;
    std::vector<CharBox> chars;
    const Laid *laid = &m_Laid[item.Para];
    if (WithFields(item.Para, page, filled)) {
      filledLaid = LayParagraph(filled, item.Width);
      PangoLayout *layout = MakeLayout(filled, filledLaid);
      chars = CharsOf(layout);
      g_object_unref(layout);
      laid = &filledLaid;
    } else {
      chars = CharsOf(LayoutOf(item.Para));
    }
    const std::string &text = laid == &filledLaid ? filled.Text : m_Body.Paragraphs[item.Para].Text;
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
      for (const Piece &piece : Pieces(item, *laid, chars, i, end)) {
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
    const Placed &item = m_Pages[pageIndex].Content.Items[itemIndex];
    if (line < static_cast<int>(item.First + item.Count)) {
      d.Page = static_cast<int32_t>(pageIndex);
      d.Y = LineTop(item, LaidFor(item), std::max(line, static_cast<int>(item.First)));
      return d;
    }
  }
  const auto &[pageIndex, itemIndex] = m_Places[para].back();
  d.Page = static_cast<int32_t>(pageIndex);
  d.Y = m_Pages[pageIndex].Content.Items[itemIndex].Y;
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
    if (p.Links.empty() || m_Places[i].empty())
      continue;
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
        const Placed &item = m_Pages[pageIndex].Content.Items[itemIndex];
        const Laid &laid = LaidFor(item);
        const std::vector<CharBox> chars = CharsOf(LayoutOf(i));
        for (const Piece &piece : Pieces(item, laid, chars, link.Start, link.End)) {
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

void DOCXDocument::MainParagraphs(const Blocks &blocks, std::vector<uint32_t> &out) const {
  for (const Block &b : blocks) {
    if (b.Kind == BlockKind::Paragraph) {
      out.push_back(b.Index);
      continue;
    }
    for (const Row &row : m_Body.Tables[b.Index].Rows)
      for (const Cell &cell : row.Cells)
        MainParagraphs(cell.Content, out);
  }
}

bool DOCXDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  out.clear();
  std::vector<uint32_t> paras;
  MainParagraphs(m_Body.Main, paras);
  // Each level's latest entry, to put deeper ones under.
  std::vector<std::pair<int, DocumentCore::OutlineItem *>> open;
  for (uint32_t i : paras) {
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
