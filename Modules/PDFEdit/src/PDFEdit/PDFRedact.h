#pragma once

#include "DocumentCore/Edit.h"

#include <vector>

class QPDF;

// Redaction: removing what's inside areas of pages for good, not covering
// it up. In each area:
//  - text in the page's content, and in the form XObjects it draws, is
//    taken out glyph by glyph (what's left of a line stays where it was);
//  - pictures have the pixels there painted over (a copy of the picture, so
//    other pages using it keep theirs); a picture that can't be changed that
//    way (an unusual kind of image) is removed whole, as are inline images;
//  - annotations touching it (comments, links, form fields, added text and
//    pictures) are removed;
//  - the area is filled with a colour, over the drawings left under it.
namespace PDFEdit::Redact {

// Throws std::exception with a message for the user if it can't; pdf may
// then be half changed.
void Apply(QPDF &pdf, const std::vector<DocumentCore::Redaction> &redactions,
           uint32_t color);

} // namespace PDFEdit::Redact
