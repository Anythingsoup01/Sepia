#pragma once

#include <libxml/tree.h>

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

// n was moved here from elsewhere: its namespaces are those declared here
// (or on it, if they're not), not where it was, which may be going.
void Settle(xmlNode *n);

// n put in parent before the first child with one of these names, or last:
// the schema wants children in order.
void PutBefore(xmlNode *parent, xmlNode *n, std::initializer_list<const char *> names);
// The children of parent with these names, gone.
void DropChildren(xmlNode *parent, std::initializer_list<const char *> names);

// A slide's theme's colours, by name.
using Palette = std::vector<std::pair<std::string, uint32_t>>;
// An a:solidFill (or other element: name) of a colour, or an a:noFill.
// One of the theme's own is put in by name, to follow the theme; not black
// and white, which are more likely meant as such. near gives the document
// and DrawingML's namespace.
xmlNode *ColourElement(const xmlNode *near, const char *name, std::optional<uint32_t> colour,
                       const Palette &theme, double alpha = 1.0);

} // namespace PPTXEdit
