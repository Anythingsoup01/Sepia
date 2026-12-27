#include "XLSXEdit/CellEdit.h"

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

static CellRange Only(CellRef at) { return {at.Row, at.Column, at.Row, at.Column}; }
static bool IsOne(const CellRange &r) { return r.Row0 == r.Row1 && r.Column0 == r.Column1; }

CellEdit::CellEdit(XLSX::XLSXDocument &document) : m_Document(document), m_Book(document.Book()), m_Calc(document.Calc()) {
  m_Original.resize(m_Book.Sheets.size());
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
    m_Original[p.Sheet].Cells.try_emplace(KeyOf(p.At), kept);
  }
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
  m_Original[sheet].Cells.try_emplace(KeyOf(at), std::move(kept));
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

void CellEdit::SetWidth(uint32_t sheet, uint32_t column, float width) {
  Sheet &s = m_Book.Sheets[sheet];
  DocumentCore::GridAxis along(s.Along.GetCount(), column == 0 ? width : s.Along.SizeOf(0));
  for (uint32_t c = 1; c < s.Along.GetCount(); ++c)
    along.SizeFrom(c, c == column ? width : s.Along.SizeOf(c));
  s.Along = std::move(along);
}

// A step's changes put in, or taken back.
void CellEdit::Go(const Step &step, bool forward) {
  std::set<uint32_t> placed;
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
  for (const Step::Heading &h : step.Headings)
    m_Book.Sheets[h.Sheet].Tables[h.Table].Columns[h.Column] = forward ? h.After : h.Before;
  for (const Step::Height &h : step.Heights) {
    Sheet &s = m_Book.Sheets[h.Sheet];
    auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), h.Row, [](const XLSX::Row &r, uint32_t i) { return r.Index < i; });
    if (row != s.Rows.end() && row->Index == h.Row)
      row->Height = forward ? h.After : h.Before;
    placed.insert(h.Sheet);
  }
  for (const Step::Width &w : step.Widths)
    SetWidth(w.Sheet, w.Column, forward ? w.After : w.Before);
  for (uint32_t s : placed)
    m_Book.PlaceRows(m_Book.Sheets[s]);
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
  std::set<std::pair<uint32_t, uint32_t>> tall; // Rows whose text goes onto more lines, or did
  std::set<std::pair<uint32_t, uint32_t>> rows;
  std::map<std::pair<uint32_t, uint32_t>, double> wide;
  for (const Step::Change &c : step.Cells) {
    const Sheet &s = m_Book.Sheets[c.Sheet];
    rows.insert({c.Sheet, c.At.Row});
    if ((c.After && m_Book.Looks[c.After->Look].Wrap) || (c.Before && m_Book.Looks[c.Before->Look].Wrap))
      tall.insert({c.Sheet, c.At.Row});
    for (uint32_t t = 0; t < s.Tables.size(); ++t)
      if (s.Tables[t].Totals && c.At.Row == s.Tables[t].Where.Row1 && s.Tables[t].Where.Contains(c.At))
        m_Tables.insert({c.Sheet, t});
    // A column as wide as its numbers, unless someone chose how wide.
    if (step.Cells.size() > 5000 || !c.After || c.After->Kind != CellKind::Number || s.MergedAt(c.At))
      continue;
    const Look &look = m_Book.Looks[c.After->Look];
    if (m_Book.Formats[look.Format].Code() == "General" || look.Shrink || look.Turn != 0 || s.Along.SizeOf(c.At.Column) <= 0 ||
        std::any_of(s.FixedColumns.begin(), s.FixedColumns.end(), [&](const auto &f) { return c.At.Column >= f.first && c.At.Column <= f.second; }))
      continue;
    const double needed = std::min(m_Document.WidthFor(c.Sheet, *c.After), 400.0);
    if (needed > s.Along.SizeOf(c.At.Column))
      wide[{c.Sheet, c.At.Column}] = std::max(wide[{c.Sheet, c.At.Column}], needed);
  }
  for (const auto &[where, width] : wide) {
    const float before = m_Book.Sheets[where.first].Along.SizeOf(where.second);
    const float after = static_cast<float>(std::ceil(width / 0.75) * 0.75); // Whole pixels
    step.Widths.push_back({where.first, where.second, before, after});
    m_Original[where.first].Widths.try_emplace(where.second, before);
    SetWidth(where.first, where.second, after);
  }
  std::set<uint32_t> placed;
  for (const auto &where : rows) {
    const XLSX::Row *row = m_Book.Sheets[where.first].RowAt(where.second);
    const float before = row ? row->Height : 0;
    if (!row || !m_Document.FitRow(where.first, where.second, tall.count(where) > 0))
      continue;
    step.Heights.push_back({where.first, where.second, before, row->Height});
    m_Original[where.first].Heights.try_emplace(where.second, before);
    placed.insert(where.first);
  }
  for (uint32_t s : placed)
    m_Book.PlaceRows(m_Book.Sheets[s]);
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
bool CellEdit::SetHeadings(uint32_t sheet, std::vector<Entry> &entries, std::string &error) {
  Sheet &s = m_Book.Sheets[sheet];
  for (uint32_t t = 0; t < s.Tables.size(); ++t) {
    Table &table = s.Tables[t];
    if (!table.Header)
      continue;
    for (Entry &e : entries) {
      if (e.At.Row != table.Where.Row0 || !table.Where.Contains(e.At))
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
        // Formulas name columns by their headings.
        std::string wanted = "[";
        for (char c : before)
          wanted += (c == '[' || c == ']' || c == '#' || c == '\'' ? "'" : "") + std::string(1, c);
        wanted = XLSX::Folded(wanted + "]");
        auto uses = [&](const std::string &formula) { return formula.find('[') != std::string::npos && XLSX::Folded(formula).find(wanted) != std::string::npos; };
        bool used = false;
        for (uint32_t i = 0; i < m_Book.Sheets.size() && !used; ++i)
          for (const XLSX::Row &row : m_Book.Sheets[i].Rows)
            for (const Cell &cell : row.Cells)
              used |= cell.Formula && uses(m_Book.Sheets[i].Formulas[cell.Formula].Text);
        for (const auto &[key, formula] : m_Book.Names)
          used |= uses(formula);
        if (used) {
          error = "Formulas use this heading (" + before + ") by its name, so it can't be changed yet";
          return false;
        }
        m_Step.Headings.push_back({sheet, t, column, before, name});
        table.Columns[column] = name;
      }
      e.Cell.Kind = CellKind::Text;
      e.Cell.Number = 0;
      e.Cell.Text = m_Book.TextId(name);
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Changing

bool CellEdit::Apply(uint32_t sheet, std::vector<Entry> &entries, const CellRange &where, bool typed, std::string &error) {
  Sheet &s = m_Book.Sheets[sheet];
  m_Step = Step();
  m_Noted.clear();
  m_Step.Where = {sheet, where};
  if (!SetHeadings(sheet, entries, error)) {
    Go(m_Step, false);
    return false;
  }
  m_Calc.Prepare(); // As it was, before anything's changed
  auto refilled = [&](uint32_t on, uint32_t formula, const CellRange &before) {
    const XLSX::Formula &f = m_Book.Sheets[on].Formulas[formula];
    m_Step.Fills.push_back({on, formula, before, f.Fills});
    if (const Cell *cell = m_Book.Sheets[on].CellAt(f.At))
      m_Original[on].Cells.try_emplace(KeyOf(f.At), Kept{*cell, before});
  };
  m_Calc.Changed = [&](uint32_t on, CellRef at, const std::optional<Cell> &before) { Note(on, at, before); };
  m_Calc.Refilled = refilled;

  // Answers that spread over cells changed now: they start over.
  std::vector<Place> changed, formulas;
  const std::vector<Spill> spills = SpillsOf(sheet);
  if (!spills.empty()) {
    std::unordered_map<uint64_t, size_t> at;
    for (size_t i = 0; i < entries.size(); ++i)
      at[KeyOf(entries[i].At)] = i;
    for (const Spill &f : spills) {
      if (IsOne(f.Fills))
        continue;
      bool hit = false;
      for (uint32_t r = f.Fills.Row0; r <= f.Fills.Row1; ++r)
        for (uint32_t c = f.Fills.Column0; c <= f.Fills.Column1 && !hit; ++c)
          hit = at.count(KeyOf({r, c})) > 0;
      if (!hit)
        continue;
      for (uint32_t r = f.Fills.Row0; r <= f.Fills.Row1; ++r)
        for (uint32_t c = f.Fills.Column0; c <= f.Fills.Column1; ++c) {
          const Cell *old = s.CellAt({r, c});
          if (CellRef{r, c} == f.At || !old || old->Formula || old->Kind == CellKind::Empty)
            continue;
          Cell empty = *old;
          empty.Kind = CellKind::Empty;
          empty.Number = 0, empty.Text = 0;
          Put(sheet, {r, c}, empty);
          changed.push_back({sheet, {r, c}});
        }
      s.Formulas[f.Formula].Fills = Only(f.At);
      refilled(sheet, f.Formula, f.Fills);
      formulas.push_back({sheet, f.At});
      changed.push_back({sheet, f.At});
    }
  }

  for (Entry &e : entries) {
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
    const Cell *old = s.CellAt(e.At);
    if ((old && old->Formula) || e.Cell.Formula)
      formulas.push_back({sheet, e.At});
    if (!old && e.Cell.Kind == CellKind::Empty)
      continue;
    Put(sheet, e.At, e.Cell);
    changed.push_back({sheet, e.At});
  }
  for (const Place &p : formulas)
    m_Calc.FormulaChanged(p);
  // Those that had no room may have some now.
  for (const Spill &f : spills)
    if (const Cell *cell = s.CellAt(f.At); f.Free && cell && cell->Formula == f.Formula && cell->Kind == CellKind::Error &&
                                           m_Book.Texts[cell->Text].Text == "#SPILL!")
      changed.push_back({sheet, f.At});
  const std::vector<Place> circle = m_Calc.Update(changed);
  m_Calc.Changed = nullptr;
  m_Calc.Refilled = nullptr;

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
    Go(m_Step, false);
    m_Step = Step();
    return false;
  }
  Finish(m_Step);
  m_Last = m_Step.Where;
  for (const Step::Heading &h : m_Step.Headings)
    m_Tables.insert({h.Sheet, h.Table});
  if (m_Step.Cells.empty() && m_Step.Headings.empty() && m_Step.Fills.empty())
    return true; // Nothing's different
  if (m_Saved > m_Done)
    m_Saved = SIZE_MAX; // What was saved can't be gone back to
  m_Steps.resize(m_Done);
  m_Steps.push_back(std::move(m_Step));
  ++m_Done;
  m_Step = Step();
  m_Document.CellsChanged();
  return true;
}

// Whether a row isn't to be touched: a filter has it out of sight.
static bool IsFilteredOut(const Sheet &s, uint32_t row, uint32_t column) {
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
  Go(m_Steps[--m_Done], false);
  m_Last = m_Steps[m_Done].Where;
  return true;
}

bool CellEdit::Redo() {
  if (m_Done >= m_Steps.size())
    return false;
  Go(m_Steps[m_Done], true);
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
  for (const XLSX::FunctionInfo &f : XLSX::CommonFunctions())
    out.push_back({f.Group, f.Name, f.Use, f.About});
  return out;
}

} // namespace XLSXEdit
