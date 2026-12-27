#pragma once

#include "XLSX/Workbook.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Formulas read: "SUM(A1:A3)*2" as a tree, ready to be worked out for any
// cell. Those typed are put the way files have them, and back.
namespace XLSX {

enum class Fault : uint8_t { Null, Div, Value, Ref, Name, Num, NA, Spill, Calc, Data };
const char *FaultText(Fault fault);                      // "#DIV/0!"
std::optional<Fault> FaultOf(const std::string &text); // Whatever its capitals

struct Function;

// Cells a formula names, as seen from the cell it was written for.
struct Reference {
  int32_t Sheet = -1, LastSheet = -1; // -1: the formula's own; "Jan:Mar!A1" has two
  CellRange Where;
  bool FixedRow0 = false, FixedColumn0 = false, FixedRow1 = false, FixedColumn1 = false; // By a $
  bool ThisRow = false; // A table's row that the formula is in
};

struct Node {
  enum class Kind : uint8_t {
    Number, Text, Bool, Error, Missing, // An argument left out
    Ref, Name,     // A defined name, in Named
    Variable,      // LET's, by Text
    Array,         // {1,2;3,4}: Args row by row, Number columns
    Negative, Plus, Percent,
    Binary,        // Op: + - * / ^ & = n(<>) < > l(<=) g(>=)
    Range, Union, Meet, // The operators : , and space
    Call,          // What, with Args
  } Type = Kind::Missing;
  char Op = 0;
  Fault Error = Fault::Value;
  double Number = 0;
  std::string Text;
  Reference Ref;
  const Function *What = nullptr;
  std::shared_ptr<const struct Program> Named;
  std::vector<Node> Args;
};

struct Program {
  Node Root;
  CellRef Base;          // The cell its references are for
  bool Known = true;     // All of it can be worked out here
  bool Volatile = false; // Changes without what it names changing: NOW()
  std::string Unknown;   // What can't be
};

// How a formula is read.
struct Parsing {
  const Workbook &Book;
  uint32_t Sheet = 0;
  CellRef At;
  bool Typed = false; // By someone, not in a file
  int Depth = 0;      // Of names within names
};

// Reads a formula (without its "="). Null, with error saying why, for one
// that isn't one.
std::shared_ptr<const Program> ReadFormula(const std::string &text, const Parsing &how, std::string &error);

// A formula as typed ("sum(a1:a3", "XLOOKUP(...)", "[@Price]*2") the way
// it's kept in files; false, with error, if it isn't a formula.
bool FormulaFromTyped(const std::string &typed, const Parsing &how, std::string &out, std::string &error);
// Whether something typed is a formula: "=A1", and "+A1" or "-A1" when
// they're ones. ("- milk" isn't.)
bool TypedFormula(const std::string &typed, const Parsing &how);
// And one in a file as it's shown to be edited.
std::string FormulaToShow(const std::string &formula);

// ---------------------------------------------------------------------------
// Things typed into cells

struct Typed {
  CellKind Kind = CellKind::Text; // Number, Text, Bool, Error or Empty
  double Number = 0;
  std::string Text;
  // The number format it asks for ("5%", "$3", "1/2/2026"): one Excel has
  // built in, or 0 for none.
  uint32_t Format = 0;
};
// What a text typed in a cell means (not a formula).
Typed ReadTyped(const std::string &text, bool from1904);
// Only a number, a date or a time, for VALUE and sums with texts.
std::optional<double> NumberIn(const std::string &text, bool from1904);

// Days as Excel counts them, with its 29 February 1900.
double SerialOf(int64_t year, int64_t month, int64_t day, bool from1904);
struct Day {
  int Year = 1900, Month = 1, Day = 0;
};
Day DayOf(double serial, bool from1904);
double Today(bool from1904, bool withTime);

// A number in a text: "0.1", "1E+20", at most 15 digits.
std::string NumberText(double value);
std::string Folded(const std::string &text); // To compare whatever its capitals

// ---------------------------------------------------------------------------
// Functions, in Functions.cpp

enum class Special : uint8_t { None, If, Ifs, Switch, Choose, IfError, IfNA, Let };
enum FunctionFlag : uint8_t {
  Function_Volatile = 1,
  Function_New = 2,    // Saved as _xlfn.NAME
  Function_Newer = 4,  // Saved as _xlfn._xlws.NAME
  Function_Arrays = 8, // Gives more than one value
};
// Null for one there isn't.
const Function *FindFunction(const std::string &name);
// One Excel has that can't be worked out here.
bool IsKnownElsewhere(const std::string &name);
struct FunctionInfo {
  const char *Group, *Name, *Use, *About;
};
const std::vector<FunctionInfo> &FunctionList(); // Every one, by kind (FunctionList.cpp)
std::vector<std::string> FunctionNames();             // Of those worked out

} // namespace XLSX
