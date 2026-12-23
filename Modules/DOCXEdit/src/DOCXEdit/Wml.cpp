#include "DOCXEdit/Wml.h"

#include <cstring>
#include <vector>

namespace DOCXEdit::Wml {

static const char *Transitional = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
static const char *Strict = "http://purl.oclc.org/ooxml/wordprocessingml/main";

static const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }
static const char *C(const xmlChar *s) { return reinterpret_cast<const char *>(s); }

static bool IsWordNs(const xmlNs *ns) {
  return ns && ns->href &&
         (!std::strcmp(C(ns->href), Transitional) || !std::strcmp(C(ns->href), Strict));
}

bool Is(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && IsWordNs(n->ns) && !std::strcmp(C(n->name), name);
}

xmlNode *NextElement(xmlNode *n) {
  for (n = n ? n->next : nullptr; n; n = n->next)
    if (n->type == XML_ELEMENT_NODE)
      return n;
  return nullptr;
}

xmlNode *FirstElement(xmlNode *n) {
  for (n = n ? n->children : nullptr; n; n = n->next)
    if (n->type == XML_ELEMENT_NODE)
      return n;
  return nullptr;
}

xmlNode *Child(xmlNode *n, const char *name) {
  for (xmlNode *c = n ? n->children : nullptr; c; c = c->next)
    if (Is(c, name))
      return c;
  return nullptr;
}

xmlNode *Ancestor(xmlNode *n, const char *name) {
  for (; n; n = n->parent)
    if (Is(n, name))
      return n;
  return nullptr;
}

static xmlNs *WordNs(xmlNode *near) {
  if (near && near->type == XML_ELEMENT_NODE && IsWordNs(near->ns))
    return near->ns;
  if (!near || !near->doc)
    return nullptr;
  if (xmlNs *ns = xmlSearchNsByHref(near->doc, near, X(Transitional)))
    return ns;
  return xmlSearchNsByHref(near->doc, near, X(Strict));
}

xmlNode *New(xmlNode *near, const char *name) {
  xmlNode *n = xmlNewDocNode(near->doc, WordNs(near), X(name), nullptr);
  return n;
}

std::string Val(const xmlNode *n, const char *attribute) {
  if (!n)
    return {};
  for (xmlAttr *a = n->properties; a; a = a->next)
    if (!std::strcmp(C(a->name), attribute) && (!a->ns || IsWordNs(a->ns))) {
      xmlChar *v = xmlNodeGetContent(reinterpret_cast<xmlNode *>(a));
      std::string out = v ? C(v) : "";
      xmlFree(v);
      return out;
    }
  return {};
}

void SetVal(xmlNode *n, const std::string &value, const char *attribute) {
  xmlSetNsProp(n, WordNs(n), X(attribute), X(value.c_str()));
}

void RemoveVal(xmlNode *n, const char *attribute) {
  for (xmlAttr *a = n->properties; a; a = a->next)
    if (!std::strcmp(C(a->name), attribute) && (!a->ns || IsWordNs(a->ns))) {
      xmlRemoveProp(a);
      return;
    }
}

std::string TextOf(const xmlNode *t) {
  xmlChar *v = xmlNodeGetContent(t);
  std::string out = v ? C(v) : "";
  xmlFree(v);
  return out;
}

void SetText(xmlNode *t, const std::string &text) {
  while (t->children) {
    xmlNode *c = t->children;
    xmlUnlinkNode(c);
    xmlFreeNode(c);
  }
  if (!text.empty()) {
    xmlNode *content = xmlNewDocTextLen(t->doc, X(text.c_str()), static_cast<int>(text.size()));
    xmlAddChild(t, content);
    auto space = [](char c) { return c == ' ' || c == '\t'; };
    if (space(text.front()) || space(text.back()))
      xmlNodeSetSpacePreserve(t, 1);
  }
}

xmlNode *NewText(xmlNode *near, const std::string &text) {
  xmlNode *t = New(near, "t");
  SetText(t, text);
  return t;
}

// A node copied on its own declares the namespaces it uses itself; once
// it's in the tree, those its ancestors declare already go.
static void Retarget(xmlNode *n, xmlNs *from, xmlNs *to) {
  if (n->type != XML_ELEMENT_NODE)
    return;
  if (n->ns == from)
    n->ns = to;
  for (xmlAttr *a = n->properties; a; a = a->next)
    if (a->ns == from)
      a->ns = to;
  for (xmlNode *c = n->children; c; c = c->next)
    Retarget(c, from, to);
}

static void Settle(xmlNode *n) {
  if (n->type != XML_ELEMENT_NODE)
    return;
  for (xmlNode *c = n->children; c; c = c->next)
    Settle(c);
  xmlNs **link = &n->nsDef;
  while (xmlNs *ns = *link) {
    xmlNs *outer = n->parent && n->parent->type == XML_ELEMENT_NODE
                       ? xmlSearchNs(n->doc, n->parent, ns->prefix)
                       : nullptr;
    if (outer && outer->href && ns->href &&
        !std::strcmp(C(outer->href), C(ns->href))) {
      Retarget(n, ns, outer);
      *link = ns->next;
      ns->next = nullptr;
      xmlFreeNs(ns);
    } else {
      link = &ns->next;
    }
  }
}

// libxml2's own functions merge text nodes they put next to each other,
// freeing one; elements are all that's moved here, but this is by hand to
// be sure nothing held is freed.
void InsertBefore(xmlNode *n, xmlNode *before) {
  xmlUnlinkNode(n);
  n->parent = before->parent;
  n->doc = before->doc;
  n->prev = before->prev;
  n->next = before;
  if (before->prev)
    before->prev->next = n;
  else if (before->parent)
    before->parent->children = n;
  before->prev = n;
  Settle(n);
}

void InsertAfter(xmlNode *n, xmlNode *after) {
  xmlUnlinkNode(n);
  n->parent = after->parent;
  n->doc = after->doc;
  n->prev = after;
  n->next = after->next;
  if (after->next)
    after->next->prev = n;
  else if (after->parent)
    after->parent->last = n;
  after->next = n;
  Settle(n);
}

void Append(xmlNode *n, xmlNode *parent) {
  xmlUnlinkNode(n);
  n->parent = parent;
  n->doc = parent->doc;
  n->next = nullptr;
  n->prev = parent->last;
  if (parent->last)
    parent->last->next = n;
  else
    parent->children = n;
  parent->last = n;
  Settle(n);
}

static std::vector<xmlNode *> *g_Removed = nullptr;

void WatchRemoved(std::vector<xmlNode *> *into) { g_Removed = into; }

static void NoteParagraphs(xmlNode *n) {
  if (n->type != XML_ELEMENT_NODE)
    return;
  if (Is(n, "p"))
    g_Removed->push_back(n);
  for (xmlNode *c = n->children; c; c = c->next)
    NoteParagraphs(c);
}

void Remove(xmlNode *n) {
  if (g_Removed)
    NoteParagraphs(n);
  xmlUnlinkNode(n);
  xmlFreeNode(n);
}

static bool IsProperties(const xmlNode *n) {
  return Is(n, "rPr") || Is(n, "pPr") || Is(n, "sdtPr") || Is(n, "sdtEndPr");
}

xmlNode *Properties(xmlNode *element, bool make) {
  const char *name = Is(element, "p")     ? "pPr"
                     : Is(element, "tc")  ? "tcPr"
                     : Is(element, "tr")  ? "trPr"
                     : Is(element, "tbl") ? "tblPr"
                                          : "rPr";
  if (xmlNode *pr = Child(element, name))
    return pr;
  if (!make)
    return nullptr;
  xmlNode *pr = New(element, name);
  // A row's come after its table property exceptions.
  if (xmlNode *exceptions = Child(element, "tblPrEx"); exceptions && !std::strcmp(name, "trPr")) {
    InsertAfter(pr, exceptions);
    return pr;
  }
  if (xmlNode *first = element->children)
    InsertBefore(pr, first);
  else
    Append(pr, element);
  return pr;
}

// The order Word's schema puts properties in (CT_RPr with the paragraph
// mark's change tracking, and CT_PPrBase with what follows it).
static const char *RunOrder[] = {
    "ins",       "del",       "moveFrom",   "moveTo",     "rStyle",   "rFonts",    "b",
    "bCs",       "i",         "iCs",        "caps",       "smallCaps", "strike",   "dstrike",
    "outline",   "shadow",    "emboss",     "imprint",    "noProof",  "snapToGrid", "vanish",
    "webHidden", "color",     "spacing",    "w",          "kern",     "position",  "sz",
    "szCs",      "highlight", "u",          "effect",     "bdr",      "shd",       "fitText",
    "vertAlign", "rtl",       "cs",         "em",         "lang",     "eastAsianLayout",
    "specVanish", "oMath",    "rPrChange",  nullptr};
static const char *ParagraphOrder[] = {
    "pStyle",       "keepNext",     "keepLines",     "pageBreakBefore", "framePr",
    "widowControl", "numPr",        "suppressLineNumbers", "pBdr",      "shd",
    "tabs",         "suppressAutoHyphens", "kinsoku", "wordWrap",       "overflowPunct",
    "topLinePunct", "autoSpaceDE",  "autoSpaceDN",   "bidi",            "adjustRightInd",
    "snapToGrid",   "spacing",      "ind",           "contextualSpacing", "mirrorIndents",
    "suppressOverlap", "jc",        "textDirection", "textAlignment",   "textboxTightWrap",
    "outlineLvl",   "divId",        "cnfStyle",      "rPr",             "sectPr",
    "pPrChange",    nullptr};

static const char *CellOrder[] = {
    "cnfStyle", "tcW",      "gridSpan",  "hMerge",   "vMerge",   "tcBorders",
    "shd",      "noWrap",   "tcMar",     "textDirection", "tcFitText", "vAlign",
    "hideMark", "headers",  "cellIns",   "cellDel",  "cellMerge", "tcPrChange", nullptr};
static const char *TableOrder[] = {
    "tblStyle", "tblpPr",   "tblOverlap", "bidiVisual", "tblStyleRowBandSize",
    "tblStyleColBandSize",  "tblW",       "jc",         "tblCellSpacing", "tblInd",
    "tblBorders", "shd",    "tblLayout",  "tblCellMar", "tblLook",  "tblCaption",
    "tblDescription", "tblPrChange", nullptr};
static const char *SectionOrder[] = {
    "headerReference", "footerReference", "footnotePr", "endnotePr", "type",
    "pgSz",     "pgMar",    "paperSrc",   "pgBorders",  "lnNumType", "pgNumType",
    "cols",     "formProt", "vAlign",     "noEndnote",  "titlePg",  "textDirection",
    "bidi",     "rtlGutter", "docGrid",   "printerSettings", "sectPrChange", nullptr};

static int Rank(const char **order, const xmlNode *n) {
  if (!n || n->type != XML_ELEMENT_NODE || !IsWordNs(n->ns))
    return 1000; // Others (extensions) come after
  for (int i = 0; order[i]; ++i)
    if (!std::strcmp(order[i], C(n->name)))
      return i;
  return 1000;
}

xmlNode *Property(xmlNode *properties, const char *name) {
  if (xmlNode *found = Child(properties, name))
    return found;
  const char **order = Is(properties, "pPr")      ? ParagraphOrder
                       : Is(properties, "tcPr")   ? CellOrder
                       : Is(properties, "tblPr")  ? TableOrder
                       : Is(properties, "sectPr") ? SectionOrder
                                                  : RunOrder;
  int mine = 1000;
  for (int i = 0; order[i]; ++i)
    if (!std::strcmp(order[i], name))
      mine = i;
  xmlNode *n = New(properties, name);
  for (xmlNode *c = properties->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && Rank(order, c) > mine) {
      InsertBefore(n, c);
      return n;
    }
  Append(n, properties);
  return n;
}

void RemoveProperty(xmlNode *properties, const char *name) {
  if (xmlNode *found = Child(properties, name))
    Remove(found);
}

xmlNode *RunChildOf(xmlNode *n, xmlNode *paragraph) {
  while (n->parent && n->parent != paragraph && !Is(n->parent, "r"))
    n = n->parent;
  return n;
}

bool IsEmpty(const xmlNode *element) {
  for (const xmlNode *c = element->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && !IsProperties(c))
      return false;
  return true;
}

void RemoveEmptyAround(xmlNode *n, xmlNode *paragraph) {
  while (n && n != paragraph &&
         (Is(n, "r") || Is(n, "hyperlink") || Is(n, "ins") || Is(n, "smartTag") || Is(n, "del") ||
          Is(n, "moveTo") || Is(n, "moveFrom")) &&
         IsEmpty(n)) {
    xmlNode *parent = n->parent;
    Remove(n);
    n = parent;
  }
}

xmlNode *Shell(xmlNode *element) {
  xmlNode *copy = xmlDocCopyNode(element, element->doc, 2);
  for (xmlNode *c = element->children; c; c = c->next)
    if (IsProperties(c))
      Append(xmlDocCopyNode(c, element->doc, 1), copy);
  // Word's ids for paragraphs have to be unique.
  for (xmlAttr *a = copy->properties; a;) {
    xmlAttr *next = a->next;
    if (!std::strcmp(C(a->name), "paraId") || !std::strcmp(C(a->name), "textId"))
      xmlRemoveProp(a);
    a = next;
  }
  return copy;
}

bool HasContentBefore(const xmlNode *n) {
  for (const xmlNode *c = n->prev; c; c = c->prev)
    if (c->type == XML_ELEMENT_NODE && !IsProperties(c))
      return true;
  return false;
}

xmlNode *SplitElement(xmlNode *element, xmlNode *child) {
  xmlNode *copy = Shell(element);
  InsertAfter(copy, element);
  for (xmlNode *c = child; c;) {
    xmlNode *next = c->next;
    Append(c, copy);
    c = next;
  }
  return copy;
}

xmlNode *SplitBefore(xmlNode *node, xmlNode *top) {
  xmlNode *right = node;
  while (right->parent && right->parent->parent != top) {
    xmlNode *parent = right->parent;
    right = HasContentBefore(right) ? SplitElement(parent, right) : parent;
  }
  return SplitElement(right->parent, right);
}

std::string Serialize(xmlDoc *doc) {
  xmlChar *buffer = nullptr;
  int size = 0;
  xmlDocDumpMemoryEnc(doc, &buffer, &size, "UTF-8");
  std::string out = buffer ? std::string(C(buffer), static_cast<size_t>(size)) : "";
  xmlFree(buffer);
  return out;
}

xmlNode *FindText(xmlNode *element, const std::string &text) {
  for (xmlNode *c = element->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE)
      continue;
    if (Is(c, "t") && TextOf(c).find(text) != std::string::npos)
      return c;
    if (xmlNode *found = FindText(c, text))
      return found;
  }
  return nullptr;
}

bool ReplaceMarker(xmlNode *paragraph, xmlNode *node) {
  xmlNode *t = FindText(paragraph, Marker());
  if (!t)
    return false;
  const std::string content = TextOf(t);
  const size_t at = content.find(Marker());
  const std::string after = content.substr(at + Marker().size());
  InsertAfter(node, t);
  if (!after.empty())
    InsertAfter(NewText(t, after), node);
  if (at > 0)
    SetText(t, content.substr(0, at));
  else
    Remove(t);
  return true;
}

} // namespace DOCXEdit::Wml
