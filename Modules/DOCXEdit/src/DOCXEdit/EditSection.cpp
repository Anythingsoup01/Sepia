// Sections, as Word keeps them: each ends with a w:sectPr (in its last
// paragraph's properties; the last section's in the body) saying its page
// size, margins and headers, and how it starts.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cmath>

namespace DOCXEdit {

using DocumentCore::PageSetup;
using DOCX::Paragraph;

static std::string Twips(float points) {
  return std::to_string(static_cast<long>(std::lround(points * 20.0f)));
}

std::vector<xmlNode *> EditDocument::SectionElements() {
  std::vector<xmlNode *> out;
  xmlDoc *main = Doc(MainPart());
  xmlNode *body = main ? Wml::Child(xmlDocGetRootElement(main), "body") : nullptr;
  if (!body)
    return out;
  // Paragraphs anywhere but in tables (content controls hold some), as the
  // reader counts them.
  auto pushChildren = [](std::vector<xmlNode *> &stack, xmlNode *parent) {
    const size_t at = stack.size();
    for (xmlNode *c = Wml::FirstElement(parent); c; c = Wml::NextElement(c))
      stack.push_back(c);
    std::reverse(stack.begin() + static_cast<long>(at), stack.end());
  };
  std::vector<xmlNode *> stack;
  pushChildren(stack, body);
  while (!stack.empty()) {
    xmlNode *n = stack.back();
    stack.pop_back();
    if (Wml::Is(n, "p")) {
      if (xmlNode *s = Wml::Child(Wml::Child(n, "pPr"), "sectPr"))
        out.push_back(s);
      continue;
    }
    if (Wml::Is(n, "tbl") || Wml::Is(n, "sectPr"))
      continue;
    pushChildren(stack, n);
  }
  if (xmlNode *last = Wml::Child(body, "sectPr"))
    out.push_back(last);
  return out;
}

// The section a position's in: the body's sections; a header's or note's is
// the first.
static uint32_t SectionOf(const Paragraph &p, size_t count) {
  return std::min<uint32_t>(p.Section, static_cast<uint32_t>(count) - 1);
}

bool EditDocument::GetPageSetup(TextPosition at, PageSetup &out) {
  if (m_Editable.empty() || m_Body.Sections.empty())
    return false;
  at = Clamp(at);
  const DOCX::Section &s =
      m_Body.Sections[at.Paragraph < StoryEnd(0) ? SectionOf(Para(at.Paragraph), m_Body.Sections.size())
                                                 : 0];
  out.Width = s.Width;
  out.Height = s.Height;
  out.Top = s.Top;
  out.Bottom = s.Bottom;
  out.Left = s.Left;
  out.Right = s.Right;
  out.FirstPageDifferent = s.TitlePage;
  return true;
}

bool EditDocument::SetPageSetup(TextPosition from, TextPosition to, bool everywhere,
                                const PageSetup &setup, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  if (setup.Width < 72 || setup.Height < 72 || setup.Width > 1584 * 2 || setup.Height > 1584 * 2) {
    error = "Pages can be from 1 to 44 inches on a side";
    return false;
  }
  if (setup.Left + setup.Right > setup.Width - 36 || setup.Top + setup.Bottom > setup.Height - 36 ||
      setup.Left < 0 || setup.Right < 0 || setup.Top < 0 || setup.Bottom < 0) {
    error = "The margins leave no room for the text";
    return false;
  }
  Order(from, to);
  // Which sections: from's to to's, in the body.
  uint32_t first = 0, last = static_cast<uint32_t>(m_Body.Sections.size()) - 1;
  if (!everywhere && from.Paragraph < StoryEnd(0)) {
    first = SectionOf(Para(from.Paragraph), m_Body.Sections.size());
    last = to.Paragraph < StoryEnd(0) ? SectionOf(Para(to.Paragraph), m_Body.Sections.size())
                                      : first;
  } else if (!everywhere) {
    last = 0;
  }
  bool newStep = false;
  Begin(false, newStep);
  Touch(MainPart());
  std::vector<xmlNode *> sections = SectionElements();
  // The last section has none if the document doesn't say: one made.
  if (sections.size() < m_Body.Sections.size()) {
    xmlNode *body = Wml::Child(xmlDocGetRootElement(Doc(MainPart())), "body");
    xmlNode *made = Wml::New(body, "sectPr");
    Wml::Append(made, body);
    sections.push_back(made);
  }
  for (uint32_t i = first; i <= last && i < sections.size(); ++i) {
    xmlNode *sect = sections[i];
    xmlNode *size = Wml::Child(sect, "pgSz");
    if (!size)
      size = Wml::Property(sect, "pgSz");
    Wml::SetVal(size, Twips(setup.Width), "w");
    Wml::SetVal(size, Twips(setup.Height), "h");
    if (setup.Width > setup.Height)
      Wml::SetVal(size, "landscape", "orient");
    else
      xmlUnsetNsProp(size, size->ns, reinterpret_cast<const xmlChar *>("orient"));
    xmlNode *margins = Wml::Child(sect, "pgMar");
    if (!margins) {
      margins = Wml::Property(sect, "pgMar");
      Wml::SetVal(margins, "720", "header");
      Wml::SetVal(margins, "720", "footer");
      Wml::SetVal(margins, "0", "gutter");
    }
    Wml::SetVal(margins, Twips(setup.Top), "top");
    Wml::SetVal(margins, Twips(setup.Bottom), "bottom");
    Wml::SetVal(margins, Twips(setup.Left), "left");
    Wml::SetVal(margins, Twips(setup.Right), "right");
    if (setup.FirstPageDifferent) {
      if (!Wml::Child(sect, "titlePg"))
        Wml::Property(sect, "titlePg");
    } else {
      Wml::RemoveProperty(sect, "titlePg");
    }
  }
  m_LayoutAll = true;
  Commit(newStep);
  return true;
}

bool EditDocument::InsertSectionBreak(TextPosition from, TextPosition to, bool continuous,
                                      TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  caret = from;
  Paragraph &p = Para(to.Paragraph);
  xmlNode *element = p.Element;
  if (to.Paragraph >= StoryEnd(0) || !element || PartOf(element) != MainPart() ||
      Wml::Ancestor(element, "tbl")) {
    error = "A section break goes in the document's own text, not a table, header or note";
    return false;
  }
  const uint32_t section = SectionOf(p, m_Body.Sections.size());
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  std::vector<xmlNode *> sections = SectionElements();
  xmlNode *body = Wml::Child(xmlDocGetRootElement(Doc(MainPart())), "body");
  if (sections.size() < m_Body.Sections.size()) {
    xmlNode *made = Wml::New(body, "sectPr");
    Wml::Append(made, body);
    sections.push_back(made);
  }
  if (section >= sections.size()) {
    Abandon(newStep);
    error = "A section break can't go there";
    return false;
  }
  // The first part keeps the section's setup (and how it starts); the
  // second carries on as the section did, starting as asked.
  xmlNode *copy = xmlDocCopyNode(sections[section], element->doc, 1);
  xmlNode *second = SplitAt(to.Paragraph, to.Offset);
  xmlNode *pPr = Wml::Properties(element, true);
  Wml::RemoveProperty(pPr, "sectPr");
  xmlNode *place = Wml::Property(pPr, "sectPr");
  Wml::InsertBefore(copy, place);
  Wml::Remove(place);
  // What starts the second part: its own w:sectPr is the next in order.
  sections = SectionElements();
  auto it = std::find(sections.begin(), sections.end(), copy);
  if (it != sections.end() && it + 1 != sections.end()) {
    xmlNode *next = *(it + 1);
    xmlNode *type = Wml::Child(next, "type");
    if (!type)
      type = Wml::Property(next, "type");
    Wml::SetVal(type, continuous ? "continuous" : "nextPage");
  }
  m_Changed.insert(second);
  DeleteRange(from, to);
  m_LayoutAll = true;
  Commit(newStep);
  caret = StartOf(second);
  return true;
}

} // namespace DOCXEdit
