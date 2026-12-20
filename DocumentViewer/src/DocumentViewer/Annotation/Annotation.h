#pragma once

#include "DocumentCore/Annotation.h"

#include <cstdint>

namespace DocumentViewer {

using DocumentCore::AnnotationType;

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

} // namespace DocumentViewer
