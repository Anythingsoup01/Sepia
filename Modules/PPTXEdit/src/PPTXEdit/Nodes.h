#pragma once

#include <libxml/tree.h>

#include <functional>
#include <string>

// Small things the slide editors do to XML.
namespace PPTXEdit {

inline const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }
inline const xmlChar *X(const std::string &s) { return X(s.c_str()); }
inline const char *C(const xmlChar *s) { return reinterpret_cast<const char *>(s); }

inline void Remove(xmlNode *n) {
  xmlUnlinkNode(n);
  xmlFreeNode(n);
}

std::string Serialize(xmlDoc *doc);
std::string Escaped(const std::string &text); // For text and attributes

// Every element under n (n too), outermost first.
void Each(xmlNode *n, const std::function<void(xmlNode *)> &f);

// libxml2 declares namespaces again on what it copies; those that what the
// copy now sits in declares already are taken off.
void Tidy(xmlNode *n);

} // namespace PPTXEdit
