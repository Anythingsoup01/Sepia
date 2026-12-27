#pragma once

#include <libxml/tree.h>

#include <cstdint>
#include <optional>
#include <string>

// Reading Office Open XML with libxml2. Elements and attributes are matched
// by namespace as well as name, and both spellings of each namespace are
// accepted: the usual ("transitional") one Word writes, and ISO's "strict"
// one.
namespace DOCX {

enum class Ns : uint8_t {
  W,   // WordprocessingML: the text
  R,   // Relationships, in attributes (r:id, r:embed)
  A,   // DrawingML
  WP,  // Pictures' place in the text
  Pic, // Pictures
  MC,  // Markup compatibility (mc:AlternateContent)
  V,   // VML, the old way of drawing
  M,   // Office Math
  WPS, // Word's shapes (wps:wsp), text boxes in them
  WPG, // Word's groups of shapes
  C,   // Charts (DrawingML charts)
  P,   // PresentationML: slides, layouts, masters
  P14, // PowerPoint 2010's additions
  Other,
};

// Which namespace a node is in.
Ns NamespaceOf(const xmlNode *node);
Ns NamespaceOf(const xmlAttr *attr);

// node is an element called name in namespace ns.
bool Is(const xmlNode *node, Ns ns, const char *name);
// The first child element called name in ns, or null.
xmlNode *Child(const xmlNode *node, Ns ns, const char *name);
// The next sibling element after node called name in ns, or null.
xmlNode *Next(const xmlNode *node, Ns ns, const char *name);

// An attribute's value, or nothing. In w: elements, attributes are in the w:
// namespace (w:val); ns says which to look for.
std::optional<std::string> Attr(const xmlNode *node, Ns ns, const char *name);
// An attribute with no namespace (most of DrawingML's: cx, cy, typeface).
std::optional<std::string> Plain(const xmlNode *node, const char *name);
// w:val of the child element name, or nothing.
std::optional<std::string> ChildVal(const xmlNode *node, const char *name);

// An on/off property such as <w:b/>, <w:b w:val="0"/>: nothing when the
// element isn't there.
std::optional<bool> OnOff(const xmlNode *node, const char *name);
bool IsTrue(const std::string &value); // "1", "true", "on"

// Numbers, in the units the file uses; nothing when there's no number.
std::optional<long> Number(const std::optional<std::string> &text);
// A length in twips: a number, or one with a unit (ST_TwipsMeasure).
std::optional<long> Twips(const std::optional<std::string> &text);
std::optional<double> Real(const std::optional<std::string> &text);
// "FF0000" as 0xFF0000; nothing for "auto" or anything else.
std::optional<uint32_t> Colour(const std::optional<std::string> &text);

// Units to points.
inline float TwipsToPoints(long twips) { return static_cast<float>(twips) / 20.0f; }
inline float EmuToPoints(long emu) { return static_cast<float>(emu) / 12700.0f; }

// The text of node and everything in it.
std::string TextOf(const xmlNode *node);

// A part of the package parsed, or null. No network, no entities from DTDs.
// Free with xmlFreeDoc.
xmlDoc *Parse(const std::string &bytes);

} // namespace DOCX
