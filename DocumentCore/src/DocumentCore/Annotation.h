#pragma once

#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentCore {

enum class AnnotationType {
  Highlight, // Covers words (or, on a page without text, an area)
  Note,      // An icon at a point, with text
};

// One highlight or note, independent of any file format. Positions are in
// page points, as Rect.
struct Annotation {
  AnnotationType Type = AnnotationType::Highlight;
  uint32_t Page = 0;  // 0 based
  uint32_t Color = 0; // 0xRRGGBB

  // Highlight: one rectangle per line it covers.
  std::vector<Rect> Rects;
  // Highlight: the words it covers, for showing and searching later.
  std::string Quote;

  // Note: the icon's top left corner.
  float X = 0.0f, Y = 0.0f;

  // A note's text, or a comment on a highlight. May be empty for highlights.
  std::string Text;

  // Where the module read it from, so saving can keep what this struct
  // doesn't hold (an author, dates). Only the module that set it knows what
  // it means; 0 is a new annotation. Everyone else copies it untouched.
  uint64_t SourceKey = 0;
};

} // namespace DocumentCore
