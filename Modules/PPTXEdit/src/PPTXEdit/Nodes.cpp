#include "PPTXEdit/Nodes.h"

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

} // namespace PPTXEdit
