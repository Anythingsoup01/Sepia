// Links, as Word writes them: runs in a w:hyperlink, its target a
// relationship (a web address) or a bookmark (w:anchor), the runs in the
// "Hyperlink" character style. And replacing every match of some text.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/tree.h>

#include <algorithm>

namespace DOCXEdit {

using DOCX::Paragraph;

static const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }

static const char *RelationshipsNs(const xmlNode *root) {
  const bool strict = root && root->ns && root->ns->href &&
                      !xmlStrcmp(root->ns->href,
                                 X("http://purl.oclc.org/ooxml/wordprocessingml/main"));
  return strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                : "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
}

bool EditDocument::LinkAt(TextPosition at, std::string &target, TextPosition &start,
                          TextPosition &end) {
  if (m_Editable.empty())
    return false;
  at = Clamp(at);
  const Paragraph &p = Para(at.Paragraph);
  for (const DOCX::Link &link : p.Links)
    if (link.Start <= at.Offset && at.Offset <= link.End) {
      target = link.Target;
      start = {at.Paragraph, link.Start};
      end = {at.Paragraph, link.End};
      return true;
    }
  return false;
}

// Its content put where it is, and it gone.
static void Unwrap(xmlNode *element) {
  for (xmlNode *c = element->children; c;) {
    xmlNode *next = c->next;
    xmlUnlinkNode(c);
    xmlAddPrevSibling(element, c);
    c = next;
  }
  xmlUnlinkNode(element);
  xmlFreeNode(element);
}

bool EditDocument::SetLink(TextPosition from, TextPosition to, const std::string &target,
                           std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  // Nothing chosen: the link there, all of it.
  if (from == to) {
    std::string was;
    TextPosition a, b;
    if (!LinkAt(from, was, a, b)) {
      error = "Choose the text to make a link first";
      return false;
    }
    from = a;
    to = b;
  }
  if (target.find_first_of("\"<>\n\r\t") != std::string::npos) {
    error = "A link's address can't have quotes, brackets or line breaks";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  const std::string style =
      target.empty() ? std::string()
                     : EnsureStyle("hyperlink", "character", "Hyperlink",
                                   "<w:rPr><w:color w:val=\"0563C1\"/><w:u w:val=\"single\"/></w:rPr>");
  std::string linkStyle;
  {
    // The style links have (to take away with them): "Hyperlink" by name.
    std::string styleError;
    const std::string part = StylesPart(styleError);
    if (xmlDoc *doc = part.empty() ? nullptr : Doc(part))
      for (xmlNode *s = Wml::FirstElement(xmlDocGetRootElement(doc)); s; s = Wml::NextElement(s))
        if (Wml::Is(s, "style") && Wml::Val(s, "type") == "character") {
          std::string name = Wml::Val(Wml::Child(s, "name"));
          std::transform(name.begin(), name.end(), name.begin(), ::tolower);
          if (name == "hyperlink")
            linkStyle = Wml::Val(s, "styleId");
        }
  }
  // Each run in the range on its own, in the link's style (or out of it).
  std::vector<xmlNode *> runs;
  ForEachRun(from, to, [&](xmlNode *run, xmlNode *props, const DOCX::Span &) {
    if (!run)
      return false;
    runs.push_back(run);
    if (!style.empty()) {
      Wml::SetVal(Wml::Property(props, "rStyle"), style);
    } else if (!linkStyle.empty()) {
      if (xmlNode *r = Wml::Child(props, "rStyle"); r && Wml::Val(r) == linkStyle)
        Wml::Remove(r);
    }
    return true;
  });
  if (runs.empty()) {
    Abandon(newStep);
    error = "There's no text there to make a link";
    return false;
  }
  // Links the runs were in are taken apart.
  for (xmlNode *run : runs)
    while (xmlNode *link = Wml::Ancestor(run->parent, "hyperlink"))
      Unwrap(link);
  if (!target.empty()) {
    // Runs side by side go in one link each.
    std::vector<std::vector<xmlNode *>> groups;
    for (xmlNode *run : runs) {
      if (!groups.empty() && Wml::NextElement(groups.back().back()) == run)
        groups.back().push_back(run);
      else
        groups.push_back({run});
    }
    for (const auto &group : groups) {
      xmlNode *first = group.front();
      xmlNode *link = Wml::New(first, "hyperlink");
      if (target[0] == '#') {
        Wml::SetVal(link, target.substr(1), "anchor");
      } else {
        const std::string part = PartOf(first);
        const std::string id = AddRelationship(part, "hyperlink", target, true);
        xmlNode *root = xmlDocGetRootElement(first->doc);
        const char *href = RelationshipsNs(root);
        xmlNs *r = xmlSearchNsByHref(first->doc, root, X(href));
        if (!r)
          r = xmlNewNs(root, X(href), X("r"));
        xmlSetNsProp(link, r, X("id"), X(id.c_str()));
        Wml::SetVal(link, "1", "history");
      }
      Wml::InsertBefore(link, first);
      for (xmlNode *run : group)
        Wml::Append(run, link);
    }
  }
  Commit(newStep);
  return true;
}

bool EditDocument::ReplaceAll(const std::string &find, const std::string &with, bool matchCase,
                              uint32_t &count, std::string &error) {
  count = 0;
  if (m_Editable.empty() || find.empty())
    return true;
  if (find.find('\n') != std::string::npos || with.find('\n') != std::string::npos) {
    error = "Replacing works within paragraphs: no line breaks";
    return false;
  }
  auto lower = [&](std::string s) {
    if (!matchCase)
      for (char &c : s)
        if (c >= 'A' && c <= 'Z')
          c = static_cast<char>(c - 'A' + 'a');
    return s;
  };
  const std::string needle = lower(find);
  bool newStep = false;
  bool begun = false;
  for (uint32_t k = 0; k < Count(); ++k) {
    Paragraph &p = Para(k);
    if (!p.Element)
      continue;
    const std::string hay = lower(p.Text);
    std::vector<uint32_t> found;
    for (size_t at = hay.find(needle, p.Lead); at != std::string::npos;
         at = hay.find(needle, at + needle.size()))
      found.push_back(static_cast<uint32_t>(at));
    if (found.empty())
      continue;
    if (!begun) {
      Begin(false, newStep);
      begun = true;
    }
    TouchFor({k, 0}, {k, 0});
    m_Changed.insert(p.Element);
    // From the last, so the ones before keep their places.
    for (auto it = found.rbegin(); it != found.rend(); ++it) {
      const uint32_t a = *it, b = a + static_cast<uint32_t>(find.size());
      InsertAt(p, b, with);
      DeleteIn(p, a, b);
      ++count;
    }
  }
  if (begun)
    Commit(newStep);
  return true;
}

} // namespace DOCXEdit
