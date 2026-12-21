#pragma once

#include "DocumentCore/Annotation.h"

#include <cstdint>

namespace DocumentViewer {

using DocumentCore::AnnotationType;
using DocumentCore::IsShape;
using DocumentCore::IsTextMarkup;

// An annotation as the viewer holds it: the format neutral one, plus an id
// to select and change it by. Ids live only while the document is open.
struct Annotation : DocumentCore::Annotation {
  uint64_t Id = 0; // Given by the AnnotationStore; 0 is never used
};

// The colours offered for highlights and notes, as 0xRRGGBB.
inline constexpr uint32_t AnnotationColors[] = {
    0xFFE066, // Yellow
    0x8CE99A, // Green
    0x74C0FC, // Blue
    0xF783AC, // Pink
    0xFFA94D, // Orange
};
inline constexpr uint32_t DefaultAnnotationColor = AnnotationColors[0];

// Colours offered for lines (underlines, shapes, drawing), which need to
// show on white.
inline constexpr uint32_t InkColors[] = {
    0xE03131, // Red
    0x1971C2, // Blue
    0x2F9E44, // Green
    0xF08C00, // Orange
    0x000000, // Black
};
inline constexpr uint32_t DefaultInkColor = InkColors[0];
// Marks for redaction, until applied.
inline constexpr uint32_t RedactColor = 0xE03131;
// Line widths offered for shapes and drawing, in points.
inline constexpr float LineWidths[] = {0.5f, 1.0f, 1.5f, 2.0f, 3.0f, 5.0f, 8.0f};

// Colours offered for added text, which needs to read on white.
inline constexpr uint32_t TextColors[] = {
    0x000000, // Black
    0x495057, // Grey
    0xE03131, // Red
    0x1971C2, // Blue
    0x2F9E44, // Green
};

} // namespace DocumentViewer
