#pragma once

#include <libxml/tree.h>

#include <string>
#include <cstdint>
#include <vector>

typedef struct _cairo cairo_t;

// Shapes' outlines: a preset's (a:prstGeom, from ECMA-376's definitions)
// or the file's own (a:custGeom), worked out for a box of a given size
// from their guides, the formulas DrawingML writes them with.
namespace PPTX {

struct Outline {
  struct Segment {
    enum Kind : uint8_t { Move, Line, Curve, Close } Type = Move;
    double X[3] = {}, Y[3] = {}; // Curves: two control points, then the end
  };
  struct Path {
    // How the path is filled: as the shape's fill, lighter or darker (a
    // shape's shading, as a cube's sides), or not at all.
    enum Shade : uint8_t { None, Normal, Lighten, LightenLess, Darken, DarkenLess } Fill = Normal;
    bool Stroke = true;
    std::vector<Segment> Segments;
  };
  std::vector<Path> Paths;
  // Where the text goes, in the box.
  double TextL = 0, TextT = 0, TextR = 0, TextB = 0;
  // The ends of an open path, and which way they point, for arrowheads.
  bool Open = false;
};

// The preset called name in a w x h box (points), with the shape's own
// adjustments (an a:avLst, or null); false for a name there's no preset of.
bool PresetOutline(const std::string &name, const xmlNode *adjustments, double w, double h, Outline &out);
// An a:custGeom in a w x h box.
bool CustomOutline(const xmlNode *custGeom, double w, double h, Outline &out);
// A rectangle, the outline when there's nothing else.
void RectOutline(double w, double h, Outline &out);

// The path, added to cr's current path.
void AddPath(cairo_t *cr, const Outline::Path &path);

} // namespace PPTX
