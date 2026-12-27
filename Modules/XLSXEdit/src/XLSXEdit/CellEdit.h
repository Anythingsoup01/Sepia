#pragma once

#include "XLSX/Calculate.h"
#include "XLSX/XLSXDocument.h"
#include "XLSXEdit/ChartEdit.h"
#include "XLSXEdit/Moves.h"
#include "XLSXEdit/PivotMake.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// A workbook's cells, rows, columns and sheets changed, and changed back.
// The workbook itself is changed, and worked out again with it; what each
// cell was in the file is remembered, so that saving writes only those that
// are different, and what was moved is written down in order (Moves), so
// that the file's other parts can be made to follow.
namespace XLSXEdit {

class CellEdit : public DocumentCore::IGridEdit {
public:
  explicit CellEdit(XLSX::XLSXDocument &document);
  ~CellEdit() override;

  bool CanChange(uint32_t sheet, CellRef cell, std::string &error) override;
  bool SetCells(uint32_t sheet, const CellRange &range, CellRef at, const std::string &typed,
                std::string &error) override;
  bool SetTexts(uint32_t sheet, CellRef from, const std::vector<std::vector<std::string>> &rows,
                std::string &error) override;
  bool ClearCells(uint32_t sheet, const CellRange &range, std::string &error) override;
  std::vector<std::string> GetChoices(uint32_t sheet, CellRef cell, bool &hasList) override;
  std::vector<DocumentCore::GridFunction> GetFunctions() override;
  DocumentCore::GridChange GetLastChange() const override { return m_Last; }
  size_t GetStepCount() const override { return m_Done; }

  // Arrange.cpp
  bool CopyCells(uint32_t sheet, const CellRange &range, bool cut, std::string &error) override;
  bool PasteCells(uint32_t sheet, const CellRange &range, DocumentCore::GridPaste what, CellRange &pasted,
                  std::string &error) override;
  bool FillCells(uint32_t sheet, const CellRange &from, const CellRange &range, bool series,
                 std::string &error) override;
  CellRange GetSortRange(uint32_t sheet, const CellRange &chosen, bool &headings) override;
  bool SortCells(uint32_t sheet, const CellRange &range, const std::vector<DocumentCore::GridSortKey> &keys,
                 std::string &error) override;

  // Format.cpp
  DocumentCore::GridStyle GetStyle(uint32_t sheet, CellRef cell) override;
  bool FormatCells(uint32_t sheet, const CellRange &range, const DocumentCore::GridFormat &format, std::string &error) override;

  // Reshape.cpp
  bool InsertLines(uint32_t sheet, bool rows, uint32_t at, uint32_t count, std::string &error) override;
  bool DeleteLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, std::string &error) override;
  bool SizeLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, float size, std::string &error) override;
  bool ShowLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, bool shown, std::string &error) override;
  bool AddSheet(uint32_t at, std::string &error) override;
  bool CopySheet(uint32_t sheet, std::string &error) override;
  bool DeleteSheet(uint32_t sheet, std::string &error) override;
  bool RenameSheet(uint32_t sheet, const std::string &name, std::string &error) override;
  bool MoveSheet(uint32_t sheet, uint32_t to, std::string &error) override;
  bool ShowSheet(uint32_t sheet, bool shown, std::string &error) override;
  bool ColourSheet(uint32_t sheet, int32_t colour, std::string &error) override;

  // ObjectEdit.cpp
  bool SetPanes(uint32_t sheet, uint32_t rows, uint32_t columns, float splitX, float splitY, std::string &error) override;
  bool PlaceObjects(uint32_t sheet, const std::vector<DocumentCore::GridObject> &objects, bool join, std::string &error) override;
  bool RemoveObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) override;
  bool FilterSlicer(uint32_t sheet, uint32_t id, const std::vector<bool> &chosen, std::string &error) override; // SlicerEdit.cpp
  bool DuplicateObjects(uint32_t sheet, const std::vector<uint32_t> &ids, uint32_t to, double right, double down,
                        std::vector<uint32_t> &copies, std::string &error) override;
  bool CopyObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) override;
  bool PasteObjects(uint32_t sheet, double x, double y, std::vector<uint32_t> &copies, std::string &error) override;
  std::vector<uint32_t> GetThemeColours() const override;
  bool OrderObjects(uint32_t sheet, const std::vector<uint32_t> &ids, DocumentCore::ShapeOrder order, std::string &error) override;
  bool AddObject(uint32_t sheet, const DocumentCore::GridObject &where, const std::string &outline, uint32_t &id, std::string &error) override;
  bool AddPicture(uint32_t sheet, double x, double y, const std::filesystem::path &file, uint32_t &id, std::string &error) override;
  bool AddChart(uint32_t sheet, const DocumentCore::GridObject &where, const DocumentCore::GridChart &chart, uint32_t &id, std::string &error) override;
  DocumentCore::GridChart GuessChart(uint32_t sheet, const CellRange &cells, DocumentCore::ChartType type, std::optional<bool> byRows) override;
  bool GetChart(uint32_t sheet, uint32_t id, DocumentCore::GridChart &out) override;
  bool SetChart(uint32_t sheet, uint32_t id, const DocumentCore::GridChart &chart, std::string &error) override;
  bool SetObjectLook(uint32_t sheet, const std::vector<uint32_t> &ids, const DocumentCore::ShapeLook &look, std::string &error) override;
  bool SetObjectText(uint32_t sheet, uint32_t id, const std::string &text, std::string &error) override;
  bool FormatObjectText(uint32_t sheet, const std::vector<uint32_t> &ids, const DocumentCore::TextFormat &format,
                        std::optional<DocumentCore::TextAlign> align, std::string &error) override;

  bool CanUndo() const { return m_Done > 0; }
  bool CanRedo() const { return m_Done < m_Steps.size(); }
  bool Undo();
  bool Redo();
  bool IsModified() const { return m_Done != m_Saved; }
  void MarkSaved() { m_Saved = m_Done; }

  // For saving.
  struct Kept {
    std::optional<XLSX::Cell> Cell;
    CellRange Fills; // Its formula's, if it's an array's
  };
  struct RowSaid { // A row, but for its cells
    bool There = false;
    float Height = -1;
    bool Measured = false, Fixed = false, Hidden = false;
    int32_t Look = -1;
    friend bool operator==(const RowSaid &, const RowSaid &) = default;
  };
  struct ColumnSaid {
    float Width = 0; // Points, as it is shown
    bool Fixed = false, Hidden = false;
    int32_t Look = -1;
    friend bool operator==(const ColumnSaid &, const ColumnSaid &) = default;
  };
  // As a sheet is in the file, where it's been changed: by where that is
  // now. One that wasn't there is nothing.
  struct Original {
    std::unordered_map<uint64_t, Kept> Cells; // By KeyOf
    std::map<uint32_t, RowSaid> Rows;
    std::map<uint32_t, std::optional<ColumnSaid>> Columns;
    bool Merges = false; // Whether cells were merged, or taken apart
  };
  static uint64_t KeyOf(CellRef at) { return uint64_t(at.Row) << 14 | at.Column; }
  static CellRef At(uint64_t key) { return {static_cast<uint32_t>(key >> 14), static_cast<uint32_t>(key & 16383)}; }
  const Original &OriginalOf(uint32_t sheet) const;
  RowSaid RowOf(uint32_t sheet, uint32_t row) const;
  std::vector<ColumnSaid> ColumnsOf(uint32_t sheet) const; // All of them
  // The look an empty cell there has from its row or column.
  uint16_t UsualLook(uint32_t sheet, CellRef at) const;
  const std::vector<Move> &Log() const { return m_Log; }
  // Whether the sheets themselves aren't as they were: which, or what
  // they're called.
  bool SheetsChanged() const;
  // A sheet's tab's colour, if that's other than in the file.
  std::optional<int32_t> TabColourOf(uint32_t sheet) const;
  // Whether it's frozen or split other than when it was opened.
  bool PanesChanged(uint32_t sheet) const;
  XLSX::XLSXDocument &Document() const { return m_Document; }

private:
  struct State { // A sheet but for its rows and formulas
    uint32_t Sheet;
    XLSX::Sheet What;
  };
  // Rows, columns or sheets put in or taken out, or what names cells made
  // to follow some that were moved.
  struct Shape {
    std::vector<Move> Moves;
    enum class Kind : uint8_t { None, Lines, Add, Remove, Reorder } What = Kind::None;
    uint32_t Sheet = 0, To = 0;
    // What's not in the workbook while it's done (or, undone).
    std::vector<XLSX::Row> Rows;
    std::vector<std::pair<uint32_t, std::vector<XLSX::Cell>>> Cells; // Of columns, by row
    Original Was;
    std::unordered_map<uint64_t, CellRange> Filled; // What remembered arrays filled, by where they are after
    std::unique_ptr<XLSX::Sheet> Held;
    struct Fill {
      uint32_t Formula;
      CellRange Before, After;
    };
    std::vector<Fill> Fills; // Array formulas moved
    std::vector<State> Before, After;
    std::map<std::string, std::string> NamesBefore, NamesAfter;
    std::vector<XLSX::Pivot> PivotsBefore, PivotsAfter;
    uint32_t ActiveBefore = 0, ActiveAfter = 0;
    bool Quiet = false;           // No cell of it is other than it was
    std::vector<uint32_t> Nudged; // Only those placed
  };
  struct Step {
    struct Change {
      uint32_t Sheet;
      CellRef At;
      std::optional<XLSX::Cell> Before, After;
    };
    std::vector<Change> Cells;
    struct Refill {
      uint32_t Sheet, Formula;
      CellRange Before, After;
    };
    std::vector<Refill> Fills;
    struct RowChange {
      uint32_t Sheet, Row;
      RowSaid Before, After;
    };
    std::vector<RowChange> Rows;
    struct ColumnChange {
      uint32_t Sheet, Column;
      ColumnSaid Before, After;
    };
    std::vector<ColumnChange> Columns;
    struct Heading {
      uint32_t Sheet, Table, Column;
      std::string Before, After;
    };
    std::vector<Heading> Headings;
    std::unique_ptr<Shape> Moved;
    DocumentCore::GridChange Where;
    std::optional<DocumentCore::GridChange> Back; // Where undoing it is seen, if that's elsewhere
  };
  using Place = XLSX::Calculator::Place;
  struct Spill {
    uint32_t Formula;
    CellRef At;
    CellRange Fills;
    bool Free; // It takes the cells it needs; else it's one for just these
  };

  // What a cell is to be given: the cell, and its formula if it has one.
  struct Entry {
    CellRef At;
    XLSX::Cell Cell;
    std::string Formula;
    bool Spills = false;
    bool Keeps = false; // The formula it has: only its look is another
    std::optional<uint32_t> Text; // Then, its text the same in other fonts
  };
  bool Check(uint32_t sheet, const CellRange &range, const std::vector<Spill> &spills, bool clearing, std::string &error);
  bool ReadEntry(uint32_t sheet, CellRef at, const std::string &typed, Entry &out, std::string &error);
  // The number format a formula's answer has, from what it's made of.
  std::optional<uint32_t> FormatFor(uint32_t sheet, const std::string &formula, CellRef at);
  bool Apply(uint32_t sheet, std::vector<Entry> &entries, const CellRange &where, bool typed, std::string &error);
  bool IsAllowed(uint32_t sheet, CellRef at, std::string &error);
  bool SetHeadings(uint32_t sheet, std::vector<Entry> &entries, std::vector<Move> &renamed, std::string &error);
  std::vector<Spill> SpillsOf(uint32_t sheet) const;

  // A step made: Begin, any of these, and End; or Abort, back to as it was.
  void Begin(uint32_t sheet, const CellRange &where);
  bool Enter(uint32_t sheet, std::vector<Entry> &entries, std::string &error);
  void Unspill(uint32_t sheet, const Spill &spill, const CellRange &over);
  Shape &Moving();
  void Keep(uint32_t sheet); // Its state, before that's changed
  void Follow(const Move &move); // What names cells, after a move
  bool FollowState(uint32_t sheet, const Move &move);
  std::vector<Place> Settle(); // Everything that depends on it worked out
  void End();
  void Abort();

  Original &Was(uint32_t sheet);
  void Note(uint32_t sheet, CellRef at, const std::optional<XLSX::Cell> &before);
  void Put(uint32_t sheet, CellRef at, const std::optional<XLSX::Cell> &now);
  void SetRow(uint32_t sheet, uint32_t row, const RowSaid &said); // In the step
  void StoreRow(uint32_t sheet, uint32_t row, const RowSaid &said);
  void StoreColumns(uint32_t sheet, const std::vector<ColumnSaid> &all);
  void SetColumns(uint32_t sheet, const std::map<uint32_t, ColumnSaid> &said); // In the step
  void Go(const Step &step, bool forward);
  void Reshape(Shape &shape, bool forward);
  void Restructure(Shape &shape, bool forward); // Its rows, columns or sheets only
  void Resite(uint32_t sheet); // Its formulas know where they are
  void Refit(uint32_t sheet, const std::set<uint32_t> &rows); // As tall as what's in them, in the step
  bool ChangeLines(const Move &move, uint32_t sheet, std::string &error);
  void ShiftOriginal(Shape &shape, const Move &move, bool forward);
  void Finish(Step &step);
  bool CheckLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, bool drop, std::string &error);
  bool ShapeTables(uint32_t sheet, const Move &move, std::vector<Entry> &entries, std::vector<Move> &headings, std::string &error);
  // What slicers filter: tables' columns (by the table's id), and sheets
  // with pivot tables (by their place in the file).
  struct Sliced {
    std::set<std::pair<long, long>> Columns;
    std::set<uint32_t> Sheets;
  };
  Sliced WhatIsSliced() const;
  bool CheckSheets(uint32_t sheet, std::string &error);
  bool ChangeState(uint32_t sheet, const std::function<void(XLSX::Sheet &)> &change);
  std::string FreeName(const std::string &stem, bool numbered) const;
  std::string FreePart(const std::string &stem) const;

  struct Drawn;
  struct Held { // An object copied: its anchor, and what that uses
    DocumentCore::GridObject Where;
    std::string Xml;
    std::map<std::string, DOCX::Relationship> Links;
    std::map<std::string, std::pair<std::string, std::string>> Charts; // By links' ids: a part, and its relationships
  };
  bool Hold(uint32_t sheet, const std::vector<uint32_t> &ids, std::vector<Held> &out, std::string &error) const;
  bool Put(uint32_t sheet, const std::vector<Held> &held, double right, double down, std::vector<uint32_t> &copies, std::string &error);
  std::vector<Held> m_Held;
  Drawn DrawingOf(uint32_t sheet) const;
  bool CheckObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) const;
  bool ChangeObjects(uint32_t sheet, std::vector<Move> moves);
  bool EditObjects(uint32_t sheet, const std::vector<uint32_t> &ids, const std::function<void(xmlNode *, uint32_t)> &change, std::string &error);
  XLSX::Corner CornerAt(uint32_t sheet, double x, double y) const;
  void PutAnchor(uint32_t sheet, xmlNode *anchor, const DocumentCore::GridObject &where) const;
  bool AddAnchor(uint32_t sheet, const DocumentCore::GridObject &where, const std::string &content, const std::string &name,
                 DOCX::Relationships links, uint32_t &id, std::string &error);
  bool IsStrict() const;
  std::string FreeIn(const std::string &stem, const std::string &end) const;
  std::string FreeLink();
  size_t MovesMade() const { return static_cast<size_t>(std::count_if(m_Log.begin(), m_Log.end(), [](const Move &m) { return !m.IsObject(); })); }
  std::string ChartPart(uint32_t sheet, uint32_t id) const;
  std::string ChartXml(uint32_t sheet, const std::string &part) const; // As it is now

  // SlicerEdit.cpp
  struct Repivot { // A pivot table filtered otherwise, not put in yet
    size_t At = 0; // In m_Book.Pivots
    XLSX::Pivot Now;
    std::vector<Entry> Cells;
  };
  bool Filtered(size_t at, const std::string &field, const std::set<int> &hidden, Repivot &out, std::string &error);
  bool FilterTable(uint32_t sheet, const XLSX::Slicer &slicer, const std::vector<bool> &chosen, std::string &error);
  void Rechart(const XLSX::Pivot &was, const XLSX::Pivot &now, std::vector<std::pair<uint32_t, Move>> &out);
  std::vector<uint32_t> SlicerSheets() const;
  std::map<std::string, std::shared_ptr<PivotCache>> m_PivotCaches; // By their parts
  std::map<std::pair<uint32_t, std::string>, std::map<std::string, uint16_t>> m_PivotLooks; // Of tables' cells, by sheet and part
  std::map<std::pair<uint32_t, std::string>, SeriesSeen> m_SeriesSeen;

  struct Clip { // What was copied
    uint32_t Sheet = 0; // Its id
    std::string Name;
    CellRange From;
    bool Cut = false;
    uint64_t Version = 0; // m_Version, for what was cut; and always what m_Log was
    size_t Moves = 0;
    struct Item {
      uint32_t Row, Column; // In From
      XLSX::Cell Cell;
      std::string Formula;
      bool Spills = false;
    };
    std::vector<uint32_t> Rows; // The rows of it there are: not those a filter hides
    std::vector<Item> Items;    // Those with anything, row by row
    std::vector<uint16_t> Looks; // Of every cell there
    std::vector<CellRange> Merged; // In it
  };

  XLSX::XLSXDocument &m_Document;
  XLSX::Workbook &m_Book;
  XLSX::Calculator &m_Calc;
  std::unordered_map<uint32_t, Original> m_Original; // By sheets' ids
  std::vector<std::tuple<uint32_t, std::string, bool, int32_t>> m_SheetsWere;
  std::map<uint32_t, std::tuple<uint32_t, uint32_t, float, float>> m_PanesWere; // By sheets' ids
  uint32_t m_NextObject = 1 << 20; // Past any file's own
  uint32_t m_LastLink = 0;
  std::vector<Move> m_Log;
  std::vector<Step> m_Steps;
  size_t m_Done = 0, m_Saved = 0;
  Step m_Step; // Being made
  std::vector<Place> m_Changed, m_Formulas; // By it
  std::vector<std::pair<uint32_t, Spill>> m_Spills; // That may have room now
  std::unordered_map<uint64_t, size_t> m_Noted; // Cells in it, by sheet and place
  uint64_t m_Version = 0;
  std::unique_ptr<Clip> m_Clip;
  DocumentCore::GridChange m_Last;
};

CellRange Only(CellRef at);
bool IsOne(const CellRange &range);
// Whether a row isn't to be touched: a filter has it out of sight.
bool IsFilteredOut(const XLSX::Sheet &sheet, uint32_t row, uint32_t column);

} // namespace XLSXEdit
