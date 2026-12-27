#pragma once

#include "DocumentCore/Document.h"
#include "DocumentCore/FlowText.h"
#include "DocumentCore/SlideShapes.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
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
  uint32_t Id = 0; // Its own, wherever it's moved to
  bool Hidden = false;
  int32_t TabColour = -1; // 0xRRGGBB, or -1 for none
  bool Headings = true;   // Row numbers and column letters
  float Zoom = 1.0f;      // As it was left
  GridAxis Rows, Columns;
  uint32_t UsedRows = 0, UsedColumns = 0;     // Those with anything in them
  uint32_t FrozenRows = 0, FrozenColumns = 0; // Kept in sight
  // Or split, in parts that scroll by themselves: how wide the left one is,
  // and how tall the top one (points at zoom 1, 0 for not split), and the
  // cell each part starts at.
  float SplitX = 0, SplitY = 0;
  CellRef Corner, SplitCorner; // The first part's, and the last's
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

// Something over the cells that can be picked up: a chart, a picture, a
// shape, a slicer. A group counts as one.
struct GridObject {
  enum Kind : uint8_t { Shape, Line, Picture, Chart, Group, Slicer, Other } Type = Shape;
  uint32_t Id = 0;  // Its own, on its sheet
  std::string Name; // As the workbook has it ("Chart 2")
  // Its box, in points of the sheet, before it's turned about its middle.
  double X = 0, Y = 0, Width = 0, Height = 0;
  float Rotation = 0;                // Degrees clockwise
  bool FlipH = false, FlipV = false; // A line's: as SlideShape's
  bool KeepsRatio = false; // Resizing keeps its proportions
  bool Turns = false;      // Can be rotated
  bool Scrolls = false;    // A slicer with more buttons than it has room for
  bool CanType = false;    // Has text of its own, or may
  std::string Text;        // A line for each paragraph
  FlowStyle TextStyle;     // Its first letter's
  ShapeLook Look;
  bool OtherFill = false; // A gradient, picture or pattern: not in Look
  bool CanFill = false, CanOutline = false;
};

// A chart over the cells: what's drawn, from which cells ("Sheet1!$B$2:$B$9"),
// and its look.
struct GridChart {
  ChartType Type = ChartType::Column;
  bool Stacked = false;
  std::string Title; // Empty for none
  bool Legend = true;
  bool Gridlines = true;
  std::string XTitle, YTitle;     // The axes', empty for none
  std::optional<double> Min, Max; // Of the values' axis; or as suits them
  std::string Categories;         // Cells; none for a scatter plot
  struct Series {
    std::string Name;    // A cell, or a text of its own
    std::string Values;  // Cells
    std::string X;       // A scatter plot's
    std::optional<uint32_t> Colour; // Or the theme's next
    std::string Shown;   // What it's called now
    uint32_t Now = 0;    // The colour it's drawn in now
    int From = -1;       // Which of the chart's it is; -1 for a new one
  };
  std::vector<Series> Data;
  bool OfPivot = false; // From a pivot table, which says what's in it
};

// A slicer over the cells: a button for each value of a field, that a table
// or pivot tables are filtered by.
struct GridSlicer {
  std::string Caption;
  struct Item {
    std::string Text;
    bool Chosen = true;
    bool Empty = false; // Nothing has it that isn't filtered out otherwise
  };
  std::vector<Item> Items;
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

  // What's over a sheet's cells, from the back to the front.
  virtual std::vector<GridObject> GetObjects(uint32_t sheet) = 0;
  // Scrolls a slicer's buttons by some points; false if it's at its end.
  virtual bool ScrollObject(uint32_t sheet, uint32_t id, double by) = 0;
  virtual bool GetSlicer(uint32_t sheet, uint32_t id, GridSlicer &out) = 0;
  // Which of a slicer's buttons is at a place in it, in points from its
  // corner: SlicerClear for the one that takes its filter off, or -1.
  static constexpr int SlicerClear = -2;
  virtual int SlicerItemAt(uint32_t sheet, uint32_t id, double x, double y) = 0;
};

// Where something was changed: shown after it, and after undoing it.
struct GridChange {
  uint32_t Sheet = 0;
  CellRange Range;
  bool Objects = false; // Something over the cells, or its panes, and none of them
};

// A function to put in a formula, for a menu of them.
struct GridFunction {
  std::string Group, Name, Use, About; // "Math", "SUM", "SUM(number, ...)", "Adds numbers"
};

// What of copied cells is put in.
enum class GridPaste : uint8_t { All, Values, Formulas, Formats };

// How a cell looks: its text as anywhere else, its fill as a highlight.
struct GridStyle {
  FlowStyle Text;
  bool Usual = true;  // Aligned as what's in it usually is, whatever Text says
  int Indent = 0;
  bool Wrap = false;  // Its text goes onto more lines
  std::string Number; // Its number format's code: "General", "0.00%"
};

// A change to how cells look: only what's named.
struct GridFormat {
  TextFormat Text;                 // Highlight fills the cell
  std::optional<TextAlign> Align;
  bool AlignUsual = false;         // Or as what's in them usually is
  int Indent = 0;                  // Steps more, or fewer
  std::optional<bool> Wrap;
  std::optional<std::string> Number; // A number format's code
  int Decimals = 0;                // Digits more after the point, or fewer
  bool Clear = false;              // First, as if nobody had formatted them
};

struct GridSortKey {
  uint32_t Column = 0; // Of the sheet
  bool Descending = false;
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
  // Copies cells, with their formulas and looks, or cuts them: kept until
  // others are, or until the workbook's rows, columns or sheets change.
  virtual bool CopyCells(uint32_t sheet, const CellRange &range, bool cut, std::string &error) = 0;
  // Puts what was copied in from a cell on, as often as it fits in range.
  // What was cut is moved, once: what names those cells goes with them.
  // pasted is where it went.
  virtual bool PasteCells(uint32_t sheet, const CellRange &range, GridPaste what, CellRange &pasted, std::string &error) = 0;
  // Fills range from the cells of it in from, which reach across it one way:
  // formulas moved, and a series ("1, 2", "Monday") carried on, unless only
  // copies are wanted.
  virtual bool FillCells(uint32_t sheet, const CellRange &from, const CellRange &range, bool series, std::string &error) = 0;
  // What to sort when only a cell is chosen: the filled cells around it, or
  // its table's; headings is whether the first row looks like it isn't one
  // to be sorted.
  virtual CellRange GetSortRange(uint32_t sheet, const CellRange &chosen, bool &headings) = 0;
  // Sorts rows, by the first key and then the ones after it.
  virtual bool SortCells(uint32_t sheet, const CellRange &range, const std::vector<GridSortKey> &keys, std::string &error) = 0;

  virtual GridStyle GetStyle(uint32_t sheet, CellRef cell) = 0;
  virtual std::vector<uint32_t> GetThemeColours() const = 0; // To choose from
  // Whole columns or rows keep it for what's put in them later.
  virtual bool FormatCells(uint32_t sheet, const CellRange &range, const GridFormat &format, std::string &error) = 0;

  // Whole rows, or columns: put in before one, looking like the one before
  // it, taken out, or set to a size in points (0: as big as what's in them).
  virtual bool InsertLines(uint32_t sheet, bool rows, uint32_t at, uint32_t count, std::string &error) = 0;
  virtual bool DeleteLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, std::string &error) = 0;
  virtual bool SizeLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, float size, std::string &error) = 0;
  virtual bool ShowLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, bool shown, std::string &error) = 0;

  // Sheets. A new one, or a copy, comes before the one at a place, and is
  // named for the caller to find by GetLastChange.
  virtual bool AddSheet(uint32_t at, std::string &error) = 0;
  virtual bool CopySheet(uint32_t sheet, std::string &error) = 0; // After it
  virtual bool DeleteSheet(uint32_t sheet, std::string &error) = 0;
  virtual bool RenameSheet(uint32_t sheet, const std::string &name, std::string &error) = 0;
  virtual bool MoveSheet(uint32_t sheet, uint32_t to, std::string &error) = 0; // To be at that place
  virtual bool ShowSheet(uint32_t sheet, bool shown, std::string &error) = 0;
  virtual bool ColourSheet(uint32_t sheet, int32_t colour, std::string &error) = 0; // 0xRRGGBB, or -1 for none

  // Rows and columns kept in sight; or, with none, the sheet split in parts
  // so wide and tall (points at zoom 1). All 0 for neither.
  virtual bool SetPanes(uint32_t sheet, uint32_t rows, uint32_t columns, float splitX, float splitY, std::string &error) = 0;

  // What's over the cells (IGrid::GetObjects). Puts objects where their box,
  // Rotation, FlipH and FlipV now say; join: part of the last step, if that
  // placed the same ones (nudging).
  virtual bool PlaceObjects(uint32_t sheet, const std::vector<GridObject> &objects, bool join, std::string &error) = 0;
  virtual bool RemoveObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) = 0;
  // Filters what a slicer is for: only what has one of these of its values
  // (GetSlicer's, in their order) stays. All of them, or none: not at all.
  virtual bool FilterSlicer(uint32_t sheet, uint32_t id, const std::vector<bool> &chosen, std::string &error) = 0;
  // Copies, on any sheet, that much farther right and down.
  virtual bool DuplicateObjects(uint32_t sheet, const std::vector<uint32_t> &ids, uint32_t to, double right, double down,
                                std::vector<uint32_t> &copies, std::string &error) = 0;
  // Or kept, whatever becomes of them, until others are; and put in with the
  // corner of them all at a place.
  virtual bool CopyObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) = 0;
  virtual bool PasteObjects(uint32_t sheet, double x, double y, std::vector<uint32_t> &copies, std::string &error) = 0;
  virtual bool OrderObjects(uint32_t sheet, const std::vector<uint32_t> &ids, ShapeOrder order, std::string &error) = 0;
  // Each in front of the rest, with id set to its own. A shape's outline is
  // a DrawingML one, "line", "arrow", or "text" for a text box.
  virtual bool AddObject(uint32_t sheet, const GridObject &where, const std::string &outline, uint32_t &id, std::string &error) = 0;
  virtual bool AddPicture(uint32_t sheet, double x, double y, const std::filesystem::path &file, uint32_t &id, std::string &error) = 0;
  // Of some cells, which GuessChart finds the headings and series in.
  virtual bool AddChart(uint32_t sheet, const GridObject &where, const GridChart &chart, uint32_t &id, std::string &error) = 0;
  // byRows: whether each row is a series, or as there seem to be fewer.
  virtual GridChart GuessChart(uint32_t sheet, const CellRange &cells, ChartType type, std::optional<bool> byRows) = 0;
  // False if it's not one that can be read. Changing it keeps the rest of
  // its look, even when it's made another type.
  virtual bool GetChart(uint32_t sheet, uint32_t id, GridChart &out) = 0;
  virtual bool SetChart(uint32_t sheet, uint32_t id, const GridChart &chart, std::string &error) = 0;
  virtual bool SetObjectLook(uint32_t sheet, const std::vector<uint32_t> &ids, const ShapeLook &look, std::string &error) = 0;
  // Its text, in the look its first letter has; and that look changed.
  virtual bool SetObjectText(uint32_t sheet, uint32_t id, const std::string &text, std::string &error) = 0;
  virtual bool FormatObjectText(uint32_t sheet, const std::vector<uint32_t> &ids, const TextFormat &format,
                                std::optional<TextAlign> align, std::string &error) = 0;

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
