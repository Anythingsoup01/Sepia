#include "PPTXEdit/Nodes.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace PPTXEdit {

std::string Serialize(xmlDoc *doc) {
  xmlChar *buffer = nullptr;
  int size = 0;
  xmlDocDumpMemoryEnc(doc, &buffer, &size, "UTF-8");
  std::string out = buffer ? std::string(C(buffer), static_cast<size_t>(size)) : "";
  xmlFree(buffer);
  return out;
}

std::string Escaped(const std::string &text) {
  xmlChar *s = xmlEncodeSpecialChars(nullptr, X(text));
  std::string out = s ? C(s) : "";
  xmlFree(s);
  for (size_t at = 0; (at = out.find('"', at)) != std::string::npos; at += 6)
    out.replace(at, 1, "&quot;");
  return out;
}

void Each(xmlNode *n, const std::function<void(xmlNode *)> &f) {
  if (!n || n->type != XML_ELEMENT_NODE)
    return;
  f(n);
  for (xmlNode *c = n->children; c; c = c->next)
    Each(c, f);
}

// Elements and attributes using one namespace declaration moved to another.
static void Rename(xmlNode *n, const xmlNs *from, xmlNs *to) {
  if (n->ns == from)
    n->ns = to;
  for (xmlAttr *a = n->properties; a; a = a->next)
    if (a->ns == from)
      a->ns = to;
  for (xmlNode *c = n->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE)
      Rename(c, from, to);
}

void Tidy(xmlNode *n) {
  for (xmlNs **at = &n->nsDef; *at;) {
    xmlNs *own = *at;
    xmlNs *above = n->parent ? xmlSearchNs(n->doc, n->parent, own->prefix) : nullptr;
    if (!above || !above->href || !own->href || !xmlStrEqual(above->href, own->href)) {
      at = &own->next;
      continue;
    }
    Rename(n, own, above);
    *at = own->next;
    own->next = nullptr;
    xmlFreeNs(own);
  }
}

void Settle(xmlNode *n) { xmlReconciliateNs(n->doc, n); }

static bool IsOneOf(const xmlNode *n, std::initializer_list<const char *> names) {
  if (n->type == XML_ELEMENT_NODE)
    for (const char *name : names)
      if (std::strcmp(C(n->name), name) == 0)
        return true;
  return false;
}

void PutBefore(xmlNode *parent, xmlNode *n, std::initializer_list<const char *> names) {
  for (xmlNode *c = parent->children; c; c = c->next)
    if (IsOneOf(c, names)) {
      xmlAddPrevSibling(c, n);
      return;
    }
  xmlAddChild(parent, n);
}

void DropChildren(xmlNode *parent, std::initializer_list<const char *> names) {
  for (xmlNode *c = parent->children; c;) {
    xmlNode *next = c->next;
    if (IsOneOf(c, names))
      Remove(c);
    c = next;
  }
}

xmlNode *ColourElement(const xmlNode *near, const char *name, std::optional<uint32_t> colour, const Palette &theme,
                       double alpha) {
  xmlNode *fill = xmlNewDocNode(near->doc, near->ns, X(colour ? name : "noFill"), nullptr);
  if (!colour)
    return fill;
  const char *themed = nullptr;
  if (*colour != 0x000000 && *colour != 0xFFFFFF)
    for (const auto &[known, rgb] : theme)
      if (rgb == *colour && !themed)
        themed = known.c_str();
  char hex[8];
  std::snprintf(hex, sizeof hex, "%06X", *colour & 0xFFFFFF);
  xmlNode *c = xmlNewChild(fill, near->ns, X(themed ? "schemeClr" : "srgbClr"), nullptr);
  xmlSetProp(c, X("val"), X(themed ? themed : hex));
  if (alpha < 0.9995)
    xmlSetProp(xmlNewChild(c, near->ns, X("alpha"), nullptr), X("val"),
               X(std::to_string(std::lround(alpha * 100000))));
  return fill;
}

} // namespace PPTXEdit
