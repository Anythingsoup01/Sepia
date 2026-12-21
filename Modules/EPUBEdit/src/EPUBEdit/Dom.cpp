#include "EPUBEdit/Dom.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

namespace EPUBEdit::Dom {

static const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }

static std::string Lower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

static bool IsSpace(char c) {
  return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f';
}

bool Is(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && xmlStrcasecmp(n->name, X(name)) == 0;
}

bool IsText(const xmlNode *n) {
  return n && (n->type == XML_TEXT_NODE || n->type == XML_CDATA_SECTION_NODE);
}

std::string Content(const xmlNode *n) {
  if (!n)
    return {};
  if (IsText(n))
    return n->content ? reinterpret_cast<const char *>(n->content) : "";
  xmlChar *value = xmlNodeGetContent(n);
  std::string out = value ? reinterpret_cast<const char *>(value) : "";
  xmlFree(value);
  return out;
}

void SetContent(xmlNode *text, const std::string &content) {
  // For a text node this takes the string as it is (no entities).
  xmlNodeSetContentLen(text, X(content.c_str()), static_cast<int>(content.size()));
}

void Unlink(xmlNode *n) {
  if (!n)
    return;
  if (n->parent) {
    if (n->parent->children == n)
      n->parent->children = n->next;
    if (n->parent->last == n)
      n->parent->last = n->prev;
  }
  if (n->prev)
    n->prev->next = n->next;
  if (n->next)
    n->next->prev = n->prev;
  n->parent = nullptr;
  n->prev = n->next = nullptr;
}

void InsertBefore(xmlNode *n, xmlNode *before) {
  Unlink(n);
  n->parent = before->parent;
  n->doc = before->doc;
  n->prev = before->prev;
  n->next = before;
  if (before->prev)
    before->prev->next = n;
  else if (before->parent)
    before->parent->children = n;
  before->prev = n;
}

void InsertAfter(xmlNode *n, xmlNode *after) {
  Unlink(n);
  n->parent = after->parent;
  n->doc = after->doc;
  n->prev = after;
  n->next = after->next;
  if (after->next)
    after->next->prev = n;
  else if (after->parent)
    after->parent->last = n;
  after->next = n;
}

void Append(xmlNode *n, xmlNode *parent) {
  if (parent->last)
    InsertAfter(n, parent->last);
  else {
    Unlink(n);
    n->parent = parent;
    n->doc = parent->doc;
    parent->children = parent->last = n;
  }
}

void Prepend(xmlNode *n, xmlNode *parent) {
  if (parent->children)
    InsertBefore(n, parent->children);
  else
    Append(n, parent);
}

xmlNode *NewText(xmlDoc *doc, const std::string &text) {
  return xmlNewDocTextLen(doc, X(text.c_str()), static_cast<int>(text.size()));
}

xmlNode *NewElement(xmlDoc *doc, const xmlNode *near, const char *name) {
  xmlNode *e = xmlNewDocNode(doc, nullptr, X(name), nullptr);
  // In the XHTML namespace if what it's going beside is.
  while (near && near->type != XML_ELEMENT_NODE)
    near = near->parent;
  if (near && near->ns)
    e->ns = near->ns;
  return e;
}

xmlNode *ShallowCopy(xmlNode *element) {
  xmlNode *copy = xmlDocCopyNode(element, element->doc, 2);
  RemoveAttribute(copy, "id");
  return copy;
}

xmlNode *SplitText(xmlNode *text, size_t at) {
  const std::string content = Content(text);
  at = std::min(at, content.size());
  xmlNode *rest = NewText(text->doc, content.substr(at));
  rest->type = text->type == XML_CDATA_SECTION_NODE ? XML_TEXT_NODE : rest->type;
  SetContent(text, content.substr(0, at));
  InsertAfter(rest, text);
  return rest;
}

xmlNode *SplitBefore(xmlNode *node, xmlNode *top) {
  xmlNode *cur = node;
  while (cur->parent && cur->parent != top) {
    xmlNode *parent = cur->parent;
    if (cur->prev) {
      // The rest of parent, from cur, in a copy of it after it.
      xmlNode *copy = ShallowCopy(parent);
      InsertAfter(copy, parent);
      for (xmlNode *c = cur; c;) {
        xmlNode *next = c->next;
        Append(c, copy);
        c = next;
      }
      cur = copy;
    } else {
      cur = parent;
    }
  }
  return cur;
}

xmlNode *SplitElement(xmlNode *element, xmlNode *node) {
  xmlNode *start = SplitBefore(node, element);
  xmlNode *copy = ShallowCopy(element);
  InsertAfter(copy, element);
  for (xmlNode *c = start; c;) {
    xmlNode *next = c->next;
    Append(c, copy);
    c = next;
  }
  return copy;
}

xmlNode *Isolate(xmlNode *node, xmlNode *top) {
  xmlNode *start = SplitBefore(node, top);
  // And split again after it.
  for (xmlNode *cur = node; cur && cur != start; cur = cur->parent)
    if (cur->next) {
      SplitBefore(cur->next, top);
      break;
    }
  if (start == node || !start->next)
    return start;
  // start's later siblings that came out of the same element are already
  // split off by SplitBefore; start holds node alone.
  return start;
}

xmlNode *Wrap(xmlNode *node, const char *name) {
  xmlNode *e = NewElement(node->doc, node->parent, name);
  InsertBefore(e, node);
  Append(node, e);
  return e;
}

void Unwrap(xmlNode *element) {
  for (xmlNode *c = element->children; c;) {
    xmlNode *next = c->next;
    InsertBefore(c, element);
    c = next;
  }
  Unlink(element);
  xmlFreeNode(element);
}

void MoveChildren(xmlNode *from, xmlNode *to) {
  for (xmlNode *c = from->children; c;) {
    xmlNode *next = c->next;
    Append(c, to);
    c = next;
  }
}

bool HasContent(const xmlNode *element) {
  for (const xmlNode *c = element->children; c; c = c->next) {
    if (c->type == XML_ELEMENT_NODE)
      return true;
    if (IsText(c)) {
      const std::string t = Content(c);
      if (std::any_of(t.begin(), t.end(), [](char ch) { return !IsSpace(ch); }))
        return true;
    }
  }
  return false;
}

void RemoveEmptyAncestors(xmlNode *n, const xmlNode *stop) {
  while (n && n != stop && n->type == XML_ELEMENT_NODE && !HasContent(n) &&
         !Is(n, "body") && !Is(n, "html")) {
    xmlNode *parent = n->parent;
    Unlink(n);
    xmlFreeNode(n);
    n = parent;
  }
}

std::vector<size_t> MapText(const std::string &content, const std::string &text) {
  // As the reader collapses white space, first; then as pre text.
  for (int pre = 0; pre < 2; ++pre) {
    std::vector<size_t> map(text.size() + 1, 0);
    size_t i = 0;
    bool ok = true;
    for (size_t j = 0; j < text.size() && ok; ++j) {
      const char p = text[j];
      if (pre) {
        while (i < content.size() && content[i] == '\r')
          ++i;
        map[j] = i;
        ok = i < content.size() && content[i] == p;
        ++i;
      } else if (p == ' ') {
        map[j] = i;
        size_t spaces = 0;
        while (i < content.size() && IsSpace(content[i]))
          ++i, ++spaces;
        ok = spaces > 0;
      } else {
        while (i < content.size() && IsSpace(content[i]))
          ++i;
        map[j] = i;
        ok = i < content.size() && content[i] == p;
        ++i;
      }
    }
    if (ok) {
      map[text.size()] = std::min(i, content.size());
      return map;
    }
  }
  return {};
}

// ---- Attributes

std::string Attribute(const xmlNode *element, const char *name) {
  for (const xmlAttr *a = element ? element->properties : nullptr; a; a = a->next)
    if (xmlStrcasecmp(a->name, X(name)) == 0 && !a->ns) {
      xmlChar *v = xmlNodeGetContent(reinterpret_cast<const xmlNode *>(a));
      std::string out = v ? reinterpret_cast<const char *>(v) : "";
      xmlFree(v);
      return out;
    }
  return {};
}

void RemoveAttribute(xmlNode *element, const char *name) {
  for (xmlAttr *a = element ? element->properties : nullptr; a; a = a->next)
    if (xmlStrcasecmp(a->name, X(name)) == 0 && !a->ns) {
      xmlRemoveProp(a);
      return;
    }
}

void SetAttribute(xmlNode *element, const char *name, const std::string &value) {
  RemoveAttribute(element, name);
  xmlNewProp(element, X(name), X(value.c_str()));
}

void SetStyle(xmlNode *element, const std::string &property,
              const std::string &value) {
  const std::string style = Attribute(element, "style");
  std::string out;
  std::stringstream in(style);
  std::string declaration;
  while (std::getline(in, declaration, ';')) {
    const size_t colon = declaration.find(':');
    if (colon == std::string::npos)
      continue;
    std::string name = declaration.substr(0, colon);
    name.erase(0, name.find_first_not_of(" \t\n"));
    name.erase(name.find_last_not_of(" \t\n") + 1);
    if (Lower(name) == property)
      continue;
    std::string kept = declaration;
    kept.erase(0, kept.find_first_not_of(" \t\n"));
    if (!out.empty())
      out += "; ";
    out += kept;
  }
  if (!value.empty()) {
    if (!out.empty())
      out += "; ";
    out += property + ": " + value;
  }
  if (out.empty())
    RemoveAttribute(element, "style");
  else
    SetAttribute(element, "style", out);
}

void Elements(xmlNode *n, std::vector<xmlNode *> &out) {
  if (!n)
    return;
  if (n->type == XML_ELEMENT_NODE)
    out.push_back(n);
  for (xmlNode *c = n->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE)
      Elements(c, out);
}

xmlNode *Body(xmlDoc *doc) {
  xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  for (xmlNode *c = root ? root->children : nullptr; c; c = c->next)
    if (Is(c, "body"))
      return c;
  return root;
}

std::string RelativeHref(const std::string &fromFile, const std::string &toPath) {
  auto split = [](const std::string &p) {
    std::vector<std::string> parts;
    std::stringstream in(p);
    std::string part;
    while (std::getline(in, part, '/'))
      parts.push_back(part);
    return parts;
  };
  std::vector<std::string> from = split(fromFile), to = split(toPath);
  if (!from.empty())
    from.pop_back(); // The file's folder
  size_t same = 0;
  while (same < from.size() && same + 1 < to.size() && from[same] == to[same])
    ++same;
  std::string out;
  for (size_t i = same; i < from.size(); ++i)
    out += "../";
  for (size_t i = same; i < to.size(); ++i) {
    out += to[i];
    if (i + 1 < to.size())
      out += '/';
  }
  return out;
}

} // namespace EPUBEdit::Dom
