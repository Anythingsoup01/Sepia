// Rows, columns and sheets put in, taken out, moved, sized and hidden, with
// everything that names cells made to follow.
#include "XLSXEdit/CellEdit.h"

#include "XLSX/Nodes.h"

#include <algorithm>
#include <cmath>

namespace XLSXEdit {

using XLSX::Cell;
using XLSX::CellKind;
using XLSX::Sheet;
using XLSX::Table;

static constexpr uint32_t MostRowsAtOnce = 200000; // That have to be there after

// ---------------------------------------------------------------------------
// The structure itself

CellEdit::Shape &CellEdit::Moving() {
  if (!m_Step.Moved) {
    m_Step.Moved = std::make_unique<Shape>();
    m_Step.Moved->NamesBefore = m_Book.Names;
    m_Step.Moved->PivotsBefore = m_Book.Pivots;
    m_Step.Moved->ActiveBefore = m_Book.Active;
  }
  return *m_Step.Moved;
}

void CellEdit::Keep(uint32_t sheet) {
  Shape &shape = Moving();
  for (const State &s : shape.Before)
    if (s.Sheet == sheet)
      return;
  Sheet &s = m_Book.Sheets[sheet];
  std::vector<XLSX::Row> rows = std::move(s.Rows);
  std::vector<XLSX::Formula> formulas = std::move(s.Formulas);
  s.Rows.clear(), s.Formulas.clear();
  shape.Before.push_back({sheet, s});
  s.Rows = std::move(rows);
  s.Formulas = std::move(formulas);
}

// What's remembered of the file goes with the rows and columns.
void CellEdit::ShiftOriginal(Shape &shape, const Move &move, bool forward) {
  Original &was = Was(shape.Sheet);
  const bool rows = move.IsRows();
  auto moved = [&](uint32_t line) {
    const auto now = forward ? LineAfter(move, line) : LineBefore(move, line);
    return now && *now > (rows ? LastRow : LastColumn) ? std::nullopt : now;
  };
  if (forward)
    shape.Was = {}, shape.Filled.clear();
  std::unordered_map<uint64_t, Kept> cells;
  cells.reserve(was.Cells.size());
  for (auto &[key, kept] : was.Cells) {
    CellRef at = At(key);
    uint32_t &line = rows ? at.Row : at.Column;
    if (const auto now = moved(line)) {
      line = *now;
      // An array's cells: those that are left of them, moved.
      if (kept.Cell && kept.Cell->Formula) {
        uint32_t &a = rows ? kept.Fills.Row0 : kept.Fills.Column0, &b = rows ? kept.Fills.Row1 : kept.Fills.Column1;
        const auto a1 = moved(a), b1 = moved(b);
        const CellRange was = kept.Fills;
        if (a1 && b1)
          a = *a1, b = *b1;
        if (forward)
          shape.Filled[KeyOf(at)] = was;
        else if (const auto it = shape.Filled.find(key); it != shape.Filled.end())
          kept.Fills = it->second;
      }
      cells.emplace(KeyOf(at), std::move(kept));
    } else if (forward) {
      shape.Was.Cells.emplace(key, std::move(kept));
    }
  }
  was.Cells = std::move(cells);
  auto lines = [&](auto &from, auto &gone) {
    std::remove_reference_t<decltype(from)> out;
    for (auto &[line, said] : from) {
      if (const auto now = moved(line))
        out.emplace(*now, said);
      else if (forward)
        gone.emplace(line, said);
    }
    from = std::move(out);
  };
  if (rows)
    lines(was.Rows, shape.Was.Rows);
  else
    lines(was.Columns, shape.Was.Columns);
  if (!forward) {
    was.Cells.merge(shape.Was.Cells);
    was.Rows.merge(shape.Was.Rows);
    was.Columns.merge(shape.Was.Columns);
    shape.Was = {};
  }
}

void CellEdit::Restructure(Shape &shape, bool forward) {
  std::vector<Sheet> &sheets = m_Book.Sheets;
  switch (shape.What) {
  case Shape::Kind::None: return;
  case Shape::Kind::Add:
  case Shape::Kind::Remove:
    if (forward == (shape.What == Shape::Kind::Add)) {
      sheets.insert(sheets.begin() + shape.Sheet, std::move(*shape.Held));
      shape.Held.reset();
    } else {
      shape.Held = std::make_unique<Sheet>(std::move(sheets[shape.Sheet]));
      sheets.erase(sheets.begin() + shape.Sheet);
    }
    return;
  case Shape::Kind::Reorder: {
    const uint32_t from = forward ? shape.Sheet : shape.To, to = forward ? shape.To : shape.Sheet;
    if (from < to)
      std::rotate(sheets.begin() + from, sheets.begin() + from + 1, sheets.begin() + to + 1);
    else
      std::rotate(sheets.begin() + to, sheets.begin() + from, sheets.begin() + from + 1);
    return;
  }
  case Shape::Kind::Lines: break;
  }
  const Move &move = shape.Moves.front();
  Sheet &s = sheets[shape.Sheet];
  const uint32_t end = move.At + move.Count;
  const bool takes = move.IsDrop() == forward; // Lines out; else in
  auto rowFrom = [&](uint32_t line) {
    return std::lower_bound(s.Rows.begin(), s.Rows.end(), line, [](const XLSX::Row &r, uint32_t i) { return r.Index < i; });
  };
  if (move.IsRows()) {
    auto at = rowFrom(move.At);
    if (takes) {
      auto stop = rowFrom(end);
      if (forward)
        shape.Rows.assign(std::make_move_iterator(at), std::make_move_iterator(stop));
      at = s.Rows.erase(at, stop);
      for (; at != s.Rows.end(); ++at)
        at->Index -= move.Count;
      if (!forward) {
        s.Rows.insert(s.Rows.end(), std::make_move_iterator(shape.Rows.begin()), std::make_move_iterator(shape.Rows.end()));
        shape.Rows.clear();
      }
    } else {
      for (auto row = at; row != s.Rows.end(); ++row)
        row->Index += move.Count;
      if (forward) {
        // Those pushed past the end, that only had a look.
        const auto over = rowFrom(LastRow + 1);
        shape.Rows.assign(std::make_move_iterator(over), std::make_move_iterator(s.Rows.end()));
        for (XLSX::Row &row : shape.Rows)
          row.Index -= move.Count; // (As they were)
        s.Rows.erase(over, s.Rows.end());
      } else {
        s.Rows.insert(at, std::make_move_iterator(shape.Rows.begin()), std::make_move_iterator(shape.Rows.end()));
        shape.Rows.clear();
      }
    }
  } else {
    auto cellFrom = [](XLSX::Row &row, uint32_t column) {
      return std::lower_bound(row.Cells.begin(), row.Cells.end(), column, [](const Cell &c, uint32_t i) { return c.Column < i; });
    };
    if (takes) {
      if (forward)
        shape.Cells.clear();
      size_t next = 0;
      for (XLSX::Row &row : s.Rows) {
        auto at = cellFrom(row, move.At), stop = cellFrom(row, end);
        if (forward && at != stop)
          shape.Cells.emplace_back(row.Index, std::vector<Cell>(at, stop));
        at = row.Cells.erase(at, stop);
        for (; at != row.Cells.end(); ++at)
          at->Column = static_cast<uint16_t>(at->Column - move.Count);
        if (!forward && next < shape.Cells.size() && shape.Cells[next].first == row.Index) {
          row.Cells.insert(row.Cells.end(), shape.Cells[next].second.begin(), shape.Cells[next].second.end());
          ++next;
        }
      }
      if (!forward)
        shape.Cells.clear();
    } else {
      size_t next = 0;
      for (XLSX::Row &row : s.Rows) {
        auto at = cellFrom(row, move.At);
        for (auto cell = at; cell != row.Cells.end(); ++cell)
          cell->Column = static_cast<uint16_t>(cell->Column + move.Count);
        if (const auto over = cellFrom(row, LastColumn + 1); forward && over != row.Cells.end()) {
          std::vector<Cell> gone(over, row.Cells.end());
          for (Cell &cell : gone)
            cell.Column = static_cast<uint16_t>(cell.Column - move.Count);
          shape.Cells.emplace_back(row.Index, std::move(gone));
          row.Cells.erase(over, row.Cells.end());
        }
        if (!forward && next < shape.Cells.size() && shape.Cells[next].first == row.Index) {
          row.Cells.insert(at, shape.Cells[next].second.begin(), shape.Cells[next].second.end());
          ++next;
        }
      }
      if (!forward)
        shape.Cells.clear();
    }
  }
  for (const Shape::Fill &f : shape.Fills)
    s.Formulas[f.Formula].Fills = forward ? f.After : f.Before;
  ShiftOriginal(shape, move, forward);
}

void CellEdit::Resite(uint32_t sheet) {
  Sheet &s = m_Book.Sheets[sheet];
  for (const XLSX::Row &row : s.Rows)
    for (const Cell &cell : row.Cells)
      if (cell.Formula)
        s.Formulas[cell.Formula].At = {row.Index, cell.Column};
}

void CellEdit::Reshape(Shape &shape, bool forward) {
  Restructure(shape, forward);
  if (forward)
    m_Log.insert(m_Log.end(), shape.Moves.begin(), shape.Moves.end());
  else
    m_Log.resize(m_Log.size() - shape.Moves.size());
  m_Book.Names = forward ? shape.NamesAfter : shape.NamesBefore;
  m_Book.FoldedNames.clear();
  for (const auto &[name, value] : m_Book.Names)
    m_Book.FoldedNames[XLSX::Folded(name)] = value;
  m_Book.Pivots = forward ? shape.PivotsAfter : shape.PivotsBefore;
  m_Book.Active = forward ? shape.ActiveAfter : shape.ActiveBefore;
}

// ---------------------------------------------------------------------------
// What names cells

bool CellEdit::FollowState(uint32_t index, const Move &move) {
  const Sheet &s = m_Book.Sheets[index];
  const uint32_t on = s.Id;
  const bool own = on == move.Id && (move.IsLines() || (move.What == Move::Kind::Cells && move.ToId == move.Id));
  bool changed = own;
  auto rules = s.Rules;
  auto lists = s.Validations;
  auto links = s.Links;
  auto names = s.Names;
  auto formula = [&](std::string &f, uint32_t from) {
    if (std::string now = FormulaAfter(move, f, from); now != f)
      f = std::move(now), changed = true;
  };
  std::erase_if(rules, [&](XLSX::RuleSet &set) {
    std::vector<std::string *> all;
    for (XLSX::Rule &r : set.Rules)
      for (std::string &f : r.Formulas)
        all.push_back(&f);
    std::vector<std::string> before;
    for (const std::string *f : all)
      before.push_back(*f);
    const bool there = RuleAfter(move, set.Where, all, on);
    for (size_t i = 0; i < all.size(); ++i)
      changed |= *all[i] != before[i];
    return !there;
  });
  std::erase_if(lists, [&](XLSX::Validation &v) {
    const std::string first = v.First, second = v.Second;
    const bool there = RuleAfter(move, v.Where, {&v.First, &v.Second}, on);
    changed |= first != v.First || second != v.Second;
    return !there;
  });
  std::erase_if(links, [&](XLSX::Link &l) {
    if (!l.Place.empty() && l.Uri.empty())
      formula(l.Place, NoSheet);
    const auto where = own ? RangeAfter(move, l.Where) : l.Where;
    if (where)
      l.Where = *where;
    return !where;
  });
  for (auto &[name, value] : names)
    formula(value, NoSheet);
  auto areas = s.Page.Areas;
  if (move.What == Move::Kind::Cells)
    std::erase_if(areas, [&](CellRange &r) {
      const std::string sheet = QuotedSheet(s.Name) + "!";
      const std::string now = FormulaAfter(move, sheet + "$" + DocumentCore::ColumnName(r.Column0) + "$" + std::to_string(r.Row0 + 1) + ":$" +
                                                     DocumentCore::ColumnName(r.Column1) + "$" + std::to_string(r.Row1 + 1), NoSheet);
      const auto to = now.rfind(sheet, 0) == 0 ? DocumentCore::ReadCellName(now.substr(sheet.size())) : std::nullopt;
      changed |= !to || !(*to == r);
      if (to)
        r = *to;
      return !to;
    });
  if (!changed)
    return false;
  Keep(index);
  Sheet &to = m_Book.Sheets[index];
  to.Rules = std::move(rules);
  to.Validations = std::move(lists);
  to.Links = std::move(links);
  to.Names = std::move(names);
  to.Page.Areas = std::move(areas);
  if (!own)
    return true;
  auto ranges = [&](std::vector<CellRange> &all) {
    std::erase_if(all, [&](CellRange &r) {
      const auto now = RangeAfter(move, r);
      if (now)
        r = *now;
      return !now;
    });
  };
  std::erase_if(to.Comments, [&](XLSX::Comment &c) {
    const auto now = CellAfter(move, c.At);
    if (now)
      c.At = *now;
    return !now;
  });
  std::erase_if(to.Tables, [&](Table &t) {
    const auto now = RangeAfter(move, t.Where);
    if (now)
      t.Where = *now;
    return !now;
  });
  if (!move.IsLines())
    return true;
  std::erase_if(to.Filtered, [&](XLSX::FilteredRows &f) {
    const auto now = RangeAfter(move, f);
    if (now)
      static_cast<CellRange &>(f) = *now;
    // Rows put in right above a table's totals are the table's.
    if (now && move.IsRows() && !move.IsDrop() && move.At == f.Row1 + 1 &&
        std::any_of(to.Tables.begin(), to.Tables.end(), [&](const Table &t) {
          return t.Totals && t.Where.Row0 == f.Row0 && t.Where.Column0 == f.Column0 && t.Where.Row1 == f.Row1 + 1 + move.Count;
        }))
      f.Row1 += move.Count;
    if (!move.IsRows())
      std::erase_if(f.Columns, [&](uint32_t &c) {
        const auto to = LineAfter(move, c);
        c = to.value_or(0);
        return !to;
      });
    // (With what it looked at gone, those hidden are only hidden.)
    return !now || f.Columns.empty();
  });
  ranges(to.Merged);
  std::erase_if(to.Merged, [](const CellRange &r) { return IsOne(r); });
  to.IndexMerged();
  to.Selected = RangeAfter(move, to.Selected).value_or(Only({0, 0}));
  XLSX::PageSetup &page = to.Page;
  ranges(page.Areas);
  std::vector<uint32_t> &breaks = move.IsRows() ? page.RowBreaks : page.ColumnBreaks;
  std::erase_if(breaks, [&](uint32_t &b) {
    const auto now = LineAfter(move, b);
    if (now)
      b = *now;
    return !now;
  });
  auto &titles = move.IsRows() ? page.TitleRows : page.TitleColumns;
  if (titles) {
    const CellRange all = move.IsRows() ? CellRange{titles->first, 0, titles->second, LastColumn} : CellRange{0, titles->first, LastRow, titles->second};
    if (const auto now = RangeAfter(move, all))
      titles = move.IsRows() ? std::pair(now->Row0, now->Row1) : std::pair(now->Column0, now->Column1);
    else
      titles.reset();
  }
  uint32_t &frozen = move.IsRows() ? to.FrozenRows : to.FrozenColumns;
  if (move.At < frozen)
    frozen = move.IsDrop() ? frozen - std::min(move.Count, frozen - move.At) : frozen + move.Count;
  return true;
}

void CellEdit::Follow(const Move &move) {
  Shape &shape = Moving();
  const bool lines = move.IsLines();
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i) {
    Sheet &s = m_Book.Sheets[i];
    const bool own = s.Id == move.Id && lines;
    struct Rewrite {
      CellRef At;
      Cell Now;
    };
    std::vector<Rewrite> all;
    std::unordered_map<uint32_t, uint32_t> leaders; // Of groups sharing a formula: the latest that says it
    for (const XLSX::Row &row : s.Rows)
      for (const Cell &cell : row.Cells) {
        if (!cell.Formula)
          continue;
        // (Where a formula is, here, is still where it was before.)
        const XLSX::Formula &f = s.Formulas[cell.Formula];
        const CellRef at{row.Index, cell.Column};
        const bool shared = f.Shared >= 0 && f.Text.empty();
        const std::string text = m_Book.FormulaOf(s, cell);
        std::string now = FormulaAfter(move, text, s.Id);
        bool keeps = now == text;
        if (keeps && own && shared) {
          const CellRef first = s.Formulas[static_cast<size_t>(f.Shared)].At;
          const uint32_t line = move.IsRows() ? std::max(f.At.Row, first.Row) : std::max(f.At.Column, first.Column);
          keeps = line < move.At;
        }
        if (keeps)
          continue;
        XLSX::Formula made;
        made.At = at;
        made.Array = f.Array, made.Spills = f.Spills, made.Fills = f.Fills;
        const uint32_t group = shared ? static_cast<uint32_t>(f.Shared) : cell.Formula;
        const uint32_t next = static_cast<uint32_t>(s.Formulas.size());
        const auto leader = leaders.find(group);
        if (!made.Array && leader != leaders.end() &&
            XLSX::Shift(s.Formulas[leader->second].Text, int64_t(at.Row) - s.Formulas[leader->second].At.Row,
                        int64_t(at.Column) - s.Formulas[leader->second].At.Column) == now) {
          made.Shared = static_cast<int32_t>(leader->second);
        } else {
          made.Text = std::move(now);
          leaders[group] = next;
        }
        Cell is = cell;
        is.Formula = next;
        s.Formulas.push_back(std::move(made));
        all.push_back({at, is});
      }
    for (const Rewrite &r : all) {
      Put(i, r.At, r.Now);
      m_Changed.push_back({i, r.At});
      m_Formulas.push_back({i, r.At});
    }
    if (own)
      Resite(i);
    FollowState(i, move);
  }
  for (auto &[name, value] : m_Book.Names)
    value = FormulaAfter(move, value, NoSheet);
  m_Book.FoldedNames.clear();
  for (const auto &[name, value] : m_Book.Names)
    m_Book.FoldedNames[XLSX::Folded(name)] = value;
  if (lines)
    for (XLSX::Pivot &p : m_Book.Pivots)
      if (m_Book.Sheets[p.Sheet].Id == move.Id)
        p.Where = RangeAfter(move, p.Where).value_or(p.Where);
  shape.Moves.push_back(move);
  m_Log.push_back(move);
}

// ---------------------------------------------------------------------------
// Rows and columns

CellEdit::Sliced CellEdit::WhatIsSliced() const {
  Sliced out;
  const std::string main = m_Book.Package.MainPart();
  std::vector<std::string> ids; // The sheets' numbers, in the file's order
  if (const DOCX::ParsedPart parsed(m_Book.Package, main); parsed)
    for (const xmlNode *s = XLSX::Sub(XLSX::Sub(xmlDocGetRootElement(parsed.Doc()), "sheets"), "sheet"); s; s = XLSX::After(s, "sheet"))
      ids.push_back(XLSX::Text(s, "sheetId").value_or(""));
  for (const auto &[id, rel] : m_Book.Package.RelationshipsOf(main)) {
    if (rel.External || (rel.Type != "slicerCache" && rel.Type != "timelineCache"))
      continue;
    const DOCX::ParsedPart parsed(m_Book.Package, rel.Target);
    const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
    for (const xmlNode *p = XLSX::Sub(XLSX::Sub(root, "pivotTables"), "pivotTable"); p; p = XLSX::After(p, "pivotTable"))
      if (const auto it = std::find(ids.begin(), ids.end(), XLSX::Text(p, "tabId").value_or("-")); it != ids.end())
        out.Sheets.insert(static_cast<uint32_t>(it - ids.begin()));
    for (const xmlNode *e = XLSX::Sub(XLSX::Sub(root, "extLst"), "ext"); e; e = XLSX::After(e, "ext"))
      if (const xmlNode *t = XLSX::Sub(e, "tableSlicerCache"))
        out.Columns.emplace(XLSX::Whole(t, "tableId").value_or(-1), XLSX::Whole(t, "column").value_or(-1));
  }
  return out;
}

bool CellEdit::CheckLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, bool drop, std::string &error) {
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet has no cells";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  const std::string lines = rows ? "rows" : "columns";
  if (s.Protected) {
    error = "This sheet is protected, so its " + lines + " can't be changed";
    return false;
  }
  if (first > last || last > (rows ? LastRow : LastColumn)) {
    error = "That goes past the end of the sheet";
    return false;
  }
  auto span = [&](const CellRange &r) { return rows ? std::pair(r.Row0, r.Row1) : std::pair(r.Column0, r.Column1); };
  for (const XLSX::Pivot &p : m_Book.Pivots) {
    const auto [a, b] = span(p.Where);
    if (p.Sheet == sheet && (drop ? first <= b && a <= last : first > a && first <= b)) {
      error = drop ? "There's a pivot table in these " + lines + ", which can't be deleted this way" : "A pivot table is in the way: nothing can be put in the middle of it";
      return false;
    }
  }
  for (const Spill &f : SpillsOf(sheet)) {
    const auto [a, b] = span(f.Fills);
    if (!f.Free && a != b && (drop ? first <= b && a <= last && !(first <= a && b <= last) : first > a && first <= b)) {
      error = "An array formula in " + DocumentCore::CellName({f.Fills.Row0, f.Fills.Column0}) + ":" +
              DocumentCore::CellName({f.Fills.Row1, f.Fills.Column1}) + " is in the way: it can only be changed as a whole";
      return false;
    }
  }
  return true;
}

// Tables on the sheet with the lines put in them or taken out: the headings
// new columns get, in entries, for where they'll be.
bool CellEdit::ShapeTables(uint32_t sheet, const Move &move, std::vector<Entry> &entries, std::vector<Move> &headings, std::string &error) {
  const uint32_t first = move.At, last = move.At + move.Count - 1;
  const std::optional<Sliced> sliced = move.IsDrop() ? std::optional(WhatIsSliced()) : std::nullopt;
  // Whether it can be, before anything's changed.
  for (const Table &t : m_Book.Sheets[sheet].Tables) {
    const CellRange &w = t.Where;
    const uint32_t a = move.IsRows() ? w.Row0 : w.Column0, b = move.IsRows() ? w.Row1 : w.Column1;
    if (!move.IsDrop() || first > b || last < a)
      continue;
    const bool whole = first <= a && b <= last;
    for (const auto &[table, column] : sliced->Columns) {
      const auto at = std::find(t.ColumnIds.begin(), t.ColumnIds.end(), column);
      const uint32_t line = w.Column0 + static_cast<uint32_t>(at - t.ColumnIds.begin());
      if (table == t.Id && (whole || (!move.IsRows() && at != t.ColumnIds.end() && line >= first && line <= last))) {
        error = "The table " + t.Name + " has a slicer that filters it, so this can't be deleted yet";
        return false;
      }
    }
    if (whole || !move.IsRows())
      continue;
    if (t.Header && first <= a) {
      error = "This is where the table " + t.Name + " has its headings, which can only be deleted with all of it";
      return false;
    }
    if (first <= a + t.Header && last + t.Totals >= b) {
      error = "The table " + t.Name + " needs at least one row";
      return false;
    }
  }
  Keep(sheet);
  for (Table &t : m_Book.Sheets[sheet].Tables) {
    const CellRange w = t.Where;
    Move names;
    names.What = Move::Kind::Headings;
    names.Name = t.Name;
    const uint32_t a = move.IsRows() ? w.Row0 : w.Column0, b = move.IsRows() ? w.Row1 : w.Column1;
    if (move.IsDrop() && first <= a && b <= last) {
      headings.push_back(names); // All of it
      continue;
    }
    if (move.IsRows()) {
      if (move.IsDrop() && t.Totals && first <= w.Row1 && w.Row1 <= last)
        t.Totals = false;
      continue;
    }
    if (move.IsDrop()) {
      for (uint32_t c = std::min<uint32_t>(b - a + 1, static_cast<uint32_t>(t.Columns.size())); c-- > 0;)
        if (a + c >= first && a + c <= last) {
          names.Named.emplace_back(t.Columns[c], std::nullopt);
          t.Columns.erase(t.Columns.begin() + c);
          t.ColumnIds.erase(t.ColumnIds.begin() + c);
        }
      if (!names.Named.empty())
        headings.push_back(std::move(names));
    } else if (first > a && first <= b && first - a <= t.Columns.size()) {
      const uint16_t look = m_Book.LookIdAt(m_Book.Sheets[sheet], {w.Row0, first - 1});
      long id = 0;
      for (long one : t.ColumnIds)
        id = std::max(id, one);
      int number = 1;
      for (uint32_t i = 0; i < move.Count; ++i) {
        std::string name;
        do
          name = "Column" + std::to_string(number++);
        while (std::any_of(t.Columns.begin(), t.Columns.end(), [&](const std::string &c) { return XLSX::Folded(c) == XLSX::Folded(name); }));
        t.Columns.insert(t.Columns.begin() + (first - a + i), name);
        t.ColumnIds.insert(t.ColumnIds.begin() + (first - a + i), ++id);
        if (!t.Header)
          continue;
        Entry e;
        e.At = {w.Row0, first + i};
        e.Cell.Column = static_cast<uint16_t>(first + i);
        e.Cell.Look = look;
        e.Cell.Kind = CellKind::Text;
        e.Cell.Text = m_Book.TextId(name);
        entries.push_back(std::move(e));
      }
    }
  }
  return true;
}

void CellEdit::Refit(uint32_t sheet, const std::set<uint32_t> &rows) {
  for (uint32_t row : rows) {
    const RowSaid before = RowOf(sheet, row);
    if (!before.There || !m_Document.FitRow(sheet, row, true))
      continue;
    Was(sheet).Rows.try_emplace(row, before);
    m_Step.Rows.push_back({sheet, row, before, RowOf(sheet, row)});
  }
}

bool CellEdit::ChangeLines(const Move &move, uint32_t sheet, std::string &error) {
  const bool rows = move.IsRows();
  const uint32_t end = move.At + move.Count;
  const CellRange where = rows ? CellRange{move.At, 0, end - 1, LastColumn} : CellRange{0, move.At, LastRow, end - 1};
  Begin(sheet, where);
  if (move.IsDrop()) {
    // Shown after: what's there now.
    const CellRef at = rows ? CellRef{move.At, 0} : CellRef{0, move.At};
    m_Step.Where.Range = Only(at);
    m_Step.Back = DocumentCore::GridChange{sheet, where};
  } else {
    m_Step.Back = DocumentCore::GridChange{sheet, Only(rows ? CellRef{move.At, 0} : CellRef{0, move.At})};
  }
  std::vector<Entry> entries;
  std::vector<Move> headings;
  if (!ShapeTables(sheet, move, entries, headings, error)) {
    Abort();
    return false;
  }
  Shape &shape = Moving();
  shape.What = Shape::Kind::Lines;
  shape.Sheet = sheet;
  shape.Moves.push_back(move); // (Restructure goes by it.)
  std::vector<ColumnSaid> columns;
  if (!rows)
    columns = ColumnsOf(sheet);
  // Answers over more cells than one: moved, or worked out again if they're cut.
  std::vector<std::pair<Spill, bool>> cut; // And whether the formula's still there
  for (const Spill &f : SpillsOf(sheet)) {
    const auto after = RangeAfter(move, f.Fills);
    const auto at = CellAfter(move, f.At);
    if (after && at)
      shape.Fills.push_back({f.Formula, f.Fills, *after});
    const auto size = [](const CellRange &r) { return std::pair(r.Row1 - r.Row0, r.Column1 - r.Column0); };
    if (after && (!at || size(*after) != size(f.Fills)))
      cut.push_back({{f.Formula, at.value_or(CellRef{UINT32_MAX, UINT32_MAX}), *after, f.Free}, at.has_value()});
  }
  Restructure(shape, true);
  shape.Moves.pop_back();
  // What takes in whole columns (or rows) has other cells now.
  const uint32_t across = rows ? m_Book.Sheets[sheet].UsedColumns : m_Book.Sheets[sheet].UsedRows;
  for (uint32_t i = 0; i < std::min(across, 20000u); ++i)
    m_Changed.push_back({sheet, rows ? CellRef{move.At, i} : CellRef{i, move.At}});
  Follow(move);
  for (const Move &names : headings)
    Follow(names);
  Sheet &s = m_Book.Sheets[sheet];
  for (const auto &[f, there] : cut) {
    Unspill(sheet, f, f.Fills);
    if (!there)
      continue;
    const uint32_t formula = s.CellAt(f.At)->Formula; // (It may have been written anew.)
    const CellRange before = s.Formulas[formula].Fills;
    s.Formulas[formula].Fills = Only(f.At);
    m_Calc.Refilled(sheet, formula, before);
    m_Changed.push_back({sheet, f.At});
  }
  for (const Spill &f : SpillsOf(sheet))
    m_Spills.emplace_back(sheet, f);
  // What says where it is.
  for (const XLSX::Row &row : s.Rows)
    for (const Cell &cell : row.Cells)
      if (cell.Formula) {
        const XLSX::Formula &f = s.Formulas[cell.Formula];
        const std::string &text = f.Text.empty() && f.Shared >= 0 ? s.Formulas[static_cast<size_t>(f.Shared)].Text : f.Text;
        if (text.find("ROW") != std::string::npos || text.find("COLUMN") != std::string::npos || text.find("CELL(") != std::string::npos)
          m_Changed.push_back({sheet, {row.Index, cell.Column}});
      }

  if (!rows) {
    const ColumnSaid like = move.At > 0 ? columns[move.At - 1] : ColumnSaid{s.DefaultWidth, false, false, -1};
    if (move.IsDrop()) {
      columns.erase(columns.begin() + move.At, columns.begin() + end);
      columns.resize(LastColumn + 1, ColumnSaid{s.DefaultWidth, false, false, -1});
    } else {
      ColumnSaid made = like;
      made.Hidden = false;
      columns.insert(columns.begin() + move.At, move.Count, made);
      columns.resize(LastColumn + 1);
      for (uint32_t c = move.At; c < end; ++c)
        Was(sheet).Columns.try_emplace(c, std::nullopt);
    }
    StoreColumns(sheet, columns);
  }
  if (!move.IsDrop()) {
    // Looking like what's before them; under a table's headings, like its rows.
    std::optional<uint32_t> model = move.At > 0 ? std::optional(move.At - 1) : std::nullopt;
    for (const Table &t : s.Tables)
      if (rows && model && t.Header && *model == t.Where.Row0)
        model = end;
    if (model && rows) {
      if (const XLSX::Row *from = s.RowAt(*model)) {
        RowSaid said{true, from->Fixed ? from->Height : s.DefaultHeight, !from->Fixed, from->Fixed, false, from->Look};
        std::vector<Cell> cells = from->Cells;
        const bool plain = from->Look < 0 && !from->Fixed && std::none_of(cells.begin(), cells.end(), [](const Cell &c) { return c.Look != 0; });
        for (uint32_t r = move.At; r < end && !plain; ++r) {
          SetRow(sheet, r, said);
          for (const Cell &c : cells) {
            Cell made;
            made.Column = c.Column;
            made.Look = c.Look;
            if (made.Look != UsualLook(sheet, {r, c.Column}))
              Put(sheet, {r, c.Column}, made);
          }
        }
      }
    } else if (model) {
      std::vector<std::pair<uint32_t, uint16_t>> looks;
      for (const XLSX::Row &row : s.Rows)
        for (const Cell &c : row.Cells)
          if (c.Column == *model)
            looks.emplace_back(row.Index, c.Look);
      for (const auto &[r, look] : looks)
        for (uint32_t c = move.At; c < end; ++c) {
          if (look == UsualLook(sheet, {r, c}))
            continue;
          Cell made;
          made.Column = static_cast<uint16_t>(c);
          made.Look = look;
          Put(sheet, {r, c}, made);
        }
    }
    // A table's columns that are all one formula go on through new rows.
    if (rows)
      for (const Table &t : s.Tables) {
        if (move.At <= t.Where.Row0 + t.Header || end > t.Where.Row1 + 1 - t.Totals)
          continue;
        for (uint32_t c = t.Where.Column0; c <= t.Where.Column1; ++c) {
          const Cell *above = s.CellAt({move.At - 1, c}), *below = s.CellAt({end, c});
          if (!above || !below || !above->Formula || !below->Formula || s.Formulas[above->Formula].Array)
            continue;
          const std::string text = m_Book.FormulaOf(s, *above);
          if (XLSX::Shift(text, int64_t(end) - move.At + 1, 0) != m_Book.FormulaOf(s, *below))
            continue;
          for (uint32_t r = move.At; r < end; ++r) {
            Entry e;
            e.At = {r, c};
            e.Cell.Column = static_cast<uint16_t>(c);
            e.Cell.Look = above->Look;
            e.Formula = XLSX::Shift(text, int64_t(r) - move.At + 1, 0);
            entries.push_back(std::move(e));
          }
        }
      }
  }
  if (!entries.empty() && !Enter(sheet, entries, error)) {
    Abort();
    return false;
  }
  m_Book.PlaceAll(m_Book.Sheets[sheet]);
  Settle();
  End();
  return true;
}

bool CellEdit::InsertLines(uint32_t sheet, bool rows, uint32_t at, uint32_t count, std::string &error) {
  const uint32_t most = rows ? LastRow : LastColumn;
  if (!count)
    return true;
  if (at > most || count > most - at) {
    error = "That goes past the end of the sheet";
    return false;
  }
  if (!CheckLines(sheet, rows, at, at, false, error))
    return false;
  const Sheet &s = m_Book.Sheets[sheet];
  for (const XLSX::Row &row : s.Rows)
    for (const Cell &cell : row.Cells)
      if ((cell.Kind != CellKind::Empty || cell.Formula) && (rows ? row.Index : cell.Column) > most - count) {
        error = std::string("There's no room: the sheet's last ") + (rows ? "rows aren't" : "columns aren't") + " empty";
        return false;
      }
  if (rows && count > MostRowsAtOnce) {
    error = "That's too many rows to put in at once";
    return false;
  }
  Move move;
  move.What = rows ? Move::Kind::AddRows : Move::Kind::AddColumns;
  move.Id = s.Id, move.Sheet = s.Name;
  move.At = at, move.Count = count;
  return ChangeLines(move, sheet, error);
}

bool CellEdit::DeleteLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, std::string &error) {
  if (!CheckLines(sheet, rows, first, last, true, error))
    return false;
  const Sheet &s = m_Book.Sheets[sheet];
  Move move;
  move.What = rows ? Move::Kind::DropRows : Move::Kind::DropColumns;
  move.Id = s.Id, move.Sheet = s.Name;
  move.At = first, move.Count = last - first + 1;
  return ChangeLines(move, sheet, error);
}

bool CellEdit::SizeLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, float size, std::string &error) {
  if (!CheckLines(sheet, rows, first, last, false, error))
    return false;
  if (!(size >= 0)) {
    error = "That isn't a size";
    return false;
  }
  if (rows && size > 0 && last - first >= MostRowsAtOnce) {
    error = "That's too many rows to change at once";
    return false;
  }
  Begin(sheet, rows ? CellRange{first, 0, last, LastColumn} : CellRange{0, first, LastRow, last});
  Sheet &s = m_Book.Sheets[sheet];
  if (rows) {
    if (size > 0) {
      for (uint32_t r = first; r <= last; ++r) {
        RowSaid said = RowOf(sheet, r);
        said.There = said.Fixed = true;
        said.Measured = said.Hidden = false;
        said.Height = std::min(size, 409.0f);
        SetRow(sheet, r, said);
      }
    } else {
      std::set<uint32_t> fit;
      for (const XLSX::Row &row : s.Rows)
        if (row.Index >= first && row.Index <= last && !row.Hidden)
          fit.insert(row.Index);
      for (uint32_t r : fit) {
        RowSaid said = RowOf(sheet, r);
        said.Fixed = false, said.Measured = true;
        SetRow(sheet, r, said);
      }
      Refit(sheet, fit);
    }
  } else {
    std::map<uint32_t, ColumnSaid> now;
    const std::vector<ColumnSaid> was = ColumnsOf(sheet);
    std::map<uint32_t, double> widest;
    std::set<uint32_t> wrapped;
    size_t looked = 0;
    for (const XLSX::Row &row : s.Rows)
      for (const Cell &cell : row.Cells) {
        if (cell.Column < first || cell.Column > last || cell.Kind == CellKind::Empty)
          continue;
        if (m_Book.Looks[cell.Look].Wrap) {
          wrapped.insert(row.Index);
          continue; // As wide as someone wants it
        }
        if (size > 0 || row.Hidden || s.MergedAt({row.Index, cell.Column}) || ++looked > 200000)
          continue;
        widest[cell.Column] = std::max(widest[cell.Column], m_Document.WidthFor(sheet, cell));
      }
    for (uint32_t c = first; c <= last; ++c) {
      ColumnSaid said = was[c];
      if (size > 0)
        said.Width = std::max(0.75f, std::round(std::min(size, 1300.0f) / 0.75f) * 0.75f), said.Fixed = true, said.Hidden = false;
      else if (const auto w = widest.find(c); w != widest.end() && !said.Hidden)
        said.Width = static_cast<float>(std::ceil(std::min(w->second, 1300.0) / 0.75) * 0.75), said.Fixed = false;
      else
        continue;
      now[c] = said;
    }
    SetColumns(sheet, now);
    if (wrapped.size() <= 5000)
      Refit(sheet, wrapped);
  }
  Settle();
  End();
  return true;
}

bool CellEdit::ShowLines(uint32_t sheet, bool rows, uint32_t first, uint32_t last, bool shown, std::string &error) {
  if (!CheckLines(sheet, rows, first, last, false, error))
    return false;
  Sheet &s = m_Book.Sheets[sheet];
  if (rows && !shown && last - first >= MostRowsAtOnce) {
    error = "That's too many rows to hide at once";
    return false;
  }
  Begin(sheet, rows ? CellRange{first, 0, last, LastColumn} : CellRange{0, first, LastRow, last});
  if (rows) {
    std::vector<uint32_t> all;
    if (shown) {
      for (const XLSX::Row &row : s.Rows)
        if (row.Index >= first && row.Index <= last && row.Hidden)
          all.push_back(row.Index);
    } else {
      for (uint32_t r = first; r <= last; ++r)
        all.push_back(r);
    }
    for (uint32_t r : all) {
      RowSaid said = RowOf(sheet, r);
      if (!said.There)
        said = {true, s.DefaultHeight, true, false, false, -1};
      said.Hidden = !shown;
      if (shown && said.Height <= 0)
        said.Height = 15, said.Fixed = true, said.Measured = false;
      SetRow(sheet, r, said);
    }
  } else {
    const std::vector<ColumnSaid> was = ColumnsOf(sheet);
    std::map<uint32_t, ColumnSaid> now;
    for (uint32_t c = first; c <= last; ++c) {
      ColumnSaid said = was[c];
      said.Hidden = !shown;
      if (said.Width <= 0)
        said.Width = s.DefaultWidth > 0 ? s.DefaultWidth : 48;
      now[c] = said;
    }
    SetColumns(sheet, now);
  }
  Settle(); // (SUBTOTAL leaves hidden rows out.)
  End();
  return true;
}

// ---------------------------------------------------------------------------
// Sheets

bool CellEdit::CheckSheets(uint32_t sheet, std::string &error) {
  if (m_Book.KeepsSheets) {
    error = "This workbook is protected: its sheets can't be added, moved or changed";
    return false;
  }
  if (sheet >= m_Book.Sheets.size()) {
    error = "There's no such sheet";
    return false;
  }
  return true;
}

std::string CellEdit::FreeName(const std::string &stem, bool numbered) const {
  auto taken = [&](const std::string &name) {
    return std::any_of(m_Book.Sheets.begin(), m_Book.Sheets.end(), [&](const Sheet &s) { return XLSX::Folded(s.Name) == XLSX::Folded(name); });
  };
  for (int n = numbered ? 1 : 2;; ++n) {
    const std::string end = numbered ? std::to_string(n) : " (" + std::to_string(n) + ")";
    // At most 31 letters, not cut in the middle of one.
    std::string start = stem;
    while (!start.empty() && size_t(g_utf8_strlen(start.c_str(), -1)) + end.size() > 31) {
      while ((start.back() & 0xC0) == 0x80)
        start.pop_back();
      start.pop_back();
    }
    if (!taken(start + end))
      return start + end;
  }
}

std::string CellEdit::FreePart(const std::string &stem) const {
  auto taken = [&](const std::string &part) {
    if (m_Book.Package.Files().Has(part) || m_Book.Package.Added().count(part))
      return true;
    auto has = [&](const Sheet &s) { return s.SavedAs == part; };
    for (const Step &step : m_Steps)
      if (step.Moved && step.Moved->Held && has(*step.Moved->Held))
        return true;
    return std::any_of(m_Book.Sheets.begin(), m_Book.Sheets.end(), has);
  };
  const std::string main = m_Book.Package.MainPart();
  const size_t slash = main.rfind('/');
  const std::string folder = slash == std::string::npos ? "" : main.substr(0, slash + 1);
  for (int n = 1;; ++n)
    if (const std::string part = folder + stem + std::to_string(n) + ".xml"; !taken(part))
      return part;
}

// Pivot tables know their sheet by its place.
static void Replace(std::vector<XLSX::Pivot> &pivots, uint32_t &active, const std::function<std::optional<uint32_t>(uint32_t)> &to) {
  std::erase_if(pivots, [&](XLSX::Pivot &p) {
    const auto now = to(p.Sheet);
    if (now)
      p.Sheet = *now;
    return !now;
  });
  active = to(active).value_or(active);
}

bool CellEdit::AddSheet(uint32_t at, std::string &error) {
  if (!CheckSheets(0, error))
    return false;
  at = std::min<uint32_t>(at, static_cast<uint32_t>(m_Book.Sheets.size()));
  Sheet made;
  made.Name = FreeName("Sheet", true);
  made.Id = m_Book.NextId++;
  made.Part = FreePart("worksheets/sheet");
  m_Book.Package.Add(made.Part, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                                "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><dimension ref=\"A1\"/><sheetViews><sheetView workbookViewId=\"0\"/>"
                                "</sheetViews><sheetFormatPr defaultRowHeight=\"15\"/><sheetData/><pageMargins left=\"0.7\" right=\"0.7\" top=\"0.75\" bottom=\"0.75\" "
                                "header=\"0.3\" footer=\"0.3\"/></worksheet>");
  Begin(at, Only({0, 0}));
  Shape &shape = Moving();
  shape.What = Shape::Kind::Add;
  shape.Sheet = at;
  shape.Held = std::make_unique<Sheet>(std::move(made));
  Restructure(shape, true);
  Replace(m_Book.Pivots, m_Book.Active, [&](uint32_t s) { return std::optional(s >= at ? s + 1 : s); });
  m_Document.ReadSheet(m_Book.Sheets[at]);
  m_Step.Back = DocumentCore::GridChange{at ? at - 1 : 0, m_Book.Sheets[at ? at - 1 : 1].Selected};
  Settle();
  End();
  return true;
}

bool CellEdit::CopySheet(uint32_t sheet, std::string &error) {
  if (!CheckSheets(sheet, error))
    return false;
  if (m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "Only sheets with cells can be copied";
    return false;
  }
  const uint32_t at = sheet + 1;
  Sheet made = m_Book.Sheets[sheet];
  Move move;
  move.What = Move::Kind::CopySheet;
  move.Id = made.Id, move.Sheet = made.Name;
  made.Id = move.ToId = m_Book.NextId++;
  // "Budget (2)" copied again is "Budget (3)".
  std::string stem = made.Name;
  if (const size_t open = stem.rfind(" ("); open != std::string::npos && open > 0 && stem.back() == ')' &&
                                           stem.find_first_not_of("0123456789", open + 2) == stem.size() - 1)
    stem.erase(open);
  made.Name = move.Name = FreeName(stem, false);
  made.SavedAs = FreePart("worksheets/sheet");
  made.Hidden = false;
  // Its tables are others, with names of their own.
  std::vector<std::pair<std::string, std::string>> tables;
  long id = 0;
  std::set<std::string> names;
  auto look = [&](const Sheet &s) {
    for (const Table &t : s.Tables)
      id = std::max(id, t.Id), names.insert(XLSX::Folded(t.Name));
  };
  for (const Sheet &s : m_Book.Sheets)
    look(s);
  for (const Step &step : m_Steps)
    if (step.Moved && step.Moved->Held)
      look(*step.Moved->Held);
  for (const auto &[name, value] : m_Book.FoldedNames)
    names.insert(name);
  for (Table &t : made.Tables) {
    std::string start = t.Name;
    while (start.size() > 1 && std::isdigit(static_cast<unsigned char>(start.back())))
      start.pop_back();
    std::string name;
    for (int n = 2; names.count(XLSX::Folded(name = start + std::to_string(n))); ++n) {
    }
    names.insert(XLSX::Folded(name));
    tables.emplace_back(t.Name, name);
    t.Name = name;
    t.Id = ++id;
  }
  m_Original[made.Id] = OriginalOf(sheet);
  for (auto &[name, value] : made.Names) {
    Move named = move;
    named.What = Move::Kind::Rename;
    value = FormulaAfter(named, value, NoSheet);
  }

  Begin(at, made.Selected);
  Shape &shape = Moving();
  shape.What = Shape::Kind::Add;
  shape.Sheet = at;
  shape.Held = std::make_unique<Sheet>(std::move(made));
  Restructure(shape, true);
  const size_t pivots = m_Book.Pivots.size();
  Replace(m_Book.Pivots, m_Book.Active, [&](uint32_t s) { return std::optional(s >= at ? s + 1 : s); });
  for (size_t i = 0; i < pivots; ++i)
    if (m_Book.Pivots[i].Sheet == sheet) {
      XLSX::Pivot p = m_Book.Pivots[i];
      p.Sheet = at;
      m_Book.Pivots.push_back(std::move(p));
    }
  shape.Moves.push_back(move);
  m_Log.push_back(move);
  Sheet &s = m_Book.Sheets[at];
  if (!tables.empty()) {
    std::vector<std::pair<CellRef, Cell>> renamed;
    for (const XLSX::Row &row : s.Rows)
      for (const Cell &cell : row.Cells) {
        if (!cell.Formula)
          continue;
        const std::string text = m_Book.FormulaOf(s, cell);
        std::string now = text;
        for (const auto &[from, to] : tables)
          now = TableRenamed(now, from, to);
        if (now == text)
          continue;
        XLSX::Formula f = s.Formulas[cell.Formula];
        f.Text = std::move(now);
        f.Shared = f.Group = -1;
        Cell is = cell;
        is.Formula = static_cast<uint32_t>(s.Formulas.size());
        s.Formulas.push_back(std::move(f));
        renamed.emplace_back(CellRef{row.Index, cell.Column}, is);
      }
    for (const auto &[where, cell] : renamed) {
      Put(at, where, cell);
      m_Changed.push_back({at, where});
    }
  }
  m_Book.PlaceAll(s);
  m_Step.Back = DocumentCore::GridChange{sheet, m_Book.Sheets[sheet].Selected};
  Settle();
  End();
  return true;
}

bool CellEdit::DeleteSheet(uint32_t sheet, std::string &error) {
  if (!CheckSheets(sheet, error))
    return false;
  std::vector<Sheet> &sheets = m_Book.Sheets;
  const Sheet &s = sheets[sheet];
  if (std::none_of(sheets.begin(), sheets.end(), [&](const Sheet &o) { return !o.Hidden && &o != &s; })) {
    error = "A workbook needs at least one sheet that shows";
    return false;
  }
  if (s.SavedAs.empty()) {
    const Sliced sliced = WhatIsSliced();
    bool uses = sliced.Sheets.count(s.Id) > 0;
    for (const auto &[table, column] : sliced.Columns)
      for (const Table &t : s.Tables)
        uses |= t.Id == table;
    if (!s.Part.empty())
      for (const auto &[id, rel] : m_Book.Package.RelationshipsOf(s.Part))
        uses |= rel.Type == "slicer" || rel.Type == "timeline";
    if (uses) {
      error = "This sheet has slicers, or what they filter, so it can't be deleted yet: it can be hidden instead";
      return false;
    }
  }
  Move move;
  move.What = Move::Kind::DropSheet;
  move.Id = s.Id, move.Sheet = s.Name;
  move.Before = sheet > 0 ? sheets[sheet - 1].Name : "";
  move.After = sheet + 1 < sheets.size() ? sheets[sheet + 1].Name : "";
  std::vector<Move> tables;
  for (const Table &t : s.Tables) {
    Move gone;
    gone.What = Move::Kind::Headings;
    gone.Name = t.Name;
    tables.push_back(std::move(gone));
  }
  // The one that's seen instead.
  uint32_t next = sheet;
  for (uint32_t i = sheet + 1; i < sheets.size() && next == sheet; ++i)
    if (!sheets[i].Hidden)
      next = i - 1;
  if (sheet + 1 >= sheets.size() || sheets[next + 1].Hidden)
    for (uint32_t i = sheet; i-- > 0;)
      if (!sheets[i].Hidden) {
        next = i;
        break;
      }
  Begin(next, {});
  m_Step.Back = DocumentCore::GridChange{sheet, s.Selected};
  Shape &shape = Moving();
  shape.What = Shape::Kind::Remove;
  shape.Sheet = sheet;
  Restructure(shape, true);
  Replace(m_Book.Pivots, m_Book.Active, [&](uint32_t p) { return p == sheet ? std::nullopt : std::optional(p > sheet ? p - 1 : p); });
  if (shape.ActiveBefore == sheet)
    m_Book.Active = next;
  m_Step.Where.Range = sheets[next].Selected;
  Follow(move);
  for (const Move &gone : tables)
    Follow(gone);
  Settle();
  End();
  return true;
}

bool CellEdit::RenameSheet(uint32_t sheet, const std::string &name, std::string &error) {
  if (!CheckSheets(sheet, error))
    return false;
  if (error = SheetNameFault(name); !error.empty())
    return false;
  Sheet &s = m_Book.Sheets[sheet];
  if (s.Name == name)
    return true;
  for (const Sheet &o : m_Book.Sheets)
    if (&o != &s && XLSX::Folded(o.Name) == XLSX::Folded(name)) {
      error = "There's a sheet called " + o.Name + " already";
      return false;
    }
  Move move;
  move.What = Move::Kind::Rename;
  move.Id = s.Id, move.Sheet = s.Name, move.Name = name;
  Begin(sheet, s.Selected);
  Keep(sheet);
  s.Name = name;
  Follow(move);
  Settle();
  End();
  return true;
}

bool CellEdit::MoveSheet(uint32_t sheet, uint32_t to, std::string &error) {
  if (!CheckSheets(sheet, error))
    return false;
  to = std::min<uint32_t>(to, static_cast<uint32_t>(m_Book.Sheets.size()) - 1);
  if (to == sheet)
    return true;
  Begin(to, m_Book.Sheets[sheet].Selected);
  m_Step.Back = DocumentCore::GridChange{sheet, m_Book.Sheets[sheet].Selected};
  Shape &shape = Moving();
  shape.What = Shape::Kind::Reorder;
  shape.Sheet = sheet;
  shape.To = to;
  Restructure(shape, true);
  Replace(m_Book.Pivots, m_Book.Active, [&](uint32_t s) -> std::optional<uint32_t> {
    if (s == sheet)
      return to;
    return s > sheet && s <= to ? s - 1 : s < sheet && s >= to ? s + 1 : s;
  });
  Settle();
  End();
  return true;
}

bool CellEdit::ChangeState(uint32_t sheet, const std::function<void(Sheet &)> &change) {
  Begin(sheet, m_Book.Sheets[sheet].Selected);
  Keep(sheet);
  change(m_Book.Sheets[sheet]);
  Settle();
  End();
  return true;
}

bool CellEdit::ShowSheet(uint32_t sheet, bool shown, std::string &error) {
  if (!CheckSheets(sheet, error))
    return false;
  std::vector<Sheet> &sheets = m_Book.Sheets;
  if (sheets[sheet].Hidden == !shown)
    return true;
  if (!shown && std::count_if(sheets.begin(), sheets.end(), [](const Sheet &s) { return !s.Hidden; }) < 2) {
    error = "A workbook needs at least one sheet that shows";
    return false;
  }
  uint32_t next = sheet;
  if (!shown) {
    for (uint32_t i = sheet + 1; i < sheets.size() && next == sheet; ++i)
      if (!sheets[i].Hidden)
        next = i;
    for (uint32_t i = sheet; i-- > 0 && next == sheet;)
      if (!sheets[i].Hidden)
        next = i;
  }
  Begin(next, sheets[next].Selected);
  m_Step.Back = DocumentCore::GridChange{sheet, sheets[sheet].Selected};
  if (shown) {
    uint32_t back = sheet;
    for (uint32_t i = 0; i < sheets.size() && back == sheet; ++i)
      if (!sheets[i].Hidden)
        back = i;
    m_Step.Back = DocumentCore::GridChange{back, sheets[back].Selected};
  }
  Keep(sheet);
  sheets[sheet].Hidden = !shown;
  if (!shown && m_Book.Active == sheet)
    m_Book.Active = next;
  Settle();
  End();
  return true;
}

bool CellEdit::ColourSheet(uint32_t sheet, int32_t colour, std::string &error) {
  if (!CheckSheets(sheet, error))
    return false;
  if (m_Book.Sheets[sheet].TabColour == colour)
    return true;
  if (m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet is a macro module, whose tab can't have a colour";
    return false;
  }
  return ChangeState(sheet, [&](Sheet &s) { s.TabColour = colour; });
}

} // namespace XLSXEdit
