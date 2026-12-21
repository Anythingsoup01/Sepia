#pragma once

#include <pango/pango.h>

#include <cmath>
#include <string>

// Pango's units and points, and fonts Linux has in place of Office's.
namespace DOCX {

inline float ToPoints(int units) { return static_cast<float>(units) / PANGO_SCALE; }
inline int ToUnits(float points) { return static_cast<int>(std::lround(points * PANGO_SCALE)); }

// A font family list for Pango: the font, then the ones that take its
// place (metric compatible where there is one).
std::string Family(const std::string &font);

} // namespace DOCX
