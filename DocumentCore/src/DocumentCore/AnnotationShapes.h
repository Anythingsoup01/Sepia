#pragma once

#include "DocumentCore/Annotation.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

// How annotations are drawn, shared by the viewer (on screen) and the modules
// (in the file), so a saved document looks as it did while editing. All in
// page points, as Rect.
namespace DocumentCore::AnnotationShapes {

// A shape's line width when it has none.
inline constexpr float DefaultWidth = 1.5f;

// The line a text mark draws over one of its rectangles (one line of text):
// how far down it is and how thick. A squiggly line waves about it.
struct MarkLine {
  float Y = 0.0f;
  float Thickness = 0.0f;
};
inline MarkLine GetMarkLine(AnnotationType type, const Rect &r) {
  const float h = r.Height();
  const float thickness = std::max(0.6f, h * 0.07f);
  if (type == AnnotationType::StrikeOut)
    return {r.Y0 + h * 0.5f, thickness};
  if (type == AnnotationType::Squiggly)
    return {r.Y1 - h * 0.1f, thickness * 0.85f};
  return {r.Y1 - h * 0.08f, thickness}; // Underline
}

// A squiggly line's zigzag across a rectangle.
inline std::vector<Point> SquigglyPoints(const Rect &r) {
  const MarkLine line = GetMarkLine(AnnotationType::Squiggly, r);
  const float h = r.Height();
  const float amplitude = std::max(0.6f, h * 0.05f);
  const float step = std::max(1.2f, h * 0.12f);
  std::vector<Point> points;
  bool up = true;
  for (float x = r.X0; x < r.X1; x += step, up = !up)
    points.push_back({x, line.Y + (up ? -amplitude : amplitude)});
  points.push_back({r.X1, line.Y + (up ? -amplitude : amplitude)});
  return points;
}

// An open arrowhead at "to": the ends of its two sides.
inline std::pair<Point, Point> ArrowWings(Point from, Point to, float width) {
  float dx = to.X - from.X, dy = to.Y - from.Y;
  const float length = std::sqrt(dx * dx + dy * dy);
  if (length < 0.001f)
    return {to, to};
  dx /= length, dy /= length;
  const float size = std::min(5.0f + width * 3.0f, length);
  const float c = std::cos(0.5f), s = std::sin(0.5f); // About 29 degrees
  // The line's direction turned each way, pointing back from the tip.
  return {Point{to.X - size * (dx * c - dy * s), to.Y - size * (dy * c + dx * s)},
          Point{to.X - size * (dx * c + dy * s), to.Y - size * (dy * c - dx * s)}};
}

// The four Bézier curves of an ellipse in a box, as the start point and then
// three points per curve.
inline std::vector<Point> EllipseCurves(const Rect &r) {
  const float k = 0.5523f; // Makes a quarter circle from one cubic curve
  const float cx = (r.X0 + r.X1) * 0.5f, cy = (r.Y0 + r.Y1) * 0.5f;
  const float rx = r.Width() * 0.5f, ry = r.Height() * 0.5f;
  return {
      {cx + rx, cy},
      {cx + rx, cy + ry * k}, {cx + rx * k, cy + ry}, {cx, cy + ry},
      {cx - rx * k, cy + ry}, {cx - rx, cy + ry * k}, {cx - rx, cy},
      {cx - rx, cy - ry * k}, {cx - rx * k, cy - ry}, {cx, cy - ry},
      {cx + rx * k, cy - ry}, {cx + rx, cy - ry * k}, {cx + rx, cy},
  };
}

} // namespace DocumentCore::AnnotationShapes
