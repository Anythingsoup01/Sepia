#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/DOCXTemplates.h"
#include "DOCXEdit/Wml.h"

#include <map>
#include <set>

#include "DOCX/Xml.h"

#include <glib.h>
#include <libxml/tree.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <system_error>
#include <unistd.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace DOCXEdit {

using DocumentCore::CaretMove;
using DocumentCore::FlowStyle;
using DocumentCore::OpenError;
using DocumentCore::PageRect;
using DocumentCore::ParagraphKind;
using DOCX::Paragraph;

// Undo steps kept; the oldest go first.
static constexpr size_t MaxSteps = 200;

static float ToPoints(int units) { return static_cast<float>(units) / PANGO_SCALE; }

std::unique_ptr<EditDocument> EditDocument::Open(const std::filesystem::path &path,
                                                 OpenError &error, std::string &message) {
  std::unique_ptr<EditDocument> doc(new EditDocument());
  doc->m_Path = path;
  if (!doc->m_Package.Open(path, error, message))
    return nullptr;
  EditDocument *self = doc.get();
  doc->m_Package.KeepParsed([self](const std::string &part) { return self->Doc(part); });
  if (!DOCX::ReadBody(doc->m_Package, doc->m_Body, message, true)) {
    error = OpenError::InvalidFormat;
    return nullptr;
  }
  doc->Paginate();
  doc->m_Editable.clear();
  doc->MainParagraphs(doc->m_Body.Main, doc->m_Editable);
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  return doc;
}

std::unique_ptr<EditDocument> EditDocument::Create(const DocumentCore::NewDocument &spec,
                                                   OpenError &error, std::string &message) {
  if (!spec.Sources.empty()) {
    error = OpenError::Unsupported;
    message = "Word documents can't be combined yet";
    return nullptr;
  }
  const std::string bytes = Templates::Build(spec.Template, spec.Paper);
  // Written to a file of its own and opened as any document is. The file
  // goes straight away: the package keeps it open, and saving copies what
  // wasn't changed from it.
  std::error_code ec;
  std::string name = (std::filesystem::temp_directory_path(ec) / "sepia-new-XXXXXX.docx").string();
  const int fd = mkstemps(name.data(), 5);
  if (fd < 0) {
    error = OpenError::Unknown;
    message = "A new document couldn't be made: there's nowhere to write it";
    return nullptr;
  }
  const bool written = write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
  close(fd);
  std::unique_ptr<EditDocument> doc;
  if (written)
    doc = Open(name, error, message);
  std::filesystem::remove(name, ec);
  if (!doc) {
    if (error == OpenError::None)
      error = OpenError::Unknown;
    if (message.empty())
      message = "A new document couldn't be made";
    return nullptr;
  }
  doc->m_Path.clear();
  return doc;
}

EditDocument::~EditDocument() {
  for (Step &step : m_Undo)
    FreeStep(step);
  for (Step &step : m_Redo)
    FreeStep(step);
  for (auto &[part, doc] : m_Docs)
    if (doc)
      xmlFreeDoc(doc);
}

// ---------------------------------------------------------------------------
// Parts

xmlDoc *EditDocument::Doc(const std::string &part) {
  if (part.empty())
    return nullptr;
  if (auto it = m_Docs.find(part); it != m_Docs.end())
    return it->second;
  xmlDoc *doc = nullptr;
  if (auto bytes = m_Package.Read(part))
    doc = DOCX::Parse(*bytes);
  m_Docs[part] = doc;
  return doc;
}

void EditDocument::Refresh() {
  m_Package.ForgetRelationships();
  std::string message;
  // Paragraphs the edit didn't change keep their layouts: those in an
  // element it didn't touch, with the same text (a list's numbers change).
  std::map<std::pair<xmlNode *, int>, uint32_t> before;
  std::vector<std::string> texts;
  if (!m_LayoutAll) {
    std::set<xmlNode *> gone(m_Removed.begin(), m_Removed.end());
    std::map<xmlNode *, int> pieces;
    texts.reserve(m_Body.Paragraphs.size());
    for (uint32_t i = 0; i < m_Body.Paragraphs.size(); ++i) {
      const Paragraph &p = m_Body.Paragraphs[i];
      texts.push_back(p.Text);
      if (p.Element && !m_Changed.count(p.Element) && !gone.count(p.Element))
        before[{p.Element, pieces[p.Element]++}] = i;
    }
  }
  std::vector<Laid> laid = std::move(m_Laid);
  m_Laid.clear();
  DOCX::ReadBody(m_Package, m_Body, message, true);
  if (!before.empty()) {
    m_Carried.assign(m_Body.Paragraphs.size(), Laid());
    std::map<xmlNode *, int> pieces;
    for (uint32_t i = 0; i < m_Body.Paragraphs.size(); ++i) {
      const Paragraph &p = m_Body.Paragraphs[i];
      if (!p.Element)
        continue;
      auto it = before.find({p.Element, pieces[p.Element]++});
      if (it != before.end() && it->second < laid.size() && texts[it->second] == p.Text)
        m_Carried[i] = std::move(laid[it->second]);
    }
  }
  m_Changed.clear();
  m_Removed.clear();
  m_LayoutAll = false;
  Wml::WatchRemoved(nullptr);
  Paginate();
  m_Editable.clear();
  MainParagraphs(m_Body.Main, m_Editable);
}

// ---------------------------------------------------------------------------
// Undo

EditDocument::Step &EditDocument::Begin(bool typing, bool &newStep) {
  if (typing && m_Typing && !m_Undo.empty() && m_Undo.back().Typing) {
    newStep = false;
    // It changes again: a saved document that's typed in is changed.
    if (m_Undo.back().Id == m_SavedId)
      m_Undo.back().Id = m_NextId++;
    Wml::WatchRemoved(&m_Removed);
    return m_Undo.back();
  }
  newStep = true;
  ++m_Steps;
  Wml::WatchRemoved(&m_Removed);
  Step step;
  step.Id = m_NextId++;
  step.Typing = typing;
  m_Undo.push_back(std::move(step));
  return m_Undo.back();
}

void EditDocument::Touch(const std::string &part) {
  // Styles, lists...: what changes can be anywhere.
  if (part != MainPart())
    m_LayoutAll = true;
  Step &step = m_Undo.back();
  m_Dirty.insert(part);
  if (step.Docs.count(part))
    return;
  xmlDoc *doc = Doc(part);
  step.Docs[part] = doc ? xmlCopyDoc(doc, 1) : nullptr;
}

void EditDocument::Commit(bool newStep) {
  for (Step &step : m_Redo)
    FreeStep(step);
  m_Redo.clear();
  m_Typing = m_Undo.back().Typing;
  if (newStep && m_Undo.size() > MaxSteps) {
    FreeStep(m_Undo.front());
    m_Undo.erase(m_Undo.begin());
  }
  Refresh();
}

void EditDocument::Abandon(bool newStep) {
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

void EditDocument::FreeStep(Step &step) {
  for (auto &[part, doc] : step.Docs)
    if (doc)
      xmlFreeDoc(doc);
  step.Docs.clear();
}

void EditDocument::Exchange(Step &step) {
  m_LayoutAll = true; // Every element is another one now
  for (auto &[part, doc] : step.Docs) {
    xmlDoc *current = m_Docs[part];
    m_Docs[part] = doc;
    doc = current;
    m_Dirty.insert(part);
  }
  Refresh();
}

bool EditDocument::Undo(std::string &error) {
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

bool EditDocument::Redo(std::string &error) {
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

bool EditDocument::Save(const std::filesystem::path &path, bool copy, std::string &error) {
  DocumentCore::ZipWriter zip;
  std::set<std::string> written;
  auto add = [&](const std::string &name) {
    if (written.count(name))
      return true;
    written.insert(name);
    if (m_Dirty.count(name)) {
      auto it = m_Docs.find(name);
      if (it != m_Docs.end() && it->second) {
        zip.Add(name, Wml::Serialize(it->second));
        return true;
      }
      if (it != m_Docs.end())
        return true; // Taken out
    }
    DocumentCore::ZipRaw raw;
    return m_Package.Files().Raw(name, raw) && (zip.AddRaw(name, raw), true);
  };
  for (const std::string &name : m_Package.Files().Names())
    if (!add(name)) {
      error = "Part of the document (" + name + ") couldn't be read to save it";
      return false;
    }
  // Parts that are new.
  for (const std::string &name : m_Dirty)
    add(name);
  std::string bytes;
  if (!zip.Finish(bytes)) {
    error = "The document is too big to save";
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
      error = "The document couldn't be written to " + path.string();
      return false;
    }
  }
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::filesystem::remove(temp, ec);
    error = "The document couldn't be saved: " + ec.message();
    return false;
  }
  if (copy)
    return true;

  // The package is what was just written; the parts kept parsed stay as
  // they are, and are what it has in it now.
  bytes.clear();
  bytes.shrink_to_fit();
  OpenError openError = OpenError::None;
  std::string message;
  if (!m_Package.Open(path, openError, message)) {
    error = "The document was saved, but couldn't be read back from " + path.string();
    return false;
  }
  m_Dirty.clear();
  m_Path = path;
  m_SavedId = TopId();
  m_Typing = false;
  return true;
}

// ---------------------------------------------------------------------------
// Positions

TextPosition EditDocument::Clamp(TextPosition at) const {
  if (m_Editable.empty())
    return {};
  at.Paragraph = std::min(at.Paragraph, Count() - 1);
  const Paragraph &p = Para(at.Paragraph);
  at.Offset = std::clamp<uint32_t>(at.Offset, p.Lead, static_cast<uint32_t>(p.Text.size()));
  // Never inside a character.
  while (at.Offset > p.Lead && at.Offset < p.Text.size() &&
         (static_cast<unsigned char>(p.Text[at.Offset]) & 0xC0) == 0x80)
    --at.Offset;
  return at;
}

bool EditDocument::Locate(uint32_t k, uint32_t offset, Where &out) {
  if (k >= Count())
    return false;
  const uint32_t model = m_Editable[k];
  if (model >= m_Places.size() || m_Places[model].empty())
    return false;
  // Laid out as it's placed (before its layout is asked for).
  const auto places = m_Places[model];
  LaidFor(m_Pages[places.front().first].Content.Items[places.front().second]);
  PangoLayout *layout = LayoutOf(model);
  int line = 0, x = 0;
  pango_layout_index_to_line_x(layout, static_cast<int>(offset), FALSE, &line, &x);
  PangoRectangle pos;
  pango_layout_index_to_pos(layout, static_cast<int>(offset), &pos);
  // The item with that line; the last, if none has.
  auto chosen = places.back();
  for (const auto &place : places) {
    const Placed &item = m_Pages[place.first].Content.Items[place.second];
    if (line < static_cast<int>(item.First + item.Count)) {
      chosen = place;
      break;
    }
  }
  const Placed &item = m_Pages[chosen.first].Content.Items[chosen.second];
  const Laid &laid = m_Laid[model];
  line = std::clamp(line, static_cast<int>(item.First),
                    static_cast<int>(item.First + item.Count) - 1);
  out.Page = chosen.first;
  out.Item = &item;
  out.Line = line;
  out.X = item.X + laid.X + ToPoints(pos.x);
  out.Top = LineTop(item, laid, line);
  out.Bottom = out.Top + laid.Lines[static_cast<size_t>(line)].Height;
  return true;
}

bool EditDocument::PositionAt(uint32_t page, DocumentCore::Point point, TextPosition &out) {
  if (page >= m_Pages.size() || m_Editable.empty())
    return false;
  // The editable paragraphs' indices, by their index in m_Body.
  std::map<uint32_t, uint32_t> editable;
  for (uint32_t k = 0; k < Count(); ++k)
    editable[m_Editable[k]] = k;
  // The nearest item of the page's text: its lines, or beside them.
  const Placed *best = nullptr;
  float bestDistance = 1e30f;
  for (const Placed &item : m_Pages[page].Content.Items) {
    if (!editable.count(item.Para))
      continue;
    const Laid &laid = LaidFor(item);
    const float top = item.Y;
    const float bottom = LineTop(item, laid, static_cast<int>(item.First + item.Count - 1)) +
                         laid.Lines[item.First + item.Count - 1].Height;
    const float left = item.X + laid.X, right = left + laid.Width;
    const float dy = point.Y < top ? top - point.Y : point.Y > bottom ? point.Y - bottom : 0;
    const float dx = point.X < left ? left - point.X : point.X > right ? point.X - right : 0;
    const float distance = dy * 4 + dx; // Lines above and below matter more
    if (distance < bestDistance) {
      bestDistance = distance;
      best = &item;
    }
  }
  if (!best)
    return false;
  const Placed item = *best;
  const Laid &laid = LaidFor(item);
  int line = static_cast<int>(item.First);
  for (uint32_t l = item.First; l < item.First + item.Count; ++l)
    if (point.Y >= LineTop(item, laid, static_cast<int>(l)))
      line = static_cast<int>(l);
  PangoLayout *layout = LayoutOf(item.Para);
  PangoLayoutLine *pl = pango_layout_get_line_readonly(layout, line);
  if (!pl)
    return false;
  const float x = point.X - item.X - laid.X - laid.Lines[static_cast<size_t>(line)].X;
  int index = 0, trailing = 0;
  pango_layout_line_x_to_index(pl, static_cast<int>(x * PANGO_SCALE), &index, &trailing);
  const std::string &text = m_Body.Paragraphs[item.Para].Text;
  uint32_t offset = static_cast<uint32_t>(index);
  for (int t = 0; t < trailing && offset < text.size(); ++t)
    offset = static_cast<uint32_t>(g_utf8_next_char(text.c_str() + offset) - text.c_str());
  uint32_t start = 0, end = 0;
  LineEnds(item.Para, line, start, end);
  offset = std::clamp(offset, start, std::max(start, end));
  out = Clamp({editable[item.Para], offset});
  return true;
}

bool EditDocument::CaretAt(TextPosition at, uint32_t &page, DocumentCore::Rect &caret) {
  if (m_Editable.empty())
    return false;
  at = Clamp(at);
  Where where;
  if (!Locate(at.Paragraph, at.Offset, where))
    return false;
  page = where.Page;
  caret = {where.X - 0.5f, where.Top, where.X + 0.5f, where.Bottom};
  return true;
}

void EditDocument::LineEnds(uint32_t model, int line, uint32_t &start, uint32_t &end) {
  PangoLayout *layout = LayoutOf(model);
  const int lines = pango_layout_get_line_count(layout);
  line = std::clamp(line, 0, std::max(0, lines - 1));
  PangoLayoutLine *l = pango_layout_get_line_readonly(layout, line);
  const std::string &text = m_Body.Paragraphs[model].Text;
  start = l ? static_cast<uint32_t>(l->start_index) : 0;
  end = l ? static_cast<uint32_t>(l->start_index + l->length) : 0;
  end = std::min<uint32_t>(end, static_cast<uint32_t>(text.size()));
  // Not after the space or line break it wrapped at.
  auto breaks = [&](uint32_t e) {
    return text[e - 1] == ' ' ||
           (e >= 3 && text.compare(e - 3, 3, "\xE2\x80\xA8") == 0);
  };
  if (line + 1 < lines)
    while (end > start && breaks(end))
      end -= text[end - 1] == ' ' ? 1 : 3;
  start = std::max(start, m_Body.Paragraphs[model].Lead);
  end = std::max(end, start);
}

TextPosition EditDocument::OnLine(uint32_t k, int line, bool last, float x) {
  const uint32_t model = m_Editable[k];
  PangoLayout *layout = LayoutOf(model);
  const int n = pango_layout_get_line_count(layout);
  if (last)
    line = n - 1;
  line = std::clamp(line, 0, std::max(0, n - 1));
  // The paragraph's left on the page its line is on.
  float left = 0, lineX = 0;
  for (const auto &[page, index] : m_Places[model]) {
    const Placed &item = m_Pages[page].Content.Items[index];
    if (line < static_cast<int>(item.First) || line >= static_cast<int>(item.First + item.Count))
      continue;
    const Laid &laid = LaidFor(item);
    left = item.X + laid.X;
    lineX = laid.Lines[static_cast<size_t>(line)].X;
  }
  layout = LayoutOf(model);
  PangoLayoutLine *pl = pango_layout_get_line_readonly(layout, line);
  if (!pl)
    return Clamp({k, 0});
  int index = 0, trailing = 0;
  pango_layout_line_x_to_index(pl, static_cast<int>((x - left - lineX) * PANGO_SCALE), &index,
                               &trailing);
  const std::string &text = m_Body.Paragraphs[model].Text;
  uint32_t offset = static_cast<uint32_t>(index);
  for (int t = 0; t < trailing && offset < text.size(); ++t)
    offset = static_cast<uint32_t>(g_utf8_next_char(text.c_str() + offset) - text.c_str());
  uint32_t start = 0, end = 0;
  LineEnds(model, line, start, end);
  return Clamp({k, std::clamp(offset, start, end)});
}

static bool IsWordChar(gunichar c) {
  return g_unichar_isalnum(c) || c == '\'' || c == 0x2019 || c == '_';
}

TextPosition EditDocument::Move(TextPosition from, CaretMove move, float x) {
  if (m_Editable.empty())
    return {};
  from = Clamp(from);
  const uint32_t k = from.Paragraph, count = Count();
  const Paragraph &p = Para(k);
  const std::string &text = p.Text;
  const char *data = text.c_str();
  const uint32_t lead = p.Lead, size = static_cast<uint32_t>(text.size());
  auto startOf = [&](uint32_t i) { return TextPosition{i, Para(i).Lead}; };
  auto endOf = [&](uint32_t i) {
    return TextPosition{i, static_cast<uint32_t>(Para(i).Text.size())};
  };
  switch (move) {
  case CaretMove::Left:
    if (from.Offset > lead)
      return {k, static_cast<uint32_t>(g_utf8_prev_char(data + from.Offset) - data)};
    return k > 0 ? endOf(k - 1) : from;
  case CaretMove::Right:
    if (from.Offset < size)
      return {k, static_cast<uint32_t>(g_utf8_next_char(data + from.Offset) - data)};
    return k + 1 < count ? startOf(k + 1) : from;
  case CaretMove::WordLeft: {
    if (from.Offset <= lead)
      return k > 0 ? endOf(k - 1) : from;
    const char *c = data + from.Offset;
    while (c > data + lead && !IsWordChar(g_utf8_get_char(g_utf8_prev_char(c))))
      c = g_utf8_prev_char(c);
    while (c > data + lead && IsWordChar(g_utf8_get_char(g_utf8_prev_char(c))))
      c = g_utf8_prev_char(c);
    return {k, static_cast<uint32_t>(c - data)};
  }
  case CaretMove::WordRight: {
    if (from.Offset >= size)
      return k + 1 < count ? startOf(k + 1) : from;
    const char *c = data + from.Offset, *end = data + size;
    while (c < end && IsWordChar(g_utf8_get_char(c)))
      c = g_utf8_next_char(c);
    while (c < end && !IsWordChar(g_utf8_get_char(c)))
      c = g_utf8_next_char(c);
    return {k, static_cast<uint32_t>(c - data)};
  }
  case CaretMove::ParagraphStart:
    return startOf(k);
  case CaretMove::ParagraphEnd:
    return endOf(k);
  case CaretMove::Start:
    return startOf(0);
  case CaretMove::End:
    return endOf(count - 1);
  default:
    break;
  }
  // By lines.
  const uint32_t model = m_Editable[k];
  PangoLayout *layout = LayoutOf(model);
  int line = 0, lineX = 0;
  pango_layout_index_to_line_x(layout, static_cast<int>(from.Offset), FALSE, &line, &lineX);
  const int lines = pango_layout_get_line_count(layout);
  if (move == CaretMove::LineStart || move == CaretMove::LineEnd) {
    uint32_t start = 0, end = 0;
    LineEnds(model, line, start, end);
    return {k, move == CaretMove::LineStart ? start : end};
  }
  if (move == CaretMove::Up) {
    if (line > 0)
      return OnLine(k, line - 1, false, x);
    return k > 0 ? OnLine(k - 1, 0, true, x) : startOf(k);
  }
  if (move == CaretMove::Down) {
    if (line + 1 < lines)
      return OnLine(k, line + 1, false, x);
    return k + 1 < count ? OnLine(k + 1, 0, false, x) : endOf(k);
  }
  return from;
}

void EditDocument::Rects(TextPosition from, TextPosition to, std::vector<PageRect> &out) {
  out.clear();
  if (m_Editable.empty())
    return;
  if (to < from)
    std::swap(from, to);
  from = Clamp(from);
  to = Clamp(to);
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    const uint32_t model = m_Editable[k];
    const Paragraph &p = m_Body.Paragraphs[model];
    const uint32_t a = k == from.Paragraph ? from.Offset : p.Lead;
    const uint32_t b = k == to.Paragraph ? to.Offset : static_cast<uint32_t>(p.Text.size());
    const bool more = k < to.Paragraph; // The selection goes on past its end
    if (model >= m_Places.size())
      continue;
    for (const auto &[page, index] : m_Places[model]) {
      const Placed item = m_Pages[page].Content.Items[index];
      const Laid &laid = LaidFor(item);
      PangoLayout *layout = LayoutOf(model);
      for (uint32_t l = item.First; l < item.First + item.Count; ++l) {
        PangoLayoutLine *pl = pango_layout_get_line_readonly(layout, static_cast<int>(l));
        if (!pl)
          continue;
        const uint32_t start = static_cast<uint32_t>(pl->start_index);
        const uint32_t end = static_cast<uint32_t>(pl->start_index + pl->length);
        const bool lastLine = l + 1 == laid.Lines.size();
        if (b < start || a > end || (a == end && !lastLine) || (b == start && start != a))
          continue;
        const float left = item.X + laid.X;
        PangoRectangle pos;
        pango_layout_index_to_pos(layout, static_cast<int>(std::max(a, start)), &pos);
        float x0 = left + ToPoints(pos.x);
        float x1;
        if (b > end || (lastLine && more)) {
          PangoRectangle ink, logical;
          pango_layout_line_get_extents(pl, &ink, &logical);
          x1 = left + laid.Lines[l].X + ToPoints(logical.width) + (lastLine && more ? 4.0f : 0.0f);
        } else {
          pango_layout_index_to_pos(layout, static_cast<int>(b), &pos);
          x1 = left + ToPoints(pos.x);
        }
        if (x1 < x0)
          std::swap(x0, x1);
        if (x1 - x0 < 0.5f && !more)
          continue;
        const float top = LineTop(item, laid, static_cast<int>(l));
        out.push_back({page, {x0, top, std::max(x1, x0 + 4.0f * more), top + laid.Lines[l].Height}});
      }
    }
  }
}

std::string EditDocument::GetText(TextPosition from, TextPosition to) {
  if (m_Editable.empty())
    return {};
  if (to < from)
    std::swap(from, to);
  from = Clamp(from);
  to = Clamp(to);
  std::string out;
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    const Paragraph &p = Para(k);
    const uint32_t a = k == from.Paragraph ? from.Offset : p.Lead;
    const uint32_t b = k == to.Paragraph ? to.Offset : static_cast<uint32_t>(p.Text.size());
    if (k > from.Paragraph)
      out += '\n';
    if (b > a)
      out += p.Text.substr(a, b - a);
  }
  // Line breaks as new lines, pictures as nothing.
  std::string clean;
  for (size_t i = 0; i < out.size(); ++i) {
    if (out.compare(i, 3, "\xE2\x80\xA8") == 0) {
      clean += '\n';
      i += 2;
    } else if (out.compare(i, 3, "\xEF\xBF\xBC") == 0) {
      i += 2;
    } else {
      clean += out[i];
    }
  }
  return clean;
}

FlowStyle EditDocument::StyleAt(TextPosition at) {
  FlowStyle style;
  if (m_Editable.empty())
    return style;
  at = Clamp(at);
  const Paragraph &p = Para(at.Paragraph);
  switch (p.Alignment) {
  case DOCX::Align::Center: style.Align = DocumentCore::TextAlign::Center; break;
  case DOCX::Align::End: style.Align = DocumentCore::TextAlign::Right; break;
  case DOCX::Align::Justify:
  case DOCX::Align::Distribute: style.Align = DocumentCore::TextAlign::Justify; break;
  default: style.Align = DocumentCore::TextAlign::Left; break;
  }
  // What kind of paragraph: by its style's name, or its list's marker.
  std::string name = StyleName(p.Style);
  std::transform(name.begin(), name.end(), name.begin(), ::tolower);
  if (name == "heading 1" || name == "title")
    style.Kind = ParagraphKind::Heading1;
  else if (name == "heading 2" || name == "subtitle")
    style.Kind = ParagraphKind::Heading2;
  else if (name == "heading 3")
    style.Kind = ParagraphKind::Heading3;
  else if (name.find("quote") != std::string::npos)
    style.Kind = ParagraphKind::Quote;
  else if (p.Lead > 0) {
    bool numbered = false;
    for (uint32_t i = 0; i < p.Lead; ++i)
      numbered = numbered || std::isalnum(static_cast<unsigned char>(p.Text[i]));
    style.Kind = numbered ? ParagraphKind::Numbered : ParagraphKind::Bullet;
  } else if (p.Outline >= 0)
    style.Kind = ParagraphKind::Other;
  // The text just before the caret, as a word processor does.
  const uint32_t o = at.Offset > p.Lead ? at.Offset - 1 : at.Offset;
  for (const DOCX::Span &span : p.Spans)
    if (span.Start <= o && o < span.End) {
      style.Bold = span.Bold;
      style.Italic = span.Italic;
      break;
    }
  return style;
}

} // namespace DOCXEdit
