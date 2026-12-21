#include "EPUBEdit/EditBook.h"
#include "EPUBEdit/Dom.h"

#include <glib.h>
#include <libxml/HTMLparser.h>
#include <libxml/tree.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

namespace EPUBEdit {

using namespace EPUB;
using DocumentCore::CaretMove;
using DocumentCore::FlowStyle;
using DocumentCore::OpenError;
using DocumentCore::PageRect;
using DocumentCore::ParagraphKind;

// Undo steps kept; the oldest go first.
static constexpr size_t MaxSteps = 200;

static float ToPoints(int units) { return static_cast<float>(units) / PANGO_SCALE; }

std::unique_ptr<EditBook> EditBook::Open(const std::filesystem::path &path,
                                         const std::filesystem::path &dataFolder,
                                         OpenError &error, std::string &message) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
  if (size < 0) {
    error = OpenError::FileNotFound;
    return nullptr;
  }
  std::string bytes(static_cast<size_t>(size), '\0');
  in.seekg(0);
  in.read(bytes.data(), size);
  std::unique_ptr<EditBook> book(new EditBook());
  book->m_Path = path;
  if (!book->Load(std::move(bytes), dataFolder, error, message))
    return nullptr;
  return book;
}

EditBook::~EditBook() {
  for (Step &step : m_Undo)
    FreeStep(step);
  for (Step &step : m_Redo)
    FreeStep(step);
  for (auto &[path, doc] : m_Docs)
    if (doc)
      xmlFreeDoc(doc);
}

// ---------------------------------------------------------------------------
// Files

std::optional<std::string> EditBook::ReadFile(const std::string &path) const {
  if (m_Removed.count(path))
    return std::nullopt;
  if (auto it = m_Overlay.find(path); it != m_Overlay.end())
    return it->second;
  return m_Book.Files().Read(path);
}

xmlDoc *EditBook::DocAt(const std::string &path) {
  if (path.empty())
    return nullptr;
  if (auto it = m_Docs.find(path); it != m_Docs.end())
    return it->second;
  auto bytes = ReadFile(path);
  if (!bytes)
    return nullptr;
  xmlDoc *doc = ParseMarkup(*bytes);
  if (doc)
    m_Docs[path] = doc;
  return doc;
}

bool EditBook::IsMarkup(const SpineItem &item) const {
  return item.MediaType.find("html") != std::string::npos ||
         item.MediaType.find("xml") != std::string::npos ||
         item.MediaType.empty();
}

xmlDoc *EditBook::ChapterDoc(uint32_t c) {
  if (c >= m_Book.Spine().size() || !IsMarkup(m_Book.Spine()[c]))
    return nullptr;
  return DocAt(m_Book.Spine()[c].Path);
}

Chapter EditBook::ReadChapterNow(uint32_t c) {
  const SpineItem &item = m_Book.Spine()[c];
  if (xmlDoc *doc = ChapterDoc(c))
    return ReadChapterFrom(doc, m_Book, item.Path, m_Metrics,
                           [this](const std::string &p) { return ReadFile(p); });
  return ReadChapter(m_Book, item, m_Metrics);
}

bool EditBook::ReadChapters(std::string &message) {
  (void)message;
  m_Chapters.clear();
  for (uint32_t c = 0; c < m_Book.Spine().size(); ++c)
    m_Chapters.push_back(ReadChapterNow(c));
  return true;
}

void EditBook::Refresh(uint32_t c) {
  if (c >= m_Chapters.size())
    return;
  m_Chapters[c] = ReadChapterNow(c);
  LayChapter(c);
}

void EditBook::RefreshAll() {
  std::string message;
  ReadChapters(message);
  Paginate();
}

std::string EditBook::OpfFolder() const {
  const std::string &opf = m_Book.PackagePath();
  const size_t slash = opf.rfind('/');
  return slash == std::string::npos ? std::string() : opf.substr(0, slash + 1);
}

// ---------------------------------------------------------------------------
// Undo

EditBook::Step &EditBook::Begin(bool typing, bool &newStep) {
  if (typing && m_Typing && !m_Undo.empty() && m_Undo.back().Typing) {
    newStep = false;
    // It changes again: a saved book that's typed in is changed.
    if (m_Undo.back().Id == m_SavedId)
      m_Undo.back().Id = m_NextId++;
    return m_Undo.back();
  }
  newStep = true;
  ++m_Steps;
  Step step;
  step.Id = m_NextId++;
  step.Typing = typing;
  m_Undo.push_back(std::move(step));
  return m_Undo.back();
}

void EditBook::Touch(const std::string &path) {
  Step &step = m_Undo.back();
  m_Dirty.insert(path);
  if (step.Docs.count(path))
    return;
  auto it = m_Docs.find(path);
  step.Docs[path] = it != m_Docs.end() && it->second ? xmlCopyDoc(it->second, 1)
                                                     : nullptr;
}

void EditBook::TouchFile(const std::string &path) {
  Step &step = m_Undo.back();
  if (step.Files.count(path))
    return;
  auto it = m_Overlay.find(path);
  step.Files[path] = it != m_Overlay.end() ? std::optional<std::string>(it->second)
                                           : std::nullopt;
}

void EditBook::TouchStructure() {
  Step &step = m_Undo.back();
  if (step.Structure)
    return;
  step.Structure = true;
  step.Spine = m_Book.Spine();
  step.Contents = m_Book.Contents();
  step.Title = m_Book.Title();
  step.NavPath = m_Book.NavPath();
  step.Removed = m_Removed;
}

void EditBook::Commit(bool newStep) {
  // What was undone can't be redone after something else is done (an edit
  // that changed nothing, abandoned, leaves it).
  for (Step &step : m_Redo)
    FreeStep(step);
  m_Redo.clear();
  m_Typing = m_Undo.back().Typing;
  if (newStep && m_Undo.size() > MaxSteps) {
    FreeStep(m_Undo.front());
    m_Undo.erase(m_Undo.begin());
  }
}

void EditBook::Abandon(bool newStep) {
  if (m_Undo.empty())
    return;
  if (newStep) {
    Exchange(m_Undo.back());
    FreeStep(m_Undo.back());
    m_Undo.pop_back();
    --m_Steps;
  }
  m_Typing = false;
}

void EditBook::FreeStep(Step &step) {
  for (auto &[path, doc] : step.Docs)
    if (doc)
      xmlFreeDoc(doc);
  step.Docs.clear();
}

void EditBook::Exchange(Step &step) {
  std::set<std::string> changed;
  for (auto &[path, doc] : step.Docs) {
    xmlDoc *current = nullptr;
    if (auto it = m_Docs.find(path); it != m_Docs.end()) {
      current = it->second;
      m_Docs.erase(it);
    }
    if (doc)
      m_Docs[path] = doc;
    doc = current;
    m_Dirty.insert(path);
    changed.insert(path);
  }
  bool styles = false;
  for (auto &[path, bytes] : step.Files) {
    std::optional<std::string> current;
    if (auto it = m_Overlay.find(path); it != m_Overlay.end()) {
      current = std::move(it->second);
      m_Overlay.erase(it);
    }
    if (bytes)
      m_Overlay[path] = std::move(*bytes);
    bytes = std::move(current);
    styles = true;
  }
  if (step.Structure) {
    std::swap(step.Spine, m_Book.EditSpine());
    std::swap(step.Contents, m_Book.EditContents());
    std::string title = m_Book.Title();
    m_Book.SetTitle(step.Title);
    step.Title = title;
    std::string nav = m_Book.NavPath();
    m_Book.SetNavPath(step.NavPath);
    step.NavPath = nav;
    std::swap(step.Removed, m_Removed);
  }
  // A document that's gone (a chapter made, then undone) isn't written,
  // even if it was saved once.
  for (const std::string &path : changed)
    if (m_Docs.count(path))
      m_Removed.erase(path);
    else
      m_Removed.insert(path);
  // Laid out again: the whole book if its chapters or styles changed,
  // otherwise only the chapters that did.
  if (step.Structure || styles) {
    RefreshAll();
    return;
  }
  for (uint32_t c = 0; c < m_Book.Spine().size(); ++c)
    if (changed.count(m_Book.Spine()[c].Path))
      Refresh(c);
  Reindex();
}

bool EditBook::Undo(std::string &error) {
  if (m_Undo.empty()) {
    error = "There's nothing to undo";
    return false;
  }
  Step step = std::move(m_Undo.back());
  m_Undo.pop_back();
  Exchange(step);
  m_Redo.push_back(std::move(step));
  m_Typing = false;
  return true;
}

bool EditBook::Redo(std::string &error) {
  if (m_Redo.empty()) {
    error = "There's nothing to redo";
    return false;
  }
  Step step = std::move(m_Redo.back());
  m_Redo.pop_back();
  Exchange(step);
  m_Undo.push_back(std::move(step));
  m_Typing = false;
  return true;
}

// ---------------------------------------------------------------------------
// Saving

std::string EditBook::Serialize(xmlDoc *doc) {
  // A chapter read as HTML (it wasn't well formed) is written as XHTML,
  // which is what it should have been.
  const bool html = doc->type == XML_HTML_DOCUMENT_NODE;
  if (html) {
    doc->type = XML_DOCUMENT_NODE;
    if (xmlNode *root = xmlDocGetRootElement(doc); root && !root->ns) {
      xmlNs *ns = xmlNewNs(root, reinterpret_cast<const xmlChar *>(
                                     "http://www.w3.org/1999/xhtml"),
                           nullptr);
      std::vector<xmlNode *> all;
      Dom::Elements(root, all);
      for (xmlNode *e : all)
        if (!e->ns)
          e->ns = ns;
    }
    if (xmlDtd *dtd = xmlGetIntSubset(doc)) {
      xmlUnlinkNode(reinterpret_cast<xmlNode *>(dtd));
      xmlFreeDtd(dtd);
    }
  }
  xmlChar *buffer = nullptr;
  int size = 0;
  xmlDocDumpMemoryEnc(doc, &buffer, &size, "UTF-8");
  std::string out = buffer ? std::string(reinterpret_cast<char *>(buffer), size) : "";
  xmlFree(buffer);
  return out;
}

bool EditBook::Save(const std::filesystem::path &path,
                    const std::vector<DocumentCore::Annotation> &annotations,
                    bool copy, std::string &error) {
  ZipWriter zip;
  // "mimetype" first, as it is: that's how a reader knows what it is.
  zip.Add("mimetype", "application/epub+zip", false);
  std::set<std::string> written{"mimetype"};
  auto add = [&](const std::string &name) {
    if (written.count(name) || m_Removed.count(name))
      return true;
    written.insert(name);
    if (m_Dirty.count(name)) {
      auto it = m_Docs.find(name);
      if (it != m_Docs.end() && it->second) {
        zip.Add(name, Serialize(it->second));
        return true;
      }
    }
    if (auto it = m_Overlay.find(name); it != m_Overlay.end()) {
      zip.Add(name, it->second);
      return true;
    }
    ZipRaw raw;
    if (m_Book.Files().Raw(name, raw)) {
      zip.AddRaw(name, raw);
      return true;
    }
    return false;
  };
  for (const std::string &name : m_Book.Files().Names())
    if (!add(name)) {
      error = "Part of the e-book (" + name + ") couldn't be read to save it";
      return false;
    }
  // Files that are new.
  for (const auto &[name, doc] : m_Docs)
    if (doc && m_Dirty.count(name))
      add(name);
  for (const auto &[name, bytes] : m_Overlay)
    add(name);
  std::string bytes;
  if (!zip.Finish(bytes)) {
    error = "The e-book is too big to save";
    return false;
  }

  // Written beside it, then put in its place.
  std::error_code ec;
  const std::filesystem::path temp = path.string() + ".saving";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) {
      std::filesystem::remove(temp, ec);
      error = "The e-book couldn't be written to " + path.string();
      return false;
    }
  }
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::filesystem::remove(temp, ec);
    error = "The e-book couldn't be saved: " + ec.message();
    return false;
  }
  if (copy)
    return true;

  // Undo steps that bring back a file as it was in the archive need its
  // bytes now: the archive won't have them.
  for (std::vector<Step> *steps : {&m_Undo, &m_Redo})
    for (Step &step : *steps)
      for (auto &[name, before] : step.Files)
        if (!before)
          before = m_Book.Files().Read(name).value_or(std::string());
  // The archive is what was just written; what changed is in it now.
  m_Book.ReplaceFiles(std::move(bytes));
  m_Overlay.clear();
  m_Removed.clear();
  m_Dirty.clear();
  m_Path = path;
  m_SavedId = TopId();
  m_Typing = false;

  // Its highlights and notes, kept under the book's identifier; if the
  // book has none, under its title, which may have changed.
  if (m_DataFolder.empty())
    return true;
  const std::string key = m_Book.Key();
  const std::filesystem::path old = AnnotationFile();
  m_Key = key;
  std::string annotationError;
  if (!SaveAnnotations(annotations, annotationError)) {
    error = "The e-book was saved, but " + annotationError;
    return false;
  }
  if (AnnotationFile() != old)
    std::filesystem::remove(old, ec);
  return true;
}

// ---------------------------------------------------------------------------
// The caret

bool EditBook::PositionAt(uint32_t page, DocumentCore::Point point,
                          TextPosition &out) {
  Spot spot;
  if (SpotAt(page, point, spot)) {
    const Block &block = m_Chapters[spot.Chapter].Blocks[spot.Block];
    spot.Offset = std::max(spot.Offset, block.Lead);
    out = ToPosition(spot);
    return true;
  }
  // A page with only a picture: the picture.
  if (page < GetPageCount() && !PageAt(page).Items.empty()) {
    const Placed &item = PageAt(page).Items.front();
    out = ToPosition({item.Chapter, item.Block, 0});
    return true;
  }
  return false;
}

bool EditBook::CaretAt(TextPosition at, uint32_t &page, DocumentCore::Rect &caret) {
  if (ParagraphCount() == 0)
    return false;
  const Spot spot = ToSpot(at);
  Where where;
  if (!Locate(spot, where))
    return false;
  page = where.Page;
  const Block &block = m_Chapters[spot.Chapter].Blocks[spot.Block];
  if (block.Kind != BlockKind::Text) {
    // Before a picture: a caret its height, at its left.
    caret = {where.X - 1.0f, where.Top, where.X + 1.0f, where.Bottom};
    return true;
  }
  // After a space at the end, which isn't laid out: a space further on.
  const float x = where.X + (spot.Offset > block.Text.size()
                                 ? m_Metrics.TextSize * block.Scale * 0.25f
                                 : 0.0f);
  caret = {x - 0.5f, where.Top, x + 0.5f, where.Bottom};
  return true;
}

void EditBook::Rects(TextPosition from, TextPosition to, std::vector<PageRect> &out) {
  if (to < from)
    std::swap(from, to);
  RangeRects(ToSpot(from), ToSpot(to), out);
}

std::string EditBook::GetText(TextPosition from, TextPosition to) {
  if (to < from)
    std::swap(from, to);
  Spot a = ToSpot(from), b = ToSpot(to);
  std::string text = TextBetween(a, b);
  return text;
}

static bool IsWordChar(gunichar c) {
  return g_unichar_isalnum(c) || c == '\'' || c == 0x2019 || c == '_';
}

TextPosition EditBook::Move(TextPosition from, CaretMove move, float x) {
  const uint32_t count = ParagraphCount();
  if (count == 0)
    return {};
  Spot spot = ToSpot(from);
  auto blockAt = [&](const Spot &s) -> const Block & {
    return m_Chapters[s.Chapter].Blocks[s.Block];
  };
  auto paragraphOf = [&](const Spot &s) { return ToPosition(s).Paragraph; };
  auto spotOf = [&](uint32_t paragraph, uint32_t offset) {
    return ToSpot({paragraph, offset});
  };
  auto endOf = [&](uint32_t paragraph) {
    Spot s = spotOf(paragraph, 0);
    s.Offset = static_cast<uint32_t>(blockAt(s).Text.size());
    return s;
  };
  auto startOf = [&](uint32_t paragraph) {
    Spot s = spotOf(paragraph, 0);
    s.Offset = blockAt(s).Lead;
    return s;
  };
  const Block &block = blockAt(spot);
  const std::string &text = block.Text;
  const uint32_t paragraph = paragraphOf(spot);
  const char *data = text.c_str();
  // After a space at the end: Left goes to the end of the text, and
  // anything else as from there.
  if (spot.Offset > text.size()) {
    spot.Offset = static_cast<uint32_t>(text.size());
    if (move == CaretMove::Left || move == CaretMove::WordLeft)
      return ToPosition(spot);
  }

  switch (move) {
  case CaretMove::Left:
    if (spot.Offset > block.Lead) {
      spot.Offset = static_cast<uint32_t>(g_utf8_prev_char(data + spot.Offset) - data);
      return ToPosition(spot);
    }
    return paragraph > 0 ? ToPosition(endOf(paragraph - 1)) : ToPosition(spot);
  case CaretMove::Right:
    if (spot.Offset < text.size()) {
      spot.Offset = static_cast<uint32_t>(g_utf8_next_char(data + spot.Offset) - data);
      return ToPosition(spot);
    }
    return paragraph + 1 < count ? ToPosition(startOf(paragraph + 1)) : ToPosition(spot);
  case CaretMove::WordLeft: {
    if (spot.Offset <= block.Lead)
      return paragraph > 0 ? ToPosition(endOf(paragraph - 1)) : ToPosition(spot);
    const char *p = data + spot.Offset;
    // Back over what isn't a word, then over the word.
    while (p > data + block.Lead &&
           !IsWordChar(g_utf8_get_char(g_utf8_prev_char(p))))
      p = g_utf8_prev_char(p);
    while (p > data + block.Lead && IsWordChar(g_utf8_get_char(g_utf8_prev_char(p))))
      p = g_utf8_prev_char(p);
    spot.Offset = static_cast<uint32_t>(p - data);
    return ToPosition(spot);
  }
  case CaretMove::WordRight: {
    if (spot.Offset >= text.size())
      return paragraph + 1 < count ? ToPosition(startOf(paragraph + 1)) : ToPosition(spot);
    const char *p = data + spot.Offset, *end = data + text.size();
    while (p < end && IsWordChar(g_utf8_get_char(p)))
      p = g_utf8_next_char(p);
    while (p < end && !IsWordChar(g_utf8_get_char(p)))
      p = g_utf8_next_char(p);
    spot.Offset = static_cast<uint32_t>(p - data);
    return ToPosition(spot);
  }
  case CaretMove::ParagraphStart:
    return ToPosition(startOf(paragraph));
  case CaretMove::ParagraphEnd:
    return ToPosition(endOf(paragraph));
  case CaretMove::Start:
    return ToPosition(startOf(0));
  case CaretMove::End:
    return ToPosition(endOf(count - 1));
  default:
    break;
  }

  // By lines: the block's layout.
  if (block.Kind != BlockKind::Text) {
    if (move == CaretMove::Up)
      return paragraph > 0 ? ToPosition(endOf(paragraph - 1)) : ToPosition(spot);
    if (move == CaretMove::Down)
      return paragraph + 1 < count ? ToPosition(startOf(paragraph + 1))
                                   : ToPosition(spot);
    return ToPosition(spot);
  }
  PangoLayout *layout = LayoutOf(spot.Chapter, spot.Block);
  int line = 0, lineX = 0;
  pango_layout_index_to_line_x(layout, static_cast<int>(spot.Offset), FALSE, &line,
                               &lineX);
  const int lines = pango_layout_get_line_count(layout);
  auto lineEnds = [&](int index, uint32_t &start, uint32_t &end) {
    PangoLayoutLine *l = pango_layout_get_line_readonly(layout, index);
    start = static_cast<uint32_t>(l->start_index);
    end = static_cast<uint32_t>(l->start_index + l->length);
    // Not after the space or line break it wrapped at.
    if (index + 1 < lines)
      while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\n'))
        --end;
    else
      while (end > start && text[end - 1] == '\n')
        --end;
  };
  if (move == CaretMove::LineStart || move == CaretMove::LineEnd) {
    uint32_t start = 0, end = 0;
    lineEnds(line, start, end);
    spot.Offset = move == CaretMove::LineStart ? std::max(start, block.Lead) : end;
    return ToPosition(spot);
  }
  // Up and down, keeping to x: in this block, or the one before or after.
  auto onLine = [&](const Spot &in, int index, bool last) -> TextPosition {
    const Block &b = blockAt(in);
    if (b.Kind != BlockKind::Text)
      return ToPosition({in.Chapter, in.Block, 0});
    PangoLayout *l = LayoutOf(in.Chapter, in.Block);
    const int n = pango_layout_get_line_count(l);
    if (last)
      index = n - 1;
    index = std::clamp(index, 0, n - 1);
    // The block's left on its page.
    Where where;
    float left = 0;
    if (Locate({in.Chapter, in.Block, b.Lead}, where) && where.Item)
      left = where.Item->X;
    PangoLayoutLine *pl = pango_layout_get_line_readonly(l, index);
    int idx = 0, trailing = 0;
    pango_layout_line_x_to_index(pl, static_cast<int>((x - left) * PANGO_SCALE), &idx,
                                 &trailing);
    const char *d = b.Text.c_str();
    uint32_t offset = static_cast<uint32_t>(idx);
    for (int t = 0; t < trailing && offset < b.Text.size(); ++t)
      offset = static_cast<uint32_t>(g_utf8_next_char(d + offset) - d);
    uint32_t start = static_cast<uint32_t>(pl->start_index), end = 0;
    end = static_cast<uint32_t>(pl->start_index + pl->length);
    if (index + 1 < n)
      while (end > start && (d[end - 1] == ' ' || d[end - 1] == '\n'))
        --end;
    offset = std::clamp(offset, std::max(start, b.Lead), std::max(end, b.Lead));
    return ToPosition({in.Chapter, in.Block, offset});
  };
  if (move == CaretMove::Up) {
    if (line > 0)
      return onLine(spot, line - 1, false);
    return paragraph > 0 ? onLine(spotOf(paragraph - 1, 0), 0, true) : ToPosition(spot);
  }
  if (move == CaretMove::Down) {
    if (line + 1 < lines)
      return onLine(spot, line + 1, false);
    return paragraph + 1 < count ? onLine(spotOf(paragraph + 1, 0), 0, false)
                                 : ToPosition(spot);
  }
  (void)lineX;
  (void)ToPoints;
  return ToPosition(spot);
}

DocumentCore::FlowStyle EditBook::StyleAt(TextPosition at) {
  FlowStyle style;
  if (ParagraphCount() == 0)
    return style;
  const Spot spot = ToSpot(at);
  const Block &block = m_Chapters[spot.Chapter].Blocks[spot.Block];
  style.Kind = KindOf(block);
  switch (block.TextAlign) {
  case Align::Center: style.Align = DocumentCore::TextAlign::Center; break;
  case Align::End: style.Align = DocumentCore::TextAlign::Right; break;
  case Align::Justify: style.Align = DocumentCore::TextAlign::Justify; break;
  default: style.Align = DocumentCore::TextAlign::Left; break;
  }
  // The text just before the caret, as a word processor does.
  const uint32_t o = spot.Offset > block.Lead ? spot.Offset - 1 : spot.Offset;
  for (const Span &span : block.Spans)
    if (span.Start <= o && o < span.End) {
      style.Bold = span.Bold;
      style.Italic = span.Italic;
      break;
    }
  return style;
}

} // namespace EPUBEdit
