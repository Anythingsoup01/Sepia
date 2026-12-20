#pragma once

#include "DocumentCore/Geometry.h"

#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageObjectHelper.hh>

#include <algorithm>
#include <utility>

// Between a PDF page's own space (from the bottom left of its media box,
// before /Rotate) and the viewer's (points from the top left of the crop
// box as shown).
namespace PDFEdit {

// What the viewer's coordinates are measured against: the crop box and the
// page's clockwise rotation.
struct Geometry {
  double X0 = 0, Y0 = 0, X1 = 0, Y1 = 0; // Crop box
  int Rotate = 0;                        // 0, 90, 180 or 270
  double Width() const { return X1 - X0; }
  double Height() const { return Y1 - Y0; }
};

inline Geometry GetGeometry(QPDFPageObjectHelper &page) {
  Geometry g;
  QPDFObjectHandle box = page.getCropBox(false, false);
  if (box.isRectangle()) {
    QPDFObjectHandle::Rectangle r = box.getArrayAsRectangle();
    g.X0 = std::min(r.llx, r.urx);
    g.Y0 = std::min(r.lly, r.ury);
    g.X1 = std::max(r.llx, r.urx);
    g.Y1 = std::max(r.lly, r.ury);
  }
  QPDFObjectHandle rotate = page.getAttribute("/Rotate", false);
  if (rotate.isInteger())
    g.Rotate = ((static_cast<int>(rotate.getIntValue()) % 360) + 360) % 360;
  if (g.Rotate % 90 != 0)
    g.Rotate = 0;
  return g;
}

// Page space to the viewer's: from the crop box's top left as shown.
inline std::pair<float, float> ToView(const Geometry &g, double x, double y) {
  // As if unrotated: from the top left, y down.
  double u = x - g.X0, v = g.Y1 - y;
  double w = g.Width(), h = g.Height();
  switch (g.Rotate) {
  case 90:
    return {float(h - v), float(u)};
  case 180:
    return {float(w - u), float(h - v)};
  case 270:
    return {float(v), float(w - u)};
  default:
    return {float(u), float(v)};
  }
}

// The viewer's space back to the page's.
inline std::pair<double, double> ToPage(const Geometry &g, float x, float y) {
  double w = g.Width(), h = g.Height();
  double u = x, v = y;
  switch (g.Rotate) {
  case 90:
    u = y, v = h - x;
    break;
  case 180:
    u = w - x, v = h - y;
    break;
  case 270:
    u = w - y, v = x;
    break;
  default:
    break;
  }
  return {g.X0 + u, g.Y1 - v};
}

// A page space rectangle in the viewer's space.
inline DocumentCore::Rect ToView(const Geometry &g,
                                 const QPDFObjectHandle::Rectangle &r) {
  auto [ax, ay] = ToView(g, r.llx, r.lly);
  auto [bx, by] = ToView(g, r.urx, r.ury);
  return {std::min(ax, bx), std::min(ay, by), std::max(ax, bx),
          std::max(ay, by)};
}

} // namespace PDFEdit
