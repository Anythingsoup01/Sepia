#pragma once

#include "DocumentCore/Module.h"

#include <string>
#include <vector>

// The Excel edit module's new workbooks: a blank one, and templates made
// the way Excel makes workbooks (a theme, cell styles, tables of numbers
// with their formulas), so they open and edit as ordinary ones anywhere.
namespace XLSXEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List();

// A whole .xlsx file for the template, printing on paper of a size; an
// empty or unknown id is a blank sheet.
std::string Build(const std::string &id, DocumentCore::PageSize paper);

} // namespace XLSXEdit::Templates
