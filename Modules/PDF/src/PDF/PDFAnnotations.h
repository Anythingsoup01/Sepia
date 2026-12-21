#pragma once

#include "DocumentCore/Annotation.h"

#include <map>
#include <string>
#include <vector>

class QPDF;

// Reading and writing the annotations the viewer edits as real PDF
// annotations: highlights, underlines, strike outs and squiggly lines as the
// text markup kinds, notes as /Text, rectangles and ellipses as /Square and
// /Circle, lines as /Line, drawing as /Ink and marks for redaction as
// /Redact. Every other kind (links, form
// fields, stamps...) is left alone.
//
// The viewer works in points from the top left of the page as shown; PDF
// annotations are in the page's own space, from the bottom left of its media
// box and before its /Rotate. Conversions go through the page's crop box
// (what is shown) and rotation.
namespace PDF::Annotations {

// What the viewer doesn't hold of an annotation read from a PDF (its author,
// dates, opacity, icon), kept as PDF syntax to write back on saving.
struct Source {
  std::map<std::string, std::string> Keys; // "/T" -> "(Ann)"
};

// Reads every highlight and note in pdf into out, and removes them from
// it, so what renders pdf doesn't draw them under the viewer's own. Each one
// read gets a SourceKey: its index in sources, plus 1. One that can't be
// understood is left in the PDF. Returns how many were taken out.
size_t Extract(QPDF &pdf, std::vector<DocumentCore::Annotation> &out,
               std::vector<Source> &sources);

// Adds annotations to pdf's pages. SourceKeys index sources, as Extract
// made them; annotations on pages past the end are skipped.
void Write(QPDF &pdf, const std::vector<DocumentCore::Annotation> &annotations,
           const std::vector<Source> &sources);

} // namespace PDF::Annotations
