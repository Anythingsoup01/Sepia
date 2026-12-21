#pragma once

#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>

namespace DocumentCore {

enum class PageItemType : uint8_t {
  Text,  // A text box
  Image, // A picture
};

// Text or a picture added on top of a page, which stays movable and
// editable (in a PDF, a FreeText or Stamp annotation), until flattened into
// the page's own content. The document draws it: the viewer only places it.
struct PageItem {
  PageItemType Type = PageItemType::Text;
  uint32_t Page = 0;
  Rect Box; // Display coordinates, as Annotation's
  // Text boxes: the text (wrapped to the box), its size in points and its
  // colour, 0xRRGGBB.
  std::string Text;
  float FontSize = 12.0f;
  uint32_t Color = 0x000000;
};

} // namespace DocumentCore
