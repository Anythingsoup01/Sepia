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
  struct Row {
    float Height = -1; // Points, or -1 to say nothing of it
    bool Fixed = false, Hidden = false;
    int32_t Look = -1;
  };
  struct Column {
    double Width = 0; // In the file's characters
    bool Usual = false; // As if nothing were said of it: written only over what is
    bool Fixed = false, Hidden = false;
    int32_t Look = -1;
    friend bool operator==(const Column &, const Column &) = default;
  };
  std::map<uint32_t, Row> Rows;       // (Each is in Cells too, if only with none.)
  std::map<uint32_t, Column> Columns;
};

// What a cell's text and formula are in the file.
struct CellNaming {
  const XLSX::Workbook &Book;
  const XLSX::Sheet &Sheet;
  std::function<std::string(uint32_t text)> Shared; // A text's number among the shared ones, or "" to write it in the cell
  int Dynamic = 0; // The cm of a formula that spills
};

// A sheet's rows and cells (what's in its sheetData) with some moved, or
// left out: where each row and column is now, or nothing for one that's
// gone. ranges gives an array formula's.
std::string MovedCells(std::string_view cells, const std::function<std::optional<uint32_t>(uint32_t)> &row,
                       const std::function<std::optional<uint32_t>(uint32_t)> &column,
                       const std::function<std::optional<DocumentCore::CellRange>(const DocumentCore::CellRange &)> &range);
std::string RangeName(const DocumentCore::CellRange &range); // "A1:B2", or "A1" for one

std::string WriteSheet(std::string_view xml, const SheetChanges &changes, const CellNaming &naming);

// For XML: "&" as "&amp;", and characters it can't have as "_x0001_".
std::string Escaped(std::string_view text, bool marks = true); // Marks: what looks like "_x0041_" kept as it is

} // namespace XLSXEdit
