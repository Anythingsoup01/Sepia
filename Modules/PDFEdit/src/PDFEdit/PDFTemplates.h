#pragma once

#include "DocumentCore/Module.h"

#include <qpdf/QPDFObjectHandle.hh>

#include <string>
#include <vector>

class QPDF;

// The PDF edit module's new documents: a blank page, and templates made of
// text boxes and pictures (blocks of colour), so every part of them stays
// movable and editable, like anything added in the editor.
namespace PDFEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List();

// A blank page of the given size, added at the end of pdf.
QPDFObjectHandle AddPage(QPDF &pdf, DocumentCore::PageSize size);

// Adds a template's pages to pdf (an empty document) on paper of the given
// size, upright; an empty or unknown id is one blank page. Throws
// std::exception with a message for the user if it can't.
void Build(QPDF &pdf, const std::string &id, DocumentCore::PageSize paper);

} // namespace PDFEdit::Templates
