#pragma once

#include <libxml/tree.h>

#include <string>
#include <vector>

// Small changes to a Word document's XML (WordprocessingML), made in place:
// what isn't changed stays exactly as it was, whatever it is.
namespace DOCXEdit::Wml {

// An element in Word's namespace (either form of it) with this local name.
bool Is(const xmlNode *n, const char *name);
// The next or previous element sibling, or null.
xmlNode *NextElement(xmlNode *n);
xmlNode *FirstElement(xmlNode *n);
// The first child element in Word's namespace with this name, or null.
xmlNode *Child(xmlNode *n, const char *name);
// The nearest ancestor (n itself too) with this name, or null.
xmlNode *Ancestor(xmlNode *n, const char *name);

// A new element in Word's namespace, as near uses it.
xmlNode *New(xmlNode *near, const char *name);
// A w:val (or other w:) attribute.
std::string Val(const xmlNode *n, const char *attribute = "val");
void SetVal(xmlNode *n, const std::string &value, const char *attribute = "val");
void RemoveVal(xmlNode *n, const char *attribute = "val");

// A w:t's text, and setting it (with xml:space="preserve", so spaces at
// its ends stay).
std::string TextOf(const xmlNode *t);
void SetText(xmlNode *t, const std::string &text);
xmlNode *NewText(xmlNode *near, const std::string &text);

// Puts n before or after another node, or at the end of a parent.
void InsertBefore(xmlNode *n, xmlNode *before);
void InsertAfter(xmlNode *n, xmlNode *after);
void Append(xmlNode *n, xmlNode *parent);
// While watching, Remove notes every paragraph it frees (so a paragraph
// made after at the same address isn't taken for the old one).
void WatchRemoved(std::vector<xmlNode *> *into);
void Remove(xmlNode *n); // Unlinked and freed

// Properties: a w:r's w:rPr, a w:p's w:pPr (a cell's, row's or table's
// too). Made (as the first child, where
// they belong) if make.
xmlNode *Properties(xmlNode *element, bool make);
// One property in a run's, paragraph's, cell's, table's or section's
// properties: found, or made in its place in the order Word requires (it rejects files with them out of
// order).
xmlNode *Property(xmlNode *properties, const char *name);
void RemoveProperty(xmlNode *properties, const char *name);

// The child of a run (or, outside runs, of the paragraph) that n is in:
// what's removed to take n out (a picture's mc:AlternateContent with it).
xmlNode *RunChildOf(xmlNode *n, xmlNode *paragraph);
// A run, or a paragraph, with nothing left in it but its properties.
bool IsEmpty(const xmlNode *element);
// Takes away the run n was in, and links and insertions around it, if
// nothing is left in them; up to (not including) the paragraph.
void RemoveEmptyAround(xmlNode *n, xmlNode *paragraph);

// A copy of an element without its content: its attributes and its
// properties (w:rPr, w:pPr, w:sdtPr), for the second half of one split.
xmlNode *Shell(xmlNode *element);
// Whether anything (but properties) comes before n in its parent.
bool HasContentBefore(const xmlNode *n);
// element split before its child: child and what follows go to a copy of
// element (its shell), put after it, which is returned.
xmlNode *SplitElement(xmlNode *element, xmlNode *child);
// Splits node's ancestors below top so that node starts the child of top
// it's in, which is returned. Ancestors with nothing before node aren't
// split, except the child of top, which always is.
xmlNode *SplitBefore(xmlNode *node, xmlNode *top);

// Serialized as Word writes it: UTF-8 with a standalone declaration.
std::string Serialize(xmlDoc *doc);
// The w:t under element whose text has text in it.
xmlNode *FindText(xmlNode *element, const std::string &text);
// Text put in a paragraph where it can go (as a marker no document has),
// found again and replaced by an element in its run: how a break or a
// picture goes in at an offset.
inline const std::string &Marker() {
  static const std::string marker = "\xEE\x80\x80\xEE\x80\x81\xEE\x80\x82";
  return marker;
}
// Takes the marker out of the w:t holding it, with node in its place.
// False if it isn't there.
bool ReplaceMarker(xmlNode *paragraph, xmlNode *node);

} // namespace DOCXEdit::Wml
