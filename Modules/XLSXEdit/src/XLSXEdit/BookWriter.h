#pragma once

#include "XLSXEdit/CellEdit.h"

#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace XLSXEdit {

// The parts of a workbook's package that are other than in its file, for
// what was edited: everything else is copied as it's stored.
struct ChangedParts {
  std::map<std::string, std::string> Parts; // Changed or new, by name
  std::set<std::string> Gone;
};
// path says which kind of workbook it's saved as. False, with error, for one
// it can't be.
bool ChangesOf(const CellEdit &edit, const std::filesystem::path &path, ChangedParts &out, std::string &error);

} // namespace XLSXEdit
