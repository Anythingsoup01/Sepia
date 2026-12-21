#pragma once

#include "DocumentCore/Module.h"

#include <string>
#include <vector>

// The Word edit module's new documents: a blank one, and templates made the
// way Word makes documents (its built-in styles, theme fonts, lists and
// settings), so everything in them is ordinary text in ordinary styles.
namespace DOCXEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List();

// A whole .docx file for the template (an empty or unknown id is a blank
// document) on paper of the given size: tab stops, tables and the header's
// and footer's tabs fit the page's text width.
std::string Build(const std::string &id, DocumentCore::PageSize paper);

} // namespace DOCXEdit::Templates
