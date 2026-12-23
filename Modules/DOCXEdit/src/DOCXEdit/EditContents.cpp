// Tables of contents, as Word makes them: a TOC field (in a content control
// Word knows as one) whose result is a paragraph for each heading, in the
// TOC1, TOC2... styles, with a link to a bookmark on the heading and a
// PAGEREF field for its page. Updating one makes its result again from
// the headings and the pages the layout put them on; laid out again, a
// longer table can move them, so their pages are looked at twice.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include "DOCX/Numbering.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cstring>
#include <functional>

namespace DOCXEdit {

using DOCX::Paragraph;

namespace {

std::string Escape(const std::string &s) {
  std::string out;
  for (char c : s) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default:
      if (static_cast<unsigned char>(c) >= 0x20)
        out += c;
    }
  }
  return out;
}

// The heading levels (1 based) a TOC field's \o switch asks for.
void Levels(const std::string &instr, int &lo, int &hi) {
  lo = 1;
  hi = 9;
  const size_t o = instr.find("\\o");
  if (o == std::string::npos)
    return;
  const size_t q = instr.find('"', o);
  if (q == std::string::npos)
    return;
  int a = 0, b = 0;
  if (std::sscanf(instr.c_str() + q + 1, "%d-%d", &a, &b) == 2 && a >= 1 && b >= a && b <= 9) {
    lo = a;
    hi = b;
  }
}

// A heading's text as a table of contents shows it: its number, then its
// words, without deleted text, pictures or breaks.
std::string HeadingText(const Paragraph &p) {
  std::string out;
  size_t at = 0;
  for (const DOCX::Span &sp : p.Spans) {
    if (sp.Start > at && at < p.Text.size())
      out += p.Text.substr(at, std::min<size_t>(sp.Start, p.Text.size()) - at);
    if (sp.Change >= 0 && sp.Start < p.Text.size())
      out += p.Text.substr(sp.Start, std::min<size_t>(sp.End, p.Text.size()) - sp.Start);
    at = sp.End;
  }
  if (at < p.Text.size())
    out += p.Text.substr(at);
  std::string clean;
  for (size_t i = 0; i < out.size(); ++i) {
    if (out.compare(i, 3, "\xEF\xBF\xBC") == 0) {
      i += 2;
      continue;
    }
    if (out.compare(i, 3, "\xE2\x80\xA8") == 0) {
      clean += ' ';
      i += 2;
      continue;
    }
    clean += out[i] == '\t' || out[i] == '\n' ? ' ' : out[i];
  }
  const size_t a = clean.find_first_not_of(' ');
  if (a == std::string::npos)
    return {};
  return clean.substr(a, clean.find_last_not_of(' ') - a + 1);
}

struct TocField {
  xmlNode *Begin = nullptr, *Separate = nullptr, *End = nullptr; // Their runs
  std::string Instr;
};

// The TOC fields in the document's text, outermost ones.
std::vector<TocField> FindTocs(xmlNode *body) {
  std::vector<TocField> out;
  struct Open {
    xmlNode *Begin = nullptr, *Separate = nullptr;
    std::string Instr;
  };
  std::vector<Open> stack;
  std::function<void(xmlNode *)> walk = [&](xmlNode *n) {
    for (xmlNode *c = n->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE || Wml::Is(c, "del") || Wml::Is(c, "moveFrom"))
        continue;
      if (Wml::Is(c, "fldChar")) {
        const std::string type = Wml::Val(c, "fldCharType");
        if (type == "begin") {
          stack.push_back({c->parent, nullptr, {}});
        } else if (type == "separate" && !stack.empty()) {
          stack.back().Separate = c->parent;
        } else if (type == "end" && !stack.empty()) {
          Open f = stack.back();
          stack.pop_back();
          const size_t a = f.Instr.find_first_not_of(' ');
          if (stack.empty() && f.Separate && a != std::string::npos &&
              f.Instr.compare(a, 3, "TOC") == 0)
            out.push_back({f.Begin, f.Separate, c->parent, f.Instr});
        }
      } else if (Wml::Is(c, "instrText")) {
        if (!stack.empty() && !stack.back().Separate)
          stack.back().Instr += Wml::TextOf(c);
      } else {
        walk(c);
      }
    }
  };
  walk(body);
  return out;
}

} // namespace

std::map<uint32_t, std::string> EditDocument::PageNumbers() {
  std::map<uint32_t, std::string> out;
  for (const Page &page : m_Pages) {
    const DOCX::Section &section =
        m_Body.Sections[std::min<size_t>(page.Section, m_Body.Sections.size() - 1)];
    for (const Placed &item : page.Content.Items)
      if (!out.count(item.Para))
        out[item.Para] = DOCX::FormatNumber(page.Number, section.PageFormat);
  }
  return out;
}

bool EditDocument::BuildContents(uint32_t &count, std::string &numbers, std::string &error) {
  count = 0;
  numbers.clear();
  xmlDoc *main = Doc(MainPart());
  xmlNode *root = main ? xmlDocGetRootElement(main) : nullptr;
  xmlNode *body = root ? Wml::Child(root, "body") : nullptr;
  if (!body) {
    error = "This document has no text";
    return false;
  }
  const std::vector<TocField> tocs = FindTocs(body);
  if (tocs.empty()) {
    error = "This document has no table of contents";
    return false;
  }
  const std::map<uint32_t, std::string> pages = PageNumbers();
  const uint32_t bodyEnd = m_Stories.size() > 1 ? m_Stories[1] : Count();
  const std::string normal = DefaultParagraphStyle();
  for (const TocField &toc : tocs) {
    xmlNode *pBegin = toc.Begin->parent, *pEnd = toc.End->parent;
    if (!Wml::Is(pBegin, "p") || !Wml::Is(pEnd, "p") || toc.Separate->parent != pBegin ||
        (pBegin != pEnd && pBegin->parent != pEnd->parent))
      continue;
    int lo, hi;
    Levels(toc.Instr, lo, hi);
    const bool links = toc.Instr.find("\\h") != std::string::npos;
    // Paragraphs of the table itself aren't in it.
    std::vector<xmlNode *> own{pBegin};
    for (xmlNode *n = pBegin; n && n != pEnd; n = Wml::NextElement(n))
      own.push_back(n);
    own.push_back(pEnd);

    struct Entry {
      int Level = 1;
      std::string Text, Bookmark, Page;
    };
    std::vector<Entry> entries;
    for (uint32_t k = 0; k < bodyEnd; ++k) {
      const Paragraph &p = Para(k);
      if (p.Outline < lo - 1 || p.Outline > hi - 1 || p.Continued || !p.Element ||
          std::find(own.begin(), own.end(), p.Element) != own.end())
        continue;
      Entry e;
      e.Level = p.Outline + 1;
      e.Text = HeadingText(p);
      if (e.Text.empty())
        continue;
      for (const DOCX::Anchor &a : p.Anchors)
        if (a.Name.rfind("_Toc", 0) == 0 && e.Bookmark.empty())
          e.Bookmark = a.Name;
      if (e.Bookmark.empty()) {
        // A bookmark on the heading, for the link and the page reference.
        const long id = NextId();
        char name[24];
        std::snprintf(name, sizeof name, "_Toc%09ld", 100000000L + id);
        e.Bookmark = name;
        const std::string ids = std::to_string(id);
        const std::vector<xmlNode *> marks =
            Elements(p.Element, "<w:bookmarkStart w:id=\"" + ids + "\" w:name=\"" + e.Bookmark +
                                    "\"/><w:bookmarkEnd w:id=\"" + ids + "\"/>");
        if (marks.size() == 2) {
          xmlNode *first = nullptr;
          for (xmlNode *c = p.Element->children; c && !first; c = c->next)
            if (c->type == XML_ELEMENT_NODE && !Wml::Is(c, "pPr"))
              first = c;
          if (first)
            Wml::InsertBefore(marks[0], first);
          else
            Wml::Append(marks[0], p.Element);
          Wml::Append(marks[1], p.Element);
        }
      }
      auto page = pages.find(m_Editable[k]);
      e.Page = page != pages.end() ? page->second : "1";
      entries.push_back(std::move(e));
    }
    // The tab to the page numbers at the right margin.
    const Paragraph *at = nullptr;
    for (uint32_t k = 0; k < bodyEnd && !at; ++k)
      if (Para(k).Element == pBegin)
        at = &Para(k);
    const DOCX::Section &section =
        m_Body.Sections[std::min<size_t>(at ? at->Section : 0, m_Body.Sections.size() - 1)];
    const long tab = std::max(720L, static_cast<long>((section.Width - section.Left - section.Right) * 20) - 10);

    // The styles each level is in.
    std::map<int, std::string> styles;
    for (const Entry &e : entries)
      if (!styles.count(e.Level))
        styles[e.Level] = EnsureStyle(
            "toc " + std::to_string(e.Level), "paragraph", "TOC" + std::to_string(e.Level),
            (normal.empty() ? std::string() : "<w:basedOn w:val=\"" + normal + "\"/><w:next w:val=\"" + normal + "\"/>") +
                "<w:autoRedefine/><w:pPr><w:spacing w:after=\"100\"/>" +
                (e.Level > 1 ? "<w:ind w:left=\"" + std::to_string((e.Level - 1) * 220) + "\"/>" : "") +
                "</w:pPr>");
    auto pPrXml = [&](const Entry &e) {
      return "<w:pPr><w:pStyle w:val=\"" + styles[e.Level] +
             "\"/><w:tabs><w:tab w:val=\"right\" w:leader=\"dot\" w:pos=\"" + std::to_string(tab) +
             "\"/></w:tabs><w:rPr><w:noProof/></w:rPr></w:pPr>";
    };
    auto contentXml = [&](const Entry &e) {
      const std::string hidden = "<w:rPr><w:noProof/><w:webHidden/></w:rPr>";
      std::string xml = "<w:r><w:rPr><w:noProof/></w:rPr><w:t xml:space=\"preserve\">" +
                        Escape(e.Text) + "</w:t></w:r><w:r>" + hidden + "<w:tab/></w:r>" +
                        "<w:r>" + hidden + "<w:fldChar w:fldCharType=\"begin\"/></w:r><w:r>" +
                        hidden + "<w:instrText xml:space=\"preserve\"> PAGEREF " + e.Bookmark +
                        " \\h </w:instrText></w:r><w:r>" + hidden +
                        "<w:fldChar w:fldCharType=\"separate\"/></w:r><w:r>" + hidden + "<w:t>" +
                        Escape(e.Page) + "</w:t></w:r><w:r>" + hidden +
                        "<w:fldChar w:fldCharType=\"end\"/></w:r>";
      if (links)
        xml = "<w:hyperlink w:anchor=\"" + e.Bookmark + "\" w:history=\"1\">" + xml + "</w:hyperlink>";
      return xml;
    };

    // The old result goes.
    for (xmlNode *c = toc.Separate->next; c && c != toc.End;) {
      xmlNode *next = c->next;
      Wml::Remove(c);
      c = next;
    }
    if (pBegin != pEnd) {
      for (xmlNode *c = pBegin->next; c && c != pEnd;) {
        xmlNode *next = c->next;
        if (c->type == XML_ELEMENT_NODE)
          Wml::Remove(c);
        c = next;
      }
      for (xmlNode *c = pEnd->children; c && c != toc.End;) {
        xmlNode *next = c->next;
        if (c->type == XML_ELEMENT_NODE && !Wml::Is(c, "pPr"))
          Wml::Remove(c);
        c = next;
      }
    }
    // The new: the first entry in the field's paragraph, the rest after it.
    if (entries.empty()) {
      Entry none;
      none.Text = "No table of contents entries found.";
      const std::vector<xmlNode *> made =
          Elements(pBegin, "<w:r><w:rPr><w:noProof/></w:rPr><w:t>" + none.Text + "</w:t></w:r>");
      for (auto it = made.rbegin(); it != made.rend(); ++it)
        Wml::InsertAfter(*it, toc.Separate);
    } else {
      // Its formatting is the first entry's (but for a section it ends).
      if (xmlNode *old = Wml::Child(pBegin, "pPr")) {
        xmlNode *section = Wml::Child(old, "sectPr");
        if (section)
          xmlUnlinkNode(section);
        Wml::Remove(old);
        const std::vector<xmlNode *> pr = Elements(pBegin, pPrXml(entries.front()));
        if (!pr.empty()) {
          if (pBegin->children)
            Wml::InsertBefore(pr.front(), pBegin->children);
          else
            Wml::Append(pr.front(), pBegin);
          if (section)
            Wml::Append(section, pr.front());
        } else if (section) {
          xmlFreeNode(section);
        }
      } else {
        const std::vector<xmlNode *> pr = Elements(pBegin, pPrXml(entries.front()));
        if (!pr.empty()) {
          if (pBegin->children)
            Wml::InsertBefore(pr.front(), pBegin->children);
          else
            Wml::Append(pr.front(), pBegin);
        }
      }
      const std::vector<xmlNode *> first = Elements(pBegin, contentXml(entries.front()));
      for (auto it = first.rbegin(); it != first.rend(); ++it)
        Wml::InsertAfter(*it, toc.Separate);
      xmlNode *previous = pBegin;
      for (size_t i = 1; i < entries.size(); ++i) {
        const std::vector<xmlNode *> p =
            Elements(pBegin, "<w:p>" + pPrXml(entries[i]) + contentXml(entries[i]) + "</w:p>");
        if (p.empty())
          continue;
        Wml::InsertAfter(p.front(), previous);
        previous = p.front();
      }
      // One paragraph held it all: its end goes to the last entry's.
      if (pBegin == pEnd && previous != pBegin)
        for (xmlNode *c = toc.End; c;) {
          xmlNode *next = c->next;
          Wml::Append(c, previous);
          c = next;
        }
    }
    for (const Entry &e : entries)
      numbers += e.Page + "\n";
    ++count;
  }
  if (count == 0) {
    error = "The table of contents can't be updated";
    return false;
  }
  return true;
}

// Made again once laid out, if that moved the headings to other pages (a
// table that's longer than it was pushes them on).
void EditDocument::SettleContents(std::string numbers) {
  for (int pass = 0; pass < 2; ++pass) {
    Touch(MainPart());
    m_LayoutAll = true;
    Wml::WatchRemoved(&m_Removed);
    uint32_t count = 0;
    std::string again, error;
    const bool built = BuildContents(count, again, error);
    Refresh();
    if (!built || again == numbers)
      return;
    numbers = again;
  }
}

bool EditDocument::UpdateContents(uint32_t &count, std::string &error) {
  count = 0;
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  Touch(MainPart());
  m_LayoutAll = true;
  std::string numbers;
  if (!BuildContents(count, numbers, error)) {
    Abandon(newStep);
    return false;
  }
  Commit(newStep);
  SettleContents(numbers);
  return true;
}

bool EditDocument::InsertContents(TextPosition at, TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  at = Clamp(at);
  caret = at;
  const uint32_t bodyEnd = m_Stories.size() > 1 ? m_Stories[1] : Count();
  Paragraph &p = Para(at.Paragraph);
  xmlNode *e = p.Element;
  if (at.Paragraph >= bodyEnd || !e || !Wml::Is(e->parent, "body")) {
    error = "A table of contents goes in the document's text, not in a table, header or note";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  Touch(MainPart());
  m_LayoutAll = true;
  const std::string normal = DefaultParagraphStyle();
  std::string styleError;
  const std::string heading1 =
      StyleNamed("heading 1", DocumentCore::ParagraphKind::Heading1, styleError);
  const std::string headingStyle = EnsureStyle(
      "toc heading", "paragraph", "TOCHeading",
      (heading1.empty() ? std::string() : "<w:basedOn w:val=\"" + heading1 + "\"/>") +
          (normal.empty() ? std::string() : "<w:next w:val=\"" + normal + "\"/>") +
          "<w:pPr><w:outlineLvl w:val=\"9\"/></w:pPr>");
  const std::vector<xmlNode *> sdt = Elements(
      e, "<w:sdt><w:sdtPr><w:docPartObj><w:docPartGallery w:val=\"Table of Contents\"/>"
         "<w:docPartUnique/></w:docPartObj></w:sdtPr><w:sdtEndPr/><w:sdtContent>"
         "<w:p><w:pPr><w:pStyle w:val=\"" + headingStyle + "\"/></w:pPr><w:r><w:t>Contents</w:t></w:r></w:p>"
         "<w:p><w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\">"
         " TOC \\o \"1-3\" \\h \\z \\u </w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/>"
         "</w:r><w:r><w:fldChar w:fldCharType=\"end\"/></w:r></w:p></w:sdtContent></w:sdt>");
  if (sdt.empty()) {
    Abandon(newStep);
    error = "The table of contents couldn't be made";
    return false;
  }
  xmlNode *pPr = Wml::Child(e, "pPr");
  const bool ends = pPr && Wml::Child(pPr, "sectPr");
  // In place of an empty paragraph; before one it's at the start of;
  // otherwise after it.
  xmlNode *after = nullptr;
  if (Wml::IsEmpty(e) && !ends && p.Text.empty()) {
    Wml::InsertBefore(sdt.front(), e);
    after = Wml::NextElement(e);
    Wml::Remove(e);
  } else if (at.Offset <= p.Lead) {
    Wml::InsertBefore(sdt.front(), e);
    after = e;
  } else {
    Wml::InsertAfter(sdt.front(), e);
    after = Wml::NextElement(sdt.front());
  }
  uint32_t count = 0;
  std::string numbers;
  BuildContents(count, numbers, error);
  error.clear();
  Commit(newStep);
  SettleContents(numbers);
  // The caret after it.
  for (uint32_t k = 0; k < Count(); ++k)
    if (after && Para(k).Element == after) {
      caret = {k, Para(k).Lead};
      break;
    }
  return true;
}

} // namespace DOCXEdit
