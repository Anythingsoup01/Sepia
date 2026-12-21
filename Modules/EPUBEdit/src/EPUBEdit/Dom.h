#pragma once

#include <libxml/tree.h>

#include <string>
#include <vector>

// Small changes to libxml2 trees, for editing a book's XHTML. Nodes are
// linked and unlinked here by hand: libxml2's own xmlAddChild and friends
// merge neighbouring text nodes and free the one added, which would leave
// pointers held elsewhere dangling.
namespace EPUBEdit::Dom {

inline const char *Name(const xmlNode *n) {
  return n ? reinterpret_cast<const char *>(n->name) : "";
}
// An element with this local name (any case, any namespace).
bool Is(const xmlNode *n, const char *name);
bool IsText(const xmlNode *n);
std::string Content(const xmlNode *n);
void SetContent(xmlNode *text, const std::string &content);

void Unlink(xmlNode *n);
void InsertBefore(xmlNode *n, xmlNode *before);
void InsertAfter(xmlNode *n, xmlNode *after);
void Append(xmlNode *n, xmlNode *parent);
void Prepend(xmlNode *n, xmlNode *parent);

xmlNode *NewText(xmlDoc *doc, const std::string &text);
// An element in the same namespace as near (its parent, usually).
xmlNode *NewElement(xmlDoc *doc, const xmlNode *near, const char *name);
// A copy of an element without its children or its id, for the second half
// of one that's split.
xmlNode *ShallowCopy(xmlNode *element);

// Splits a text node at a byte offset: the node keeps the start, and the
// new node after it, returned, the rest.
xmlNode *SplitText(xmlNode *text, size_t at);
// Splits node's ancestors below top so that node starts the child of top
// that it's in, which is returned: everything before node stays in the
// ancestors it was in.
xmlNode *SplitBefore(xmlNode *node, xmlNode *top);
// Splits element in two before node (inside it): the second half, a copy
// without the id, is returned, after element.
xmlNode *SplitElement(xmlNode *element, xmlNode *node);
// node's ancestors from just below top split so that the child of top it's
// in holds node and nothing else; returned.
xmlNode *Isolate(xmlNode *node, xmlNode *top);
// Wraps node in a new element; returned.
xmlNode *Wrap(xmlNode *node, const char *name);
// Replaces an element by its children; the element is freed.
void Unwrap(xmlNode *element);
// Moves element's children to the end of to.
void MoveChildren(xmlNode *from, xmlNode *to);
// Takes away empty containers above n, up to (not including) stop: those
// with nothing but white space left in them.
void RemoveEmptyAncestors(xmlNode *n, const xmlNode *stop);
bool HasContent(const xmlNode *element);

// The text node's content index for each byte of text the reader made of
// it (and one past the end): text is content with white space collapsed
// (or, for pre, with carriage returns taken out). Empty if it doesn't
// match (a text-transform changed the case).
std::vector<size_t> MapText(const std::string &content, const std::string &text);

// A style attribute's property set, or taken away (value empty).
void SetStyle(xmlNode *element, const std::string &property,
              const std::string &value);
void RemoveAttribute(xmlNode *element, const char *name);
std::string Attribute(const xmlNode *element, const char *name);
void SetAttribute(xmlNode *element, const char *name, const std::string &value);

// Every element below n (n too) in document order.
void Elements(xmlNode *n, std::vector<xmlNode *> &out);
// The body of an XHTML document, or its root.
xmlNode *Body(xmlDoc *doc);

// The path from one file in the book to another, as an href.
std::string RelativeHref(const std::string &fromFile, const std::string &toPath);

} // namespace EPUBEdit::Dom
