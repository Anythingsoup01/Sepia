#pragma once

namespace DocumentCore {

// Page size in points (1/72 of an inch), the unit PDF uses. Multiply by a
// render scale to get pixels: scale 1.0 is 72 DPI, 2.0 is 144 DPI, and so on.
struct PageSize {
  float Width = 0.0f;
  float Height = 0.0f;
};

// A point on a page, in points, from its top left corner as shown.
struct Point {
  float X = 0.0f, Y = 0.0f;
};

// A rectangle on a page, in points, with the origin at the page's top left
// corner as it is shown (after its rotation), y growing downwards.
struct Rect {
  float X0 = 0.0f, Y0 = 0.0f; // Top left
  float X1 = 0.0f, Y1 = 0.0f; // Bottom right

  float Width() const { return X1 - X0; }
  float Height() const { return Y1 - Y0; }
  bool Contains(float x, float y) const {
    return x >= X0 && x <= X1 && y >= Y0 && y <= Y1;
  }
};

} // namespace DocumentCore
