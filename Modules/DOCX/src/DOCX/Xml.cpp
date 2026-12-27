#include "DOCX/Xml.h"

#include <libxml/parser.h>

#include <cstdlib>
#include <cstring>

namespace DOCX {

static Ns FromHref(const xmlChar *href) {
  if (!href)
    return Ns::Other;
  const char *h = reinterpret_cast<const char *>(href);
  struct Known {
    const char *Href;
    Ns Space;
  };
  static const Known known[] = {
      {"http://schemas.openxmlformats.org/wordprocessingml/2006/main", Ns::W},
      {"http://purl.oclc.org/ooxml/wordprocessingml/main", Ns::W},
      {"http://schemas.openxmlformats.org/officeDocument/2006/relationships", Ns::R},
      {"http://purl.oclc.org/ooxml/officeDocument/relationships", Ns::R},
      {"http://schemas.openxmlformats.org/drawingml/2006/main", Ns::A},
      {"http://purl.oclc.org/ooxml/drawingml/main", Ns::A},
      {"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing", Ns::WP},
      {"http://purl.oclc.org/ooxml/drawingml/wordprocessingDrawing", Ns::WP},
      {"http://schemas.openxmlformats.org/drawingml/2006/picture", Ns::Pic},
      {"http://purl.oclc.org/ooxml/drawingml/picture", Ns::Pic},
      {"http://schemas.openxmlformats.org/markup-compatibility/2006", Ns::MC},
      {"urn:schemas-microsoft-com:vml", Ns::V},
      {"http://schemas.openxmlformats.org/officeDocument/2006/math", Ns::M},
      {"http://purl.oclc.org/ooxml/officeDocument/math", Ns::M},
      {"http://schemas.microsoft.com/office/word/2010/wordprocessingShape", Ns::WPS},
      {"http://schemas.microsoft.com/office/word/2010/wordprocessingGroup", Ns::WPG},
      {"http://schemas.openxmlformats.org/drawingml/2006/chart", Ns::C},
      {"http://purl.oclc.org/ooxml/drawingml/chart", Ns::C},
      {"http://schemas.openxmlformats.org/presentationml/2006/main", Ns::P},
      {"http://purl.oclc.org/ooxml/presentationml/main", Ns::P},
      {"http://schemas.microsoft.com/office/powerpoint/2010/main", Ns::P14},
  };
  for (const Known &k : known)
    if (std::strcmp(h, k.Href) == 0)
      return k.Space;
  return Ns::Other;
}

Ns NamespaceOf(const xmlNode *node) {
  return node && node->ns ? FromHref(node->ns->href) : Ns::Other;
}

Ns NamespaceOf(const xmlAttr *attr) {
  return attr && attr->ns ? FromHref(attr->ns->href) : Ns::Other;
}

bool Is(const xmlNode *node, Ns ns, const char *name) {
  return node && node->type == XML_ELEMENT_NODE &&
         std::strcmp(reinterpret_cast<const char *>(node->name), name) == 0 &&
         NamespaceOf(node) == ns;
}

xmlNode *Child(const xmlNode *node, Ns ns, const char *name) {
  if (!node)
    return nullptr;
  for (xmlNode *c = node->children; c; c = c->next)
    if (Is(c, ns, name))
      return c;
  return nullptr;
}

xmlNode *Next(const xmlNode *node, Ns ns, const char *name) {
  if (!node)
    return nullptr;
  for (xmlNode *c = node->next; c; c = c->next)
    if (Is(c, ns, name))
      return c;
  return nullptr;
}

static std::optional<std::string> Find(const xmlNode *node, bool wantNs, Ns ns,
                                       const char *name) {
  if (!node || node->type != XML_ELEMENT_NODE)
    return std::nullopt;
  for (const xmlAttr *a = node->properties; a; a = a->next) {
    if (std::strcmp(reinterpret_cast<const char *>(a->name), name) != 0)
      continue;
    if (wantNs ? NamespaceOf(a) != ns : a->ns != nullptr)
      continue;
    std::string value;
    for (const xmlNode *t = a->children; t; t = t->next)
      if (t->content)
        value += reinterpret_cast<const char *>(t->content);
    return value;
  }
  return std::nullopt;
}

std::optional<std::string> Attr(const xmlNode *node, Ns ns, const char *name) {
  return Find(node, true, ns, name);
}

std::optional<std::string> Plain(const xmlNode *node, const char *name) {
  return Find(node, false, Ns::Other, name);
}

std::optional<std::string> ChildVal(const xmlNode *node, const char *name) {
  return Attr(Child(node, Ns::W, name), Ns::W, "val");
}

bool IsTrue(const std::string &value) {
  return value == "1" || value == "true" || value == "on";
}

std::optional<bool> OnOff(const xmlNode *node, const char *name) {
  const xmlNode *e = Child(node, Ns::W, name);
  if (!e)
    return std::nullopt;
  auto val = Attr(e, Ns::W, "val");
  return !val || IsTrue(*val);
}

std::optional<long> Number(const std::optional<std::string> &text) {
  if (!text || text->empty())
    return std::nullopt;
  char *end = nullptr;
  // Some writers put decimals where whole numbers belong: take the whole
  // part.
  const double v = std::strtod(text->c_str(), &end);
  if (end == text->c_str())
    return std::nullopt;
  return static_cast<long>(v);
}

std::optional<long> Twips(const std::optional<std::string> &text) {
  if (!text || text->empty())
    return std::nullopt;
  char *end = nullptr;
  const double v = std::strtod(text->c_str(), &end);
  if (end == text->c_str())
    return std::nullopt;
  // A universal measure ("510.30pt", "2.5cm"), or else twips.
  const std::string unit(end);
  const double twips = unit == "pt"                 ? v * 20.0
                       : unit == "in"               ? v * 1440.0
                       : unit == "cm"               ? v * 1440.0 / 2.54
                       : unit == "mm"               ? v * 144.0 / 2.54
                       : unit == "pc" || unit == "pi" ? v * 240.0
                                                    : v;
  return static_cast<long>(twips);
}

std::optional<double> Real(const std::optional<std::string> &text) {
  if (!text || text->empty())
    return std::nullopt;
  char *end = nullptr;
  const double v = std::strtod(text->c_str(), &end);
  if (end == text->c_str())
    return std::nullopt;
  return v;
}

std::optional<uint32_t> Colour(const std::optional<std::string> &text) {
  if (!text || text->size() != 6)
    return std::nullopt;
  char *end = nullptr;
  const unsigned long v = std::strtoul(text->c_str(), &end, 16);
  if (end != text->c_str() + 6)
    return std::nullopt;
  return static_cast<uint32_t>(v);
}

std::string TextOf(const xmlNode *node) {
  std::string out;
  if (!node)
    return out;
  for (const xmlNode *c = node->children; c; c = c->next) {
    if (c->type == XML_TEXT_NODE || c->type == XML_CDATA_SECTION_NODE) {
      if (c->content)
        out += reinterpret_cast<const char *>(c->content);
    } else if (c->type == XML_ELEMENT_NODE) {
      out += TextOf(c);
    }
  }
  return out;
}

xmlDoc *Parse(const std::string &bytes) {
  // Big documents have long text nodes and deep nesting: XML_PARSE_HUGE
  // lifts libxml2's limits on those, which a real document can pass.
  const int options = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING |
                      XML_PARSE_HUGE;
  xmlDoc *doc = xmlReadMemory(bytes.data(), static_cast<int>(bytes.size()), nullptr,
                              nullptr, options);
  if (doc && !xmlDocGetRootElement(doc)) {
    xmlFreeDoc(doc);
    return nullptr;
  }
  return doc;
}

} // namespace DOCX
