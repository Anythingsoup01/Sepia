#pragma once

#include "XLSXEdit/Moves.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The parts of a workbook's file that name cells, made to follow what was
// moved: each function gives a part's new bytes, or nothing if it's the same
// as it was.
namespace XLSXEdit {

// What happened to a sheet since the file was read.
class Follower {
public:
  Follower(const std::vector<Move> &log, uint32_t id) : m_Log(log), m_Id(id) {}

  std::optional<CellRange> Range(CellRange range) const;
  std::optional<CellRange> Columns(uint32_t first, uint32_t last) const;
  std::optional<uint32_t> Line(uint32_t line, bool rows) const;
  bool Anchor(Corner &from, Corner &to, bool sizes) const;
  std::string Formula(const std::string &formula, bool follows = false) const { return FormulaNow(m_Log, m_Id, formula, follows); }
  bool Rule(std::vector<CellRange> &where, const std::vector<std::string *> &formulas) const;
  std::string SheetName(std::string name) const; // One a part of its own names
  bool HasLines(bool rows) const; // Whether any went in or out
  const std::vector<Move> &Log() const { return m_Log; }
  uint32_t Id() const { return m_Id; }

private:
  const std::vector<Move> &m_Log;
  uint32_t m_Id;
};

struct SheetPart {
  bool Copy = false;                  // Of another: nothing in it that there can't be two of
  std::optional<int32_t> TabColour;   // Set to this, -1 for none
  const std::vector<CellRange> *Merged = nullptr; // Those there are now
  std::set<std::string> TablesGone;   // Relationships
};
std::optional<std::string> SheetAfter(const std::string &xml, const Follower &follower, const SheetPart &how);

struct TablePart {
  const XLSX::Table &Table;           // As it is
  std::string Was;                    // What it's called in its part
  bool Copy = false;
};
// Whether to change a column's total is asked of total, with the column.
std::optional<std::string> TableAfter(const std::string &xml, const Follower &follower, const TablePart &how,
                                      const std::function<bool(xmlNode *column, uint32_t index)> &total);

std::optional<std::string> DrawingAfter(const std::string &xml, const Follower &follower, bool copy);
std::optional<std::string> ChartAfter(const std::string &xml, const Follower &follower);
std::optional<std::string> CommentsAfter(const std::string &xml, const Follower &follower); // Of both kinds
std::optional<std::string> NotesDrawingAfter(const std::string &vml, const Follower &follower);
std::optional<std::string> PivotAfter(const std::string &xml, const Follower &follower);
std::optional<std::string> PivotSourceAfter(const std::string &xml, const std::vector<Move> &log);
std::optional<std::string> ControlAfter(const std::string &xml, const Follower &follower);

} // namespace XLSXEdit
