#include "XLSXEdit/CellEdit.h"

#include "XLSXEdit/Parts.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace XLSXEdit {

using XLSX::Cell;
using XLSX::CellKind;
using XLSX::Look;
using XLSX::Node;
using XLSX::NumberFormat;
using XLSX::Sheet;
using XLSX::Table;
using XLSX::Value;

static constexpr uint64_t MostCells = 1000000; // Changed at once

CellRange Only(CellRef at) { return {at.Row, at.Column, at.Row, at.Column}; }
bool IsOne(const CellRange &r) { return r.Row0 == r.Row1 && r.Column0 == r.Column1; }

CellEdit::CellEdit(XLSX::XLSXDocument &document) : m_Document(document), m_Book(document.Book()), m_Calc(document.Calc()) {
  // What the file had no values for is written with them.
  for (const Place &p : document.Filled()) {
    const Sheet &s = m_Book.Sheets[p.Sheet];
    const Cell *cell = s.CellAt(p.At);
    Kept kept;
    if (cell && cell->Formula) {
      kept.Cell = *cell;
      kept.Cell->Kind = CellKind::Empty;
      kept.Cell->Number = 0, kept.Cell->Text = 0;
      if (s.Formulas[cell->Formula].Spills)
        kept.Fills = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}; // Wherever it was, it's written
    }
    Was(p.Sheet).Cells.try_emplace(KeyOf(p.At), kept);
  }
  for (const Sheet &s : m_Book.Sheets)
    m_SheetsWere.emplace_back(s.Id, s.Name, s.Hidden, s.TabColour), m_PanesWere[s.Id] = {s.FrozenRows, s.FrozenColumns, s.SplitX, s.SplitY};
  // Charts and what else is over the cells are read from the file's parts.
  m_Book.DrawingOf = [this](const Sheet &s, const std::string &part) -> std::unique_ptr<XLSX::DrawingNow> {
    return DrawingAfter(part.empty() ? std::nullopt : m_Book.Package.Read(part), Follower(m_Log, s.Id), !s.SavedAs.empty());
  };
  m_Book.ChartOf = [this](const Sheet &s, const std::string &part) -> std::optional<std::string> {
    const auto bytes = m_Log.empty() ? std::nullopt : m_Book.Package.Read(part);
    return bytes ? ChartAfter(*bytes, Follower(m_Log, s.Id), part) : std::nullopt;
  };
}

CellEdit::~CellEdit() {
  m_Book.DrawingOf = nullptr;
  m_Book.ChartOf = nullptr;
}

CellEdit::Original &CellEdit::Was(uint32_t sheet) { return m_Original[m_Book.Sheets[sheet].Id]; }

const CellEdit::Original &CellEdit::OriginalOf(uint32_t sheet) const {
  static const Original none;
  const auto it = m_Original.find(m_Book.Sheets[sheet].Id);
  return it == m_Original.end() ? none : it->second;
}

std::optional<int32_t> CellEdit::TabColourOf(uint32_t sheet) const {
  // (A copy starts with what the one it's of has in the file.)
  const Sheet &s = m_Book.Sheets[sheet];
  const uint32_t first = SourceOf(m_Log, s.Id);
  for (const auto &[id, name, hidden, colour] : m_SheetsWere)
    if (id == first)
      return colour == s.TabColour ? std::nullopt : std::optional(s.TabColour);
  return s.TabColour < 0 ? std::nullopt : std::optional(s.TabColour);
}

bool CellEdit::PanesChanged(uint32_t sheet) const {
  const Sheet &s = m_Book.Sheets[sheet];
  const auto was = m_PanesWere.find(SourceOf(m_Log, s.Id));
  return std::tuple(s.FrozenRows, s.FrozenColumns, s.SplitX, s.SplitY) !=
         (was == m_PanesWere.end() ? std::tuple(0u, 0u, 0.0f, 0.0f) : was->second);
}

bool CellEdit::SheetsChanged() const {
  if (m_SheetsWere.size() != m_Book.Sheets.size())
    return true;
  for (size_t i = 0; i < m_SheetsWere.size(); ++i)
    if (const Sheet &s = m_Book.Sheets[i]; m_SheetsWere[i] != std::tuple(s.Id, s.Name, s.Hidden, s.TabColour))
      return true;
  return false;
}

// ---------------------------------------------------------------------------
// The step being made

void CellEdit::Note(uint32_t sheet, CellRef at, const std::optional<Cell> &before) {
  const uint64_t key = uint64_t(sheet) << 34 | KeyOf(at);
  if (!m_Noted.try_emplace(key, m_Step.Cells.size()).second)
    return;
  m_Step.Cells.push_back({sheet, at, before, {}});
  Kept kept{before, {}};
  if (before && before->Formula)
    kept.Fills = m_Book.Sheets[sheet].Formulas[before->Formula].Fills;
  Was(sheet).Cells.try_emplace(KeyOf(at), std::move(kept));
}

void CellEdit::Put(uint32_t sheet, CellRef at, const std::optional<Cell> &now) {
  Sheet &s = m_Book.Sheets[sheet];
  const Cell *was = s.CellAt(at);
  Note(sheet, at, was ? std::optional<Cell>(*was) : std::nullopt);
  s.Put(at, now);
  if (now && (now->Kind != CellKind::Empty || now->Formula)) {
    s.UsedRows = std::max(s.UsedRows, at.Row + 1);
    s.UsedColumns = std::max(s.UsedColumns, at.Column + 1);
  }
}

uint16_t CellEdit::UsualLook(uint32_t sheet, CellRef at) const {
  const Sheet &s = m_Book.Sheets[sheet];
  return static_cast<uint16_t>(&m_Book.LookAt(s, at, s.RowAt(at.Row), nullptr) - m_Book.Looks.data());
}

CellEdit::RowSaid CellEdit::RowOf(uint32_t sheet, uint32_t row) const {
  const XLSX::Row *r = m_Book.Sheets[sheet].RowAt(row);
  return r ? RowSaid{true, r->Height, r->Measured, r->Fixed, r->Hidden, r->Look} : RowSaid();
}

void CellEdit::StoreRow(uint32_t sheet, uint32_t index, const RowSaid &said) {
  Sheet &s = m_Book.Sheets[sheet];
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), index, [](const XLSX::Row &r, uint32_t i) { return r.Index < i; });
  const bool there = row != s.Rows.end() && row->Index == index;
  if (!said.There) {
    if (there && row->Cells.empty())
      s.Rows.erase(row);
    return;
  }
  if (!there) {
    XLSX::Row made;
    made.Index = index;
    row = s.Rows.insert(row, std::move(made));
  }
  row->Height = said.Height, row->Measured = said.Measured, row->Fixed = said.Fixed, row->Hidden = said.Hidden, row->Look = said.Look;
}

void CellEdit::SetRow(uint32_t sheet, uint32_t row, const RowSaid &said) {
  const RowSaid before = RowOf(sheet, row);
  if (before == said)
    return;
  Was(sheet).Rows.try_emplace(row, before);
  m_Step.Rows.push_back({sheet, row, before, said});
  StoreRow(sheet, row, said);
}

std::vector<CellEdit::ColumnSaid> CellEdit::ColumnsOf(uint32_t sheet) const {
  const Sheet &s = m_Book.Sheets[sheet];
  std::vector<ColumnSaid> out(s.Along.GetCount());
  for (uint32_t c = 0; c < out.size(); ++c)
    out[c].Width = s.Along.SizeOf(c);
  auto each = [&](uint32_t first, uint32_t last, auto &&set) {
    for (uint32_t c = first; c <= last && c < out.size(); ++c)
      set(out[c]);
  };
  for (const auto &[first, last] : s.FixedColumns)
    each(first, last, [](ColumnSaid &c) { c.Fixed = true; });
  for (const XLSX::HiddenColumns &h : s.Unseen)
    each(h.First, h.Last, [&](ColumnSaid &c) { c.Hidden = true, c.Width = h.Width; });
  for (const XLSX::ColumnLook &l : s.Columns)
    each(l.First, l.Last, [&](ColumnSaid &c) { c.Look = l.Look; });
  return out;
}

void CellEdit::StoreColumns(uint32_t sheet, const std::vector<ColumnSaid> &all) {
  Sheet &s = m_Book.Sheets[sheet];
  s.FixedColumns.clear();
  s.Unseen.clear();
  s.Columns.clear();
  auto size = [&](uint32_t c) { return all[c].Hidden ? 0 : all[c].Width; };
  s.Along = DocumentCore::GridAxis(static_cast<uint32_t>(all.size()), size(0));
  for (uint32_t c = 0; c < all.size(); ++c) {
    const ColumnSaid &one = all[c];
    s.Along.SizeFrom(c, size(c));
    if (one.Fixed) {
      if (!s.FixedColumns.empty() && s.FixedColumns.back().second + 1 == c)
        s.FixedColumns.back().second = c;
      else
        s.FixedColumns.emplace_back(c, c);
    }
    if (one.Hidden) {
      if (!s.Unseen.empty() && s.Unseen.back().Last + 1 == c && s.Unseen.back().Width == one.Width)
        s.Unseen.back().Last = c;
      else
        s.Unseen.push_back({c, c, one.Width});
    }
    if (one.Look >= 0) {
      if (!s.Columns.empty() && s.Columns.back().Last + 1 == c && s.Columns.back().Look == one.Look)
        s.Columns.back().Last = c;
      else
        s.Columns.push_back({c, c, one.Look});
    }
  }
}

void CellEdit::SetColumns(uint32_t sheet, const std::map<uint32_t, ColumnSaid> &said) {
  std::vector<ColumnSaid> all = ColumnsOf(sheet);
  bool any = false;
  for (const auto &[column, now] : said) {
    if (all[column] == now)
      continue;
    any = true;
    Was(sheet).Columns.try_emplace(column, all[column]);
    m_Step.Columns.push_back({sheet, column, all[column], now});
    all[column] = now;
  }
  if (any)
    StoreColumns(sheet, all);
}

// A step's changes put in, or taken back.
void CellEdit::Go(const Step &step, bool forward) {
  Shape *moved = step.Moved.get();
  if (moved && forward)
    Reshape(*moved, true);
  for (const Step::Refill &f : step.Fills)
    if (forward) // (One can be filled twice in a step.)
      m_Book.Sheets[f.Sheet].Formulas[f.Formula].Fills = f.After;
  if (!forward)
    for (auto it = step.Fills.rbegin(); it != step.Fills.rend(); ++it)
      m_Book.Sheets[it->Sheet].Formulas[it->Formula].Fills = it->Before;
  std::vector<Place> formulas;
  for (const Step::Change &c : step.Cells) {
    m_Book.Sheets[c.Sheet].Put(c.At, forward ? c.After : c.Before);
    if ((c.Before ? c.Before->Formula : 0) != (c.After ? c.After->Formula : 0))
      formulas.push_back({c.Sheet, c.At});
  }
  for (const Step::Refill &f : step.Fills)
    formulas.push_back({f.Sheet, m_Book.Sheets[f.Sheet].Formulas[f.Formula].At});
  std::set<uint32_t> placed;
  // (A row can be changed twice in a step.)
  if (forward)
    for (const Step::RowChange &r : step.Rows)
      StoreRow(r.Sheet, r.Row, r.After), placed.insert(r.Sheet);
  else
    for (auto r = step.Rows.rbegin(); r != step.Rows.rend(); ++r)
      StoreRow(r->Sheet, r->Row, r->Before), placed.insert(r->Sheet);
  std::map<uint32_t, std::vector<ColumnSaid>> columns;
  auto column = [&](const Step::ColumnChange &c, const ColumnSaid &said) {
    const auto [it, isNew] = columns.try_emplace(c.Sheet);
    if (isNew)
      it->second = ColumnsOf(c.Sheet);
    it->second[c.Column] = said;
  };
  if (forward)
    for (const Step::ColumnChange &c : step.Columns)
      column(c, c.After);
  else
    for (auto c = step.Columns.rbegin(); c != step.Columns.rend(); ++c)
      column(*c, c->Before);
  for (const auto &[sheet, all] : columns)
    StoreColumns(sheet, all), placed.insert(sheet);
  if (moved) {
    // Whatever else the sheets are, as they were kept.
    for (const State &state : forward ? moved->After : moved->Before) {
      Sheet &s = m_Book.Sheets[state.Sheet];
      std::vector<XLSX::Row> rows = std::move(s.Rows);
      std::vector<XLSX::Formula> kept = std::move(s.Formulas);
      s = state.What;
      s.Rows = std::move(rows);
      s.Formulas = std::move(kept);
      placed.erase(state.Sheet);
    }
  }
  for (const Step::Heading &h : step.Headings)
    m_Book.Sheets[h.Sheet].Tables[h.Table].Columns[h.Column] = forward ? h.After : h.Before;
  for (uint32_t s : placed)
    m_Book.PlaceAll(m_Book.Sheets[s]);
  if (moved && !forward)
    Reshape(*moved, false);
  if (moved && moved->What == Shape::Kind::Lines)
    Resite(moved->Sheet);
  if (moved && !moved->Quiet)
    m_Calc.Forget();
  else if (!moved)
    for (const Place &p : formulas)
      m_Calc.FormulaChanged(p);
  m_Document.CellsChanged();
}

// What the cells changed came to, and what goes with them.
void CellEdit::Finish(Step &step) {
  for (Step::Change &c : step.Cells)
    if (const Cell *now = m_Book.Sheets[c.Sheet].CellAt(c.At))
      c.After = *now;
  // (Those that come to the same as before weren't changed.)
  std::erase_if(step.Cells, [](const Step::Change &c) {
    return c.Before.has_value() == c.After.has_value() &&
           (!c.Before || (c.Before->Kind == c.After->Kind && c.Before->Number == c.After->Number && c.Before->Text == c.After->Text &&
                          c.Before->Formula == c.After->Formula && c.Before->Look == c.After->Look));
  });
  // (What was moved had room already.)
  const bool widens = step.Cells.size() <= 5000 && !step.Moved;
  std::set<std::pair<uint32_t, uint32_t>> tall; // Rows whose text goes onto more lines, or did
  std::set<std::pair<uint32_t, uint32_t>> rows;
  std::map<std::pair<uint32_t, uint32_t>, double> wide;
  for (const Step::Change &c : step.Cells) {
    const Sheet &s = m_Book.Sheets[c.Sheet];
    rows.insert({c.Sheet, c.At.Row});
    if ((c.After && m_Book.Looks[c.After->Look].Wrap) || (c.Before && m_Book.Looks[c.Before->Look].Wrap))
      tall.insert({c.Sheet, c.At.Row});
    if (c.After && (!c.Before || c.After->Look != c.Before->Look)) {
      const XLSX::Font &a = m_Book.Looks[c.After->Look].Text, &b = m_Book.Looks[c.Before ? c.Before->Look : 0].Text;
      if (a.Size != b.Size || a.Family != b.Family)
        tall.insert({c.Sheet, c.At.Row});
    }
    // A column as wide as its numbers, unless someone chose how wide.
    if (!widens || !c.After || c.After->Kind != CellKind::Number || s.MergedAt(c.At))
      continue;
    const Look &look = m_Book.Looks[c.After->Look];
    if (m_Book.Formats[look.Format].Code() == "General" || look.Shrink || look.Turn != 0 || s.Along.SizeOf(c.At.Column) <= 0 ||
        std::any_of(s.FixedColumns.begin(), s.FixedColumns.end(), [&](const auto &f) { return c.At.Column >= f.first && c.At.Column <= f.second; }))
      continue;
    const double needed = std::min(m_Document.WidthFor(c.Sheet, *c.After), 400.0);
    if (needed > s.Along.SizeOf(c.At.Column))
      wide[{c.Sheet, c.At.Column}] = std::max(wide[{c.Sheet, c.At.Column}], needed);
  }
  std::map<uint32_t, std::map<uint32_t, ColumnSaid>> widths;
  for (const auto &[where, width] : wide) {
    ColumnSaid said = ColumnsOf(where.first)[where.second];
    said.Width = static_cast<float>(std::ceil(width / 0.75) * 0.75); // Whole pixels
    widths[where.first][where.second] = said;
  }
  for (const auto &[sheet, said] : widths)
    SetColumns(sheet, said);
  for (const auto &where : rows) {
    const RowSaid before = RowOf(where.first, where.second);
    if (!before.There || !m_Document.FitRow(where.first, where.second, tall.count(where) > 0))
      continue;
    const RowSaid after = RowOf(where.first, where.second);
    Was(where.first).Rows.try_emplace(where.second, before);
    step.Rows.push_back({where.first, where.second, before, after});
  }
  std::set<uint32_t> placed;
  for (const Step::RowChange &r : step.Rows)
    placed.insert(r.Sheet);
  for (const Step::ColumnChange &c : step.Columns)
    placed.insert(c.Sheet);
  for (uint32_t s : placed)
    m_Book.PlaceAll(m_Book.Sheets[s]);
}

// ---------------------------------------------------------------------------
// What can be changed

std::vector<CellEdit::Spill> CellEdit::SpillsOf(uint32_t sheet) const {
  std::vector<Spill> out;
  const Sheet &s = m_Book.Sheets[sheet];
  for (uint32_t i = 1; i < s.Formulas.size(); ++i) {
    const XLSX::Formula &f = s.Formulas[i];
    if (!f.Array)
      continue;
    if (const Cell *cell = s.CellAt(f.At); cell && cell->Formula == i)
      out.push_back({i, f.At, f.Fills, f.Spills});
  }
  return out;
}

bool CellEdit::Check(uint32_t sheet, const CellRange &range, const std::vector<Spill> &spills, bool clearing, std::string &error) {
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet has no cells";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  if (range.Row1 >= s.Down.GetCount() || range.Column1 >= s.Along.GetCount()) {
    error = "That goes past the end of the sheet";
    return false;
  }
  for (const XLSX::Pivot &p : m_Book.Pivots)
    if (p.Sheet == sheet && p.Where.Meets(range)) {
      error = "These cells are a pivot table's: they come from its data, and can't be changed themselves";
      return false;
    }
  for (const Spill &f : spills)
    if (!f.Free && !IsOne(f.Fills) && f.Fills.Meets(range) &&
        !(range.Contains({f.Fills.Row0, f.Fills.Column0}) && range.Contains({f.Fills.Row1, f.Fills.Column1}))) {
      error = "This cell is part of an array formula in " + DocumentCore::CellName({f.Fills.Row0, f.Fills.Column0}) + ":" +
              DocumentCore::CellName({f.Fills.Row1, f.Fills.Column1}) + ", which can only be changed as a whole";
      return false;
    }
  if (s.Protected) {
    bool locked = false;
    const uint64_t count = uint64_t(range.Row1 - range.Row0 + 1) * (range.Column1 - range.Column0 + 1);
    if (!clearing && count <= 10000) {
      for (uint32_t r = range.Row0; r <= range.Row1; ++r)
        for (uint32_t c = range.Column0; c <= range.Column1; ++c)
          locked |= m_Book.Looks[m_Book.LookIdAt(s, {r, c})].Locked;
    } else {
      locked = !clearing;
      for (const XLSX::Row &row : s.Rows)
        if (row.Index >= range.Row0 && row.Index <= range.Row1)
          for (const Cell &cell : row.Cells)
            locked |= range.Contains({row.Index, cell.Column}) && m_Book.Looks[cell.Look].Locked;
    }
    if (locked) {
      error = "This sheet is protected, and " + std::string(IsOne(range) ? "this cell is locked" : "some of these cells are locked");
      return false;
    }
  }
  return true;
}

bool CellEdit::CanChange(uint32_t sheet, CellRef at, std::string &error) {
  if (sheet < m_Book.Sheets.size())
    if (const CellRange *m = m_Book.Sheets[sheet].MergedAt(at))
      at = {m->Row0, m->Column0};
  return Check(sheet, Only(at), sheet < m_Book.Sheets.size() ? SpillsOf(sheet) : std::vector<Spill>(), false, error);
}

// ---------------------------------------------------------------------------
// What was typed

std::optional<uint32_t> CellEdit::FormatFor(uint32_t sheet, const std::string &formula, CellRef at) {
  std::string error;
  const auto program = XLSX::ReadFormula(formula, {m_Book, sheet, at}, error);
  if (!program)
    return {};
  // As Excel does: a date's or an amount's, when it's only added up or
  // looked up.
  std::function<std::optional<uint32_t>(const Node &, int)> of = [&](const Node &n, int depth) -> std::optional<uint32_t> {
    if (depth > 20)
      return {};
    switch (n.Type) {
    case Node::Kind::Ref: {
      const uint32_t on = n.Ref.Sheet >= 0 ? static_cast<uint32_t>(n.Ref.Sheet) : sheet;
      if (on >= m_Book.Sheets.size())
        return {};
      const CellRef first{n.Ref.Where.Row0, n.Ref.Where.Column0};
      const Sheet &s = m_Book.Sheets[on];
      // The first cell with anything in it, near its start.
      for (uint32_t r = first.Row; r <= std::min(n.Ref.Where.Row1, first.Row + 20); ++r)
        if (const Cell *cell = s.CellAt({r, first.Column}); cell && cell->Kind == CellKind::Number) {
          const Look &look = m_Book.Looks[cell->Look];
          return m_Book.Formats[look.Format].Code() == "General" ? std::nullopt : std::optional(look.FormatId);
        }
      return {};
    }
    case Node::Kind::Negative:
    case Node::Kind::Plus: return of(n.Args[0], depth + 1);
    case Node::Kind::Binary: {
      if (n.Op != '+' && n.Op != '-' && n.Op != '*' && n.Op != '/')
        return {};
      const auto a = of(n.Args[0], depth + 1), b = of(n.Args[1], depth + 1);
      const auto kind = [&](const std::optional<uint32_t> &f) {
        // (Whichever look has it knows what it is.)
        const auto look = std::find_if(m_Book.Looks.begin(), m_Book.Looks.end(), [&](const Look &l) { return f && l.FormatId == *f; });
        return look == m_Book.Looks.end() ? NumberFormat("General") : m_Book.Formats[look->Format];
      };
      const auto date = [&](const std::optional<uint32_t> &f) { return f && kind(f).IsDate(); };
      if (n.Op == '*' || n.Op == '/') {
        // An amount times or over a plain number, or a percent of it.
        const auto amount = [&](const std::optional<uint32_t> &f) { return f && !kind(f).IsDate() && !kind(f).IsPercent() && kind(f).Code() != "@"; };
        if (amount(a) && !amount(b) && !date(b))
          return a;
        return n.Op == '*' && amount(b) && !date(a) && !amount(a) ? b : std::nullopt;
      }
      if (n.Op == '-' && date(a) && date(b))
        return {}; // Days between
      return a ? a : b;
    }
    case Node::Kind::Call: {
      if (!n.What)
        return {};
      const std::string name = n.What->Name;
      if (name == "TODAY" || name == "DATE")
        return 14;
      if (name == "NOW")
        return 22;
      if (name == "TIME")
        return 18;
      if (name == "PMT" || name == "IPMT" || name == "PPMT" || name == "FV" || name == "PV" || name == "NPV")
        return 8;
      if (name == "IRR" || name == "RATE" || name == "XIRR")
        return 9;
      if (name == "SUM" || name == "AVERAGE" || name == "MIN" || name == "MAX" || name == "MEDIAN" || name == "SUMIF" || name == "SUMIFS") {
        const Node *from = &n.Args[0];
        if (name == "SUMIF" && n.Args.size() > 2)
          from = &n.Args[2];
        return of(*from, depth + 1);
      }
      if (name == "IF" && n.Args.size() > 1)
        return of(n.Args[1], depth + 1);
      if (name == "IFERROR" || name == "ROUND")
        return of(n.Args[0], depth + 1);
      return {};
    }
    default: return {};
    }
  };
  return of(program->Root, 0);
}

bool CellEdit::ReadEntry(uint32_t sheet, CellRef at, const std::string &typed, Entry &out, std::string &error) {
  const Sheet &s = m_Book.Sheets[sheet];
  out.At = at;
  out.Cell = Cell();
  out.Cell.Column = static_cast<uint16_t>(at.Column);
  out.Cell.Look = m_Book.LookIdAt(s, at);
  if (typed.empty())
    return true;
  const NumberFormat format = m_Book.Formats[m_Book.Looks[out.Cell.Look].Format];
  const bool textCell = format.Code() == "@", general = format.Code() == "General";
  const XLSX::Parsing how{m_Book, sheet, at, true};
  if (!textCell && XLSX::TypedFormula(typed, how)) {
    if (!XLSX::FormulaFromTyped(typed[0] == '=' ? typed.substr(1) : typed, how, out.Formula, error))
      return false;
    if (out.Formula.size() > 8192) {
      error = "This formula is too long";
      return false;
    }
    // One with more than one answer fills as many cells.
    bool spread = false;
    const auto v = m_Calc.Evaluate(out.Formula, sheet, at, at, true, &spread);
    out.Spills = v && (spread || v->Is(Value::Kind::Array));
    if (general)
      if (const auto id = FormatFor(sheet, out.Formula, at))
        out.Cell.Look = m_Book.LookLike(out.Cell.Look, id, false);
    return true;
  }
  XLSX::Typed is;
  if (textCell || typed[0] == '\'')
    is.Text = textCell ? typed : typed.substr(1);
  else
    is = XLSX::ReadTyped(typed, m_Book.From1904);
  out.Cell.Kind = is.Kind;
  switch (is.Kind) {
  case CellKind::Number: {
    out.Cell.Number = is.Number;
    if (format.IsPercent() && !is.Format && std::fabs(is.Number) >= 1)
      out.Cell.Number /= 100; // "5" in such a cell is 5%
    if (is.Format) {
      const NumberFormat asked(NumberFormat::BuiltIn(is.Format));
      if (general || asked.IsDate() != format.IsDate() || (asked.IsPercent() && !format.IsPercent()))
        out.Cell.Look = m_Book.LookLike(out.Cell.Look, is.Format, false);
    }
    break;
  }
  case CellKind::Bool: out.Cell.Number = is.Number; break;
  case CellKind::Text: {
    m_Book.InternShared();
    if (is.Text.size() > 32767 && g_utf8_strlen(is.Text.c_str(), -1) > 32767) {
      error = "This is more text than a cell can hold";
      return false;
    }
    out.Cell.Text = m_Book.TextId(is.Text);
    if (is.Text.find('\n') != std::string::npos)
      out.Cell.Look = m_Book.LookLike(out.Cell.Look, {}, true);
    break;
  }
  case CellKind::Error: out.Cell.Text = m_Book.TextId(is.Text); break;
  case CellKind::Empty: break;
  }
  return true;
}

// Tables' headings are their columns' names too: never the same twice, and
// never nothing.
bool CellEdit::SetHeadings(uint32_t sheet, std::vector<Entry> &entries, std::vector<Move> &renamed, std::string &error) {
  Sheet &s = m_Book.Sheets[sheet];
  for (uint32_t t = 0; t < s.Tables.size(); ++t) {
    Table &table = s.Tables[t];
    if (!table.Header)
      continue;
    Move names;
    names.What = Move::Kind::Headings;
    names.Name = table.Name;
    for (Entry &e : entries) {
      if (e.Keeps || e.At.Row != table.Where.Row0 || !table.Where.Contains(e.At))
        continue;
      const uint32_t column = e.At.Column - table.Where.Column0;
      if (column >= table.Columns.size())
        continue;
      if (!e.Formula.empty()) {
        error = "A table's heading can't be a formula";
        return false;
      }
      std::string name = e.Cell.Kind == CellKind::Empty ? "" : m_Book.ShownOf(s, e.Cell, m_Book.Looks[e.Cell.Look]).Text;
      const std::string before = table.Columns[column];
      if (name == before && e.Cell.Kind == CellKind::Text)
        continue;
      auto taken = [&](const std::string &n) {
        for (uint32_t i = 0; i < table.Columns.size(); ++i)
          if (i != column && XLSX::Folded(table.Columns[i]) == XLSX::Folded(n))
            return true;
        return false;
      };
      const std::string stem = name.empty() ? "Column" : name;
      if (name.empty())
        name = stem + std::to_string(column + 1);
      for (int n = 2; taken(name); ++n)
        name = stem + std::to_string(n);
      if (name != before) {
        // (Formulas name columns by their headings, and follow.)
        names.Named.emplace_back(before, name);
        m_Step.Headings.push_back({sheet, t, column, before, name});
        table.Columns[column] = name;
      }
      e.Cell.Kind = CellKind::Text;
      e.Cell.Number = 0;
      e.Cell.Text = m_Book.TextId(name);
    }
    if (!names.Named.empty())
      renamed.push_back(std::move(names));
  }
  return true;
}

// ---------------------------------------------------------------------------
// Changing

void CellEdit::Begin(uint32_t sheet, const CellRange &where) {
  m_Step = Step();
  m_Step.Where = {sheet, where};
  m_Noted.clear();
  m_Changed.clear();
  m_Formulas.clear();
  m_Spills.clear();
  m_Calc.Prepare(); // As it was, before anything's changed
  m_Calc.Changed = [this](uint32_t on, CellRef at, const std::optional<Cell> &before) { Note(on, at, before); };
  m_Calc.Refilled = [this](uint32_t on, uint32_t formula, const CellRange &before) {
    const XLSX::Formula &f = m_Book.Sheets[on].Formulas[formula];
    m_Step.Fills.push_back({on, formula, before, f.Fills});
    if (const Cell *cell = m_Book.Sheets[on].CellAt(f.At))
      Was(on).Cells.try_emplace(KeyOf(f.At), Kept{*cell, before});
  };
}

// An answer that spread over some cells is taken off them, to be worked out
// again.
void CellEdit::Unspill(uint32_t sheet, const Spill &f, const CellRange &over) {
  Sheet &s = m_Book.Sheets[sheet];
  for (uint32_t r = over.Row0; r <= over.Row1; ++r)
    for (uint32_t c = over.Column0; c <= over.Column1; ++c) {
      const Cell *old = s.CellAt({r, c});
      if (CellRef{r, c} == f.At || !old || old->Formula || old->Kind == CellKind::Empty)
        continue;
      Cell empty = *old;
      empty.Kind = CellKind::Empty;
      empty.Number = 0, empty.Text = 0;
      Put(sheet, {r, c}, empty);
      m_Changed.push_back({sheet, {r, c}});
    }
}

bool CellEdit::Enter(uint32_t sheet, std::vector<Entry> &entries, std::string &error) {
  Sheet &s = m_Book.Sheets[sheet];
  std::vector<Move> renamed;
  if (!SetHeadings(sheet, entries, renamed, error))
    return false;

  // Answers that spread over cells changed now: they start over.
  const std::vector<Spill> spills = SpillsOf(sheet);
  if (!spills.empty()) {
    std::unordered_map<uint64_t, size_t> at;
    for (size_t i = 0; i < entries.size(); ++i)
      if (!entries[i].Keeps)
        at[KeyOf(entries[i].At)] = i;
    for (const Spill &f : spills) {
      m_Spills.emplace_back(sheet, f);
      if (IsOne(f.Fills))
        continue;
      bool hit = false;
      for (uint32_t r = f.Fills.Row0; r <= f.Fills.Row1; ++r)
        for (uint32_t c = f.Fills.Column0; c <= f.Fills.Column1 && !hit; ++c)
          hit = at.count(KeyOf({r, c})) > 0;
      if (!hit)
        continue;
      Unspill(sheet, f, f.Fills);
      s.Formulas[f.Formula].Fills = Only(f.At);
      m_Calc.Refilled(sheet, f.Formula, f.Fills);
      m_Formulas.push_back({sheet, f.At});
      m_Changed.push_back({sheet, f.At});
    }
  }

  for (Entry &e : entries) {
    const Cell *old = s.CellAt(e.At);
    if (e.Keeps) {
      const uint16_t look = e.Cell.Look;
      e.Cell = old ? *old : Cell();
      e.Cell.Column = static_cast<uint16_t>(e.At.Column);
      e.Cell.Look = look;
      if (e.Text && e.Cell.Kind == CellKind::Text)
        e.Cell.Text = *e.Text;
      if (old ? old->Look != look || old->Text != e.Cell.Text : look != UsualLook(sheet, e.At))
        Put(sheet, e.At, e.Cell);
      continue;
    }
    if (!e.Formula.empty()) {
      XLSX::Formula f;
      f.Text = e.Formula;
      f.At = e.At;
      f.Array = f.Spills = e.Spills;
      f.Fills = Only(e.At);
      e.Cell.Formula = static_cast<uint32_t>(s.Formulas.size());
      s.Formulas.push_back(std::move(f));
      // (What it says until it's worked out, and still if it can't be.)
      e.Cell.Kind = CellKind::Error;
      e.Cell.Text = m_Book.TextId(XLSX::FaultText(XLSX::Fault::Name));
    }
    if ((old && old->Formula) || e.Cell.Formula)
      m_Formulas.push_back({sheet, e.At});
    if (!old && e.Cell.Kind == CellKind::Empty && !e.Cell.Formula && e.Cell.Look == UsualLook(sheet, e.At))
      continue;
    Put(sheet, e.At, e.Cell);
    m_Changed.push_back({sheet, e.At});
  }
  for (const Move &names : renamed)
    Follow(names);
  return true;
}

std::vector<CellEdit::Place> CellEdit::Settle() {
  if (m_Step.Moved)
    m_Calc.Forget();
  else
    for (const Place &p : m_Formulas)
      m_Calc.FormulaChanged(p);
  // Those that had no room may have some now.
  for (const auto &[sheet, f] : m_Spills)
    if (const Cell *cell = m_Book.Sheets[sheet].CellAt(f.At); f.Free && cell && cell->Formula == f.Formula && cell->Kind == CellKind::Error &&
                                                              m_Book.Texts[cell->Text].Text == "#SPILL!")
      m_Changed.push_back({sheet, f.At});
  // Rows hidden or shown count as changed: SUBTOTAL leaves out hidden ones.
  for (const Step::RowChange &r : m_Step.Rows)
    if (r.Before.Hidden != r.After.Hidden)
      if (const XLSX::Row *row = m_Book.Sheets[r.Sheet].RowAt(r.Row))
        for (const Cell &cell : row->Cells)
          m_Changed.push_back({r.Sheet, {r.Row, cell.Column}});
  std::vector<Place> circle = m_Calc.Update(m_Changed);
  m_Calc.Changed = nullptr;
  m_Calc.Refilled = nullptr;
  return circle;
}

void CellEdit::Abort() {
  m_Calc.Changed = nullptr;
  m_Calc.Refilled = nullptr;
  // (What the cells came to since is what's put back over.)
  Go(m_Step, false);
  m_Step = Step();
}

void CellEdit::End() {
  Finish(m_Step);
  if (Shape *moved = m_Step.Moved.get()) {
    for (const State &before : moved->Before) {
      Sheet &s = m_Book.Sheets[before.Sheet];
      std::vector<XLSX::Row> rows = std::move(s.Rows);
      std::vector<XLSX::Formula> formulas = std::move(s.Formulas);
      s.Rows.clear(), s.Formulas.clear();
      moved->After.push_back({before.Sheet, s});
      s.Rows = std::move(rows);
      s.Formulas = std::move(formulas);
    }
    moved->NamesAfter = m_Book.Names;
    moved->PivotsAfter = m_Book.Pivots;
    moved->ActiveAfter = m_Book.Active;
  }
  m_Last = m_Step.Where;
  if (m_Step.Cells.empty() && m_Step.Headings.empty() && m_Step.Fills.empty() && m_Step.Rows.empty() && m_Step.Columns.empty() && !m_Step.Moved)
    return; // Nothing's different
  if (m_Saved > m_Done)
    m_Saved = SIZE_MAX; // What was saved can't be gone back to
  m_Steps.resize(m_Done);
  m_Steps.push_back(std::move(m_Step));
  ++m_Done;
  ++m_Version;
  m_Step = Step();
  m_Document.CellsChanged();
}

bool CellEdit::Apply(uint32_t sheet, std::vector<Entry> &entries, const CellRange &where, bool typed, std::string &error) {
  Begin(sheet, where);
  if (!Enter(sheet, entries, error)) {
    Abort();
    return false;
  }
  const std::vector<Place> circle = Settle();
  bool fine = true;
  if (!m_Book.Iterates && !circle.empty())
    for (const Entry &e : entries)
      if (!e.Formula.empty() && fine)
        for (const Place &p : circle)
          if (p.Sheet == sheet && p.At == e.At) {
            error = "This formula needs its own answer: it uses " + DocumentCore::CellName(e.At) + " itself, or a cell that depends on it";
            fine = false;
            break;
          }
  if (fine && typed && !entries.empty())
    fine = IsAllowed(sheet, entries[0].At, error);
  if (!fine) {
    Abort();
    return false;
  }
  End();
  return true;
}

// Whether a row isn't to be touched: a filter has it out of sight.
bool IsFilteredOut(const Sheet &s, uint32_t row, uint32_t column) {
  if (s.Filtered.empty())
    return false;
  const XLSX::Row *r = s.RowAt(row);
  return r && r->Hidden && std::any_of(s.Filtered.begin(), s.Filtered.end(), [&](const CellRange &f) { return f.Contains({row, column}); });
}

bool CellEdit::SetCells(uint32_t sheet, const CellRange &wanted, CellRef at, const std::string &typed, std::string &error) {
  if (sheet >= m_Book.Sheets.size()) {
    error = "There's no such sheet";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  CellRange range = wanted;
  if (const CellRange *m = s.MergedAt(at)) {
    if (range.Contains(at) && m->Contains({range.Row0, range.Column0}) && m->Contains({range.Row1, range.Column1}))
      range = Only({m->Row0, m->Column0});
    at = {m->Row0, m->Column0};
  }
  if (uint64_t(range.Row1 - range.Row0 + 1) * (range.Column1 - range.Column0 + 1) > MostCells) {
    error = "That's too many cells to fill at once";
    return false;
  }
  if (!Check(sheet, range, SpillsOf(sheet), false, error))
    return false;
  std::string text;
  text.reserve(typed.size());
  for (char c : typed)
    if (c != '\r')
      text += c;
  std::vector<Entry> entries;
  Entry first;
  if (!ReadEntry(sheet, at, text, first, error))
    return false;
  const bool formula = !first.Formula.empty();
  for (uint32_t r = range.Row0; r <= range.Row1; ++r)
    for (uint32_t c = range.Column0; c <= range.Column1; ++c) {
      const CellRef here{r, c};
      if (const CellRange *m = s.MergedAt(here); (m && !(CellRef{m->Row0, m->Column0} == here)) || (!IsOne(range) && IsFilteredOut(s, r, c)))
        continue;
      if (here == at) {
        entries.push_back(first);
        continue;
      }
      Entry e;
      if (formula) {
        e = first;
        e.At = here;
        e.Cell.Column = static_cast<uint16_t>(c);
        e.Formula = XLSX::Shift(first.Formula, int64_t(r) - at.Row, int64_t(c) - at.Column);
        const uint16_t look = m_Book.LookIdAt(s, here);
        const Look &own = m_Book.Looks[look], &like = m_Book.Looks[first.Cell.Look];
        e.Cell.Look = m_Book.Formats[own.Format].Code() == "General" && like.Format != own.Format ? m_Book.LookLike(look, like.FormatId, false) : look;
      } else if (!ReadEntry(sheet, here, text, e, error)) {
        return false;
      }
      entries.push_back(std::move(e));
    }
  // The one typed in first: what's wrong is said of it.
  for (size_t i = 0; i < entries.size(); ++i)
    if (entries[i].At == at)
      std::swap(entries[0], entries[i]);
  return Apply(sheet, entries, range, !text.empty(), error);
}

bool CellEdit::SetTexts(uint32_t sheet, CellRef from, const std::vector<std::vector<std::string>> &rows, std::string &error) {
  if (sheet >= m_Book.Sheets.size()) {
    error = "There's no such sheet";
    return false;
  }
  size_t widest = 0, count = 0;
  for (const auto &row : rows)
    widest = std::max(widest, row.size()), count += row.size();
  if (!widest)
    return true;
  if (count > MostCells) {
    error = "That's too many cells to put in at once";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  const CellRange range{from.Row, from.Column, from.Row + static_cast<uint32_t>(rows.size()) - 1, from.Column + static_cast<uint32_t>(widest) - 1};
  if (!Check(sheet, range, SpillsOf(sheet), false, error))
    return false;
  std::vector<Entry> entries;
  entries.reserve(count);
  for (size_t r = 0; r < rows.size(); ++r)
    for (size_t c = 0; c < rows[r].size(); ++c) {
      const CellRef here{from.Row + static_cast<uint32_t>(r), from.Column + static_cast<uint32_t>(c)};
      if (const CellRange *m = s.MergedAt(here); m && !(CellRef{m->Row0, m->Column0} == here))
        continue;
      Entry e;
      std::string wrong;
      if (!ReadEntry(sheet, here, rows[r][c], e, wrong) && !ReadEntry(sheet, here, "'" + rows[r][c], e, error))
        return false; // (What isn't a formula after all is a text.)
      entries.push_back(std::move(e));
    }
  return Apply(sheet, entries, range, false, error);
}

bool CellEdit::ClearCells(uint32_t sheet, const CellRange &range, std::string &error) {
  const std::vector<Spill> spills = sheet < m_Book.Sheets.size() ? SpillsOf(sheet) : std::vector<Spill>();
  if (!Check(sheet, range, spills, true, error))
    return false;
  const Sheet &s = m_Book.Sheets[sheet];
  std::vector<Entry> entries;
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), range.Row0, [](const XLSX::Row &r, uint32_t i) { return r.Index < i; });
  for (; row != s.Rows.end() && row->Index <= range.Row1; ++row)
    for (const Cell &cell : row->Cells) {
      const CellRef at{row->Index, cell.Column};
      if (!range.Contains(at) || (cell.Kind == CellKind::Empty && !cell.Formula) || (!IsOne(range) && IsFilteredOut(s, at.Row, at.Column)))
        continue;
      // An answer spread here goes with its formula, not on its own.
      if (!cell.Formula && std::any_of(spills.begin(), spills.end(), [&](const Spill &f) { return f.Fills.Contains(at) && !range.Contains(f.At); }))
        continue;
      Entry e;
      e.At = at;
      e.Cell.Column = cell.Column;
      e.Cell.Look = cell.Look;
      entries.push_back(e);
    }
  return Apply(sheet, entries, range, false, error);
}

bool CellEdit::Undo() {
  if (!m_Done)
    return false;
  const Step &step = m_Steps[--m_Done];
  Go(step, false);
  ++m_Version;
  m_Last = step.Back.value_or(step.Where);
  return true;
}

bool CellEdit::Redo() {
  if (m_Done >= m_Steps.size())
    return false;
  Go(m_Steps[m_Done], true);
  ++m_Version;
  m_Last = m_Steps[m_Done++].Where;
  return true;
}

// ---------------------------------------------------------------------------
// What a cell takes

static const XLSX::Validation *RuleAt(const Sheet &s, CellRef at) {
  for (const XLSX::Validation &v : s.Validations)
    for (const CellRange &w : v.Where)
      if (w.Contains(at))
        return &v;
  return nullptr;
}

std::vector<std::string> CellEdit::GetChoices(uint32_t sheet, CellRef at, bool &hasList) {
  hasList = false;
  std::vector<std::string> out;
  if (sheet >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[sheet];
  if (const CellRange *m = s.MergedAt(at))
    at = {m->Row0, m->Column0};
  const XLSX::Validation *rule = RuleAt(s, at);
  if (!rule || rule->Type != "list" || rule->First.empty())
    return out;
  hasList = rule->Shown;
  if (rule->First.front() == '"') {
    // Written out: "Yes,No".
    std::string text = rule->First.substr(1, rule->First.size() - (rule->First.ends_with('"') ? 2 : 1));
    for (size_t from = 0; from <= text.size();) {
      const size_t to = std::min(text.find(',', from), text.size());
      std::string one = text.substr(from, to - from);
      one.erase(0, std::min(one.find_first_not_of(' '), one.size()));
      while (!one.empty() && one.back() == ' ')
        one.pop_back();
      for (size_t i = 0; (i = one.find("\"\"", i)) != std::string::npos; ++i)
        one.erase(i, 1);
      if (!one.empty())
        out.push_back(std::move(one));
      from = to + 1;
    }
    return out;
  }
  const CellRef base{rule->Where[0].Row0, rule->Where[0].Column0};
  const auto v = m_Calc.Evaluate(rule->First, sheet, base, at, true);
  if (!v)
    return out;
  constexpr size_t most = 20000;
  if (v->Is(Value::Kind::Cells)) {
    for (const XLSX::Area &a : v->Where) {
      const Sheet &from = m_Book.Sheets[a.Sheet];
      for (uint32_t r = a.Where.Row0; r <= std::min(a.Where.Row1, from.UsedRows) && out.size() < most; ++r)
        for (uint32_t c = a.Where.Column0; c <= std::min(a.Where.Column1, from.UsedColumns); ++c)
          if (const Cell *cell = from.CellAt({r, c}); cell && cell->Kind != CellKind::Empty)
            if (std::string text = m_Book.ShownOf(from, *cell, m_Book.Looks[cell->Look]).Text; !text.empty())
              out.push_back(std::move(text));
    }
  } else if (v->Is(Value::Kind::Array)) {
    for (const Value &one : v->Many->Cells)
      if (!one.IsError() && !one.IsBlank() && out.size() < most)
        out.push_back(m_Calc.ToText(one));
  }
  return out;
}

bool CellEdit::IsAllowed(uint32_t sheet, CellRef at, std::string &error) {
  const Sheet &s = m_Book.Sheets[sheet];
  const XLSX::Validation *rule = RuleAt(s, at);
  const Cell *cell = s.CellAt(at);
  if (!rule || !rule->Stops || !cell || cell->Kind == CellKind::Empty)
    return true;
  const CellRef base{rule->Where[0].Row0, rule->Where[0].Column0};
  bool fine = true;
  if (rule->Type == "list") {
    bool hasList = false;
    const std::vector<std::string> choices = GetChoices(sheet, at, hasList);
    if (choices.empty() && rule->First.front() != '"')
      return true; // Its list isn't there
    const std::string text = XLSX::Folded(m_Book.ShownOf(s, *cell, m_Book.Looks[cell->Look]).Text), input = XLSX::Folded(m_Book.InputOf(s, *cell));
    fine = std::any_of(choices.begin(), choices.end(), [&](const std::string &c) { return XLSX::Folded(c) == text || XLSX::Folded(c) == input; });
  } else if (rule->Type == "custom") {
    const auto v = m_Calc.Evaluate(rule->First, sheet, base, at);
    std::optional<XLSX::Fault> fault;
    fine = !v || (!v->IsError() && m_Calc.ToNumber(*v, fault) != 0 && !fault);
  } else {
    auto number = [&](const std::string &formula) -> std::optional<double> {
      const auto v = formula.empty() ? std::nullopt : m_Calc.Evaluate(formula, sheet, base, at);
      if (!v || v->IsError())
        return {};
      XLSX::Frame f{m_Calc, sheet, at, base};
      const Value one = m_Calc.Single(*v, f);
      std::optional<XLSX::Fault> fault;
      const double n = m_Calc.ToNumber(one, fault);
      return fault || one.IsError() ? std::nullopt : std::optional(n);
    };
    const auto a = number(rule->First), b = number(rule->Second);
    const std::string &op = rule->Operator;
    if (!a || ((op == "between" || op == "notBetween") && !b))
      return true;
    double v = cell->Number;
    if (rule->Type == "textLength")
      v = double(g_utf8_strlen(m_Book.InputOf(s, *cell).c_str(), -1));
    else if (cell->Kind != CellKind::Number || (rule->Type == "whole" && v != std::floor(v)))
      fine = false;
    fine = fine && (op == "between"              ? v >= *a && v <= *b
                    : op == "notBetween"         ? v < *a || v > *b
                    : op == "equal"              ? v == *a
                    : op == "notEqual"           ? v != *a
                    : op == "greaterThan"        ? v > *a
                    : op == "lessThan"           ? v < *a
                    : op == "greaterThanOrEqual" ? v >= *a
                    : op == "lessThanOrEqual"    ? v <= *a
                                                 : true);
  }
  if (!fine)
    error = !rule->Message.empty() ? (rule->Title.empty() ? "" : rule->Title + ": ") + rule->Message
                                   : "This cell only takes certain values, and this isn't one of them";
  return fine;
}

std::vector<DocumentCore::GridFunction> CellEdit::GetFunctions() {
  std::vector<DocumentCore::GridFunction> out;
  for (const XLSX::FunctionInfo &f : XLSX::FunctionList())
    out.push_back({f.Group, f.Name, f.Use, f.About});
  return out;
}

} // namespace XLSXEdit
