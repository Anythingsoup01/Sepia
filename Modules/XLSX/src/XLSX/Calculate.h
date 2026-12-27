#pragma once

#include "XLSX/Formula.h"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Formulas worked out: what a workbook's come to, and after a change, only
// those that depend on it, each once, in order.
namespace XLSX {

struct Matrix;
struct Area {
  uint32_t Sheet = 0;
  CellRange Where;
};

struct Value {
  enum class Kind : uint8_t { Blank, Number, Bool, Text, Error, Array, Cells, Missing } Type = Kind::Blank;
  Fault Error = Fault::Value;
  double Number = 0; // Bool: 0 or 1
  std::string Text;
  std::shared_ptr<Matrix> Many; // Array
  std::vector<Area> Where;      // Cells

  Value() = default;
  Value(double n) : Type(Kind::Number), Number(n) {
    if (!(n - n == 0))
      Type = Kind::Error, Error = Fault::Num;
  }
  Value(std::string s) : Type(Kind::Text), Text(std::move(s)) {}
  Value(Fault f) : Type(Kind::Error), Error(f) {}
  static Value Truth(bool b) {
    Value v;
    v.Type = Kind::Bool;
    v.Number = b;
    return v;
  }
  static Value Of(std::shared_ptr<Matrix> m) {
    Value v;
    v.Type = Kind::Array;
    v.Many = std::move(m);
    return v;
  }
  bool Is(Kind k) const { return Type == k; }
  bool IsError() const { return Type == Kind::Error; }
  bool IsBlank() const { return Type == Kind::Blank || Type == Kind::Missing; }
};

struct Matrix {
  uint32_t Rows = 0, Columns = 0;
  std::vector<Value> Cells; // Row by row
  Matrix(uint32_t rows, uint32_t columns) : Rows(rows), Columns(columns), Cells(size_t(rows) * columns) {}
  Value &At(uint32_t r, uint32_t c) { return Cells[size_t(r) * Columns + c]; }
  const Value &At(uint32_t r, uint32_t c) const { return Cells[size_t(r) * Columns + c]; }
};

class Calculator;

// What a formula is being worked out for.
struct Frame {
  Calculator &Calc;
  uint32_t Sheet = 0;
  CellRef At;            // The cell
  CellRef Base;          // The cell the references are written for
  bool Arrays = false;   // Ranges are gone through, not met with the cell
  bool Whole = false;    // By the formula being one for arrays, not by what it's in
  bool *Spread = nullptr; // Set when Arrays made a difference
  std::vector<std::pair<std::string, Value>> *Variables = nullptr;
  int Depth = 0;
};

struct Function {
  const char *Name;
  int Least, Most;
  // Each argument: 's' one value (a range or array gives a result for each),
  // 'a' an array worked out as one, 'v' cells or values as they are, 'p'
  // only where cells are. After a | they repeat.
  const char *Takes;
  uint8_t Flags;
  Special Lazy;
  Value (*Run)(Frame &f, std::vector<Value> &args);
};

class Calculator {
public:
  explicit Calculator(Workbook &book) : m_Book(book) {}

  // Told of each cell that's given another value, with what it was.
  std::function<void(uint32_t sheet, CellRef at, const std::optional<Cell> &before)> Changed;

  // Told when an array formula's answer takes up other cells than before
  // (they're in Sheet::Formulas).
  std::function<void(uint32_t sheet, uint32_t formula, const CellRange &before)> Refilled;

  struct Place {
    uint32_t Sheet = 0;
    CellRef At;
  };

  // Formulas a file has no values for, worked out. True if there were any.
  bool FillMissing();
  // Reads every formula and what each depends on: before the first change.
  void Prepare();
  // A cell's formula was put in, taken out or changed (its model already
  // is): its dependencies are read again. Then Update with all of them.
  void FormulaChanged(const Place &place);
  // Works out what depends on these cells, and any formulas in them. The
  // formulas that go round in a circle keep their values, and are returned.
  std::vector<Place> Update(const std::vector<Place> &changed);
  // Everything worked out again.
  std::vector<Place> UpdateAll();
  // A formula's program for a cell that has one.
  std::shared_ptr<const Program> ProgramOf(uint32_t sheet, const Cell &cell);

  // A formula on its own: a rule's, a list's, or one being typed. Written
  // for the cell base, worked out for at. Null if it can't be read or isn't
  // all known.
  std::optional<Value> Evaluate(const std::string &formula, uint32_t sheet, CellRef base, CellRef at, bool arrays = false,
                                bool *spread = nullptr);

  // What names and tables are called changed: all is read again.
  void Forget();

  // For the functions.
  Value Work(const Node &node, Frame &f);
  Value Read(uint32_t sheet, CellRef at);
  Value ValueOf(const Cell &cell) const;
  // One value: of a range, the one beside the cell, unless f.Arrays.
  Value Single(Value v, Frame &f);
  // A range or value as an array.
  std::shared_ptr<Matrix> Spread(const Value &v);
  // Every filled cell of a value's; direct: written in the formula.
  // Return false from each to stop.
  using Each = std::function<bool(const Value &v, bool direct)>;
  bool ForEach(const Value &v, const Each &each);
  // Where a value is in one row or column of cells, or -1: exactly, the
  // first. Remembered while a calculation goes on.
  int64_t FindExact(const Value &wanted, const Area &line);

  // Every filled cell of some, with where it is.
  void EachCell(const Area &area, const std::function<void(CellRef at, const Value &v)> &each);
  // Where a value is among some cells, row by row through them all.
  std::vector<uint64_t> Places(const Value &wanted, const Area &area);

  double ToNumber(const Value &v, std::optional<Fault> &fault);
  std::string ToText(const Value &v);
  // -1, 0 or 1: numbers before texts before truths.
  int Compare(const Value &a, const Value &b);
  bool From1904() const { return m_Book.From1904; }
  Workbook &Book() { return m_Book; }

private:
  static uint64_t Key(uint32_t sheet, CellRef at) { return uint64_t(sheet) << 34 | uint64_t(at.Row) << 14 | at.Column; }
  struct Formula {
    Place Where;
    CellRange Fills; // An array formula's cells; else its own
    std::shared_ptr<const Program> What;
    std::vector<uint32_t> Uses; // In m_Ranges
    bool Alive = false;
  };
  struct Range {
    Area Where;
    std::vector<uint32_t> Users; // In m_Formulas
  };
  void Collect(const Node &node, const Formula &formula, CellRef base, uint32_t sheet, std::vector<Area> &out) const;
  uint32_t AddFormula(const Place &place, const Cell &cell);
  void Unlink(uint32_t formula);
  uint32_t RangeOf(const Area &area);
  template <typename F> void RangesWith(uint32_t sheet, CellRef at, F &&f);
  void WorkOut(uint32_t formula);
  void Store(uint32_t sheet, CellRef at, const Value &v);
  Value Binary(char op, const Value &a, const Value &b);
  Value Lift(const Value &a, const Value &b, const std::function<Value(const Value &, const Value &)> &one);
  Value Call(const Node &node, Frame &f);
  Value Lazily(const Node &node, Frame &f);
  Value CellsOf(const Reference &r, const Frame &f) const;

  Workbook &m_Book;
  bool m_Prepared = false;
  std::vector<Formula> m_Formulas;
  std::unordered_map<uint64_t, uint32_t> m_ByCell; // Formulas, by their cells
  std::vector<uint32_t> m_Volatile;
  std::vector<Range> m_Ranges;
  std::unordered_map<uint64_t, uint32_t> m_Singles; // Ranges of one cell
  std::unordered_map<std::string, uint32_t> m_Others; // By their corners
  std::unordered_map<uint64_t, std::vector<uint32_t>> m_Tiles; // Ranges over each block of cells
  std::vector<uint32_t> m_Large;                    // Those over too many
  std::vector<std::unordered_map<uint32_t, std::shared_ptr<const Program>>> m_Programs; // By sheet and formula
  std::unordered_map<std::string, std::shared_ptr<const Program>> m_Loose; // Evaluate's
  std::unordered_map<uint64_t, uint32_t> m_Waiting; // Cells to be worked out yet
  std::unordered_set<uint32_t> m_Working;
  struct Lookup {
    int Asked = 0;
    std::unordered_map<std::string, uint32_t> First;
  };
  std::unordered_map<std::string, Lookup> m_Lookups;
  std::unordered_map<std::string, std::unordered_map<std::string, std::vector<uint64_t>>> m_Places;
  int m_Depth = 0;
};

// A pivot table's value (GETPIVOTDATA): of a data field, for some fields'
// items.
Value PivotValue(Calculator &calc, const Area &in, const std::string &data,
                 const std::vector<std::pair<std::string, Value>> &items);

} // namespace XLSX
