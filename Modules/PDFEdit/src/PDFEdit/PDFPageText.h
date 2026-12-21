#pragma once

#include "DocumentCore/Geometry.h"
#include "PDF/PDFGeometry.h"

#include <qpdf/QPDFObjectHandle.hh>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

class QPDF;

// Text drawn in a page's own content, taken out so it can become a text box.
namespace PDFEdit::PageText {

// What the text taken out looked like: where its first glyph sat, and the
// font, size and colour most of it had.
struct Removed {
  int Glyphs = 0;          // How many were taken out; 0: none were found
  QPDFObjectHandle Font;   // Its font dictionary
  double Size = 12.0;      // As shown, in points
  uint32_t Color = 0;      // Fill colour, 0xRRGGBB
  float BaselineX = 0, BaselineY = 0; // Where it sat, display coordinates
};

// Takes the glyphs whose middles are inside any of boxes (display
// coordinates) out of a page's content streams. Everything else stays
// exactly where it was: a glyph taken out leaves its advance behind.
// Text inside form XObjects is left alone.
Removed Remove(QPDF &pdf, uint32_t page,
               const std::vector<DocumentCore::Rect> &boxes);

// The same for any content (a page's, or a form XObject's), drawn with
// the fonts given, starting from the matrix ctm (to page space) in a page
// of the given geometry. Returns the new content; removed is set to how
// many glyphs went.
std::string RemoveGlyphs(QPDF &pdf, const std::string &content,
                         QPDFObjectHandle fonts, const PDF::Geometry &geometry,
                         const std::array<double, 6> &ctm,
                         const std::vector<DocumentCore::Rect> &boxes,
                         int &removed);

// The family, bold and italic a PDF font dictionary is closest to, from its
// name and descriptor, as fontconfig can look up.
void DescribeFont(QPDFObjectHandle font, std::string &family, bool &bold,
                  bool &italic);

} // namespace PDFEdit::PageText
