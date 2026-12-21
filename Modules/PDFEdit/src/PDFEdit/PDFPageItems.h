#pragma once

#include "DocumentCore/PageItem.h"

#include <string>
#include <vector>

class QPDF;

// Added text and pictures as PDF annotations: text boxes as /FreeText (any,
// except callouts), pictures as /Stamp annotations this module made, which
// it marks with /DVImage. Every function that changes pdf throws
// std::exception with a message for the user if it can't.
namespace PDFEdit::PageItems {

// Space between a text box's edge and its text, in points.
inline constexpr double TextPadding = 2.0;

void List(QPDF &pdf, std::vector<DocumentCore::PageItem> &items);

void AddText(QPDF &pdf, const DocumentCore::PageItem &item);
// file is a PNG or JPEG's bytes. width is in points; 0 for its natural
// size, made smaller to fit.
void AddImage(QPDF &pdf, uint32_t page, float x, float y,
              const std::string &file, float width = 0.0f);
// A block of solid colour (0xRRGGBB) filling box: a picture, so it can be
// moved, resized and deleted like one.
void AddColorBlock(QPDF &pdf, uint32_t page, const DocumentCore::Rect &box,
                   uint32_t rgb);
void Update(QPDF &pdf, uint32_t index, const DocumentCore::PageItem &item);
void Remove(QPDF &pdf, uint32_t index);

} // namespace PDFEdit::PageItems
