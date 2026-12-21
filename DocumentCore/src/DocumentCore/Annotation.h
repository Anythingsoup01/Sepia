#pragma once

#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentCore {

enum class AnnotationType {
  Highlight, // Covers words (or, on a page without text, an area)
  Note,      // An icon at a point, with text
  // Marks on words, like Highlight: a line under, through, or a wavy line
  // under them.
  Underline,
  StrikeOut,
  Squiggly,
  // Shapes drawn on the page, outlined in their colour.
  Rectangle, // Rects[0] is its box
  Ellipse,   // The ellipse inside Rects[0]
  Line,      // Strokes[0]: from, to; Arrow puts an arrowhead at "to"
  Ink,       // Freehand: each stroke of the pen a list of points
  // Marked for redaction: the words (one rectangle per line) or areas in
  // Rects, whose content applying redactions removes for good.
  Redact,
};

// Marks that cover words, held as one rectangle per line. A redaction mark
// is one too, though it may cover an area instead.
inline bool IsTextMarkup(AnnotationType type) {
  return type == AnnotationType::Highlight ||
         type == AnnotationType::Underline ||
         type == AnnotationType::StrikeOut ||
         type == AnnotationType::Squiggly || type == AnnotationType::Redact;
}
// Shapes and drawing, which have a line width.
inline bool IsShape(AnnotationType type) {
  return type == AnnotationType::Rectangle ||
         type == AnnotationType::Ellipse || type == AnnotationType::Line ||
         type == AnnotationType::Ink;
}

// One highlight or note, independent of any file format. Positions are in
// page points, as Rect.
struct Annotation {
  AnnotationType Type = AnnotationType::Highlight;
  uint32_t Page = 0;  // 0 based
  uint32_t Color = 0; // 0xRRGGBB

  // Highlight and the other text marks: one rectangle per line covered.
  // Rectangle and Ellipse: their box, alone.
  std::vector<Rect> Rects;
  // Text marks: the words covered, for showing and searching later.
  std::string Quote;

  // Line and Ink: the points of each stroke.
  std::vector<std::vector<Point>> Strokes;
  float Width = 0.0f;  // Shapes: the line's width in points
  bool Arrow = false;  // Line: an arrowhead at its end

  // Note: the icon's top left corner.
  float X = 0.0f, Y = 0.0f;

  // A note's text, or a comment on anything else, where it may be empty.
  std::string Text;

  // Where the module read it from, so saving can keep what this struct
  // doesn't hold (an author, dates). Only the module that set it knows what
  // it means; 0 is a new annotation. Everyone else copies it untouched.
  uint64_t SourceKey = 0;
  // Where it is in text that flows from page to page (an e-book), so it
  // follows its words when the pages are laid out again. Only the module
  // knows what it means; everyone else copies it untouched. Empty for a new
  // annotation, and for formats with fixed pages.
  std::string Anchor;
};

} // namespace DocumentCore
