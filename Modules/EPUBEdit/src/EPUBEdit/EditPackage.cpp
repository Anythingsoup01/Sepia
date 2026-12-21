#include "EPUBEdit/Dom.h"
#include "EPUBEdit/EditBook.h"

#include <glib.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <functional>

namespace EPUBEdit {

using namespace EPUB;

static const char *DcNamespace = "http://purl.org/dc/elements/1.1/";

static std::string Lower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

static std::string Trim(const std::string &s) {
  const size_t a = s.find_first_not_of(" \t\r\n\f");
  if (a == std::string::npos)
    return {};
  return s.substr(a, s.find_last_not_of(" \t\r\n\f") - a + 1);
}

// ---------------------------------------------------------------------------
// The package

xmlNode *EditBook::Metadata() {
  xmlDoc *opf = Opf();
  xmlNode *root = opf ? xmlDocGetRootElement(opf) : nullptr;
  for (xmlNode *c = root ? root->children : nullptr; c; c = c->next)
    if (Dom::Is(c, "metadata"))
      return c;
  return nullptr;
}

xmlNode *EditBook::ManifestItemFor(const std::string &path) {
  xmlDoc *opf = Opf();
  if (!opf)
    return nullptr;
  std::vector<xmlNode *> all;
  Dom::Elements(xmlDocGetRootElement(opf), all);
  for (xmlNode *e : all)
    if (Dom::Is(e, "item") &&
        ResolvePath(m_Book.PackagePath(), Dom::Attribute(e, "href")) == path)
      return e;
  return nullptr;
}

std::string EditBook::NewFilePath(const std::string &beside, const std::string &extension) {
  const size_t dot = beside.rfind('.');
  const std::string stem = dot == std::string::npos ? beside : beside.substr(0, dot);
  for (int n = 2;; ++n) {
    const std::string path = stem + "-" + std::to_string(n) + extension;
    if (!m_Book.Files().Has(path) && !m_Docs.count(path) && !m_Overlay.count(path) &&
        !ManifestItemFor(path))
      return path;
  }
}

std::string EditBook::NewManifestId(const std::string &base) {
  xmlDoc *opf = Opf();
  std::set<std::string> used;
  std::vector<xmlNode *> all;
  if (opf)
    Dom::Elements(xmlDocGetRootElement(opf), all);
  for (xmlNode *e : all)
    used.insert(Dom::Attribute(e, "id"));
  for (int n = 1;; ++n) {
    const std::string id = base + "-" + std::to_string(n);
    if (!used.count(id))
      return id;
  }
}

static xmlNode *DcElement(xmlNode *metadata, const char *name) {
  for (xmlNode *c = metadata ? metadata->children : nullptr; c; c = c->next)
    if (Dom::Is(c, name))
      return c;
  return nullptr;
}

DocumentCore::BookInfo EditBook::GetInfo() {
  DocumentCore::BookInfo info;
  xmlNode *metadata = Metadata();
  info.Title = Trim(Dom::Content(DcElement(metadata, "title")));
  info.Author = Trim(Dom::Content(DcElement(metadata, "creator")));
  info.Language = Trim(Dom::Content(DcElement(metadata, "language")));
  return info;
}

bool EditBook::SetInfo(const DocumentCore::BookInfo &info, std::string &error) {
  xmlNode *metadata = Metadata();
  if (!metadata) {
    error = "The book's details couldn't be found to change them";
    return false;
  }
  const DocumentCore::BookInfo now = GetInfo();
  const DocumentCore::BookInfo want{Trim(info.Title), Trim(info.Author),
                                    Trim(info.Language)};
  if (want.Title.empty()) {
    error = "A book needs a title";
    return false;
  }
  if (now.Title == want.Title && now.Author == want.Author &&
      now.Language == want.Language)
    return true;
  bool newStep = false;
  Begin(false, newStep);
  TouchStructure();
  Touch(m_Book.PackagePath());
  metadata = Metadata();
  xmlNs *dc = xmlSearchNsByHref(metadata->doc, metadata,
                                reinterpret_cast<const xmlChar *>(DcNamespace));
  auto set = [&](const char *name, const std::string &value) {
    xmlNode *e = DcElement(metadata, name);
    if (value.empty()) {
      if (e) {
        Dom::Unlink(e);
        xmlFreeNode(e);
      }
      return;
    }
    if (!e) {
      e = xmlNewDocNode(metadata->doc, dc, reinterpret_cast<const xmlChar *>(name),
                        nullptr);
      Dom::Append(e, metadata);
    }
    while (e->children) {
      xmlNode *child = e->children;
      Dom::Unlink(child);
      xmlFreeNode(child);
    }
    Dom::Append(Dom::NewText(metadata->doc, value), e);
  };
  set("title", want.Title);
  set("creator", want.Author);
  if (!want.Language.empty())
    set("language", want.Language);
  m_Book.SetTitle(want.Title);
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Cleaning up

bool EditBook::Clean(DocumentCore::Cleanup what, size_t &changed, std::string &out) {
  changed = 0;
  std::string error;
  switch (what) {
  case DocumentCore::Cleanup::JoinBrokenLines:
    changed = JoinBrokenLines(error);
    break;
  case DocumentCore::Cleanup::PlainFonts:
    changed = PlainFonts();
    break;
  case DocumentCore::Cleanup::RebuildContents:
    changed = RebuildContents(error);
    break;
  }
  if (!error.empty())
    out = error;
  return error.empty();
}

static bool EndsSentence(const std::string &text) {
  const std::string t = Trim(text);
  if (t.empty())
    return true;
  const char *end = t.c_str() + t.size();
  const gunichar c = g_utf8_get_char(g_utf8_prev_char(end));
  // Full stops, question and exclamation marks, colons, closing quotes and
  // brackets, dashes and ellipses end things; letters and commas don't.
  static const gunichar enders[] = {'.', '!', '?', ':', ';', '"', ')', ']',
                                    0x201D, 0x2019, 0x00BB, 0x2026, 0x2014};
  return std::find(std::begin(enders), std::end(enders), c) != std::end(enders);
}

static bool StartsLower(const std::string &text, size_t from = 0) {
  const char *p = text.c_str() + from;
  while (*p == ' ')
    ++p;
  if (!*p)
    return false;
  return g_unichar_islower(g_utf8_get_char(p));
}

size_t EditBook::JoinBrokenLines(std::string &error) {
  (void)error;
  size_t joins = 0;
  bool newStep = false;
  bool begun = false;
  std::vector<uint32_t> changed;
  for (uint32_t c = 0; c < m_Chapters.size(); ++c) {
    if (!ChapterDoc(c))
      continue;
    auto &blocks = m_Chapters[c].Blocks;
    // Paragraphs: one that doesn't end a sentence, then one beside it that
    // starts in lower case.
    std::vector<uint32_t> pairs;
    for (uint32_t k = 0; k + 1 < blocks.size(); ++k) {
      const Block &a = blocks[k], &b = blocks[k + 1];
      if (a.Kind != BlockKind::Text || b.Kind != BlockKind::Text || !a.From.Whole ||
          !b.From.Whole || a.Lead || b.Lead)
        continue;
      if (!(Dom::Is(a.From.Element, "p") || Dom::Is(a.From.Element, "div")) ||
          !(Dom::Is(b.From.Element, "p") || Dom::Is(b.From.Element, "div")))
        continue;
      xmlNode *next = a.From.Element->next;
      while (next && next->type != XML_ELEMENT_NODE)
        next = next->next;
      if (next != b.From.Element)
        continue;
      if (!EndsSentence(a.Text) && StartsLower(b.Text))
        pairs.push_back(k);
    }
    // Line breaks in the middle of a sentence, in long lines.
    struct Break {
      uint32_t Block;
      xmlNode *Node;
      bool Hyphen;
    };
    std::vector<Break> breaks;
    for (uint32_t k = 0; k < blocks.size(); ++k) {
      const Block &block = blocks[k];
      for (const TextPiece &piece : block.Pieces) {
        if (!piece.Node || !Dom::Is(piece.Node, "br") || piece.Start == 0)
          continue;
        const size_t lineStart = block.Text.rfind('\n', piece.Start - 1);
        const std::string line = block.Text.substr(
            lineStart == std::string::npos ? 0 : lineStart + 1,
            piece.Start - (lineStart == std::string::npos ? 0 : lineStart + 1));
        if (g_utf8_strlen(line.c_str(), -1) < 40 || EndsSentence(line) ||
            !StartsLower(block.Text, piece.End))
          continue;
        breaks.push_back({k, piece.Node, Trim(line).back() == '-'});
      }
    }
    if (pairs.empty() && breaks.empty())
      continue;
    if (!begun) {
      Begin(false, newStep);
      begun = true;
    }
    Touch(m_Book.Spine()[c].Path);
    changed.push_back(c);
    xmlDoc *doc = ChapterDoc(c);
    for (const Break &br : breaks) {
      xmlNode *text = Dom::NewText(doc, br.Hyphen ? "" : " ");
      Dom::InsertBefore(text, br.Node);
      Dom::Unlink(br.Node);
      xmlFreeNode(br.Node);
      ++joins;
    }
    std::vector<xmlNode *> freed;
    for (auto it = pairs.rbegin(); it != pairs.rend(); ++it) {
      Block &a = blocks[*it];
      Block &b = blocks[*it + 1];
      const std::string t = Trim(a.Text);
      JoinBlocks(a, b, freed, !t.empty() && t.back() == '-' ? "" : " ");
      ++joins;
    }
    for (xmlNode *n : freed)
      xmlFreeNode(n);
  }
  if (!begun)
    return 0;
  for (uint32_t c : changed)
    Refresh(c);
  Reindex();
  Commit(newStep);
  return joins;
}

// ---- Fonts

// Whether a font size in a rule for these selectors is one for body text,
// to take out: about the text's own size, in a rule that isn't for
// headings or small print.
static bool IsBodySize(const std::string &selectors, const std::string &value) {
  const std::string s = Lower(selectors);
  static const char *keep[] = {"h1", "h2", "h3", "h4", "h5", "h6", "sup", "sub",
                               "small", "big", "title", "head", "caption", "footnote"};
  for (const char *k : keep)
    if (s.find(k) != std::string::npos)
      return false;
  const std::string v = Lower(Trim(value));
  if (v == "medium" || v == "small" || v == "x-small" || v == "smaller" || v == "1em" ||
      v == "100%" || v == "inherit" || v == "initial")
    return true;
  char *end = nullptr;
  const double number = std::strtod(v.c_str(), &end);
  const std::string unit = Trim(end ? std::string(end) : std::string());
  if (unit == "em" || unit == "rem")
    return number >= 0.7 && number <= 1.3;
  if (unit == "%")
    return number >= 70 && number <= 130;
  if (unit == "pt")
    return number >= 8 && number <= 16;
  if (unit == "px")
    return number >= 10 && number <= 21;
  return false;
}

// A declaration block's text without its typeface (and body text size)
// declarations.
static std::string StripDeclarations(const std::string &block, const std::string &selectors,
                                     size_t &removed) {
  std::string out;
  size_t start = 0;
  int depth = 0;
  char quote = 0;
  auto flush = [&](size_t end) {
    const std::string declaration = block.substr(start, end - start);
    const size_t colon = declaration.find(':');
    if (colon != std::string::npos) {
      const std::string property = Lower(Trim(declaration.substr(0, colon)));
      const std::string value = declaration.substr(colon + 1);
      if (property == "font-family" || property == "font" ||
          (property == "font-size" && IsBodySize(selectors, value))) {
        ++removed;
        return;
      }
    }
    if (!Trim(declaration).empty()) {
      out += declaration;
      out += ';';
    }
  };
  for (size_t i = 0; i < block.size(); ++i) {
    const char c = block[i];
    if (quote) {
      if (c == quote)
        quote = 0;
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '(') {
      ++depth;
    } else if (c == ')') {
      depth = std::max(0, depth - 1);
    } else if (c == ';' && depth == 0) {
      flush(i);
      start = i + 1;
    }
  }
  flush(block.size());
  return out;
}

// The end of a {...} block starting at open, or npos.
static size_t BlockEnd(const std::string &css, size_t open) {
  int depth = 0;
  char quote = 0;
  for (size_t i = open; i < css.size(); ++i) {
    const char c = css[i];
    if (quote) {
      if (c == '\\')
        ++i;
      else if (c == quote)
        quote = 0;
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') {
      const size_t end = css.find("*/", i + 2);
      if (end == std::string::npos)
        return std::string::npos;
      i = end + 1;
    } else if (c == '{') {
      ++depth;
    } else if (c == '}' && --depth == 0) {
      return i;
    }
  }
  return std::string::npos;
}

static std::string StripFonts(const std::string &css, size_t &removed) {
  std::string out;
  size_t i = 0;
  while (i < css.size()) {
    // Comments as they are.
    if (css.compare(i, 2, "/*") == 0) {
      const size_t end = css.find("*/", i + 2);
      const size_t to = end == std::string::npos ? css.size() : end + 2;
      out += css.substr(i, to - i);
      i = to;
      continue;
    }
    const size_t open = css.find('{', i);
    const size_t semicolon = css.find(';', i);
    if (css[i] == '@' && semicolon != std::string::npos &&
        (open == std::string::npos || semicolon < open)) {
      out += css.substr(i, semicolon + 1 - i); // @import, @charset
      i = semicolon + 1;
      continue;
    }
    if (open == std::string::npos) {
      out += css.substr(i);
      break;
    }
    const size_t close = BlockEnd(css, open);
    if (close == std::string::npos) {
      out += css.substr(i);
      break;
    }
    const std::string selectors = css.substr(i, open - i);
    const std::string inner = css.substr(open + 1, close - open - 1);
    const std::string head = Lower(Trim(selectors));
    if (head.rfind("@font-face", 0) == 0) {
      ++removed; // The book's own fonts aren't wanted
    } else if (head[0] == '@') {
      out += selectors + "{" + StripFonts(inner, removed) + "}";
    } else {
      out += selectors + "{" + StripDeclarations(inner, selectors, removed) + "}";
    }
    i = close + 1;
  }
  return out;
}

size_t EditBook::PlainFonts() {
  size_t removed = 0;
  bool newStep = false, begun = false;
  auto begin = [&]() {
    if (!begun) {
      Begin(false, newStep);
      begun = true;
    }
  };
  // Stylesheets.
  if (xmlDoc *opf = Opf()) {
    std::vector<xmlNode *> all;
    Dom::Elements(xmlDocGetRootElement(opf), all);
    for (xmlNode *e : all) {
      if (!Dom::Is(e, "item") || Dom::Attribute(e, "media-type") != "text/css")
        continue;
      const std::string path = ResolvePath(m_Book.PackagePath(), Dom::Attribute(e, "href"));
      auto css = ReadFile(path);
      if (!css)
        continue;
      size_t count = 0;
      const std::string plain = StripFonts(*css, count);
      if (count == 0)
        continue;
      begin();
      TouchFile(path);
      m_Overlay[path] = plain;
      removed += count;
    }
  }
  // Styles in the chapters: <style>, style="", and <font>.
  for (uint32_t c = 0; c < m_Chapters.size(); ++c) {
    xmlDoc *doc = ChapterDoc(c);
    if (!doc)
      continue;
    std::vector<xmlNode *> all;
    Dom::Elements(xmlDocGetRootElement(doc), all);
    bool touched = false;
    auto touch = [&]() {
      if (!touched) {
        begin();
        Touch(m_Book.Spine()[c].Path);
        touched = true;
      }
    };
    for (xmlNode *e : all) {
      if (Dom::Is(e, "style")) {
        size_t count = 0;
        const std::string plain = StripFonts(Dom::Content(e), count);
        if (count) {
          touch();
          while (e->children) {
            xmlNode *child = e->children;
            Dom::Unlink(child);
            xmlFreeNode(child);
          }
          Dom::Append(Dom::NewText(doc, plain), e);
          removed += count;
        }
        continue;
      }
      const std::string style = Dom::Attribute(e, "style");
      if (!style.empty()) {
        size_t count = 0;
        const std::string plain = StripDeclarations(style, Dom::Name(e), count);
        if (count) {
          touch();
          if (Trim(plain).empty())
            Dom::RemoveAttribute(e, "style");
          else
            Dom::SetAttribute(e, "style", plain);
          removed += count;
        }
      }
      if (Dom::Is(e, "font") && (!Dom::Attribute(e, "face").empty() ||
                                 !Dom::Attribute(e, "size").empty())) {
        touch();
        Dom::RemoveAttribute(e, "face");
        Dom::RemoveAttribute(e, "size");
        ++removed;
      }
    }
  }
  if (!begun)
    return 0;
  RefreshAll();
  Commit(newStep);
  return removed;
}

// ---- Contents

size_t EditBook::RebuildContents(std::string &error) {
  struct Heading {
    int Level;
    uint32_t Chapter;
    xmlNode *Element;
    std::string Title;
  };
  std::vector<Heading> headings;
  for (uint32_t c = 0; c < m_Chapters.size(); ++c) {
    if (m_Book.Spine()[c].Path == m_Book.NavPath())
      continue;
    xmlDoc *doc = ChapterDoc(c);
    if (!doc)
      continue;
    std::vector<xmlNode *> all;
    Dom::Elements(Dom::Body(doc), all);
    for (xmlNode *e : all) {
      const int level = Dom::Is(e, "h1") ? 1 : Dom::Is(e, "h2") ? 2 : Dom::Is(e, "h3") ? 3 : 0;
      if (!level)
        continue;
      std::string title = Trim(Dom::Content(e));
      // White space inside collapsed.
      std::string collapsed;
      bool space = false;
      for (char ch : title) {
        if (ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r') {
          space = true;
          continue;
        }
        if (space && !collapsed.empty())
          collapsed += ' ';
        space = false;
        collapsed += ch;
      }
      if (!collapsed.empty())
        headings.push_back({level, c, e, collapsed});
    }
  }
  if (headings.empty()) {
    error = "There are no headings to make the contents from: choose Heading 1, 2 "
            "or 3 for the chapters' titles first";
    return 0;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchStructure();
  // Every heading gets an id, to be gone to.
  std::map<uint32_t, std::set<std::string>> ids;
  for (const Heading &h : headings)
    if (Dom::Attribute(h.Element, "id").empty() && !ids.count(h.Chapter)) {
      std::set<std::string> &used = ids[h.Chapter];
      std::vector<xmlNode *> all;
      Dom::Elements(xmlDocGetRootElement(ChapterDoc(h.Chapter)), all);
      for (xmlNode *e : all)
        used.insert(Dom::Attribute(e, "id"));
    }
  std::vector<TocEntry> entries;
  int counter = 0;
  for (Heading &h : headings) {
    const std::string &path = m_Book.Spine()[h.Chapter].Path;
    std::string id = Dom::Attribute(h.Element, "id");
    if (id.empty()) {
      Touch(path);
      do
        id = "heading-" + std::to_string(++counter);
      while (ids[h.Chapter].count(id));
      ids[h.Chapter].insert(id);
      Dom::SetAttribute(h.Element, "id", id);
    }
    TocEntry entry{h.Title, path + "#" + id, {}};
    // Under the last heading of a higher level.
    std::vector<TocEntry> *list = &entries;
    for (int level = 1; level < h.Level && !list->empty(); ++level)
      list = &list->back().Children;
    list->push_back(std::move(entry));
  }

  xmlDoc *opf = Opf();
  const bool epub3 = opf && Dom::Attribute(xmlDocGetRootElement(opf), "version").rfind("3", 0) == 0;
  std::string navPath = m_Book.NavPath();
  // EPUB 3: the navigation document's list. A book without one gets one.
  if (navPath.empty() && (epub3 || m_Book.NcxPath().empty()) && opf) {
    Touch(m_Book.PackagePath());
    navPath = NewFilePath(OpfFolder() + "nav", ".xhtml");
    Touch(navPath);
    static const char *skeleton =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\" "
        "xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Contents</title>"
        "</head><body><nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1><ol/></nav>"
        "</body></html>";
    m_Docs[navPath] = ParseMarkup(skeleton);
    m_Dirty.insert(navPath);
    m_Removed.erase(navPath);
    std::vector<xmlNode *> all;
    Dom::Elements(xmlDocGetRootElement(opf), all);
    for (xmlNode *e : all)
      if (Dom::Is(e, "manifest")) {
        xmlNode *item = Dom::NewElement(opf, e, "item");
        Dom::SetAttribute(item, "id", NewManifestId("nav"));
        Dom::SetAttribute(item, "href", Dom::RelativeHref(m_Book.PackagePath(), navPath));
        Dom::SetAttribute(item, "media-type", "application/xhtml+xml");
        Dom::SetAttribute(item, "properties", "nav");
        Dom::Append(item, e);
        break;
      }
    m_Book.SetNavPath(navPath);
  }
  if (xmlDoc *nav = DocAt(navPath)) {
    std::vector<xmlNode *> all;
    Dom::Elements(xmlDocGetRootElement(nav), all);
    xmlNode *list = nullptr;
    for (xmlNode *e : all)
      if (Dom::Is(e, "nav") && EPUB::Attribute(e, "type") == "toc") {
        for (xmlNode *c = e->children; c; c = c->next)
          if (Dom::Is(c, "ol"))
            list = c;
        if (!list) {
          list = Dom::NewElement(nav, e, "ol");
          Dom::Append(list, e);
        }
        break;
      }
    if (list) {
      Touch(navPath);
      while (list->children) {
        xmlNode *child = list->children;
        Dom::Unlink(child);
        xmlFreeNode(child);
      }
      std::function<void(xmlNode *, const std::vector<TocEntry> &)> write =
          [&](xmlNode *ol, const std::vector<TocEntry> &items) {
            for (const TocEntry &item : items) {
              xmlNode *li = Dom::NewElement(nav, ol, "li");
              xmlNode *a = Dom::NewElement(nav, ol, "a");
              const size_t hash = item.Target.find('#');
              Dom::SetAttribute(a, "href",
                                Dom::RelativeHref(navPath, item.Target.substr(0, hash)) +
                                    item.Target.substr(hash));
              Dom::Append(Dom::NewText(nav, item.Title), a);
              Dom::Append(a, li);
              if (!item.Children.empty()) {
                xmlNode *sub = Dom::NewElement(nav, ol, "ol");
                Dom::Append(sub, li);
                write(sub, item.Children);
              }
              Dom::Append(li, ol);
            }
          };
      write(list, entries);
    }
  }
  // EPUB 2: the NCX's map.
  if (xmlDoc *ncx = DocAt(m_Book.NcxPath())) {
    const std::string &ncxPath = m_Book.NcxPath();
    std::vector<xmlNode *> all;
    Dom::Elements(xmlDocGetRootElement(ncx), all);
    xmlNode *map = nullptr;
    for (xmlNode *e : all)
      if (Dom::Is(e, "navMap"))
        map = e;
    if (map) {
      Touch(ncxPath);
      while (map->children) {
        xmlNode *child = map->children;
        Dom::Unlink(child);
        xmlFreeNode(child);
      }
      int order = 0;
      std::function<void(xmlNode *, const std::vector<TocEntry> &)> write =
          [&](xmlNode *parent, const std::vector<TocEntry> &items) {
            for (const TocEntry &item : items) {
              ++order;
              xmlNode *point = Dom::NewElement(ncx, map, "navPoint");
              Dom::SetAttribute(point, "id", "navpoint-" + std::to_string(order));
              Dom::SetAttribute(point, "playOrder", std::to_string(order));
              xmlNode *label = Dom::NewElement(ncx, map, "navLabel");
              xmlNode *text = Dom::NewElement(ncx, map, "text");
              Dom::Append(Dom::NewText(ncx, item.Title), text);
              Dom::Append(text, label);
              Dom::Append(label, point);
              xmlNode *content = Dom::NewElement(ncx, map, "content");
              const size_t hash = item.Target.find('#');
              Dom::SetAttribute(content, "src",
                                Dom::RelativeHref(ncxPath, item.Target.substr(0, hash)) +
                                    item.Target.substr(hash));
              Dom::Append(content, point);
              Dom::Append(point, parent);
              write(point, item.Children);
            }
          };
      write(map, entries);
    }
  }
  size_t count = 0;
  std::function<void(const std::vector<TocEntry> &)> countAll =
      [&](const std::vector<TocEntry> &items) {
        for (const TocEntry &item : items) {
          ++count;
          countAll(item.Children);
        }
      };
  countAll(entries);
  m_Book.EditContents() = std::move(entries);
  // Ids were added to headings: those chapters are read again.
  for (uint32_t c = 0; c < m_Chapters.size(); ++c)
    if (ids.count(c) || m_Book.Spine()[c].Path == navPath)
      Refresh(c);
  Reindex();
  Commit(newStep);
  return count;
}

} // namespace EPUBEdit
