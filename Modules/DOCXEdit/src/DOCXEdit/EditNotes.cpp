// Footnotes and endnotes, headers and footers, and fields, as Word writes
// them. A note is a w:footnote in the notes part, referred to from a run of
// its own in the text; a header is a part of its own, referred to from its
// section's w:sectPr; a page number is a field (w:fldChar ... w:instrText
// PAGE ... w:fldChar) with its last result as text.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cstring>

namespace DOCXEdit {

using DocumentCore::FlowField;
using DOCX::Paragraph;

static const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }

static std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), ::tolower);
  return s;
}

static const char *RelationshipsNs(bool strict) {
  return strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                : "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
}

static bool IsStrict(const xmlNode *n) {
  return n && n->ns && n->ns->href &&
         !std::strcmp(reinterpret_cast<const char *>(n->ns->href),
                      "http://purl.oclc.org/ooxml/wordprocessingml/main");
}

// Word XML (several elements, in a w:x) parsed with near's namespace; its
// elements copied into near's document, not linked in yet.
std::vector<xmlNode *> EditDocument::Elements(xmlNode *near, const std::string &xml) {
  std::vector<xmlNode *> out;
  xmlNode *root = xmlDocGetRootElement(near->doc);
  if (!root || !root->ns || !root->ns->href)
    return out;
  const std::string wrapped =
      "<w:x xmlns:w=\"" + std::string(reinterpret_cast<const char *>(root->ns->href)) +
      "\" xmlns:r=\"" + RelationshipsNs(IsStrict(root)) + "\">" + xml + "</w:x>";
  xmlDoc *tmp = xmlReadMemory(wrapped.c_str(), static_cast<int>(wrapped.size()), nullptr,
                              nullptr, XML_PARSE_NONET);
  if (!tmp)
    return out;
  for (xmlNode *c = Wml::FirstElement(xmlDocGetRootElement(tmp)); c; c = Wml::NextElement(c))
    out.push_back(xmlDocCopyNode(c, near->doc, 1));
  xmlFreeDoc(tmp);
  return out;
}

std::string EditDocument::EnsureStyle(const std::string &name, const std::string &type,
                                      const std::string &id, const std::string &inner) {
  std::string error;
  const std::string part = StylesPart(error);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  if (!doc)
    return {};
  xmlNode *root = xmlDocGetRootElement(doc);
  std::set<std::string> ids;
  for (xmlNode *s = Wml::FirstElement(root); s; s = Wml::NextElement(s)) {
    if (!Wml::Is(s, "style"))
      continue;
    ids.insert(Wml::Val(s, "styleId"));
    if (Wml::Val(s, "type") == type && Lower(Wml::Val(Wml::Child(s, "name"))) == name)
      return Wml::Val(s, "styleId");
  }
  std::string made = id;
  while (ids.count(made))
    made += "1";
  const std::vector<xmlNode *> style = Elements(
      root, "<w:style w:type=\"" + type + "\" w:styleId=\"" + made + "\"><w:name w:val=\"" + name +
                "\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/>" + inner + "</w:style>");
  if (style.empty())
    return {};
  // In the order Word requires: what it's based on before its priority.
  if (xmlNode *priority = Wml::Child(style.front(), "uiPriority"))
    for (const char *name : {"basedOn", "next", "link", "autoRedefine", "hidden"})
      if (xmlNode *n = Wml::Child(style.front(), name))
        Wml::InsertBefore(n, priority);
  Touch(part);
  Wml::Append(style.front(), root);
  xmlReconciliateNs(doc, style.front());
  return made;
}

// ---------------------------------------------------------------------------
// Notes

bool EditDocument::InsertNote(TextPosition at, bool endnote, TextPosition &caret,
                              std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  TextPosition to = at;
  Order(at, to);
  caret = at;
  Paragraph &p = Para(at.Paragraph);
  if (!p.Element || PartOf(p.Element) != MainPart()) {
    error = "Notes are referred to from the document's own text, not a header or another note";
    return false;
  }
  const char *kind = endnote ? "endnote" : "footnote";
  const std::string Kind = endnote ? "Endnote" : "Footnote";
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(at, at);

  // The notes part, made with Word's separators if there's none.
  std::string part = m_Package.Related(MainPart(), std::string(kind) + "s");
  if (part.empty() || !Doc(part)) {
    part = PartFor(std::string(kind) + "s", endnote ? "endnotes" : "footnotes",
                   endnote ? "application/vnd.openxmlformats-officedocument.wordprocessingml.endnotes+xml"
                           : "application/vnd.openxmlformats-officedocument.wordprocessingml.footnotes+xml",
                   error);
    if (part.empty()) {
      Abandon(newStep);
      return false;
    }
    xmlNode *root = xmlDocGetRootElement(Doc(part));
    for (xmlNode *n : Elements(root, std::string("<w:") + kind +
                                         " w:type=\"separator\" w:id=\"-1\"><w:p><w:pPr><w:spacing "
                                         "w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
                                         "<w:r><w:separator/></w:r></w:p></w:" + kind + "><w:" + kind +
                                         " w:type=\"continuationSeparator\" w:id=\"0\"><w:p><w:pPr>"
                                         "<w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/>"
                                         "</w:pPr><w:r><w:continuationSeparator/></w:r></w:p></w:" +
                                         kind + ">"))
      Wml::Append(n, root);
  } else {
    Touch(part);
  }
  xmlDoc *notes = Doc(part);
  xmlNode *notesRoot = xmlDocGetRootElement(notes);
  long id = 1;
  for (xmlNode *n = Wml::FirstElement(notesRoot); n; n = Wml::NextElement(n))
    if (Wml::Is(n, kind))
      id = std::max(id, std::atol(Wml::Val(n, "id").c_str()) + 1);

  // Word's styles for them.
  const std::string textStyle = EnsureStyle(
      std::string(kind) + " text", "paragraph", Kind + "Text",
      "<w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
      "<w:rPr><w:sz w:val=\"20\"/><w:szCs w:val=\"20\"/></w:rPr>");
  const std::string markStyle =
      EnsureStyle(std::string(kind) + " reference", "character", Kind + "Reference",
                  "<w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr>");
  const std::string markProps = markStyle.empty()
                                    ? "<w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr>"
                                    : "<w:rPr><w:rStyle w:val=\"" + markStyle + "\"/></w:rPr>";

  // The note: its mark, a space, and room to type.
  const std::vector<xmlNode *> note = Elements(
      notesRoot, std::string("<w:") + kind + " w:id=\"" + std::to_string(id) + "\"><w:p>" +
                     (textStyle.empty() ? "" : "<w:pPr><w:pStyle w:val=\"" + textStyle + "\"/></w:pPr>") +
                     "<w:r>" + markProps + "<w:" + kind + "Ref/></w:r><w:r><w:t xml:space=\"preserve\"> "
                     "</w:t></w:r></w:p></w:" + kind + ">");
  // And its mark in the text, in a run of its own.
  const std::vector<xmlNode *> mark = Elements(
      p.Element, std::string("<w:") + kind + "Reference w:id=\"" + std::to_string(id) + "\"/>");
  if (note.empty() || mark.empty()) {
    Abandon(newStep);
    error = "The note couldn't be made";
    return false;
  }
  InsertAt(p, at.Offset, Wml::Marker());
  if (!Wml::ReplaceMarker(p.Element, mark.front())) {
    xmlFreeNode(mark.front());
    xmlFreeNode(note.front());
    Abandon(newStep);
    error = "A note can't go there";
    return false;
  }
  xmlNode *run = mark.front()->parent;
  if (Wml::Is(run, "r")) {
    if (Wml::HasContentBefore(mark.front()))
      run = Wml::SplitElement(run, mark.front());
    if (xmlNode *next = Wml::NextElement(mark.front()))
      Wml::SplitElement(run, next);
    if (xmlNode *old = Wml::Child(run, "rPr"))
      Wml::Remove(old);
    const std::vector<xmlNode *> props = Elements(run, markProps);
    if (!props.empty())
      Wml::InsertBefore(props.front(), mark.front());
  }
  Wml::Append(note.front(), notesRoot);
  m_LayoutAll = true; // The notes after it are numbered on
  xmlNode *noteParagraph = Wml::Child(note.front(), "p");
  Commit(newStep);
  caret = EndOf(noteParagraph);
  return true;
}

// The note whose mark is at the caret, or whose text the caret is in: its
// mark is deleted as text is (struck out when tracking), and the note with
// it (DropOrphanNotes).
bool EditDocument::DeleteNote(TextPosition at, bool onlyEmpty, TextPosition &caret,
                              std::string &error) {
  caret = at;
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  at = Clamp(at);
  const uint32_t bodyEnd = m_Stories.size() > 1 ? m_Stories[1] : Count();
  auto markEnd = [](const Paragraph &p, uint32_t start) -> uint32_t {
    for (const DOCX::Source &s : p.Sources)
      if (s.Start == start && s.Kind == DOCX::SourceKind::Object && s.End > start)
        return s.End;
    return start;
  };
  int64_t para = -1;
  uint32_t from = 0, to = 0;
  if (onlyEmpty && at.Paragraph < bodyEnd)
    return false;
  // A note with nothing in it but its own mark (and spaces).
  auto empty = [&](uint32_t story) {
    std::vector<uint32_t> paragraphs;
    MainParagraphs(m_Body.Stories[story].Content, paragraphs);
    for (uint32_t model : paragraphs)
      for (const DOCX::Source &s : m_Body.Paragraphs[model].Sources) {
        if (s.Kind == DOCX::SourceKind::Text) {
          const std::string text = m_Body.Paragraphs[model].Text.substr(s.Start, s.End - s.Start);
          if (text.find_first_not_of(" \t\xC2\xA0") != std::string::npos)
            return false;
        } else if (s.Kind == DOCX::SourceKind::Object &&
                   !(Wml::Is(s.Node, "footnoteRef") || Wml::Is(s.Node, "endnoteRef"))) {
          return false;
        }
      }
    return true;
  };
  if (at.Paragraph < bodyEnd) {
    // Touching the caret, or a character (a space) away: the nearest.
    const Paragraph &p = Para(at.Paragraph);
    uint32_t best = 2;
    for (const DOCX::NoteRef &n : p.Notes) {
      const uint32_t end = markEnd(p, n.At);
      if (end <= n.At)
        continue;
      const uint32_t away = at.Offset < n.At ? n.At - at.Offset : at.Offset > end ? at.Offset - end : 0;
      if (away < best)
        best = away, para = at.Paragraph, from = n.At, to = end;
    }
  } else {
    const uint32_t here = m_Editable[at.Paragraph];
    for (uint32_t k = 0; k < bodyEnd && para < 0; ++k) {
      const Paragraph &p = Para(k);
      for (const DOCX::NoteRef &n : p.Notes) {
        if (n.Story >= m_Body.Stories.size())
          continue;
        std::vector<uint32_t> paragraphs;
        MainParagraphs(m_Body.Stories[n.Story].Content, paragraphs);
        if (std::find(paragraphs.begin(), paragraphs.end(), here) == paragraphs.end())
          continue;
        if (onlyEmpty && !empty(n.Story))
          return false;
        const uint32_t end = markEnd(p, n.At);
        if (end > n.At)
          para = k, from = n.At, to = end;
        break;
      }
    }
  }
  if (para < 0) {
    if (onlyEmpty)
      return false;
    error = "There's no footnote or endnote at the caret";
    return false;
  }
  bool newStep = false;
  const TextPosition mark{static_cast<uint32_t>(para), from};
  if (!Replace(mark, {mark.Paragraph, to}, "", false, caret, newStep, error))
    return false;
  return true;
}

// ---------------------------------------------------------------------------
// Headers and footers

// A header's caret is on the page last clicked on, if that's in its
// section; or else on the section's first page.
void EditDocument::ShowSection(uint32_t section) {
  if (m_HintPage < m_Pages.size() && m_Pages[m_HintPage].Section == section)
    return;
  for (uint32_t page = 0; page < m_Pages.size(); ++page)
    if (m_Pages[page].Section == section) {
      m_HintPage = page;
      return;
    }
}

bool EditDocument::GoToHeader(TextPosition at, bool footer, TextPosition &caret,
                              std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  at = Clamp(at);
  caret = at;
  // The section: the body's, even from a header or note.
  const uint32_t k = at.Paragraph < StoryEnd(0) ? at.Paragraph : 0;
  const uint32_t section = std::min<uint32_t>(Para(k).Section,
                                              static_cast<uint32_t>(m_Body.Sections.size()) - 1);
  auto storyStart = [&](int32_t story) -> std::optional<TextPosition> {
    if (story < 0 || static_cast<size_t>(story) >= m_Body.Stories.size())
      return std::nullopt;
    std::vector<uint32_t> paragraphs;
    MainParagraphs(m_Body.Stories[story].Content, paragraphs);
    for (uint32_t model : paragraphs)
      for (uint32_t i = 0; i < Count(); ++i)
        if (m_Editable[i] == model)
          return TextPosition{i, Para(i).Lead};
    return std::nullopt;
  };
  // Which: the first page's, even pages' or the others', as the page the
  // caret was last on (or the section's first) has.
  ShowSection(section);
  int kind = DOCX::DefaultHeader;
  if (m_HintPage < m_Pages.size() && m_Pages[m_HintPage].Section == section) {
    const bool first = m_HintPage == 0 || m_Pages[m_HintPage - 1].Section != section;
    if (first && m_Body.Sections[section].TitlePage)
      kind = DOCX::FirstHeader;
    else if (m_Body.EvenHeaders && m_Pages[m_HintPage].Number % 2 == 0)
      kind = DOCX::EvenHeader;
  }
  // It has one (its own or the section before's): there.
  if (auto start = storyStart(HeaderStory(section, kind, footer))) {
    caret = *start;
    return true;
  }
  // None: made, empty, as Word makes one.
  bool newStep = false;
  Begin(false, newStep);
  xmlNode *p = MakeHeader(section, footer, kind, error);
  if (!p) {
    Abandon(newStep);
    return false;
  }
  Commit(newStep);
  caret = StartOf(p);
  ShowSection(section);
  return true;
}

// A header (or footer) part of the kind, with one empty paragraph in
// Word's "Header" style, that the section refers to; in a step begun.
xmlNode *EditDocument::MakeHeader(uint32_t section, bool footer, int kind, std::string &error,
                                  const std::string &copyFrom) {
  xmlDoc *main = Doc(MainPart());
  xmlNode *mainRoot = main ? xmlDocGetRootElement(main) : nullptr;
  xmlNode *body = Wml::Child(mainRoot, "body");
  if (!body || !mainRoot->ns) {
    error = "This document can't have a header added";
    return nullptr;
  }
  Touch(MainPart());
  // The section's w:sectPr: the section-th in the body's order.
  std::vector<xmlNode *> sections = SectionElements();
  if (sections.size() < m_Body.Sections.size()) {
    xmlNode *made = Wml::New(body, "sectPr");
    Wml::Append(made, body);
    sections.push_back(made);
  }
  xmlNode *sectPr = section < sections.size() ? sections[section] : nullptr;
  if (!sectPr) {
    error = "This document can't have a header added";
    return nullptr;
  }
  const char *what = footer ? "footer" : "header";
  const size_t slash = MainPart().rfind('/');
  const std::string folder = slash == std::string::npos ? "" : MainPart().substr(0, slash + 1);
  std::string name;
  for (int i = 1; name.empty() || m_Package.Read(folder + name) || Doc(folder + name); ++i)
    name = std::string(what) + std::to_string(i) + ".xml";
  const std::string part = folder + name;
  const bool strict = IsStrict(mainRoot);

  const std::string style = EnsureStyle(
      what, "paragraph", footer ? "Footer" : "Header",
      "<w:pPr><w:tabs><w:tab w:val=\"center\" w:pos=\"4680\"/><w:tab w:val=\"right\" "
      "w:pos=\"9360\"/></w:tabs><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>");
  Touch(part);
  xmlDoc *doc = xmlNewDoc(X("1.0"));
  doc->standalone = 1;
  xmlNode *top = xmlNewDocNode(doc, nullptr, X(footer ? "ftr" : "hdr"), nullptr);
  xmlDocSetRootElement(doc, top);
  xmlSetNs(top, xmlNewNs(top, mainRoot->ns->href, X("w")));
  xmlNewNs(top, X(RelationshipsNs(strict)), X("r"));
  m_Docs[part] = doc;
  xmlNode *p = nullptr;
  // Another's content to start with: copied whole, without what must be
  // unique in a document (bookmarks, paragraph ids), and with its links,
  // which point the same way from the same folder.
  xmlDoc *source = copyFrom.empty() ? nullptr : Doc(copyFrom);
  xmlNode *sourceRoot = source ? xmlDocGetRootElement(source) : nullptr;
  if (sourceRoot && Wml::FirstElement(sourceRoot)) {
    for (xmlNs *ns = sourceRoot->nsDef; ns; ns = ns->next)
      if (ns->prefix && !xmlSearchNs(doc, top, ns->prefix))
        xmlNewNs(top, ns->href, ns->prefix);
    for (xmlAttr *a = sourceRoot->properties; a; a = a->next)
      if (!xmlHasProp(top, a->name))
        xmlCopyProp(top, a);
    for (xmlNode *c = sourceRoot->children; c; c = c->next) {
      xmlNode *copy = xmlDocCopyNode(c, doc, 1);
      if (copy)
        xmlAddChild(top, copy);
    }
    xmlReconciliateNs(doc, top);
    // Copies carry the declarations they used; the root has them.
    for (xmlNode *c = top->children; c; c = c->next)
      for (xmlNs **ns = &c->nsDef; *ns;) {
        xmlNs *same = (*ns)->prefix ? xmlSearchNs(doc, top, (*ns)->prefix) : nullptr;
        if (same && xmlStrEqual(same->href, (*ns)->href)) {
          // Point what used it at the root's, then drop it.
          std::vector<xmlNode *> stack{c};
          while (!stack.empty()) {
            xmlNode *n = stack.back();
            stack.pop_back();
            if (n->type != XML_ELEMENT_NODE)
              continue;
            if (n->ns == *ns)
              n->ns = same;
            for (xmlAttr *a = n->properties; a; a = a->next)
              if (a->ns == *ns)
                a->ns = same;
            for (xmlNode *k = n->children; k; k = k->next)
              stack.push_back(k);
          }
          xmlNs *gone = *ns;
          *ns = gone->next;
          gone->next = nullptr;
          xmlFreeNs(gone);
        } else {
          ns = &(*ns)->next;
        }
      }
    std::vector<xmlNode *> stack{top}, drop;
    while (!stack.empty()) {
      xmlNode *n = stack.back();
      stack.pop_back();
      for (xmlNode *c = n->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
          continue;
        if (Wml::Is(c, "bookmarkStart") || Wml::Is(c, "bookmarkEnd")) {
          drop.push_back(c);
          continue;
        }
        for (xmlAttr *a = c->properties; a;) {
          xmlAttr *next = a->next;
          const std::string name = reinterpret_cast<const char *>(a->name);
          if (name == "paraId" || name == "textId")
            xmlRemoveProp(a);
          a = next;
        }
        stack.push_back(c);
      }
    }
    for (xmlNode *n : drop)
      Wml::Remove(n);
    for (xmlNode *c = Wml::FirstElement(top); c && !p; c = Wml::NextElement(c))
      if (Wml::Is(c, "p"))
        p = c;
    if (xmlDoc *links = Doc(DOCX::Package::RelsPath(copyFrom))) {
      const std::string rels = DOCX::Package::RelsPath(part);
      Touch(rels);
      m_Docs[rels] = xmlCopyDoc(links, 1);
    }
  }
  if (!p) {
    p = Wml::New(top, "p");
    if (!style.empty()) {
      xmlNode *pPr = Wml::Properties(p, true);
      Wml::SetVal(Wml::Property(pPr, "pStyle"), style);
    }
    Wml::Append(p, top);
  }

  const std::string id = AddRelationship(MainPart(), what, name);
  // Its type in [Content_Types].xml.
  if (xmlDoc *types = Doc("[Content_Types].xml")) {
    Touch("[Content_Types].xml");
    xmlNode *typesRoot = xmlDocGetRootElement(types);
    xmlNode *o = xmlNewDocNode(types, typesRoot->ns, X("Override"), nullptr);
    const std::string partName = "/" + part;
    const std::string type = std::string("application/vnd.openxmlformats-officedocument."
                                         "wordprocessingml.") + what + "+xml";
    xmlSetProp(o, X("PartName"), X(partName.c_str()));
    xmlSetProp(o, X("ContentType"), X(type.c_str()));
    Wml::Append(o, typesRoot);
  }
  // The section refers to it, first among its properties (one of the kind
  // it had goes).
  const char *referenceName = footer ? "footerReference" : "headerReference";
  const char *type = kind == DOCX::FirstHeader ? "first" : kind == DOCX::EvenHeader ? "even" : "default";
  for (xmlNode *c = Wml::FirstElement(sectPr); c;) {
    xmlNode *next = Wml::NextElement(c);
    if (Wml::Is(c, referenceName) && Wml::Val(c, "type") == type)
      Wml::Remove(c);
    c = next;
  }
  xmlNode *reference = Wml::New(sectPr, referenceName);
  Wml::SetVal(reference, type, "type");
  xmlNs *r = xmlSearchNsByHref(main, sectPr, X(RelationshipsNs(strict)));
  if (!r)
    r = xmlNewNs(reference, X(RelationshipsNs(strict)), X("r"));
  xmlSetNsProp(reference, r, X("id"), X(id.c_str()));
  // Headers' references before footers', as Word writes them (LibreOffice
  // misses a footer referred to before a header); all of them first.
  xmlNode *lastHeader = nullptr, *lastReference = nullptr;
  for (xmlNode *c = Wml::FirstElement(sectPr); c; c = Wml::NextElement(c)) {
    if (Wml::Is(c, "headerReference"))
      lastHeader = lastReference = c;
    else if (Wml::Is(c, "footerReference"))
      lastReference = c;
  }
  xmlNode *after = footer ? lastReference : lastHeader;
  if (after)
    Wml::InsertAfter(reference, after);
  else if (xmlNode *first = Wml::FirstElement(sectPr))
    Wml::InsertBefore(reference, first);
  else
    Wml::Append(reference, sectPr);
  return p;
}

// ---------------------------------------------------------------------------
// Fields

bool EditDocument::InsertField(TextPosition from, TextPosition to, FlowField what,
                               TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  caret = from;
  Paragraph &p = Para(to.Paragraph);
  if (!p.Element) {
    error = "A field can't go there";
    return false;
  }
  const char *code = what == FlowField::PageCount ? " NUMPAGES " : " PAGE ";
  const std::vector<xmlNode *> nodes =
      Elements(p.Element, std::string("<w:fldChar w:fldCharType=\"begin\"/>"
                                      "<w:instrText xml:space=\"preserve\">") +
                              code +
                              "</w:instrText><w:fldChar w:fldCharType=\"separate\"/>"
                              "<w:t>1</w:t><w:fldChar w:fldCharType=\"end\"/>");
  if (nodes.size() != 5) {
    for (xmlNode *n : nodes)
      xmlFreeNode(n);
    error = "The field couldn't be made";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  InsertAt(p, to.Offset, Wml::Marker());
  if (!Wml::ReplaceMarker(p.Element, nodes.front())) {
    for (xmlNode *n : nodes)
      xmlFreeNode(n);
    Abandon(newStep);
    error = "A field can't go there";
    return false;
  }
  xmlNode *after = nodes.front();
  for (size_t i = 1; i < nodes.size(); ++i) {
    Wml::InsertAfter(nodes[i], after);
    after = nodes[i];
  }
  DeleteRange(from, to);
  Commit(newStep);
  // After its result (one character, as it's read now).
  const uint32_t k = from.Paragraph;
  caret = Clamp({k, from.Offset + 1});
  return true;
}

} // namespace DOCXEdit
