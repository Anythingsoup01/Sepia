#pragma once

#include "DOCX/Package.h"

#include <libxml/tree.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

typedef struct _cairo cairo_t;

// DrawingML's colours, fills and lines, as slides, layouts and masters use
// them: colours from the theme through the master's colour map, changed by
// lighter, darker, see-through and the rest; fills of a colour, a gradient,
// a picture or a pattern; lines with dashes and arrowheads.
namespace PPTX {

struct Rgba {
  double R = 0, G = 0, B = 0, A = 1;
  static Rgba FromHex(uint32_t rgb, double alpha = 1.0) {
    return {((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0, alpha};
  }
  uint32_t Hex() const;
};

// A theme (ppt/theme/themeN.xml): its colours, fonts and the fills, lines
// and backgrounds shapes refer to by number (p:style, p:bgRef).
struct Theme {
  std::map<std::string, uint32_t> Colours; // dk1, lt1, accent1...
  std::string Major = "Calibri Light", Minor = "Calibri";
  std::vector<const xmlNode *> Fills, Lines, Effects, Backgrounds; // In the theme's document
  xmlDoc *Doc = nullptr;                                         // Owned by whoever read it
};

// What a colour is read against: the theme, the colour map in effect
// (bg1 -> lt1, tx1 -> dk1...), and the colour a style reference gives
// placeholders' "phClr".
struct ColourContext {
  const PPTX::Theme *Palette = nullptr;
  std::map<std::string, std::string> Map;
  std::optional<Rgba> Placeholder;
};

// The first colour element in parent (a:srgbClr, a:schemeClr...), with its
// changes made; nothing if there's none.
std::optional<Rgba> ReadColour(const xmlNode *parent, const ColourContext &context);

struct GradientStop {
  double At = 0; // 0..1
  Rgba Colour;
};

struct Fill {
  enum Kind : uint8_t { Unset, None, Solid, Gradient, Picture, Pattern, Group } Type = Unset;
  Rgba Colour; // Solid; a pattern's foreground
  Rgba Back;   // A pattern's background
  std::vector<GradientStop> Stops;
  double Angle = 0;     // Linear gradients: degrees clockwise from left to right
  bool Radial = false;  // Path gradients (circle, rect, shape)
  double FocusX = 0.5, FocusY = 0.5; // Where a radial one's centre is, 0..1 of the box
  std::string PicturePart;           // A picture fill's picture
  double CropL = 0, CropT = 0, CropR = 0, CropB = 0; // a:srcRect, shares of the picture
  bool Tile = false;
  double PictureAlpha = 1;
  bool Set() const { return Type != Unset; }
};

struct LineEnd {
  std::string Kind; // "triangle", "arrow", "stealth", "diamond", "oval"; empty for none
  char Width = 'm', Length = 'm'; // 's', 'm', 'l'
};

struct Line {
  bool Has = false; // Any a:ln seen (else the style's, or none)
  double Width = 0.75; // Points
  Fill Paint;          // None for no line
  std::vector<double> Dashes; // In line widths; empty for solid
  char Cap = 'f';             // 'f' flat, 'r' round, 's' square
  char Join = 'r';            // 'r' round, 'b' bevel, 'm' mitre
  LineEnd Head, Tail;
};

// Reads the fill in props (a:spPr, a:bgPr, a:tcPr...): the first fill
// element there. rels are those of the part props is in, for pictures.
Fill ReadFill(const xmlNode *props, const ColourContext &context,
              const DOCX::Relationships &rels);
// The fill element itself (a:solidFill, a:gradFill...).
Fill ReadFillElement(const xmlNode *fill, const ColourContext &context,
                     const DOCX::Relationships &rels);
// An a:ln element, on top of what's already in line.
void ReadLine(const xmlNode *ln, const ColourContext &context, Line &line);

// The theme's fill (or line, or background) number index (1-based; 1000
// and up for backgrounds), with phClr as colour.
Fill ThemeFill(const Theme &theme, int index, const ColourContext &context,
               const DOCX::Relationships &rels);
Line ThemeLine(const Theme &theme, int index, const ColourContext &context);

// Lengths: EMUs to points, and DrawingML's angles (60000ths of a degree).
inline double Emu(long emu) { return emu / 12700.0; }
inline double Degrees(long angle) { return angle / 60000.0; }

// Attributes as numbers.
std::optional<long> Long(const xmlNode *node, const char *name);
std::optional<std::string> Text(const xmlNode *node, const char *name);
bool Flag(const xmlNode *node, const char *name, bool fallback);

} // namespace PPTX
