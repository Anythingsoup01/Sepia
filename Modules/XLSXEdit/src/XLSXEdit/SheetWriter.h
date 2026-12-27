#pragma once

#include "XLSX/Workbook.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// A sheet's XML with some of its cells changed: only what's said of those
// is written anew, and everything else stays as it is, byte for byte.
namespace XLSXEdit {

struct SheetChanges {
  // By row and column: a cell to write, or null to leave out.
  struct Change {
    const XLSX::Cell *Now = nullptr;
    bool KeepsFormula = false; // The one that's in the file
    bool Refilled = false;     // An array formula, over other cells than it was
  };
  std::map<uint32_t, std::map<uint32_t, Change>> Cells;
  std::map<uint32_t, float> Heights;  // Rows', in points
  std::map<uint32_t, double> Widths;  // Columns', in the file's characters
};

// What a cell's text and formula are in the file.
struct CellNaming {
  const XLSX::Workbook &Book;
  const XLSX::Sheet &Sheet;
  std::function<std::string(uint32_t text)> Shared; // A text's number among the shared ones, or "" to write it in the cell
  int Dynamic = 0; // The cm of a formula that spills
};

std::string WriteSheet(std::string_view xml, const SheetChanges &changes, const CellNaming &naming);

// For XML: "&" as "&amp;", and characters it can't have as "_x0001_".
std::string Escaped(std::string_view text, bool marks = true); // Marks: what looks like "_x0041_" kept as it is

} // namespace XLSXEdit
