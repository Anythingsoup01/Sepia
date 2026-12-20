#pragma once

#include "DocumentCore/Form.h"

#include <string>
#include <vector>

class QPDF;

// Reading and filling in a PDF's interactive form (AcroForm). Text, check
// box, radio and choice fields are listed; push buttons and signatures
// aren't. Field indices are the order of the form's field tree, so they stay
// the same as long as the fields do.
namespace PDFEdit::Forms {

void Read(QPDF &pdf, std::vector<DocumentCore::FormField> &fields,
          std::vector<DocumentCore::FormWidget> &widgets);

// Sets a field's value (see IEditableDocument::SetFieldValue) and its
// appearance. Throws std::exception, with a message for the user, if it
// can't.
void SetValue(QPDF &pdf, uint32_t field, const std::string &value);

} // namespace PDFEdit::Forms
