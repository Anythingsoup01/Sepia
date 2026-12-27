#pragma once

#include "DOCX/Xml.h"

#include <cstring>
#include <optional>
#include <string>

// SpreadsheetML by local name: its elements are in one namespace (either
// spelling of it), and nothing in the parts read here is called the same in
// another.
namespace XLSX {

inline bool Named(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && std::strcmp(reinterpret_cast<const char *>(n->name), name) == 0;
}
inline const xmlNode *After(const xmlNode *n, const char *name) {
  for (n = n ? n->next : nullptr; n; n = n->next)
    if (Named(n, name))
      return n;
  return nullptr;
}
inline const xmlNode *Sub(const xmlNode *n, const char *name) {
  for (const xmlNode *c = n ? n->children : nullptr; c; c = c->next)
    if (Named(c, name))
      return c;
  return nullptr;
}
inline std::optional<std::string> Text(const xmlNode *n, const char *name) {
  return n ? DOCX::Plain(n, name) : std::nullopt;
}
inline std::optional<long> Whole(const xmlNode *n, const char *name) { return DOCX::Number(Text(n, name)); }
inline std::optional<double> Real(const xmlNode *n, const char *name) { return DOCX::Real(Text(n, name)); }
inline bool Flag(const xmlNode *n, const char *name, bool otherwise) {
  const auto t = Text(n, name);
  return t ? DOCX::IsTrue(*t) : otherwise;
}

} // namespace XLSX
