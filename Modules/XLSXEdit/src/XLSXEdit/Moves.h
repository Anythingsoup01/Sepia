#pragma once

#include "XLSX/Workbook.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// Rows, columns, cells and sheets put in, taken out and moved, and what that
// makes of everything that names cells: the same for a workbook that's open
// as for its file's parts when it's saved.
namespace XLSXEdit {

using DocumentCore::CellRange;
using DocumentCore::CellRef;

constexpr uint32_t LastRow = 1048575, LastColumn = 16383;

struct Move {
  enum class Kind : uint8_t {
    AddRows, DropRows, AddColumns, DropColumns, // Count of them, from At
    Cells,     // From cut, and pasted at To on ToSheet
    Rename,    // To Name
    DropSheet,
    CopySheet, // As ToId, called Name
    Headings,  // Of the table called Name: Named
    // What's over the sheet's cells: these name no cells, and move none.
    Object,      // The one with the key Object is Xml now, or added so
    ObjectGone,
    ObjectOrder, // From the back to the front: Keys
    Chart,       // What's drawn in its chart part called Name is Xml now
  } What = Kind::AddRows;
  uint32_t Id = 0;   // The sheet's
  std::string Sheet; // What it's called then
  uint32_t At = 0, Count = 0;
  CellRange From;
  CellRef To;
  uint32_t ToId = 0;
  std::string ToSheet, Name;
  // Columns' names, and what they are now: nothing for those gone. None at
  // all if the table is.
  std::vector<std::pair<std::string, std::optional<std::string>>> Named;
  std::string Before, After; // A dropped sheet's neighbours, "" for none
  uint32_t Object = 0;
  std::string Xml;           // An anchor of a drawing, or a chart part
  DOCX::Relationships Links; // That Xml uses, and the drawing's file hasn't
  std::vector<uint32_t> Keys;

  bool IsLines() const { return What <= Kind::DropColumns; }
  bool IsRows() const { return What == Kind::AddRows || What == Kind::DropRows; }
  bool IsObject() const { return What >= Kind::Object; }
  bool IsDrop() const { return What == Kind::DropRows || What == Kind::DropColumns; }
};

// Where a row (or column) of the move's sheet is after it, or nothing for
// one taken out; and which one was there before, or nothing for a new one.
std::optional<uint32_t> LineAfter(const Move &move, uint32_t line);
std::optional<uint32_t> LineBefore(const Move &move, uint32_t line);
// Where some cells of the sheet are after it; nothing if they're all gone.
// Those only partly in what was cut stay.
std::optional<CellRange> RangeAfter(const Move &move, const CellRange &range);
std::optional<CellRef> CellAfter(const Move &move, CellRef at);

// A formula on a sheet (by its id, or NoSheet) after the move: "#REF!"
// where what it named is gone.
constexpr uint32_t NoSheet = UINT32_MAX;
std::string FormulaAfter(const Move &move, const std::string &formula, uint32_t on);
// The ranges a rule or a list is for, and its formulas, which are written
// for the first cell of the first range. False if none are left.
bool RuleAfter(const Move &move, std::vector<CellRange> &where, const std::vector<std::string *> &formulas, uint32_t on);

// Goes through what happened to a sheet, from what its part is in the file:
// for a copy, that's first what happened to the one it's of. each is given
// the id the sheet had then.
void Through(const std::vector<Move> &log, uint32_t id, const std::function<void(const Move &move, uint32_t on)> &each);
// A formula in a sheet's part, or one of a part of its own (a chart's: a
// copy's names the copy where it named the sheet).
// The sheet of the file one is, or was first copied from.
uint32_t SourceOf(const std::vector<Move> &log, uint32_t id);
// since: only what's happened from that place of the log on.
std::string FormulaNow(const std::vector<Move> &log, uint32_t id, std::string formula, bool follows, size_t since = 0);
// Whether anything but what's over the cells was changed.
bool HasMoved(const std::vector<Move> &log);

// What names no sheet names this one from now on.
std::string Qualified(const std::string &formula, const std::string &sheet);
// Names of tables in a formula changed.
std::string TableRenamed(const std::string &formula, const std::string &from, const std::string &to);
// "Sheet1" or "'My sheet'".
std::string QuotedSheet(const std::string &name);
// Why a sheet can't be called that, or "".
std::string SheetNameFault(const std::string &name);

using XLSX::Corner;
// A picture's or chart's corners after the move, moved and sized with the
// cells or only moved. False if it's gone with its cells.
bool AnchorAfter(const Move &move, Corner &from, Corner &to, bool sizes);

} // namespace XLSXEdit
