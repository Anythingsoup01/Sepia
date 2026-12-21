#pragma once

#include "DocumentCore/Edit.h"

#include <vector>

class QPDF;

// Recognised text (from OCR) added to pages as an invisible layer, the way
// scanned documents are made searchable: each word drawn in render mode 3
// (neither filled nor stroked), stretched over where it is in the page's
// picture, in a font with no glyphs whose codes map to the words' Unicode
// text, so readers find, choose and copy it.
namespace PDFEdit::TextLayer {

// Throws std::exception with a message for the user if it can't.
void Add(QPDF &pdf, const std::vector<DocumentCore::PageWords> &pages);

} // namespace PDFEdit::TextLayer
