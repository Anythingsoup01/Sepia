#pragma once

#include "DocumentCore/PageItem.h"

#include <qpdf/QPDFObjectHandle.hh>

#include <string>

class QPDF;

// Text laid out in system fonts for an appearance stream: shaped with
// HarfBuzz, wrapped to a width, aligned, and drawn in subsets of the fonts
// it uses, embedded as Type0 fonts (with ToUnicode, so it can be copied and
// searched). Characters the chosen font hasn't got come from another font
// that has them; a bold or italic the family hasn't got is faked.
namespace PDFEdit::Text {

struct Layout {
  std::string Content;    // Draws the text in a box of Width x Height
  QPDFObjectHandle Fonts; // The /Font resources it uses
  double Height = 0;      // At least what was asked: enough for every line
  std::string FontName;   // The first font's resource name, for /DA
};

// Lays text out in a box width points wide, with padding inside its
// edges, and at least minHeight tall. Throws std::runtime_error if there
// are no usable fonts.
Layout Lay(QPDF &pdf, const std::string &text,
           const DocumentCore::TextStyle &style, double width,
           double minHeight, double padding);

// How far above the baseline the top of a line of text in style is, in
// points: where Lay puts the first baseline, below the padding.
double Ascent(const DocumentCore::TextStyle &style);

// A character's advance in the installed font closest to family, in
// 1/1000 of the size; 500 if there's none.
double AdvanceOf(const std::string &family, bool bold, bool italic,
                 char32_t character);

} // namespace PDFEdit::Text
