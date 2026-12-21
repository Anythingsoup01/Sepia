#pragma once

#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>

namespace DocumentCore {

enum class PageItemType : uint8_t {
  Text,  // A text box
  Image, // A picture
};

enum class TextAlign : uint8_t { Left, Center, Right, Justify };

// How a text box's text looks. It applies to the whole box.
struct TextStyle {
  std::string Font; // A family, as Fonts::ListFamilies gives; empty: the
                    // system's default. Missing fonts get the closest.
  float Size = 12.0f; // Points
  uint32_t Color = 0x000000; // 0xRRGGBB
  bool Bold = false;
  bool Italic = false;
  bool Underline = false;
  bool Strikethrough = false;
  TextAlign Align = TextAlign::Left;

  bool operator==(const TextStyle &) const = default;
};

// Text or a picture on top of a page, which stays movable and editable for
// good (in a PDF, a FreeText or Stamp annotation). The document draws it:
// the viewer only places it.
struct PageItem {
  PageItemType Type = PageItemType::Text;
  uint32_t Page = 0;
  Rect Box; // Display coordinates, as Annotation's
  // Text boxes: the text (wrapped to the box) and its style.
  std::string Text;
  TextStyle Style;
};

} // namespace DocumentCore
