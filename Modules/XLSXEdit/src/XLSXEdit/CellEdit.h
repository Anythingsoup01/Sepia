#pragma once

#include "DocumentCore/Grid.h"
#include "XLSX/XLSXDocument.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace XLSXEdit {

using DocumentCore::CellRange;
using DocumentCore::CellRef;

// Changing a workbook's cells, with undo. The workbook the view module's
// XLSXDocument holds is changed itself, everything that depends on a cell
// worked out again with it; what each cell was in the file is remembered,
// so that saving writes only those that are different.
class CellEdit : public DocumentCore::IGridEdit {
public:
  explicit CellEdit(XLSX::XLSXDocument &document);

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
  struct Original { // As a sheet is in the file, where it's been changed
    std::unordered_map<uint64_t, Kept> Cells; // By KeyOf
    std::map<uint32_t, float> Heights;
    std::map<uint32_t, double> Widths;
  };
  static uint64_t KeyOf(CellRef at) { return uint64_t(at.Row) << 14 | at.Column; }
  static CellRef At(uint64_t key) { return {static_cast<uint32_t>(key >> 14), static_cast<uint32_t>(key & 16383)}; }
  const Original &OriginalOf(uint32_t sheet) const { return m_Original[sheet]; }
  bool IsChanged(uint32_t sheet, CellRef at) const { return m_Original[sheet].Cells.count(KeyOf(at)) > 0; }
  // The look an empty cell there has from its row or column.
  uint16_t UsualLook(uint32_t sheet, CellRef at) const;
  // Tables whose headings or totals were changed.
  const std::set<std::pair<uint32_t, uint32_t>> &ChangedTables() const { return m_Tables; }
  XLSX::XLSXDocument &Document() const { return m_Document; }

private:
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
    struct Height {
      uint32_t Sheet, Row;
      float Before, After;
    };
    std::vector<Height> Heights;
    struct Width {
      uint32_t Sheet, Column;
      float Before, After;
    };
    std::vector<Width> Widths;
    struct Heading {
      uint32_t Sheet, Table, Column;
      std::string Before, After;
    };
    std::vector<Heading> Headings;
    DocumentCore::GridChange Where;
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
  };
  bool Check(uint32_t sheet, const CellRange &range, const std::vector<Spill> &spills, bool clearing, std::string &error);
  bool ReadEntry(uint32_t sheet, CellRef at, const std::string &typed, Entry &out, std::string &error);
  // The number format a formula's answer has, from what it's made of.
  std::optional<uint32_t> FormatFor(uint32_t sheet, const std::string &formula, CellRef at);
  bool Apply(uint32_t sheet, std::vector<Entry> &entries, const CellRange &where, bool typed, std::string &error);
  bool IsAllowed(uint32_t sheet, CellRef at, std::string &error);
  bool SetHeadings(uint32_t sheet, std::vector<Entry> &entries, std::string &error);
  std::vector<Spill> SpillsOf(uint32_t sheet) const;

  void Note(uint32_t sheet, CellRef at, const std::optional<XLSX::Cell> &before);
  void Put(uint32_t sheet, CellRef at, const std::optional<XLSX::Cell> &now);
  void SetWidth(uint32_t sheet, uint32_t column, float width);
  void Go(const Step &step, bool forward);
  void Finish(Step &step);

  XLSX::XLSXDocument &m_Document;
  XLSX::Workbook &m_Book;
  XLSX::Calculator &m_Calc;
  std::vector<Original> m_Original;
  std::set<std::pair<uint32_t, uint32_t>> m_Tables;
  std::vector<Step> m_Steps;
  size_t m_Done = 0, m_Saved = 0;
  Step m_Step; // Being made
  std::unordered_map<uint64_t, size_t> m_Noted; // Cells in it, by sheet and place
  DocumentCore::GridChange m_Last;
};

} // namespace XLSXEdit
