#pragma once

#include "DocumentCore/Document.h"

#include <vector>

class QPDF;

// Reading a PDF's links (/Link annotations) and table of contents
// (/Outlines), with their destinations as pages and heights in the viewer's
// space. Poppler's C++ API gives neither.
namespace PDF::Links {

// Every link that goes to a page of this document or to a web address.
// Links to other files, scripts and the like are left out.
void ReadLinks(QPDF &pdf, std::vector<DocumentCore::PageLink> &out);

// The outline, entries without a destination included (they may have
// children that do).
void ReadOutline(QPDF &pdf, std::vector<DocumentCore::OutlineItem> &out);

} // namespace PDF::Links
