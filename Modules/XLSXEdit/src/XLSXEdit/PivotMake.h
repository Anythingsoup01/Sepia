#pragma once

#include "XLSX/Workbook.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Pivot tables worked out again: from what they last read (their cache's
// records, not the cells it came from) and what's filtered out of it, to
// their rows, columns and cells as Excel lays them out.
namespace XLSXEdit {

struct PivotValue {
  XLSX::CellKind Kind = XLSX::CellKind::Empty;
  double Number = 0;
  std::string Text; // Errors' too
};

// What a pivot table read: its fields, and each record's value of each.
struct PivotCache {
  struct Field {
    std::string Name;
    std::vector<PivotValue> Values; // The shared ones first, that items are numbered by
    size_t Shared = 0;
    std::vector<int> Records; // Which of Values each has; none for one worked out from others
    // One whose items are groups of a field's values.
    std::vector<PivotValue> Groups;
    size_t Base = 0;
    std::vector<int> GroupOf; // By the base's Values
    bool Formula = false;     // Worked out from other fields
  };
  std::vector<Field> Fields;
  size_t Count = 0; // Records
  std::string Fault; // Why it can't be used

  const std::vector<PivotValue> &ItemsOf(size_t field) const { return Fields[field].Groups.empty() ? Fields[field].Values : Fields[field].Groups; }
  int ItemOf(size_t field, size_t record) const; // -1 for none
};
std::shared_ptr<PivotCache> ReadPivotCache(const DOCX::Package &package, const std::string &part, bool from1904);

// By fields, which of their cache's items are left out.
using PivotFilter = std::map<size_t, std::set<int>>;

// How many of a line's items are the same as the line's before, which
// aren't said again.
size_t LineStart(const std::vector<XLSX::Pivot::Line> &lines, size_t n);

// What a table calls its totals and what's empty, in the language it was
// made in.
struct PivotWords {
  std::string Grand = "Grand Total", Total = "Total", Blank = "(blank)";
};

struct PivotMade {
  uint32_t Height = 0, Width = 0;
  std::vector<XLSX::Pivot::Line> Rows, Columns;
  struct Cell {
    PivotValue Is;
    bool Fixed = false; // Whatever's there already
    // Where in the table it is, for its look: one row's or column's own,
    // any like it, and (for what has no like) any of its column.
    std::string Own, Like, Loose;
  };
  std::vector<Cell> Cells; // Row by row
  const Cell &At(uint32_t row, uint32_t column) const { return Cells[size_t(row) * Width + column]; }
};

class PivotMaker {
public:
  // False if there's something in it that can't be worked out here.
  bool Open(const std::string &xml, std::shared_ptr<PivotCache> cache, std::string &error);
  const PivotFilter &Filter() const { return m_Filter; } // As it is in the file
  // like: the table as it was, whose order what sorts the same stays in.
  bool Make(const XLSX::Pivot &like, const PivotFilter &filter, PivotMade &out, std::string &error) const;
  // Learnt from the cells it has: text tells what's in one, from its first.
  void Learn(const XLSX::Pivot &now, const std::function<std::string(uint32_t row, uint32_t column)> &text);
  // Of a field, the items nothing has that isn't filtered out by others.
  std::set<int> WithoutData(const PivotFilter &filter, size_t field) const;

private:
  struct Item {
    int Value = -1; // Of the cache's
    std::string Name; // It's called something else here
    bool Open = true; // What's in it is shown
  };
  struct Field {
    std::vector<Item> Items;
    bool Compact = true, Outline = true, Top = true, Subtotal = false, Gap = false;
    int SortBy = -1; // A data field's value
    bool Descending = false;
    bool Repeats = false; // Its labels are on every row
  };
  struct Datum {
    std::string Name, How, As;
    size_t Field = 0;
  };
  struct Sum;
  struct Side;
  std::vector<uint32_t> Places() const; // Where each of the rows' fields has its labels
  void Lay(Side &side, size_t level, size_t node, XLSX::Pivot::Line &line) const;

  std::shared_ptr<PivotCache> m_Cache;
  std::vector<Field> m_Fields;
  std::vector<Datum> m_Data;
  std::vector<int> m_Rows, m_Columns;
  bool m_RowTotal = false, m_ColumnTotal = false; // A last row, or column, of all
  uint32_t m_FirstRow = 1, m_FirstColumn = 1;
  PivotFilter m_Filter;
  PivotWords m_Words;
};

} // namespace XLSXEdit
