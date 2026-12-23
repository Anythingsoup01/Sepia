// Sections, as Word keeps them: each ends with a w:sectPr (in its last
// paragraph's properties; the last section's in the body) saying its page
// size, margins and headers, and how it starts.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <set>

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

using DocumentCore::PageNumberFormat;
using DocumentCore::PageNumberPlace;
using DocumentCore::PageNumberText;
using DocumentCore::TextAlign;

static const char *const NumberFormats[] = {"decimal", "lowerRoman", "upperRoman", "lowerLetter",
                                            "upperLetter"};

static bool StrictWord(const xmlNode *n) {
  return n && n->ns && n->ns->href &&
         !std::strcmp(reinterpret_cast<const char *>(n->ns->href),
                      "http://purl.oclc.org/ooxml/wordprocessingml/main");
}

static bool On(const xmlNode *n) {
  if (!n)
    return false;
  const std::string v = Wml::Val(n);
  return v != "0" && v != "false" && v != "off";
}

// A paragraph that's only a page number: "3", "Page 3", "Page 3 of 9"
// (what's put in for one, or the like).
static bool OnlyNumbers(const Paragraph &p, bool &count, bool &word) {
  std::vector<DOCX::PageField> fields = p.Fields;
  std::sort(fields.begin(), fields.end(),
            [](const DOCX::PageField &a, const DOCX::PageField &b) { return a.Start < b.Start; });
  bool page = false;
  count = false;
  std::string rest;
  uint32_t at = p.Lead;
  for (const DOCX::PageField &f : fields) {
    if (f.Kind == DOCX::FieldKind::Page)
      page = true;
    else
      count = true;
    if (f.Start > at && f.Start <= p.Text.size())
      rest += p.Text.substr(at, f.Start - at);
    at = std::max(at, f.End);
  }
  if (at < p.Text.size())
    rest += p.Text.substr(at);
  std::string letters;
  for (char c : rest)
    if (!std::isspace(static_cast<unsigned char>(c)))
      letters += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  word = letters.find("page") != std::string::npos;
  return page && (letters.empty() || letters == "page" || letters == "pageof" || letters == "of");
}

// Page numbers as SetPageSetup puts them in: a content control from
// Word's "Page Numbers" gallery, which the text around it is kept apart
// from (and the editor keeps whole).
static bool PageNumberControl(const xmlNode *n) {
  if (!Wml::Is(n, "sdt"))
    return false;
  xmlNode *gallery = Wml::Child(Wml::Child(Wml::Child(const_cast<xmlNode *>(n), "sdtPr"),
                                           "docPartObj"),
                                "docPartGallery");
  return gallery && Wml::Val(gallery).rfind("Page Numbers", 0) == 0;
}

static xmlNode *ControlIn(const Paragraph &p) {
  for (const DOCX::Source &s : p.Sources)
    if (s.Kind == DOCX::SourceKind::Object && PageNumberControl(s.Node))
      return s.Node;
  return nullptr;
}

// What a control says: the number of pages too, and "Page".
static void ControlText(xmlNode *sdt, bool &count, bool &word) {
  count = word = false;
  std::vector<xmlNode *> stack{sdt};
  while (!stack.empty()) {
    xmlNode *n = stack.back();
    stack.pop_back();
    for (xmlNode *c = Wml::FirstElement(n); c; c = Wml::NextElement(c)) {
      if (Wml::Is(c, "instrText")) {
        if (Wml::TextOf(c).find("NUMPAGES") != std::string::npos)
          count = true;
      } else if (Wml::Is(c, "t")) {
        std::string t = Wml::TextOf(c);
        std::transform(t.begin(), t.end(), t.begin(), ::tolower);
        if (t.find("page") != std::string::npos)
          word = true;
      } else {
        stack.push_back(c);
      }
    }
  }
}

// The runs of a number: "3", "Page 3" or "Page 3 of 9".
static std::string NumberRuns(PageNumberText text) {
  auto field = [](const char *code) {
    return std::string("<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText "
                       "xml:space=\"preserve\"> ") +
           code +
           " </w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r><w:r><w:t>1</w:t>"
           "</w:r><w:r><w:fldChar w:fldCharType=\"end\"/></w:r>";
  };
  std::string xml;
  if (text != PageNumberText::Number)
    xml += "<w:r><w:t xml:space=\"preserve\">Page </w:t></w:r>";
  xml += field("PAGE");
  if (text == PageNumberText::PageOfPages)
    xml += "<w:r><w:t xml:space=\"preserve\"> of </w:t></w:r>" + field("NUMPAGES");
  return xml;
}

static void SetAlign(xmlNode *p, TextAlign align) {
  const bool strict = StrictWord(p);
  const char *jc = align == TextAlign::Center ? "center"
                   : align == TextAlign::Right ? (strict ? "end" : "right")
                                               : (strict ? "start" : "left");
  xmlNode *pPr = Wml::Properties(p, true);
  xmlNode *j = Wml::Child(pPr, "jc");
  if (!j)
    j = Wml::Property(pPr, "jc");
  Wml::SetVal(j, jc);
}

// A control taken out; its paragraph too if that leaves it empty, and the
// part has others.
static void RemoveControl(xmlNode *sdt) {
  xmlNode *p = sdt->parent;
  while (p && !Wml::Is(p, "p"))
    p = p->parent;
  Wml::Remove(sdt);
  if (!p)
    return;
  for (xmlNode *c = Wml::FirstElement(p); c; c = Wml::NextElement(c))
    if (!Wml::Is(c, "pPr"))
      return;
  int paragraphs = 0;
  for (xmlNode *c = Wml::FirstElement(p->parent); c; c = Wml::NextElement(c))
    paragraphs += Wml::Is(c, "p");
  if (paragraphs > 1)
    Wml::Remove(p);
}

// The paragraphs of a story, in the body's list.
std::vector<uint32_t> EditDocument::StoryParagraphs(int32_t story) const {
  std::vector<uint32_t> out;
  if (story >= 0 && static_cast<size_t>(story) < m_Body.Stories.size())
    MainParagraphs(m_Body.Stories[story].Content, out);
  return out;
}

// Where a section's page numbers are, as put in by SetPageSetup.
void EditDocument::PageNumbersOf(uint32_t section, PageSetup &out) const {
  out.Numbers = PageNumberPlace::None;
  out.NumbersOnFirstPage = true;
  auto find = [&](int32_t story, bool &count, bool &word) -> const Paragraph * {
    for (uint32_t k : StoryParagraphs(story)) {
      const Paragraph &p = m_Body.Paragraphs[k];
      if (xmlNode *control = ControlIn(p)) {
        ControlText(control, count, word);
        return &p;
      }
      if (OnlyNumbers(p, count, word))
        return &p;
    }
    return nullptr;
  };
  for (const bool footer : {true, false}) {
    bool count = false, word = false;
    const Paragraph *p = find(HeaderStory(section, DOCX::DefaultHeader, footer), count, word);
    if (!p)
      continue;
    out.Numbers = footer ? PageNumberPlace::Footer : PageNumberPlace::Header;
    out.NumbersAlign = p->Alignment == DOCX::Align::Center ? TextAlign::Center
                       : p->Alignment == DOCX::Align::End  ? TextAlign::Right
                                                           : TextAlign::Left;
    out.NumbersText = count ? PageNumberText::PageOfPages
                      : word ? PageNumberText::PageNumber
                             : PageNumberText::Number;
    if (m_Body.Sections[0].TitlePage)
      out.NumbersOnFirstPage = find(HeaderStory(0, DOCX::FirstHeader, footer), count, word);
    return;
  }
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
  out.HeaderDistance = s.HeaderDistance;
  out.FooterDistance = s.FooterDistance;
  out.NumberFormat = PageNumberFormat::Decimal;
  for (size_t i = 0; i < std::size(NumberFormats); ++i)
    if (s.PageFormat == NumberFormats[i])
      out.NumberFormat = static_cast<PageNumberFormat>(i);
  out.NumberStart = std::max(s.PageStart, 0);
  const uint32_t section = static_cast<uint32_t>(&s - m_Body.Sections.data());
  out.Header = out.Footer = false;
  for (int kind = 0; kind < 3; ++kind) {
    out.Header = out.Header || HeaderStory(section, kind, false) >= 0;
    out.Footer = out.Footer || HeaderStory(section, kind, true) >= 0;
  }
  out.EvenOddDifferent = m_Body.EvenHeaders;
  PageNumbersOf(section, out);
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
  if (setup.HeaderDistance < 0 || setup.FooterDistance < 0 ||
      setup.HeaderDistance > setup.Height / 2 || setup.FooterDistance > setup.Height / 2) {
    error = "Headers and footers go within the page's top and bottom halves";
    return false;
  }
  if (setup.NumberStart < 0 || setup.NumberStart > 100000) {
    error = "Pages can be numbered from 1 to 100000";
    return false;
  }
  Order(from, to);
  // The document-wide settings change where they differ from from's.
  PageSetup current;
  GetPageSetup(from, current);
  PageSetup want = setup;
  // Numbers go in a header or footer: one turned off takes them with it;
  // asked for in one that's off, it's turned on.
  for (const bool footer : {false, true}) {
    const PageNumberPlace place = footer ? PageNumberPlace::Footer : PageNumberPlace::Header;
    bool &on = footer ? want.Footer : want.Header;
    const bool was = footer ? current.Footer : current.Header;
    if (want.Numbers == place && !on) {
      if (was)
        want.Numbers = PageNumberPlace::None;
      else
        on = true;
    }
  }
  // Numbers there are go in again when the kinds of pages change (even
  // pages' or the first page's own header made, to have them too).
  const bool numbersChanged =
      want.Numbers != current.Numbers ||
      (want.Numbers != PageNumberPlace::None &&
       (want.EvenOddDifferent != current.EvenOddDifferent ||
        want.FirstPageDifferent != current.FirstPageDifferent)) ||
      (want.Numbers != PageNumberPlace::None &&
       (want.NumbersAlign != current.NumbersAlign || want.NumbersText != current.NumbersText ||
        want.NumbersOnFirstPage != current.NumbersOnFirstPage));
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
  // Page numbers changing: their controls, by part, are filled again or
  // taken out (below); a paragraph that's only numbers (Word's, or the
  // like) goes now, from every header and footer (a part keeps a
  // paragraph: an emptied one).
  std::map<std::string, std::vector<xmlNode *>> controls;
  if (numbersChanged) {
    std::set<int32_t> stories;
    for (const DOCX::Section &sec : m_Body.Sections)
      for (int kind = 0; kind < 3; ++kind)
        stories.insert(sec.Header[kind]), stories.insert(sec.Footer[kind]);
    for (int32_t story : stories)
      for (uint32_t k : StoryParagraphs(story)) {
        bool count = false, word = false;
        xmlNode *p = m_Body.Paragraphs[k].Element;
        if (!p)
          continue;
        if (xmlNode *control = ControlIn(m_Body.Paragraphs[k])) {
          std::vector<xmlNode *> &in = controls[PartOf(p)];
          if (std::find(in.begin(), in.end(), control) == in.end())
            in.push_back(control);
          continue;
        }
        if (!OnlyNumbers(m_Body.Paragraphs[k], count, word))
          continue;
        Touch(PartOf(p));
        int paragraphs = 0;
        for (xmlNode *c = Wml::FirstElement(p->parent); c; c = Wml::NextElement(c))
          paragraphs += Wml::Is(c, "p");
        if (paragraphs > 1) {
          Wml::Remove(p);
          continue;
        }
        for (xmlNode *c = p->children; c;) {
          xmlNode *next = c->next;
          if (!Wml::Is(c, "pPr"))
            Wml::Remove(c);
          c = next;
        }
      }
  }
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
    Wml::SetVal(margins, Twips(setup.HeaderDistance), "header");
    Wml::SetVal(margins, Twips(setup.FooterDistance), "footer");
    // How its pages are numbered.
    xmlNode *numbering = Wml::Child(sect, "pgNumType");
    if (setup.NumberFormat == PageNumberFormat::Decimal && setup.NumberStart == 0) {
      if (numbering) {
        xmlUnsetNsProp(numbering, numbering->ns, reinterpret_cast<const xmlChar *>("fmt"));
        xmlUnsetNsProp(numbering, numbering->ns, reinterpret_cast<const xmlChar *>("start"));
        if (!numbering->properties)
          Wml::Remove(numbering);
      }
    } else {
      if (!numbering)
        numbering = Wml::Property(sect, "pgNumType");
      if (setup.NumberFormat == PageNumberFormat::Decimal)
        xmlUnsetNsProp(numbering, numbering->ns, reinterpret_cast<const xmlChar *>("fmt"));
      else
        Wml::SetVal(numbering, NumberFormats[static_cast<int>(setup.NumberFormat)], "fmt");
      if (setup.NumberStart == 0)
        xmlUnsetNsProp(numbering, numbering->ns, reinterpret_cast<const xmlChar *>("start"));
      else
        Wml::SetVal(numbering, std::to_string(setup.NumberStart), "start");
    }
    if (setup.FirstPageDifferent) {
      if (!Wml::Child(sect, "titlePg"))
        Wml::Property(sect, "titlePg");
    } else {
      Wml::RemoveProperty(sect, "titlePg");
    }
  }

  // Headers and footers turned off: every section's references go (the
  // parts stay, unreferred to, as Word leaves them).
  for (const bool footer : {false, true}) {
    if (!(footer ? current.Footer && !want.Footer : current.Header && !want.Header))
      continue;
    const char *name = footer ? "footerReference" : "headerReference";
    for (xmlNode *sect : sections)
      for (xmlNode *c = Wml::FirstElement(sect); c;) {
        xmlNode *next = Wml::NextElement(c);
        if (Wml::Is(c, name))
          Wml::Remove(c);
        c = next;
      }
  }
  // Even pages' own headers, in the settings.
  if (want.EvenOddDifferent != current.EvenOddDifferent &&
      !SetSetting("evenAndOddHeaders", want.EvenOddDifferent, error)) {
    Abandon(newStep);
    return false;
  }
  // A first page without the numbers has a header of its own.
  // (The document's first page: a later section's first pages are as the
  // rest of their pages.)
  if (numbersChanged && want.Numbers != PageNumberPlace::None && !want.NumbersOnFirstPage &&
      !sections.empty() && !On(Wml::Child(sections[0], "titlePg"))) {
    Wml::RemoveProperty(sections[0], "titlePg");
    Wml::Property(sections[0], "titlePg");
  }

  // What's on has a header (or footer) for each kind of page there is, to
  // be typed in: made where there's none.
  auto reference = [&](size_t i, bool footer, const char *type) -> xmlNode * {
    const char *name = footer ? "footerReference" : "headerReference";
    for (size_t s = i + 1; s-- > 0;)
      for (xmlNode *c = Wml::FirstElement(sections[s]); c; c = Wml::NextElement(c))
        if (Wml::Is(c, name) && Wml::Val(c, "type") == type)
          return c;
    return nullptr;
  };
  // The part a header reference names.
  auto PartOf = [&](const xmlNode *ref) -> std::string {
    if (!ref)
      return {};
    m_Package.ForgetRelationships();
    std::string id;
    for (xmlAttr *a = ref->properties; a; a = a->next)
      if (!std::strcmp(reinterpret_cast<const char *>(a->name), "id") && a->children)
        id = reinterpret_cast<const char *>(a->children->content);
    const DOCX::Relationships &relationships = m_Package.RelationshipsOf(MainPart());
    auto it = relationships.find(id);
    return it == relationships.end() ? std::string() : it->second.Target;
  };
  const bool firstChanged = setup.FirstPageDifferent != current.FirstPageDifferent;
  for (const bool footer : {false, true}) {
    const bool on = footer ? want.Footer : want.Header;
    const bool turnedOn = on && !(footer ? current.Footer : current.Header);
    if (!on || !(turnedOn || firstChanged || numbersChanged ||
                 want.EvenOddDifferent != current.EvenOddDifferent))
      continue;
    for (size_t i = 0; i < sections.size(); ++i) {
      const std::pair<int, const char *> kinds[] = {
          {DOCX::DefaultHeader, "default"}, {DOCX::FirstHeader, "first"}, {DOCX::EvenHeader, "even"}};
      for (const auto &[kind, type] : kinds) {
        if ((kind == DOCX::FirstHeader && !On(Wml::Child(sections[i], "titlePg"))) ||
            (kind == DOCX::EvenHeader && !want.EvenOddDifferent) || reference(i, footer, type))
          continue;
        // A first (or left) page's own starts as what it showed till now;
        // its page number is filled in below, or taken out if not wanted.
        std::string copyFrom;
        if (kind != DOCX::DefaultHeader && !turnedOn)
          copyFrom = PartOf(reference(i, footer, "default"));
        xmlNode *made = MakeHeader(static_cast<uint32_t>(i), footer, kind, error, copyFrom);
        if (!made) {
          Abandon(newStep);
          return false;
        }
        if (!copyFrom.empty()) {
          std::string part;
          for (const auto &[name, doc] : m_Docs)
            if (doc == made->doc)
              part = name;
          std::vector<xmlNode *> stack{xmlDocGetRootElement(made->doc)};
          while (!stack.empty()) {
            xmlNode *n = stack.back();
            stack.pop_back();
            for (xmlNode *c = Wml::FirstElement(n); c; c = Wml::NextElement(c))
              if (PageNumberControl(c))
                controls[part].push_back(c);
              else
                stack.push_back(c);
          }
        }
      }
    }
  }

  // The numbers: a paragraph of their own in each header (or footer) of
  // the kinds that show them.
  if (numbersChanged && want.Numbers != PageNumberPlace::None) {
    const bool footer = want.Numbers == PageNumberPlace::Footer;
    m_Package.ForgetRelationships();
    std::set<std::string> done;
    for (size_t i = 0; i < sections.size(); ++i) {
      const bool titlePage = On(Wml::Child(sections[i], "titlePg"));
      for (const char *type : {"default", "first", "even"}) {
        if ((!std::strcmp(type, "first") && (!titlePage || (i == 0 && !want.NumbersOnFirstPage))) ||
            (!std::strcmp(type, "even") && !want.EvenOddDifferent))
          continue;
        xmlNode *ref = reference(i, footer, type);
        // A later section's first page with the first page's own (without
        // numbers): one of its own, to have them.
        if (ref && i > 0 && !want.NumbersOnFirstPage && !std::strcmp(type, "first") &&
            ref->parent == sections[0]) {
          if (!MakeHeader(static_cast<uint32_t>(i), footer, DOCX::FirstHeader, error)) {
            Abandon(newStep);
            return false;
          }
          m_Package.ForgetRelationships();
          ref = reference(i, footer, type);
        }
        const DOCX::Relationships &relationships = m_Package.RelationshipsOf(MainPart());
        std::string id;
        for (xmlAttr *a = ref ? ref->properties : nullptr; a; a = a->next)
          if (!std::strcmp(reinterpret_cast<const char *>(a->name), "id") && a->children)
            id = reinterpret_cast<const char *>(a->children->content);
        auto it = relationships.find(id);
        if (it == relationships.end() || !done.insert(it->second.Target).second)
          continue;
        xmlDoc *doc = Doc(it->second.Target);
        if (!doc || !xmlDocGetRootElement(doc))
          continue;
        Touch(it->second.Target);
        // The part's own control: made to say what's asked, where it is,
        // in the look it has (text put around it stays).
        auto own = controls.find(it->second.Target);
        if (own != controls.end() && !own->second.empty()) {
          FillPageNumber(own->second.front(), want.NumbersText);
          xmlNode *p = own->second.front()->parent;
          while (p && !Wml::Is(p, "p"))
            p = p->parent;
          if (p)
            SetAlign(p, want.NumbersAlign);
          for (size_t c = 1; c < own->second.size(); ++c)
            RemoveControl(own->second[c]);
          controls.erase(own);
          continue;
        }
        AddPageNumber(xmlDocGetRootElement(doc), footer, want.NumbersAlign, want.NumbersText);
      }
    }
  }
  // Controls where numbers no longer are.
  for (auto &[part, in] : controls) {
    Touch(part);
    for (xmlNode *control : in)
      RemoveControl(control);
  }
  m_LayoutAll = true;
  Commit(newStep);
  return true;
}

// The number's paragraph, in its control, at the end of a header or
// footer (or in place of its one empty paragraph).
void EditDocument::AddPageNumber(xmlNode *root, bool footer, TextAlign align, PageNumberText text) {
  const std::string style = EnsureStyle(
      footer ? "footer" : "header", "paragraph", footer ? "Footer" : "Header",
      "<w:pPr><w:tabs><w:tab w:val=\"center\" w:pos=\"4680\"/><w:tab w:val=\"right\" "
      "w:pos=\"9360\"/></w:tabs><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>");
  std::string xml = "<w:p><w:pPr>";
  if (!style.empty())
    xml += "<w:pStyle w:val=\"" + style + "\"/>";
  xml += std::string("</w:pPr><w:sdt><w:sdtPr><w:docPartObj><w:docPartGallery w:val=\"Page Numbers (") +
         (footer ? "Bottom" : "Top") +
         " of Page)\"/><w:docPartUnique/></w:docPartObj></w:sdtPr><w:sdtContent>" + NumberRuns(text) +
         "</w:sdtContent></w:sdt></w:p>";
  const std::vector<xmlNode *> made = Elements(root, xml);
  if (made.empty())
    return;
  SetAlign(made.front(), align);
  // A part with only an empty paragraph: the number's in its place.
  xmlNode *only = nullptr;
  int paragraphs = 0;
  for (xmlNode *c = Wml::FirstElement(root); c; c = Wml::NextElement(c))
    if (Wml::Is(c, "p"))
      ++paragraphs, only = c;
    else
      paragraphs += 2; // A table, say: not empty
  bool empty = paragraphs == 1 && only;
  for (xmlNode *c = only ? Wml::FirstElement(only) : nullptr; empty && c; c = Wml::NextElement(c))
    empty = Wml::Is(c, "pPr");
  Wml::Append(made.front(), root);
  if (empty)
    Wml::Remove(only);
  for (size_t i = 1; i < made.size(); ++i)
    xmlFreeNode(made[i]);
}

// A control's number made to say text, in the look its first run had.
void EditDocument::FillPageNumber(xmlNode *sdt, PageNumberText text) {
  xmlNode *content = Wml::Child(sdt, "sdtContent");
  if (!content) {
    content = Wml::New(sdt, "sdtContent");
    Wml::Append(content, sdt);
  }
  xmlNode *look = nullptr;
  std::vector<xmlNode *> stack{content};
  while (!stack.empty() && !look) {
    xmlNode *n = stack.back();
    stack.pop_back();
    for (xmlNode *c = Wml::FirstElement(n); c && !look; c = Wml::NextElement(c))
      if (Wml::Is(c, "r"))
        look = Wml::Child(c, "rPr");
      else
        stack.push_back(c);
  }
  if (look)
    xmlUnlinkNode(look);
  for (xmlNode *c = content->children; c;) {
    xmlNode *next = c->next;
    Wml::Remove(c);
    c = next;
  }
  for (xmlNode *run : Elements(content, NumberRuns(text))) {
    if (look) {
      xmlNode *copy = xmlDocCopyNode(look, run->doc, 1);
      if (xmlNode *first = run->children)
        Wml::InsertBefore(copy, first);
      else
        Wml::Append(copy, run);
    }
    Wml::Append(run, content);
  }
  if (look)
    xmlFreeNode(look);
}

// A settings.xml switch (w:evenAndOddHeaders...), on or off, in its place.
bool EditDocument::SetSetting(const char *name, bool on, std::string &error) {
  const std::string part = PartFor(
      "settings", "settings",
      "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml", error);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  if (!root) {
    if (error.empty())
      error = "This document's settings can't be changed";
    return false;
  }
  Touch(part);
  xmlNode *there = Wml::Child(root, name);
  if (!on) {
    if (there)
      Wml::Remove(there);
    return true;
  }
  if (there) {
    xmlUnsetNsProp(there, there->ns, reinterpret_cast<const xmlChar *>("val"));
    return true;
  }
  // Settings are in an order: after the last of those before it.
  static const char *const order[] = {
      "writeProtection", "view", "zoom", "removePersonalInformation", "removeDateAndTime",
      "doNotDisplayPageBoundaries", "displayBackgroundShape", "printPostScriptOverText",
      "printFractionalCharacterWidth", "printFormsData", "embedTrueTypeFonts", "embedSystemFonts",
      "saveSubsetFonts", "saveFormsData", "mirrorMargins", "alignBordersAndEdges",
      "bordersDoNotSurroundHeader", "bordersDoNotSurroundFooter", "gutterAtTop",
      "hideSpellingErrors", "hideGrammaticalErrors", "activeWritingStyle", "proofState",
      "formsDesign", "attachedTemplate", "linkStyles", "stylePaneFormatFilter",
      "stylePaneSortMethod", "documentType", "mailMerge", "revisionView", "trackRevisions",
      "doNotTrackMoves", "doNotTrackFormatting", "documentProtection", "autoFormatOverride",
      "styleLockTheme", "styleLockQFSet", "defaultTabStop", "autoHyphenation",
      "consecutiveHyphenLimit", "hyphenationZone", "doNotHyphenateCaps", "showEnvelope",
      "summaryLength", "clickAndTypeStyle", "defaultTableStyle", "evenAndOddHeaders",
      "bookFoldRevPrinting", "bookFoldPrinting", "bookFoldPrintingSheets",
      "drawingGridHorizontalSpacing", "drawingGridVerticalSpacing",
      "displayHorizontalDrawingGridEvery", "displayVerticalDrawingGridEvery",
      "doNotUseMarginsForDrawingGridOrigin", "drawingGridHorizontalOrigin",
      "drawingGridVerticalOrigin", "doNotShadeFormData", "noPunctuationKerning",
      "characterSpacingControl"};
  std::set<std::string> before;
  for (const char *o : order) {
    if (!std::strcmp(o, name))
      break;
    before.insert(o);
  }
  xmlNode *after = nullptr;
  for (xmlNode *c = Wml::FirstElement(root); c; c = Wml::NextElement(c))
    if (before.count(reinterpret_cast<const char *>(c->name)))
      after = c;
  xmlNode *made = Wml::New(root, name);
  if (after)
    Wml::InsertAfter(made, after);
  else if (xmlNode *first = Wml::FirstElement(root))
    Wml::InsertBefore(made, first);
  else
    Wml::Append(made, root);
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
