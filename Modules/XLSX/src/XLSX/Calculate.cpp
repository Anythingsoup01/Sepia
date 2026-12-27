#include "XLSX/Calculate.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <utility>

namespace XLSX {

static constexpr int DeepestWork = 400;
static constexpr uint32_t LastRow = 1048575, LastColumn = 16383;
using Kind = Value::Kind;

// ---------------------------------------------------------------------------
// Values

std::string Folded(const std::string &text) {
  std::string low(text);
  bool plain = true;
  for (char &c : low) {
    plain &= !(c & 0x80);
    c = g_ascii_tolower(c);
  }
  if (plain)
    return low;
  char *f = g_utf8_casefold(text.c_str(), static_cast<gssize>(text.size()));
  low = f;
  g_free(f);
  return low;
}

std::string NumberText(double value) {
  char s[40];
  std::snprintf(s, sizeof s, "%.15g", value == 0 ? 0.0 : value);
  std::string out = s;
  if (const size_t e = out.find('e'); e != std::string::npos)
    out[e] = 'E';
  return out;
}

double Calculator::ToNumber(const Value &v, std::optional<Fault> &fault) {
  switch (v.Type) {
  case Kind::Number:
  case Kind::Bool:
    return v.Number;
  case Kind::Text:
    if (const auto n = NumberIn(v.Text, m_Book.From1904))
      return *n;
    fault = Fault::Value;
    return 0;
  case Kind::Error:
    fault = v.Error;
    return 0;
  case Kind::Blank:
  case Kind::Missing:
    return 0;
  default:
    fault = Fault::Value;
    return 0;
  }
}

std::string Calculator::ToText(const Value &v) {
  switch (v.Type) {
  case Kind::Number: return NumberText(v.Number);
  case Kind::Bool: return v.Number ? "TRUE" : "FALSE";
  case Kind::Text: return v.Text;
  case Kind::Error: return FaultText(v.Error);
  default: return {};
  }
}

int Calculator::Compare(const Value &a, const Value &b) {
  // An empty cell is whatever the other is, empty.
  if (a.IsBlank() || b.IsBlank()) {
    if (a.IsBlank() && b.IsBlank())
      return 0;
    if (b.IsBlank())
      return -Compare(b, a);
    if (b.Is(Kind::Text))
      return b.Text.empty() ? 0 : -1;
    return b.Number > 0 ? -1 : b.Number < 0 ? 1 : 0;
  }
  auto rank = [](const Value &v) { return v.Is(Kind::Number) ? 0 : v.Is(Kind::Text) ? 1 : 2; };
  if (rank(a) != rank(b))
    return rank(a) < rank(b) ? -1 : 1;
  if (a.Is(Kind::Text)) {
    const std::string l = Folded(a.Text), r = Folded(b.Text);
    return l < r ? -1 : l > r ? 1 : 0;
  }
  // As far as 15 digits show.
  if (std::fabs(a.Number - b.Number) <= std::fabs(a.Number) * 1e-15)
    return 0;
  return a.Number < b.Number ? -1 : 1;
}

Value Calculator::Read(uint32_t sheet, CellRef at) {
  if (sheet >= m_Book.Sheets.size())
    return Fault::Ref;
  if (!m_Waiting.empty())
    if (const auto it = m_Waiting.find(Key(sheet, at)); it != m_Waiting.end())
      WorkOut(it->second); // (Only what INDIRECT and OFFSET go to.)
  const Cell *cell = m_Book.Sheets[sheet].CellAt(at);
  if (!cell)
    return {};
  return ValueOf(*cell);
}

Value Calculator::ValueOf(const Cell &cell) const {
  switch (cell.Kind) {
  case CellKind::Number: return cell.Number;
  case CellKind::Bool: return Value::Truth(cell.Number != 0);
  case CellKind::Text: return m_Book.Texts[cell.Text].Text;
  case CellKind::Error: return FaultOf(m_Book.Texts[cell.Text].Text).value_or(Fault::Value);
  case CellKind::Empty: break;
  }
  return {};
}

bool Calculator::ForEach(const Value &v, const Each &each) {
  if (v.Is(Kind::Array)) {
    for (const Value &one : v.Many->Cells)
      if (!each(one, false))
        return false;
    return true;
  }
  if (!v.Is(Kind::Cells))
    return each(v, true);
  for (const Area &a : v.Where) {
    if (a.Sheet >= m_Book.Sheets.size())
      continue;
    if (!m_Waiting.empty()) {
      // Worked out first, as that can put rows in.
      std::vector<uint32_t> first;
      if (uint64_t(a.Where.Row1 - a.Where.Row0 + 1) * (a.Where.Column1 - a.Where.Column0 + 1) < m_Waiting.size()) {
        for (uint32_t r = a.Where.Row0; r <= a.Where.Row1; ++r)
          for (uint32_t c = a.Where.Column0; c <= a.Where.Column1; ++c)
            if (const auto it = m_Waiting.find(Key(a.Sheet, {r, c})); it != m_Waiting.end())
              first.push_back(it->second);
      } else {
        for (const auto &[key, formula] : m_Waiting)
          if (key >> 34 == a.Sheet && a.Where.Contains({static_cast<uint32_t>(key >> 14 & 0xFFFFF), static_cast<uint32_t>(key & 0x3FFF)}))
            first.push_back(formula);
      }
      for (uint32_t i : first)
        WorkOut(i);
    }
    const Sheet &s = m_Book.Sheets[a.Sheet];
    auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), a.Where.Row0, [](const Row &r, uint32_t i) { return r.Index < i; });
    Value one;
    for (; row != s.Rows.end() && row->Index <= a.Where.Row1; ++row) {
      auto cell = std::lower_bound(row->Cells.begin(), row->Cells.end(), a.Where.Column0, [](const Cell &c, uint32_t i) { return c.Column < i; });
      for (; cell != row->Cells.end() && cell->Column <= a.Where.Column1; ++cell) {
        if (cell->Kind == CellKind::Empty)
          continue;
        if (cell->Kind == CellKind::Number || cell->Kind == CellKind::Bool) {
          one.Type = cell->Kind == CellKind::Number ? Kind::Number : Kind::Bool;
          one.Number = cell->Number;
        } else if (cell->Kind == CellKind::Text) {
          one.Type = Kind::Text;
          one.Text = m_Book.Texts[cell->Text].Text;
        } else {
          one = FaultOf(m_Book.Texts[cell->Text].Text).value_or(Fault::Value);
        }
        if (!each(one, false))
          return false;
      }
    }
  }
  return true;
}

void Calculator::EachCell(const Area &a, const std::function<void(CellRef, const Value &)> &each) {
  Value cells;
  cells.Type = Kind::Cells;
  cells.Where = {a};
  if (!m_Waiting.empty())
    ForEach(cells, [](const Value &, bool) { return false; });
  const Sheet &s = m_Book.Sheets[a.Sheet];
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), a.Where.Row0, [](const Row &r, uint32_t i) { return r.Index < i; });
  for (; row != s.Rows.end() && row->Index <= a.Where.Row1; ++row) {
    auto cell = std::lower_bound(row->Cells.begin(), row->Cells.end(), a.Where.Column0, [](const Cell &c, uint32_t i) { return c.Column < i; });
    for (; cell != row->Cells.end() && cell->Column <= a.Where.Column1; ++cell)
      if (cell->Kind != CellKind::Empty)
        each({row->Index, cell->Column}, ValueOf(*cell));
  }
}

std::shared_ptr<Matrix> Calculator::Spread(const Value &v) {
  if (v.Is(Kind::Array))
    return v.Many;
  if (!v.Is(Kind::Cells)) {
    auto m = std::make_shared<Matrix>(1, 1);
    m->Cells[0] = v;
    return m;
  }
  Area a = v.Where.empty() ? Area{} : v.Where[0];
  // Whole columns and rows, as far as anything's used on any sheet.
  uint32_t rows = 1, columns = 1;
  for (const Sheet &s : m_Book.Sheets)
    rows = std::max(rows, s.UsedRows), columns = std::max(columns, s.UsedColumns);
  if (a.Where.Row0 == 0 && a.Where.Row1 == LastRow)
    a.Where.Row1 = rows - 1;
  if (a.Where.Column0 == 0 && a.Where.Column1 == LastColumn)
    a.Where.Column1 = columns - 1;
  const uint64_t size = uint64_t(a.Where.Row1 - a.Where.Row0 + 1) * (a.Where.Column1 - a.Where.Column0 + 1);
  if (size > 20000000) {
    auto m = std::make_shared<Matrix>(1, 1);
    m->Cells[0] = Fault::Num;
    return m;
  }
  auto m = std::make_shared<Matrix>(a.Where.Row1 - a.Where.Row0 + 1, a.Where.Column1 - a.Where.Column0 + 1);
  if (a.Sheet >= m_Book.Sheets.size())
    return m;
  if (!m_Waiting.empty()) {
    Value cells;
    cells.Type = Kind::Cells;
    cells.Where = {a};
    ForEach(cells, [](const Value &, bool) { return false; });
  }
  const Sheet &s = m_Book.Sheets[a.Sheet];
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), a.Where.Row0, [](const Row &r, uint32_t i) { return r.Index < i; });
  for (; row != s.Rows.end() && row->Index <= a.Where.Row1; ++row)
    for (const Cell &c : row->Cells)
      if (c.Column >= a.Where.Column0 && c.Column <= a.Where.Column1 && c.Kind != CellKind::Empty) {
        Value &to = m->At(row->Index - a.Where.Row0, c.Column - a.Where.Column0);
        switch (c.Kind) {
        case CellKind::Number: to = c.Number; break;
        case CellKind::Bool: to = Value::Truth(c.Number != 0); break;
        case CellKind::Text: to = m_Book.Texts[c.Text].Text; break;
        default: to = FaultOf(m_Book.Texts[c.Text].Text).value_or(Fault::Value);
        }
      }
  return m;
}

Value Calculator::Single(Value v, Frame &f) {
  if (!v.Is(Kind::Cells))
    return v;
  if (v.Where.size() != 1)
    return Fault::Value;
  const Area &a = v.Where[0];
  const CellRange &w = a.Where;
  if (w.Row0 == w.Row1 && w.Column0 == w.Column1)
    return Read(a.Sheet, {w.Row0, w.Column0});
  if (f.Arrays) {
    if (f.Spread)
      *f.Spread = true;
    return Value::Of(Spread(v));
  }
  // The one in line with the cell.
  if (w.Column0 == w.Column1 && f.At.Row >= w.Row0 && f.At.Row <= w.Row1)
    return Read(a.Sheet, {f.At.Row, w.Column0});
  if (w.Row0 == w.Row1 && f.At.Column >= w.Column0 && f.At.Column <= w.Column1)
    return Read(a.Sheet, {w.Row0, f.At.Column});
  return Fault::Value;
}

static std::string LookupKey(const Value &v) {
  if (v.Is(Kind::Text))
    return "t" + Folded(v.Text);
  if (v.Is(Kind::Bool))
    return v.Number ? "b1" : "b0";
  return "n" + NumberText(v.Number);
}

std::vector<uint64_t> Calculator::Places(const Value &wanted, const Area &a) {
  const std::string name(reinterpret_cast<const char *>(&a), sizeof a);
  const auto [it, isNew] = m_Places.try_emplace(name);
  if (isNew) {
    const uint64_t across = a.Where.Column1 - a.Where.Column0 + 1;
    EachCell(a, [&](CellRef at, const Value &v) {
      if (v.IsError())
        return;
      const uint64_t place = (at.Row - a.Where.Row0) * across + (at.Column - a.Where.Column0);
      m_Places[name][LookupKey(v)].push_back(place);
      if (v.Is(Kind::Text)) // "5" is as good as 5 here
        if (const auto n = NumberIn(v.Text, m_Book.From1904))
          m_Places[name][LookupKey(Value(*n))].push_back(place);
    });
  }
  const auto &all = m_Places[name];
  const auto found = all.find(LookupKey(wanted));
  return found == all.end() ? std::vector<uint64_t>() : found->second;
}

int64_t Calculator::FindExact(const Value &wanted, const Area &line) {
  const CellRange &w = line.Where;
  const bool down = w.Column0 == w.Column1;
  const Value look = wanted.IsBlank() ? Value(0.0) : wanted;
  if (line.Sheet >= m_Book.Sheets.size())
    return -1;
  const std::string name = std::to_string(line.Sheet) + "/" + std::to_string(w.Row0) + "/" + std::to_string(w.Column0) + "/" +
                           std::to_string(w.Row1) + "/" + std::to_string(w.Column1);
  // From the second time on, by a table of them all.
  Lookup &known = m_Lookups[name];
  Value cells;
  cells.Type = Kind::Cells;
  cells.Where = {line};
  if (!m_Waiting.empty())
    ForEach(cells, [](const Value &, bool) { return false; });
  const Sheet &s = m_Book.Sheets[line.Sheet];
  auto go = [&](auto &&each) {
    auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), w.Row0, [](const Row &r, uint32_t i) { return r.Index < i; });
    for (; row != s.Rows.end() && row->Index <= w.Row1; ++row) {
      auto cell = std::lower_bound(row->Cells.begin(), row->Cells.end(), w.Column0, [](const Cell &c, uint32_t i) { return c.Column < i; });
      for (; cell != row->Cells.end() && cell->Column <= w.Column1; ++cell)
        if (cell->Kind != CellKind::Empty && !each(*cell, down ? row->Index - w.Row0 : cell->Column - w.Column0))
          return;
    }
  };
  if (known.Asked++ == 0) {
    int64_t found = -1;
    const std::string text = look.Is(Kind::Text) ? Folded(look.Text) : "";
    go([&](const Cell &c, uint32_t i) {
      if (look.Is(Kind::Text) ? c.Kind == CellKind::Text && Folded(m_Book.Texts[c.Text].Text) == text
          : look.Is(Kind::Bool) ? c.Kind == CellKind::Bool && c.Number == look.Number
                                : c.Kind == CellKind::Number && std::fabs(c.Number - look.Number) <= std::fabs(look.Number) * 1e-15)
        found = i;
      return found < 0;
    });
    return found;
  }
  if (known.Asked == 2)
    go([&](const Cell &c, uint32_t i) {
      Value v;
      if (c.Kind == CellKind::Number)
        v = c.Number;
      else if (c.Kind == CellKind::Bool)
        v = Value::Truth(c.Number != 0);
      else if (c.Kind == CellKind::Text)
        v = m_Book.Texts[c.Text].Text;
      else
        return true;
      known.First.emplace(LookupKey(v), i);
      return true;
    });
  const auto it = known.First.find(LookupKey(look));
  return it == known.First.end() ? -1 : int64_t(it->second);
}

// ---------------------------------------------------------------------------
// Working out

Value Calculator::Lift(const Value &a, const Value &b, const std::function<Value(const Value &, const Value &)> &one) {
  if (!a.Is(Kind::Array) && !b.Is(Kind::Array))
    return one(a, b);
  const auto l = Spread(a), r = Spread(b);
  auto out = std::make_shared<Matrix>(std::max(l->Rows, r->Rows), std::max(l->Columns, r->Columns));
  auto pick = [](const Matrix &m, uint32_t row, uint32_t column) -> const Value * {
    if (m.Rows == 1)
      row = 0;
    if (m.Columns == 1)
      column = 0;
    return row < m.Rows && column < m.Columns ? &m.At(row, column) : nullptr;
  };
  for (uint32_t y = 0; y < out->Rows; ++y)
    for (uint32_t x = 0; x < out->Columns; ++x) {
      const Value *p = pick(*l, y, x), *q = pick(*r, y, x);
      out->At(y, x) = p && q ? one(*p, *q) : Value(Fault::NA);
    }
  return Value::Of(out);
}

Value Calculator::Binary(char op, const Value &a, const Value &b) {
  if (a.IsError())
    return a;
  if (b.IsError())
    return b;
  switch (op) {
  case '&': return ToText(a) + ToText(b);
  case '=': return Value::Truth(Compare(a, b) == 0);
  case 'n': return Value::Truth(Compare(a, b) != 0);
  case '<': return Value::Truth(Compare(a, b) < 0);
  case '>': return Value::Truth(Compare(a, b) > 0);
  case 'l': return Value::Truth(Compare(a, b) <= 0);
  case 'g': return Value::Truth(Compare(a, b) >= 0);
  }
  std::optional<Fault> fault;
  const double x = ToNumber(a, fault), y = ToNumber(b, fault);
  if (fault)
    return *fault;
  switch (op) {
  case '+':
  case '-': {
    const double r = op == '+' ? x + y : x - y;
    return std::fabs(r) < std::fabs(x) * 1e-15 ? 0.0 : r; // 0.3-0.2-0.1
  }
  case '*': return x * y;
  case '/': return y == 0 ? Value(Fault::Div) : Value(x / y);
  case '^':
    if (x == 0 && y == 0)
      return Fault::Num;
    if (x == 0 && y < 0)
      return Fault::Div;
    return std::pow(x, y);
  }
  return Fault::Value;
}

Value Calculator::CellsOf(const Reference &r, const Frame &f) const {
  const int64_t rows = int64_t(f.At.Row) - f.Base.Row, columns = int64_t(f.At.Column) - f.Base.Column;
  CellRange w = r.Where;
  auto move = [](uint32_t &to, bool fixed, int64_t by, int64_t last) {
    if (fixed)
      return true;
    // Past an edge it goes on from the other, as names count on.
    to = static_cast<uint32_t>(((int64_t(to) + by) % (last + 1) + last + 1) % (last + 1));
    return true;
  };
  if (!move(w.Row0, r.FixedRow0, rows, LastRow) || !move(w.Row1, r.FixedRow1, rows, LastRow) ||
      !move(w.Column0, r.FixedColumn0, columns, LastColumn) || !move(w.Column1, r.FixedColumn1, columns, LastColumn))
    return Fault::Ref;
  if (w.Row0 > w.Row1)
    std::swap(w.Row0, w.Row1);
  if (w.Column0 > w.Column1)
    std::swap(w.Column0, w.Column1);
  if (r.ThisRow) {
    if (f.At.Row < w.Row0 || f.At.Row > w.Row1)
      return Fault::Value;
    w.Row0 = w.Row1 = f.At.Row;
  }
  Value v;
  v.Type = Kind::Cells;
  const uint32_t first = r.Sheet < 0 ? f.Sheet : static_cast<uint32_t>(r.Sheet);
  const uint32_t last = r.LastSheet < 0 ? first : static_cast<uint32_t>(r.LastSheet);
  for (uint32_t i = first; i <= last; ++i)
    v.Where.push_back({i, w});
  return v;
}

Value Calculator::Work(const Node &n, Frame &f) {
  struct Deeper {
    int &Depth;
    ~Deeper() { --Depth; }
  };
  if (++m_Depth > DeepestWork * 4) {
    --m_Depth;
    return Fault::Num;
  }
  const Deeper deeper{m_Depth};
  switch (n.Type) {
  case Node::Kind::Number: return n.Number;
  case Node::Kind::Text: return n.Text;
  case Node::Kind::Bool: return Value::Truth(n.Number != 0);
  case Node::Kind::Error: return n.Error;
  case Node::Kind::Missing: {
    Value v;
    v.Type = Kind::Missing;
    return v;
  }
  case Node::Kind::Ref: return CellsOf(n.Ref, f);
  case Node::Kind::Name: {
    Frame inner = f;
    inner.Base = n.Named->Base;
    inner.Variables = nullptr;
    return Work(n.Named->Root, inner);
  }
  case Node::Kind::Variable:
    if (f.Variables)
      for (auto it = f.Variables->rbegin(); it != f.Variables->rend(); ++it)
        if (it->first == n.Text)
          return it->second;
    return Fault::Name;
  case Node::Kind::Array: {
    const uint32_t columns = std::max(1u, static_cast<uint32_t>(n.Number));
    auto m = std::make_shared<Matrix>(static_cast<uint32_t>(n.Args.size()) / columns, columns);
    for (size_t i = 0; i < m->Cells.size(); ++i)
      m->Cells[i] = Work(n.Args[i], f);
    return Value::Of(m);
  }
  case Node::Kind::Plus: return Work(n.Args[0], f);
  case Node::Kind::Negative:
  case Node::Kind::Percent: {
    const Value v = Single(Work(n.Args[0], f), f);
    const double by = n.Type == Node::Kind::Percent ? 0.01 : -1;
    const bool percent = n.Type == Node::Kind::Percent;
    return Lift(v, Value(by), [&](const Value &a, const Value &b) -> Value {
      if (a.IsError())
        return a;
      std::optional<Fault> fault;
      const double x = ToNumber(a, fault);
      return fault ? Value(*fault) : percent ? Value(x / 100) : Value(x * b.Number);
    });
  }
  case Node::Kind::Binary: {
    const Value a = Single(Work(n.Args[0], f), f), b = Single(Work(n.Args[1], f), f);
    if (!a.Is(Kind::Array) && !b.Is(Kind::Array))
      return Binary(n.Op, a, b);
    return Lift(a, b, [&](const Value &x, const Value &y) { return Binary(n.Op, x, y); });
  }
  case Node::Kind::Range:
  case Node::Kind::Union:
  case Node::Kind::Meet: {
    Value a = Work(n.Args[0], f), b = Work(n.Args[1], f);
    if (a.IsError())
      return a;
    if (b.IsError())
      return b;
    if (!a.Is(Kind::Cells) || !b.Is(Kind::Cells))
      return Fault::Value;
    if (n.Type == Node::Kind::Union) {
      a.Where.insert(a.Where.end(), b.Where.begin(), b.Where.end());
      return a;
    }
    std::vector<Area> out;
    for (const Area &p : a.Where)
      for (const Area &q : b.Where) {
        if (p.Sheet != q.Sheet)
          return Fault::Value;
        if (n.Type == Node::Kind::Range) { // From the first corner to the last
          const CellRange &w = out.empty() ? p.Where : out[0].Where;
          const CellRange both{std::min({w.Row0, p.Where.Row0, q.Where.Row0}), std::min({w.Column0, p.Where.Column0, q.Where.Column0}),
                               std::max({w.Row1, p.Where.Row1, q.Where.Row1}), std::max({w.Column1, p.Where.Column1, q.Where.Column1})};
          out.assign(1, {p.Sheet, both});
        } else if (p.Where.Meets(q.Where)) {
          out.push_back({p.Sheet, {std::max(p.Where.Row0, q.Where.Row0), std::max(p.Where.Column0, q.Where.Column0),
                                   std::min(p.Where.Row1, q.Where.Row1), std::min(p.Where.Column1, q.Where.Column1)}});
        }
      }
    if (out.empty())
      return Fault::Null;
    a.Where = std::move(out);
    return a;
  }
  case Node::Kind::Call: return Call(n, f);
  }
  return Fault::Value;
}

Value Calculator::Lazily(const Node &n, Frame &f) {
  const std::vector<Node> &args = n.Args;
  // IF works with one value at a time, even within SUMPRODUCT and its like,
  // unless the whole formula is for arrays.
  Frame alone = f;
  alone.Arrays = f.Whole;
  auto truth = [&](const Value &v, std::optional<Fault> &fault) {
    if (v.Is(Kind::Text)) {
      const std::string low = Folded(v.Text);
      if (low == "true" || low == "false")
        return low == "true";
      fault = Fault::Value;
      return false;
    }
    return ToNumber(v, fault) != 0;
  };
  // Whether a value is one choice for all, worked out.
  auto each = [&](const Value &test, auto &&choose) {
    // An array of choices: every result, put together.
    auto m = Spread(test);
    std::vector<std::optional<std::shared_ptr<Matrix>>> known(args.size());
    auto piece = [&](size_t i, uint32_t y, uint32_t x) -> Value {
      if (i >= args.size())
        return Value::Truth(false);
      if (!known[i])
        known[i] = Spread(Single(Work(args[i], f), f));
      const Matrix &from = **known[i];
      const uint32_t r = from.Rows == 1 ? 0 : y, c = from.Columns == 1 ? 0 : x;
      return r < from.Rows && c < from.Columns ? from.At(r, c) : Value(Fault::NA);
    };
    // As big as the biggest.
    uint32_t rows = m->Rows, columns = m->Columns;
    for (size_t i = 1; i < args.size(); ++i) {
      known[i] = Spread(Single(Work(args[i], f), f));
      rows = std::max(rows, (*known[i])->Rows), columns = std::max(columns, (*known[i])->Columns);
    }
    auto out = std::make_shared<Matrix>(rows, columns);
    for (uint32_t y = 0; y < rows; ++y)
      for (uint32_t x = 0; x < columns; ++x) {
        const uint32_t r = m->Rows == 1 ? 0 : y, c = m->Columns == 1 ? 0 : x;
        out->At(y, x) = r < m->Rows && c < m->Columns ? choose(m->At(r, c), [&](size_t i) { return piece(i, y, x); }) : Value(Fault::NA);
      }
    return Value::Of(out);
  };
  switch (n.What->Lazy) {
  case Special::If: {
    const Value test = Single(Work(args[0], alone), alone);
    if (test.Is(Kind::Array) && test.Many->Cells.size() > 1)
      return each(test, [&](const Value &v, auto &&piece) -> Value {
        if (v.IsError())
          return v;
        std::optional<Fault> fault;
        const bool yes = truth(v, fault);
        return fault ? Value(*fault) : yes ? piece(1) : piece(2);
      });
    const Value one = test.Is(Kind::Array) ? test.Many->Cells[0] : test;
    if (one.IsError())
      return one;
    std::optional<Fault> fault;
    const bool yes = truth(one, fault);
    if (fault)
      return *fault;
    const size_t i = yes ? 1 : 2;
    if (i >= args.size())
      return Value::Truth(false);
    Value v = Work(args[i], alone);
    return v.Is(Kind::Missing) ? Value(0.0) : v;
  }
  case Special::Ifs:
    for (size_t i = 0; i + 1 < args.size(); i += 2) {
      const Value test = Single(Work(args[i], alone), alone);
      if (test.IsError())
        return test;
      std::optional<Fault> fault;
      const bool yes = truth(test.Is(Kind::Array) ? test.Many->Cells[0] : test, fault);
      if (fault)
        return *fault;
      if (yes)
        return Work(args[i + 1], f);
    }
    return Fault::NA;
  case Special::Switch: {
    const Value v = Single(Work(args[0], f), f);
    if (v.IsError())
      return v;
    size_t i = 1;
    for (; i + 1 < args.size(); i += 2) {
      const Value other = Single(Work(args[i], f), f);
      if (other.IsError())
        return other;
      if (Compare(v, other) == 0)
        return Work(args[i + 1], f);
    }
    return i < args.size() ? Work(args[i], f) : Value(Fault::NA);
  }
  case Special::Choose: {
    const Value v = Single(Work(args[0], f), f);
    if (v.Is(Kind::Array) && v.Many->Cells.size() > 1) {
      // CHOOSE({1,2},A:A,B:B): columns side by side.
      return each(v, [&](const Value &k, auto &&piece) -> Value {
        std::optional<Fault> fault;
        const double i = std::floor(ToNumber(k, fault));
        return fault ? Value(*fault) : i < 1 || i >= double(args.size()) ? Value(Fault::Value) : piece(static_cast<size_t>(i));
      });
    }
    std::optional<Fault> fault;
    const double i = std::floor(ToNumber(v.Is(Kind::Array) ? v.Many->Cells[0] : v, fault));
    if (fault)
      return *fault;
    return i < 1 || i >= double(args.size()) ? Value(Fault::Value) : Work(args[static_cast<size_t>(i)], f);
  }
  case Special::IfError:
  case Special::IfNA: {
    const bool only = n.What->Lazy == Special::IfNA;
    auto wrong = [&](const Value &v) { return v.IsError() && (!only || v.Error == Fault::NA); };
    Value v = Work(args[0], f);
    if (v.Is(Kind::Cells) || v.Is(Kind::Array)) {
      v = Single(std::move(v), alone);
      if (v.Is(Kind::Array) && v.Many->Cells.size() > 1)
        return each(v, [&](const Value &one, auto &&piece) -> Value { return wrong(one) ? piece(1) : one; });
      if (v.Is(Kind::Array))
        v = v.Many->Cells[0];
    }
    if (!wrong(v))
      return v.IsBlank() ? Value(0.0) : v;
    Value other = Single(Work(args[1], f), f);
    return other.IsBlank() ? (other.Is(Kind::Missing) ? Value(std::string()) : Value(0.0)) : other;
  }
  case Special::Let: {
    if (args.size() % 2 == 0)
      return Fault::Value;
    std::vector<std::pair<std::string, Value>> own;
    std::vector<std::pair<std::string, Value>> *variables = f.Variables ? f.Variables : &own;
    const size_t before = variables->size();
    Frame inner = f;
    inner.Variables = variables;
    for (size_t i = 0; i + 1 < args.size(); i += 2) {
      Value v = Work(args[i + 1], inner);
      variables->emplace_back(args[i].Text, std::move(v));
    }
    Value out = Work(args.back(), inner);
    variables->resize(before);
    return out;
  }
  case Special::None: break;
  }
  return Fault::Value;
}

Value Calculator::Call(const Node &n, Frame &f) {
  if (!n.What)
    return Fault::Name;
  if (n.What->Lazy != Special::None)
    return Lazily(n, f);
  std::vector<Value> args;
  args.reserve(n.Args.size());
  const char *takes = n.What->Takes, *again = std::strchr(takes, '|');
  std::vector<size_t> lifted;
  for (size_t i = 0; i < n.Args.size(); ++i) {
    const size_t fixed = again ? static_cast<size_t>(again - takes) : std::strlen(takes);
    const char kind = i < fixed ? takes[i] : again ? again[1 + (i - fixed) % std::strlen(again + 1)] : takes[fixed - 1];
    if (kind == 'a') {
      Frame inner = f;
      inner.Arrays = true;
      inner.Spread = nullptr;
      args.push_back(Work(n.Args[i], inner));
      continue;
    }
    Value v = Work(n.Args[i], f);
    if (kind == 's') {
      v = Single(std::move(v), f);
      if (v.Is(Kind::Array)) {
        if (v.Many->Cells.size() == 1)
          v = Value(v.Many->Cells[0]);
        else
          lifted.push_back(i);
      }
    }
    args.push_back(std::move(v));
  }
  auto run = [&](std::vector<Value> &given) -> Value {
    try {
      return n.What->Run(f, given);
    } catch (Fault fault) {
      return fault;
    }
  };
  if (lifted.empty())
    return run(args);
  // A result for each value in the arrays.
  uint32_t rows = 1, columns = 1;
  for (size_t i : lifted)
    rows = std::max(rows, args[i].Many->Rows), columns = std::max(columns, args[i].Many->Columns);
  auto out = std::make_shared<Matrix>(rows, columns);
  std::vector<Value> one = args;
  for (uint32_t y = 0; y < rows; ++y)
    for (uint32_t x = 0; x < columns; ++x) {
      bool inside = true;
      for (size_t i : lifted) {
        const Matrix &m = *args[i].Many;
        const uint32_t r = m.Rows == 1 ? 0 : y, c = m.Columns == 1 ? 0 : x;
        inside &= r < m.Rows && c < m.Columns;
        if (inside)
          one[i] = m.At(r, c);
      }
      for (size_t i = 0; i < args.size(); ++i) // (Functions may take theirs apart.)
        if (std::find(lifted.begin(), lifted.end(), i) == lifted.end())
          one[i] = args[i];
      Value v = inside ? run(one) : Value(Fault::NA);
      if (v.Is(Kind::Cells))
        v = v.Where.size() == 1 ? Read(v.Where[0].Sheet, {v.Where[0].Where.Row0, v.Where[0].Where.Column0}) : Value(Fault::Value);
      if (v.Is(Kind::Array))
        v = Value(v.Many->Cells.empty() ? Value() : v.Many->Cells[0]);
      out->At(y, x) = std::move(v);
    }
  return Value::Of(out);
}

std::optional<Value> Calculator::Evaluate(const std::string &formula, uint32_t sheet, CellRef base, CellRef at, bool arrays, bool *spread) {
  const std::string name = std::to_string(sheet) + "/" + std::to_string(base.Row) + "/" + std::to_string(base.Column) + "/" + formula;
  if (m_Loose.size() > 20000)
    m_Loose.clear();
  const auto [it, isNew] = m_Loose.try_emplace(name);
  if (isNew) {
    std::string error;
    it->second = ReadFormula(formula, {m_Book, sheet, base}, error);
  }
  const std::shared_ptr<const Program> program = it->second;
  if (!program || !program->Known)
    return {};
  Frame f{*this, sheet, at, base, arrays, arrays, spread};
  return Work(program->Root, f);
}

void Calculator::Forget() {
  m_Programs.clear();
  m_Loose.clear();
  if (!m_Prepared)
    return;
  m_Prepared = false;
  m_Formulas.clear();
  m_ByCell.clear();
  m_Volatile.clear();
  m_Ranges.clear();
  m_Singles.clear();
  m_Others.clear();
  m_Tiles.clear();
  m_Large.clear();
  Prepare();
}

// ---------------------------------------------------------------------------
// What depends on what

std::shared_ptr<const Program> Calculator::ProgramOf(uint32_t sheet, const Cell &cell) {
  if (m_Programs.size() < m_Book.Sheets.size())
    m_Programs.resize(m_Book.Sheets.size());
  const Sheet &s = m_Book.Sheets[sheet];
  if (!cell.Formula || cell.Formula >= s.Formulas.size())
    return nullptr;
  uint32_t index = cell.Formula;
  if (s.Formulas[index].Shared >= 0 && s.Formulas[index].Text.empty())
    index = static_cast<uint32_t>(s.Formulas[index].Shared);
  auto [it, isNew] = m_Programs[sheet].try_emplace(index);
  if (isNew) {
    std::string error;
    it->second = ReadFormula(s.Formulas[index].Text, {m_Book, sheet, s.Formulas[index].At}, error);
  }
  return it->second;
}

void Calculator::Collect(const Node &n, const Formula &formula, CellRef base, uint32_t sheet, std::vector<Area> &out) const {
  if (n.Type == Node::Kind::Ref) {
    Frame f{const_cast<Calculator &>(*this), sheet, formula.Where.At, base};
    const Value v = CellsOf(n.Ref, f);
    if (v.Is(Kind::Cells))
      out.insert(out.end(), v.Where.begin(), v.Where.end());
    return;
  }
  if (n.Type == Node::Kind::Name) {
    Collect(n.Named->Root, formula, n.Named->Base, sheet, out);
    return;
  }
  const size_t before = out.size();
  for (size_t i = 0; i < n.Args.size(); ++i) {
    // Where a cell is doesn't depend on what's in it.
    if (n.Type == Node::Kind::Call && n.What && n.What->Takes[std::min(i, std::strlen(n.What->Takes) - 1)] == 'p')
      continue;
    Collect(n.Args[i], formula, base, sheet, out);
  }
  if (n.Type == Node::Kind::Range)
    for (size_t i = before + 1; i < out.size(); ++i)
      if (out[i].Sheet == out[before].Sheet) {
        CellRange &w = out[before].Where;
        const CellRange &o = out[i].Where;
        w = {std::min(w.Row0, o.Row0), std::min(w.Column0, o.Column0), std::max(w.Row1, o.Row1), std::max(w.Column1, o.Column1)};
      }
  // F2#: every cell its answer is spread to.
  if (n.Type == Node::Kind::Call && n.What && std::strcmp(n.What->Name, "ANCHORARRAY") == 0)
    for (size_t i = before; i < out.size(); ++i)
      out[i].Where = m_Book.Sheets[out[i].Sheet].SpreadFrom({out[i].Where.Row0, out[i].Where.Column0});
  // A pivot table's values come from all of it.
  if (n.Type == Node::Kind::Call && n.What && std::strcmp(n.What->Name, "GETPIVOTDATA") == 0)
    for (size_t i = before; i < out.size(); ++i)
      for (const Pivot &p : m_Book.Pivots)
        if (p.Sheet == out[i].Sheet && p.Where.Contains({out[i].Where.Row0, out[i].Where.Column0})) {
          out[i].Where = p.Where;
          break;
        }
}

uint32_t Calculator::RangeOf(const Area &a) {
  const CellRange &w = a.Where;
  const bool single = w.Row0 == w.Row1 && w.Column0 == w.Column1;
  const uint32_t next = static_cast<uint32_t>(m_Ranges.size());
  if (single) {
    const auto [it, isNew] = m_Singles.emplace(Key(a.Sheet, {w.Row0, w.Column0}), next);
    if (isNew)
      m_Ranges.push_back({a, {}});
    return it->second;
  }
  std::string name(reinterpret_cast<const char *>(&a), sizeof a);
  const auto [it, isNew] = m_Others.emplace(std::move(name), next);
  if (!isNew)
    return it->second;
  m_Ranges.push_back({a, {}});
  const uint64_t tiles = uint64_t((w.Row1 >> 7) - (w.Row0 >> 7) + 1) * ((w.Column1 >> 3) - (w.Column0 >> 3) + 1);
  if (tiles > 512) {
    m_Large.push_back(next);
  } else {
    for (uint32_t r = w.Row0 >> 7; r <= w.Row1 >> 7; ++r)
      for (uint32_t c = w.Column0 >> 3; c <= w.Column1 >> 3; ++c)
        m_Tiles[Key(a.Sheet, {r, c})].push_back(next);
  }
  return next;
}

template <typename F> void Calculator::RangesWith(uint32_t sheet, CellRef at, F &&f) {
  if (const auto it = m_Singles.find(Key(sheet, at)); it != m_Singles.end())
    f(it->second);
  if (const auto it = m_Tiles.find(Key(sheet, {at.Row >> 7, at.Column >> 3})); it != m_Tiles.end())
    for (uint32_t r : it->second)
      if (m_Ranges[r].Where.Where.Contains(at))
        f(r);
  for (uint32_t r : m_Large)
    if (m_Ranges[r].Where.Sheet == sheet && m_Ranges[r].Where.Where.Contains(at))
      f(r);
}

uint32_t Calculator::AddFormula(const Place &place, const Cell &cell) {
  const uint32_t index = static_cast<uint32_t>(m_Formulas.size());
  Formula formula;
  formula.Where = place;
  formula.What = ProgramOf(place.Sheet, cell);
  formula.Alive = true;
  const XLSX::Formula &text = m_Book.Sheets[place.Sheet].Formulas[cell.Formula];
  formula.Fills = text.Array ? text.Fills : CellRange{place.At.Row, place.At.Column, place.At.Row, place.At.Column};
  if (formula.What) {
    std::vector<Area> uses;
    Collect(formula.What->Root, formula, formula.What->Base, place.Sheet, uses);
    for (const Area &a : uses) {
      const uint32_t r = RangeOf(a);
      if (std::find(formula.Uses.begin(), formula.Uses.end(), r) != formula.Uses.end())
        continue;
      formula.Uses.push_back(r);
      m_Ranges[r].Users.push_back(index);
    }
    if (formula.What->Volatile)
      m_Volatile.push_back(index);
  }
  m_ByCell[Key(place.Sheet, place.At)] = index;
  m_Formulas.push_back(std::move(formula));
  return index;
}

void Calculator::Unlink(uint32_t index) {
  Formula &formula = m_Formulas[index];
  for (uint32_t r : formula.Uses)
    std::erase(m_Ranges[r].Users, index);
  std::erase(m_Volatile, index);
  m_ByCell.erase(Key(formula.Where.Sheet, formula.Where.At));
  formula = {};
}

void Calculator::Prepare() {
  if (std::exchange(m_Prepared, true))
    return;
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i)
    for (const Row &row : m_Book.Sheets[i].Rows)
      for (const Cell &cell : row.Cells)
        if (cell.Formula)
          AddFormula({i, {row.Index, cell.Column}}, cell);
}

void Calculator::FormulaChanged(const Place &place) {
  if (const auto it = m_ByCell.find(Key(place.Sheet, place.At)); it != m_ByCell.end())
    Unlink(it->second);
  if (const Cell *cell = m_Book.Sheets[place.Sheet].CellAt(place.At); cell && cell->Formula)
    AddFormula(place, *cell);
}

void Calculator::Store(uint32_t sheet, CellRef at, const Value &v) {
  Sheet &s = m_Book.Sheets[sheet];
  const Cell *was = s.CellAt(at);
  Cell now = was ? *was : Cell{};
  now.Column = static_cast<uint16_t>(at.Column);
  now.Text = 0;
  now.Number = 0;
  std::string text;
  switch (v.Type) {
  case Kind::Number: now.Kind = CellKind::Number, now.Number = v.Number; break;
  case Kind::Bool: now.Kind = CellKind::Bool, now.Number = v.Number; break;
  case Kind::Text: now.Kind = CellKind::Text, text = v.Text; break;
  case Kind::Error: now.Kind = CellKind::Error, text = FaultText(v.Error); break;
  default: now.Kind = CellKind::Number; // An empty cell is 0
  }
  if (now.Kind == CellKind::Text || now.Kind == CellKind::Error) {
    if (was && was->Kind == now.Kind && m_Book.Texts[was->Text].Text == text) {
      return;
    }
    now.Text = m_Book.TextId(text);
  }
  if (was && was->Kind == now.Kind && was->Number == now.Number && was->Text == now.Text)
    return;
  const std::optional<Cell> before = was ? std::optional<Cell>(*was) : std::nullopt;
  s.Put(at, now);
  if (Changed)
    Changed(sheet, at, before);
}

void Calculator::WorkOut(uint32_t index) {
  if (!m_Working.insert(index).second)
    return; // Going round in a circle by INDIRECT
  const Formula formula = m_Formulas[index];
  const Place at = formula.Where;
  if (m_Working.size() < size_t(DeepestWork) && formula.What && formula.What->Known) {
    const Cell *cell = m_Book.Sheets[at.Sheet].CellAt(at.At);
    const XLSX::Formula text = cell && cell->Formula ? m_Book.Sheets[at.Sheet].Formulas[cell->Formula] : XLSX::Formula{};
    Frame f{*this, at.Sheet, at.At, formula.What->Base, text.Array, text.Array};
    Value v = Work(formula.What->Root, f);
    if (text.Array) {
      auto m = v.Is(Kind::Cells) || v.Is(Kind::Array) ? Spread(v) : nullptr;
      CellRange fills = formula.Fills;
      if (text.Spills) {
        // As many cells as it has values, if they're free.
        const uint32_t rows = m ? m->Rows : 1, columns = m ? m->Columns : 1;
        CellRange wanted{at.At.Row, at.At.Column, std::min(at.At.Row + rows - 1, LastRow), std::min(at.At.Column + columns - 1, LastColumn)};
        Sheet &s = m_Book.Sheets[at.Sheet];
        bool room = true;
        for (auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), wanted.Row0, [](const Row &r, uint32_t i) { return r.Index < i; });
             row != s.Rows.end() && row->Index <= wanted.Row1 && room; ++row)
          for (const Cell &c : row->Cells)
            if (const CellRef here{row->Index, c.Column}; wanted.Contains(here) && !(here == at.At) && !fills.Contains(here) &&
                                                          (c.Kind != CellKind::Empty || c.Formula))
              room = false;
        if (!room) {
          v = Fault::Spill;
          m.reset();
          wanted = {at.At.Row, at.At.Column, at.At.Row, at.At.Column};
        }
        // What it filled and no longer does.
        for (uint32_t r = fills.Row0; r <= fills.Row1; ++r)
          for (uint32_t c = fills.Column0; c <= fills.Column1; ++c)
            if (!wanted.Contains({r, c}))
              if (const Cell *old = s.CellAt({r, c}); old && old->Kind != CellKind::Empty && !old->Formula) {
                const std::optional<Cell> before = *old;
                Cell empty = *old;
                empty.Kind = CellKind::Empty;
                empty.Number = 0, empty.Text = 0;
                s.Put({r, c}, empty);
                if (Changed)
                  Changed(at.Sheet, {r, c}, before);
              }
        fills = wanted;
        m_Formulas[index].Fills = fills;
        if (const Cell *own = m_Book.Sheets[at.Sheet].CellAt(at.At); own && own->Formula) {
          CellRange &to = m_Book.Sheets[at.Sheet].Formulas[own->Formula].Fills;
          const CellRange was = to;
          to = fills;
          if (!(was == fills) && Refilled)
            Refilled(at.Sheet, own->Formula, was);
        }
      }
      for (uint32_t r = fills.Row0; r <= fills.Row1; ++r)
        for (uint32_t c = fills.Column0; c <= fills.Column1; ++c) {
          if (!m) {
            Store(at.Sheet, {r, c}, v);
            continue;
          }
          const uint32_t y = m->Rows == 1 ? 0 : r - fills.Row0, x = m->Columns == 1 ? 0 : c - fills.Column0;
          Store(at.Sheet, {r, c}, y < m->Rows && x < m->Columns ? m->At(y, x) : Value(Fault::NA));
        }
    } else {
      v = Single(std::move(v), f);
      if (v.Is(Kind::Array))
        v = Value(v.Many->Cells.empty() ? Value() : v.Many->Cells[0]);
      Store(at.Sheet, at.At, v);
    }
  }
  m_Waiting.erase(Key(at.Sheet, at.At));
  m_Working.erase(index);
}

std::vector<Calculator::Place> Calculator::Update(const std::vector<Place> &changed) {
  Prepare();
  m_Lookups.clear();
  m_Places.clear();
  // Every formula that depends on them, and what each still waits for.
  std::unordered_map<uint32_t, uint32_t> waits, ranges; // How many, by formula and by range
  std::deque<uint32_t> next;
  auto dirty = [&](uint32_t formula) {
    if (waits.emplace(formula, 0).second)
      next.push_back(formula);
  };
  auto reach = [&](uint32_t sheet, CellRef at, bool counted) {
    RangesWith(sheet, at, [&](uint32_t r) {
      const auto [it, isNew] = ranges.emplace(r, 0);
      if (counted)
        ++it->second;
      if (isNew)
        for (uint32_t user : m_Ranges[r].Users) {
          dirty(user);
          ++waits[user];
        }
    });
  };
  for (const Place &p : changed) {
    if (const auto it = m_ByCell.find(Key(p.Sheet, p.At)); it != m_ByCell.end())
      dirty(it->second);
    reach(p.Sheet, p.At, false);
  }
  for (uint32_t v : m_Volatile)
    dirty(v);
  auto cells = [&](uint32_t formula, auto &&each) {
    const Formula &f = m_Formulas[formula];
    for (uint32_t r = f.Fills.Row0; r <= f.Fills.Row1; ++r)
      for (uint32_t c = f.Fills.Column0; c <= f.Fills.Column1; ++c)
        each(f.Where.Sheet, CellRef{r, c});
  };
  std::vector<uint32_t> all;
  while (!next.empty()) {
    const uint32_t formula = next.front();
    next.pop_front();
    all.push_back(formula);
    cells(formula, [&](uint32_t sheet, CellRef at) { reach(sheet, at, true); });
  }
  for (uint32_t formula : all)
    m_Waiting[Key(m_Formulas[formula].Where.Sheet, m_Formulas[formula].Where.At)] = formula;
  std::deque<uint32_t> ready;
  auto settled = [&](uint32_t r) {
    for (uint32_t user : m_Ranges[r].Users)
      if (--waits[user] == 0)
        ready.push_back(user);
  };
  // (Those with nothing to wait for first; settling others adds more.)
  for (uint32_t formula : all)
    if (waits[formula] == 0)
      ready.push_back(formula);
  std::vector<uint32_t> free;
  for (const auto &[r, n] : ranges)
    if (n == 0)
      free.push_back(r);
  for (uint32_t r : free)
    settled(r);
  std::unordered_set<uint32_t> done;
  std::vector<Place> spilled;
  while (!ready.empty()) {
    const uint32_t formula = ready.front();
    ready.pop_front();
    if (!done.insert(formula).second)
      continue;
    // The ranges its cells were in when they were counted.
    std::vector<uint32_t> in;
    const CellRange before = m_Formulas[formula].Fills;
    cells(formula, [&](uint32_t sheet, CellRef at) { RangesWith(sheet, at, [&](uint32_t r) { in.push_back(r); }); });
    if (m_Waiting.count(Key(m_Formulas[formula].Where.Sheet, m_Formulas[formula].Where.At)))
      WorkOut(formula);
    const CellRange after = m_Formulas[formula].Fills;
    if (!(before == after))
      for (uint32_t r = after.Row0; r <= after.Row1; ++r)
        for (uint32_t c = after.Column0; c <= after.Column1; ++c)
          if (!before.Contains({r, c}))
            spilled.push_back({m_Formulas[formula].Where.Sheet, {r, c}});
    for (uint32_t r : in)
      if (--ranges[r] == 0)
        settled(r);
  }
  std::vector<Place> circle;
  for (uint32_t formula : all)
    if (!done.count(formula))
      circle.push_back(m_Formulas[formula].Where);
  m_Waiting.clear();
  m_Working.clear();
  m_Lookups.clear();
  m_Places.clear();
  // What depends on cells an answer newly spread to.
  if (!spilled.empty() && m_Depth < 8) {
    ++m_Depth;
    const auto more = Update(spilled);
    --m_Depth;
    circle.insert(circle.end(), more.begin(), more.end());
  }
  return circle;
}

std::vector<Calculator::Place> Calculator::UpdateAll() {
  Prepare();
  std::vector<Place> all;
  for (const Formula &f : m_Formulas)
    if (f.Alive)
      all.push_back(f.Where);
  return Update(all);
}

bool Calculator::FillMissing() {
  std::vector<Place> missing;
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i)
    for (const Row &row : m_Book.Sheets[i].Rows)
      for (const Cell &cell : row.Cells)
        if (cell.Formula && cell.Kind == CellKind::Empty)
          missing.push_back({i, {row.Index, cell.Column}});
  if (missing.empty())
    return false;
  Update(missing);
  return true;
}

} // namespace XLSX
