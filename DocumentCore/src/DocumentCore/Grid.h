#pragma once

#include "DocumentCore/Document.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Spreadsheets: sheets of cells, scrolled over instead of paged through.
// Such a document's pages are what printing it gives; IGrid is how it's
// looked at on screen, a piece at a time however big the sheet.
namespace DocumentCore {

// A cell, by row and column from 0 ("B1" is row 0, column 1).
struct CellRef {
  uint32_t Row = 0, Column = 0;
  friend bool operator==(const CellRef &, const CellRef &) = default;
};

// A rectangle of cells, both corners in it.
struct CellRange {
  uint32_t Row0 = 0, Column0 = 0, Row1 = 0, Column1 = 0;
  bool Contains(CellRef c) const {
    return c.Row >= Row0 && c.Row <= Row1 && c.Column >= Column0 && c.Column <= Column1;
  }
  bool Meets(const CellRange &o) const {
    return Row0 <= o.Row1 && o.Row0 <= Row1 && Column0 <= o.Column1 && o.Column0 <= Column1;
  }
  friend bool operator==(const CellRange &, const CellRange &) = default;
};

// Where the rows (or the columns) of a sheet are: most are the same size,
// so only where the size changes is kept. In points; hidden ones are 0.
class GridAxis {
public:
  explicit GridAxis(uint32_t count = 0, float size = 0) : m_Count(count) {
    m_Runs.push_back({0, 0.0, size});
  }
  // From index on they're size. Called in order of index.
  void SizeFrom(uint32_t index, float size) {
    Run &last = m_Runs.back();
    if (size == last.Size || index >= m_Count)
      return;
    if (last.First == index) {
      last.Size = size;
      return;
    }
    m_Runs.push_back({index, StartOf(index), size});
  }
  uint32_t GetCount() const { return m_Count; }
  float SizeOf(uint32_t index) const { return RunOf(index).Size; }
  double StartOf(uint32_t index) const {
    const Run &run = RunOf(index);
    return run.Start + double(index - run.First) * run.Size;
  }
  double GetLength() const { return StartOf(m_Count); }
  // The one at position, never a hidden one unless all after it are.
  uint32_t At(double position) const {
    auto it = std::upper_bound(m_Runs.begin(), m_Runs.end(), position,
                               [](double p, const Run &r) { return p < r.Start; });
    if (it != m_Runs.begin())
      --it;
    if (it->Size <= 0)
      return std::min(it->First, m_Count ? m_Count - 1 : 0);
    const double at = it->First + std::max(0.0, position - it->Start) / it->Size;
    const uint32_t end = it + 1 == m_Runs.end() ? m_Count : (it + 1)->First;
    return std::min(static_cast<uint32_t>(std::min(at, 4e9)), end ? end - 1 : 0);
  }

private:
  struct Run {
    uint32_t First;
    double Start;
    float Size;
  };
  const Run &RunOf(uint32_t index) const {
    auto it = std::upper_bound(m_Runs.begin(), m_Runs.end(), index,
                               [](uint32_t i, const Run &r) { return i < r.First; });
    return *(it - 1);
  }
  std::vector<Run> m_Runs;
  uint32_t m_Count = 0;
};

// A sheet, all but its cells: what the app needs to place and scroll it.
struct GridSheet {
  std::string Name;
  bool Hidden = false;
  int32_t TabColour = -1; // 0xRRGGBB, or -1 for none
  bool Headings = true;   // Row numbers and column letters
  float Zoom = 1.0f;      // As it was left
  GridAxis Rows, Columns;
  uint32_t UsedRows = 0, UsedColumns = 0;     // Those with anything in them
  uint32_t FrozenRows = 0, FrozenColumns = 0; // Kept in sight
  CellRange Selected;                         // As it was left
  std::vector<CellRange> Merged;              // Cells joined into one
};

struct GridCell {
  std::string Text;  // As it's shown
  std::string Input; // As it would be typed: "=SUM(A1:A3)", "0.25"
  std::string Comment;
  // A link: to a web address, or to a cell of this workbook.
  std::string Uri;
  std::optional<std::pair<uint32_t, CellRef>> Target;
};

// What the numbers in some cells come to.
struct GridTotals {
  uint64_t Filled = 0, Numbers = 0;
  double Sum = 0, Min = 0, Max = 0;
  std::string SumText, AverageText, MinText, MaxText; // In the cells' format
};

struct GridMatch {
  uint32_t Sheet = 0;
  CellRef Cell;
};

class IGrid {
public:
  virtual ~IGrid() = default;

  virtual uint32_t GetSheetCount() const = 0;
  virtual GridSheet GetSheet(uint32_t sheet) = 0;
  virtual uint32_t GetActiveSheet() const = 0; // As it was left

  // Draws width by height pixels of a sheet at scale pixels to a point,
  // from the pixel (x, y) of the whole sheet drawn at that scale. An edge
  // of a cell is always on the pixel nearest it, so pieces fit together.
  virtual bool RenderArea(uint32_t sheet, int64_t x, int64_t y, uint32_t width, uint32_t height,
                          float scale, PageBitmap &out) = 0;

  virtual GridCell GetCell(uint32_t sheet, CellRef cell) = 0;
  // The cells as shown, tabs between columns and a line for each row, as
  // spreadsheets copy them.
  virtual std::string GetText(uint32_t sheet, const CellRange &range) = 0;
  virtual GridTotals GetTotals(uint32_t sheet, const CellRange &range) = 0;
  // From cell to the end of the filled cells (or of the empty ones) in a
  // direction, as Ctrl with an arrow goes.
  virtual CellRef GetEdge(uint32_t sheet, CellRef cell, int rows, int columns) = 0;
  // Adds the cells with text in them to found, sheet by sheet, row by row,
  // a part of the workbook at a time so as not to hold it for long: from
  // place on (a new GridSearch to start), which is moved. False once
  // there's no more to look through.
  struct GridSearch {
    uint32_t Sheet = 0;
    size_t Row = 0; // Of those with cells
  };
  virtual bool Find(const std::string &text, bool matchCase, GridSearch &place, std::vector<GridMatch> &found) = 0;
};

// Where something was changed: shown after it, and after undoing it.
struct GridChange {
  uint32_t Sheet = 0;
  CellRange Range;
};

// A function to put in a formula, for a menu of them.
struct GridFunction {
  std::string Group, Name, Use, About; // "Math", "SUM", "SUM(number, ...)", "Adds numbers"
};

// Changing what's in a spreadsheet's cells. Each call that succeeds is one
// undo step, with everything that depends on those cells worked out again.
// One that fails changes nothing, and says why in error, for the user.
class IGridEdit {
public:
  virtual ~IGridEdit() = default;

  // Whether a cell can be changed at all, before anything's typed in it.
  virtual bool CanChange(uint32_t sheet, CellRef cell, std::string &error) = 0;
  // Puts what was typed in every cell of some: a number, a date, a text or
  // a formula, whose references are for the cell at, and are moved for the
  // others.
  virtual bool SetCells(uint32_t sheet, const CellRange &range, CellRef at, const std::string &typed,
                        std::string &error) = 0;
  // Puts rows of texts in, each as if it were typed, from a cell on.
  virtual bool SetTexts(uint32_t sheet, CellRef from, const std::vector<std::vector<std::string>> &rows,
                        std::string &error) = 0;
  // Empties cells; how they look stays.
  virtual bool ClearCells(uint32_t sheet, const CellRange &range, std::string &error) = 0;
  // What a cell is to be chosen from, if it has a list; hasList is set for
  // one that's empty too.
  virtual std::vector<std::string> GetChoices(uint32_t sheet, CellRef cell, bool &hasList) = 0;
  virtual std::vector<GridFunction> GetFunctions() = 0;
  // Of the last change made, undone or redone.
  virtual GridChange GetLastChange() const = 0;
  // Undo steps there are: one more after a change that made a difference.
  virtual size_t GetStepCount() const = 0;
};

// "B1" for row 0, column 1; "AA" for column 26.
std::string ColumnName(uint32_t column);
std::string CellName(CellRef cell);
// "B1", "$b$1" or "B1:C5" read; nothing for anything else.
std::optional<CellRange> ReadCellName(const std::string &name);

} // namespace DocumentCore
