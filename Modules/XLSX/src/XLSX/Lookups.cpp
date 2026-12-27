// Functions that find things: cells by what's in them, and cells by where
// they are. And those that put arrays in order or together.
#include "XLSX/FunctionHelp.h"

#include <algorithm>
#include <set>

namespace XLSX {

static constexpr uint32_t LastRow = 1048575, LastColumn = 16383;

static Value CellsAt(uint32_t sheet, const CellRange &where) {
  Value v;
  v.Type = Kind::Cells;
  v.Where = {{sheet, where}};
  return v;
}

namespace {

// A row or a column of values to look through: cells, or an array's.
struct Strip {
  Calculator &C;
  std::optional<Area> Cells;
  std::shared_ptr<Matrix> Many;
  bool Down = true;
  uint32_t Fixed = 0, Count = 0; // The column of an array gone down, say

  Strip(Calculator &c, const Value &v, bool down, uint32_t fixed = 0) : C(c), Down(down), Fixed(fixed) {
    if (v.IsError())
      throw v.Error;
    if (v.Is(Kind::Cells)) {
      if (v.Where.size() != 1)
        throw Fault::Value;
      Cells = v.Where[0];
      CellRange &w = Cells->Where;
      if (down)
        w.Column0 = w.Column1 = w.Column0 + fixed;
      else
        w.Row0 = w.Row1 = w.Row0 + fixed;
      Count = down ? w.Row1 - w.Row0 + 1 : w.Column1 - w.Column0 + 1;
      // No further than there's anything.
      const Sheet &s = c.Book().Sheets[Cells->Sheet];
      const uint32_t used = down ? (s.UsedRows > w.Row0 ? s.UsedRows - w.Row0 : 1) : (s.UsedColumns > w.Column0 ? s.UsedColumns - w.Column0 : 1);
      Count = std::min(Count, used);
    } else {
      Many = c.Spread(v);
      Count = down ? Many->Rows : Many->Columns;
    }
  }
  Value At(uint32_t i) const {
    if (Cells)
      return C.Read(Cells->Sheet, Down ? CellRef{Cells->Where.Row0 + i, Cells->Where.Column0} : CellRef{Cells->Where.Row0, Cells->Where.Column0 + i});
    return Down ? Many->At(i, Fixed) : Many->At(Fixed, i);
  }
  int64_t Exact(const Value &wanted) const {
    if (Cells)
      return C.FindExact(wanted, *Cells);
    const Value look = wanted.IsBlank() ? Value(0.0) : wanted;
    for (uint32_t i = 0; i < Count; ++i)
      if (const Value v = At(i); v.Type == look.Type && C.Compare(v, look) == 0)
        return i;
    return -1;
  }
  int64_t Like(const std::string &pattern, bool last = false) const {
    const std::string low = Folded(pattern);
    for (uint32_t n = 0; n < Count; ++n) {
      const uint32_t i = last ? Count - 1 - n : n;
      if (const Value v = At(i); v.Is(Kind::Text) && Wild(low, Folded(v.Text)))
        return i;
    }
    return -1;
  }
  // The last not after wanted, in a line in order (as halving it finds it).
  int64_t Sorted(const Value &wanted, bool falling = false) const {
    const Value look = wanted.IsBlank() ? Value(0.0) : wanted;
    int64_t low = 0, high = int64_t(Count) - 1, found = -1;
    while (low <= high) {
      const int64_t mid = (low + high) / 2;
      int64_t at = mid;
      Value v = At(static_cast<uint32_t>(at));
      while (v.Type != look.Type && at < high) // Other kinds are stepped over
        v = At(static_cast<uint32_t>(++at));
      if (v.Type != look.Type) {
        high = mid - 1;
        continue;
      }
      const int k = C.Compare(v, look) * (falling ? -1 : 1);
      if (k <= 0) {
        found = at, low = at + 1;
        if (k == 0 && falling)
          break;
      } else {
        high = mid - 1;
      }
    }
    return found;
  }
  // XLOOKUP's and XMATCH's: how is 0, -1 (or the next smaller), 1 (or the
  // next larger) or 2 (wildcards); order 1, -1 (from the end), or 2 and -2
  // for a line in order.
  int64_t Find(const Value &wanted, int how, int order) const {
    if (how == 2 && wanted.Is(Kind::Text) && HasWild(wanted.Text))
      return Like(wanted.Text, order < 0);
    if ((how == 0 || how == 2) && order != -1)
      return Exact(wanted);
    const Value look = wanted.IsBlank() ? Value(0.0) : wanted;
    int64_t best = -1;
    Value near;
    for (uint32_t n = 0; n < Count; ++n) {
      const uint32_t i = order == -1 ? Count - 1 - n : n;
      const Value v = At(i);
      if (v.Type != look.Type)
        continue;
      const int k = C.Compare(v, look);
      if (k == 0)
        return i;
      if ((how == -1 && k < 0 && (best < 0 || C.Compare(v, near) > 0)) || (how == 1 && k > 0 && (best < 0 || C.Compare(v, near) < 0)))
        best = i, near = v;
    }
    return best;
  }
};

} // namespace

// One cell of some, or a whole row or column (0) of them.
static Value Part(Calculator &c, const Value &v, double row, double column) {
  if (v.IsError())
    return v;
  if (row < 0 || column < 0)
    return Fault::Value;
  if (v.Is(Kind::Cells)) {
    CellRange w = v.Where[0].Where;
    if (row > double(w.Row1 - w.Row0) + 1 || column > double(w.Column1 - w.Column0) + 1)
      return Fault::Ref;
    if (row >= 1)
      w.Row0 = w.Row1 = w.Row0 + static_cast<uint32_t>(row) - 1;
    if (column >= 1)
      w.Column0 = w.Column1 = w.Column0 + static_cast<uint32_t>(column) - 1;
    return CellsAt(v.Where[0].Sheet, w);
  }
  const auto m = c.Spread(v);
  if (row > m->Rows || column > m->Columns)
    return Fault::Ref;
  const uint32_t r = static_cast<uint32_t>(row), k = static_cast<uint32_t>(column);
  if (r && k)
    return m->At(r - 1, k - 1);
  if (!r && !k)
    return v;
  return MatrixOf(r ? 1 : m->Rows, k ? 1 : m->Columns, [&](uint32_t y, uint32_t x) { return m->At(r ? r - 1 : y, k ? k - 1 : x); });
}

template <bool Down> static Value TableLookup(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  if (a[1].IsError())
    return a[1];
  const double at = in.Whole(2);
  double most = 0;
  if (a[1].Is(Kind::Cells)) {
    const CellRange &w = in.Where(1).Where;
    most = Down ? w.Column1 - w.Column0 + 1 : w.Row1 - w.Row0 + 1;
  } else {
    const auto m = in.Many(1);
    most = Down ? m->Columns : m->Rows;
  }
  if (at < 1)
    return Fault::Value;
  if (at > most)
    return Fault::Ref;
  const Strip line(in.C, a[1], Down);
  const bool near = a.size() < 4 || in.Truth(3);
  const int64_t i = near ? line.Sorted(a[0]) : a[0].Is(Kind::Text) && HasWild(a[0].Text) ? line.Like(a[0].Text) : line.Exact(a[0]);
  if (i < 0)
    return Fault::NA;
  return in.C.Single(Part(in.C, a[1], Down ? double(i) + 1 : at, Down ? at : double(i) + 1), f);
}

static void Shape(In &in, size_t i, uint32_t &rows, uint32_t &columns) {
  if (in.A[i].Is(Kind::Cells)) {
    const CellRange &w = in.Where(i).Where;
    rows = w.Row1 - w.Row0 + 1, columns = w.Column1 - w.Column0 + 1;
  } else {
    if (in.A[i].IsError())
      throw in.A[i].Error;
    const auto m = in.Many(i);
    rows = m->Rows, columns = m->Columns;
  }
}

static Value LookupOld(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  uint32_t rows = 0, columns = 0;
  Shape(in, 1, rows, columns);
  const bool down = rows >= columns;
  const int64_t i = Strip(in.C, a[1], down).Sorted(a[0]);
  if (i < 0)
    return Fault::NA;
  if (!in.Has(2)) // The last row or column of the table
    return in.C.Single(Part(in.C, a[1], down ? double(i) + 1 : rows, down ? columns : double(i) + 1), f);
  Shape(in, 2, rows, columns);
  if (rows != 1 && columns != 1)
    return Fault::NA;
  return in.C.Single(Part(in.C, a[2], columns == 1 ? double(i) + 1 : 1, columns == 1 ? 1 : double(i) + 1), f);
}

static Value Match(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  uint32_t rows = 0, columns = 0;
  Shape(in, 1, rows, columns);
  if (rows != 1 && columns != 1)
    return Fault::NA;
  const Strip line(in.C, a[1], columns == 1);
  const double how = a.size() > 2 ? in.Num(2) : 1; // (Left out after a comma it's 0.)
  const int64_t i = how == 0 ? (a[0].Is(Kind::Text) && HasWild(a[0].Text) ? line.Like(a[0].Text) : line.Exact(a[0])) : line.Sorted(a[0], how < 0);
  return i < 0 ? Value(Fault::NA) : Value(double(i) + 1);
}

static Value XMatch(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  uint32_t rows = 0, columns = 0;
  Shape(in, 1, rows, columns);
  if (rows != 1 && columns != 1)
    return Fault::Value;
  const int64_t i = Strip(in.C, a[1], columns == 1).Find(a[0], static_cast<int>(in.Whole(2, 0)), static_cast<int>(in.Whole(3, 1)));
  return i < 0 ? Value(Fault::NA) : Value(double(i) + 1);
}

static Value XLookup(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  uint32_t rows = 0, columns = 0, outRows = 0, outColumns = 0;
  Shape(in, 1, rows, columns);
  Shape(in, 2, outRows, outColumns);
  if (rows != 1 && columns != 1)
    return Fault::Value;
  // (One cell to look in: as the results lie.)
  const bool down = rows == 1 && columns == 1 ? outRows == 1 : columns == 1;
  if (down ? rows != outRows : columns != outColumns)
    return Fault::Value;
  const int64_t i = Strip(in.C, a[1], down).Find(a[0], static_cast<int>(in.Whole(4, 0)), static_cast<int>(in.Whole(5, 1)));
  if (i < 0)
    return in.Has(3) ? a[3] : Value(Fault::NA);
  return Part(in.C, a[2], down ? double(i) + 1 : 0, down ? 0 : double(i) + 1);
}

static Value Index(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  Value from = a[0];
  if (from.Is(Kind::Cells)) {
    const double area = in.Whole(3, 1);
    if (area < 1 || area > double(from.Where.size()))
      return Fault::Ref;
    from.Where = {from.Where[static_cast<size_t>(area) - 1]};
  }
  uint32_t rows = 0, columns = 0;
  {
    Args one{from};
    In first(f, one);
    Shape(first, 0, rows, columns);
  }
  double row = in.Whole(1, 0), column = in.Whole(2, 0);
  if (a.size() == 2 && rows == 1) // A row's: the number is the column
    column = row, row = 1;
  else if (a.size() == 2 && columns == 1)
    column = 1;
  return Part(in.C, from, row, column);
}

static Value Offset(Frame &f, Args &a) {
  In in(f, a);
  const Area &from = in.Where(0);
  const double row = double(from.Where.Row0) + in.Whole(1, 0), column = double(from.Where.Column0) + in.Whole(2, 0);
  double height = in.Whole(3, double(from.Where.Row1 - from.Where.Row0) + 1), width = in.Whole(4, double(from.Where.Column1 - from.Where.Column0) + 1);
  if (height == 0 || width == 0)
    return Fault::Ref;
  const double r0 = height < 0 ? row + height + 1 : row, c0 = width < 0 ? column + width + 1 : column;
  height = std::fabs(height), width = std::fabs(width);
  if (r0 < 0 || c0 < 0 || r0 + height - 1 > LastRow || c0 + width - 1 > LastColumn)
    return Fault::Ref;
  return CellsAt(from.Sheet, {static_cast<uint32_t>(r0), static_cast<uint32_t>(c0), static_cast<uint32_t>(r0 + height - 1), static_cast<uint32_t>(c0 + width - 1)});
}

// "R2C3", "R[-1]C": a cell by numbers, from the formula's own.
static std::optional<CellRef> NumberedCell(const std::string &s, size_t &i, CellRef at) {
  auto one = [&](char letter, uint32_t own) -> std::optional<int64_t> {
    if (i >= s.size() || (s[i] | 32) != letter)
      return {};
    ++i;
    const bool relative = i < s.size() && s[i] == '[';
    i += relative;
    char *end = nullptr;
    const long n = std::strtol(s.c_str() + i, &end, 10);
    const bool said = end != s.c_str() + i;
    i = static_cast<size_t>(end - s.c_str());
    if (relative && (i >= s.size() || s[i++] != ']'))
      return {};
    return relative ? own + n : said ? n - 1 : int64_t(own);
  };
  const auto row = one('r', at.Row);
  const auto column = row ? one('c', at.Column) : std::nullopt;
  if (!row || !column || *row < 0 || *column < 0 || *row > LastRow || *column > LastColumn)
    return {};
  return CellRef{static_cast<uint32_t>(*row), static_cast<uint32_t>(*column)};
}

static Value Indirect(Frame &f, Args &a) {
  In in(f, a);
  std::string text = in.Text(0);
  if (!in.Truth(1, true)) {
    uint32_t sheet = f.Sheet;
    if (const size_t mark = text.rfind('!'); mark != std::string::npos) {
      std::string name = text.substr(0, mark);
      if (name.size() > 1 && name.front() == '\'')
        name = name.substr(1, name.size() - 2);
      text = text.substr(mark + 1);
      sheet = UINT32_MAX;
      for (uint32_t i = 0; i < in.C.Book().Sheets.size(); ++i)
        if (Folded(in.C.Book().Sheets[i].Name) == Folded(name))
          sheet = i;
    }
    size_t i = 0;
    const auto first = NumberedCell(text, i, f.At);
    auto last = first;
    if (first && i < text.size() && text[i] == ':')
      last = NumberedCell(text, ++i, f.At);
    if (!first || !last || i != text.size() || sheet == UINT32_MAX)
      return Fault::Ref;
    return CellsAt(sheet, {std::min(first->Row, last->Row), std::min(first->Column, last->Column), std::max(first->Row, last->Row), std::max(first->Column, last->Column)});
  }
  if (text.empty() || text.find('(') != std::string::npos)
    return Fault::Ref;
  const auto v = in.C.Evaluate(text, f.Sheet, f.At, f.At);
  return v && v->Is(Kind::Cells) ? *v : Value(Fault::Ref);
}

static Value Address(Frame &f, Args &a) {
  In in(f, a);
  const double row = in.Whole(0), column = in.Whole(1), kind = in.Whole(2, 1);
  if (row < 1 || column < 1 || row > LastRow + 1 || column > LastColumn + 1 || kind < 1 || kind > 4)
    return Fault::Value;
  const bool fixedRow = kind == 1 || kind == 2, fixedColumn = kind == 1 || kind == 3;
  std::string out;
  if (in.Has(4)) {
    const std::string sheet = in.Text(4);
    const bool plain = !sheet.empty() && std::all_of(sheet.begin(), sheet.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '.' || c >= 128; }) &&
                       !std::isdigit(static_cast<unsigned char>(sheet[0]));
    if (plain || sheet.empty()) {
      out = sheet + "!";
    } else {
      out = "'";
      for (char c : sheet)
        out += c == '\'' ? "''" : std::string(1, c);
      out += "'!";
    }
  }
  const std::string r = NumberText(row), c = NumberText(column);
  if (!in.Truth(3, true))
    return out + "R" + (fixedRow ? r : "[" + r + "]") + "C" + (fixedColumn ? c : "[" + c + "]");
  return out + (fixedColumn ? "$" : "") + DocumentCore::ColumnName(static_cast<uint32_t>(column) - 1) + (fixedRow ? "$" : "") + r;
}

// Rows of values as one, to tell them apart.
static std::string RowKey(Calculator &c, const Matrix &m, uint32_t at, bool columns) {
  std::string key;
  for (uint32_t i = 0; i < (columns ? m.Rows : m.Columns); ++i) {
    const Value &v = columns ? m.At(i, at) : m.At(at, i);
    key += std::to_string(static_cast<int>(v.IsBlank() ? Kind::Blank : v.Type)) + Folded(c.ToText(v)) + '\1';
  }
  return key;
}

static Value Picked(const Matrix &m, const std::vector<uint32_t> &which, bool columns) {
  if (which.empty())
    return Fault::Calc;
  return MatrixOf(columns ? m.Rows : static_cast<uint32_t>(which.size()), columns ? static_cast<uint32_t>(which.size()) : m.Columns,
                  [&](uint32_t r, uint32_t c) { return columns ? m.At(r, which[c]) : m.At(which[r], c); });
}

static Value Unique(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  const auto m = in.Many(0);
  const bool columns = in.Truth(1), once = in.Truth(2);
  std::unordered_map<std::string, int> counts;
  std::vector<std::string> keys;
  for (uint32_t i = 0; i < (columns ? m->Columns : m->Rows); ++i)
    ++counts[keys.emplace_back(RowKey(in.C, *m, i, columns))];
  std::vector<uint32_t> which;
  for (uint32_t i = 0; i < keys.size(); ++i)
    if (int &n = counts[keys[i]]; n > 0 && (!once || n == 1))
      which.push_back(i), n = 0;
  return Picked(*m, which, columns);
}

static Value Filter(Frame &f, Args &a) {
  In in(f, a);
  for (const Value *v : {&a[0], &a[1]})
    if (v->IsError())
      return *v;
  const auto m = in.Many(0), by = in.Many(1);
  const bool rows = by->Columns == 1 && by->Rows == m->Rows;
  if (!rows && !(by->Rows == 1 && by->Columns == m->Columns))
    return Fault::Value;
  std::vector<uint32_t> which;
  for (uint32_t i = 0; i < by->Cells.size(); ++i) {
    if (by->Cells[i].IsError())
      return by->Cells[i];
    if (in.Number(by->Cells[i]) != 0)
      which.push_back(i);
  }
  if (which.empty() && in.Has(2))
    return a[2];
  return Picked(*m, which, !rows);
}

// Empty cells go last whichever way.
static int Order(Calculator &c, const Value &a, const Value &b, bool falling) {
  if (a.IsBlank() || b.IsBlank())
    return int(a.IsBlank()) - int(b.IsBlank());
  if (a.IsError() || b.IsError())
    return int(a.IsError()) - int(b.IsError());
  const int k = c.Compare(a, b);
  return falling ? -k : k;
}

static Value Sort(Frame &f, Args &a) {
  In in(f, a);
  if (a[0].IsError())
    return a[0];
  const auto m = in.Many(0);
  const bool columns = in.Truth(3);
  std::vector<uint32_t> which(columns ? m->Columns : m->Rows), by;
  for (uint32_t i = 0; i < which.size(); ++i)
    which[i] = i;
  std::vector<bool> falling;
  const auto keys = in.Has(1) ? in.Many(1) : nullptr, ways = in.Has(2) ? in.Many(2) : nullptr;
  for (size_t i = 0; i < (keys ? keys->Cells.size() : 1); ++i) {
    const double k = keys ? std::trunc(in.Number(keys->Cells[i])) : 1;
    const double way = ways ? in.Number(ways->Cells[std::min(i, ways->Cells.size() - 1)]) : 1;
    if (k < 1 || k > (columns ? m->Rows : m->Columns) || (way != 1 && way != -1))
      return Fault::Value;
    by.push_back(static_cast<uint32_t>(k) - 1);
    falling.push_back(way < 0);
  }
  std::stable_sort(which.begin(), which.end(), [&](uint32_t p, uint32_t q) {
    for (size_t i = 0; i < by.size(); ++i)
      if (const int k = columns ? Order(in.C, m->At(by[i], p), m->At(by[i], q), falling[i]) : Order(in.C, m->At(p, by[i]), m->At(q, by[i]), falling[i]))
        return k < 0;
    return false;
  });
  return Picked(*m, which, columns);
}

static Value SortBy(Frame &f, Args &a) {
  In in(f, a);
  const auto m = in.Many(0);
  std::vector<std::shared_ptr<Matrix>> by;
  std::vector<bool> falling;
  for (size_t i = 1; i < a.size(); i += 2) {
    if (a[i].IsError())
      return a[i];
    by.push_back(in.Many(i));
    falling.push_back(i + 1 < a.size() && in.Num(i + 1, 1) < 0);
  }
  const bool columns = by[0]->Rows == 1 && m->Columns > 1 && by[0]->Columns == m->Columns;
  std::vector<uint32_t> which(columns ? m->Columns : m->Rows);
  for (const auto &one : by)
    if (one->Cells.size() != which.size())
      return Fault::Value;
  for (uint32_t i = 0; i < which.size(); ++i)
    which[i] = i;
  std::stable_sort(which.begin(), which.end(), [&](uint32_t p, uint32_t q) {
    for (size_t i = 0; i < by.size(); ++i)
      if (const int k = Order(in.C, by[i]->Cells[p], by[i]->Cells[q], falling[i]))
        return k < 0;
    return false;
  });
  return Picked(*m, which, columns);
}

template <bool Keep> static Value TakeDrop(Frame &f, Args &a) {
  In in(f, a);
  const auto m = in.Many(0);
  auto span = [&](size_t i, uint32_t count) {
    std::pair<uint32_t, uint32_t> all{0, count};
    if (!in.Has(i))
      return all;
    const double n = in.Whole(i);
    const uint32_t k = static_cast<uint32_t>(std::min(std::fabs(n), double(count)));
    if (Keep)
      return n >= 0 ? std::pair{0u, k} : std::pair{count - k, count};
    return n >= 0 ? std::pair{k, count} : std::pair{0u, count - k};
  };
  const auto [r0, r1] = span(1, m->Rows);
  const auto [c0, c1] = span(2, m->Columns);
  if (r0 >= r1 || c0 >= c1)
    return Fault::Calc;
  return MatrixOf(r1 - r0, c1 - c0, [&, r = r0, c = c0](uint32_t y, uint32_t x) { return m->At(r + y, c + x); });
}

template <bool Columns> static Value ChooseLines(Frame &f, Args &a) {
  In in(f, a);
  const auto m = in.Many(0);
  const double count = Columns ? m->Columns : m->Rows;
  std::vector<uint32_t> which;
  for (size_t i = 1; i < a.size(); ++i)
    for (const Value &v : in.Many(i)->Cells) {
      const double n = std::trunc(in.Number(v));
      if (n == 0 || std::fabs(n) > count)
        return Fault::Value;
      which.push_back(static_cast<uint32_t>(n > 0 ? n - 1 : count + n));
    }
  return Picked(*m, which, Columns);
}

template <bool Row> static Value ToLine(Frame &f, Args &a) {
  In in(f, a);
  const auto m = in.Many(0);
  const int without = static_cast<int>(in.Whole(1, 0));
  const bool byColumn = in.Truth(2);
  std::vector<Value> out;
  for (uint32_t i = 0; i < m->Cells.size(); ++i) {
    const Value &v = byColumn ? m->At(i % m->Rows, i / m->Rows) : m->Cells[i];
    if (((without & 1) && v.IsBlank()) || ((without & 2) && v.IsError()))
      continue;
    out.push_back(v);
  }
  if (out.empty())
    return Fault::Calc;
  const uint32_t n = static_cast<uint32_t>(out.size());
  return MatrixOf(Row ? 1 : n, Row ? n : 1, [&](uint32_t r, uint32_t c) { return out[Row ? c : r]; });
}

template <bool Rows> static Value Wrap(Frame &f, Args &a) {
  In in(f, a);
  const auto m = in.Many(0);
  const double by = in.Whole(1);
  if (m->Rows != 1 && m->Columns != 1)
    return Fault::Value;
  if (by < 1)
    return Fault::Num;
  const uint32_t n = static_cast<uint32_t>(m->Cells.size()), k = static_cast<uint32_t>(std::min(by, double(n))), lines = (n + k - 1) / k;
  const Value fill = in.Has(2) ? a[2] : Value(Fault::NA);
  return MatrixOf(Rows ? lines : k, Rows ? k : lines, [&](uint32_t r, uint32_t c) {
    const uint32_t i = Rows ? r * k + c : c * k + r;
    return i < n ? m->Cells[i] : fill;
  });
}

template <bool Down> static Value Stack(Frame &f, Args &a) {
  In in(f, a);
  std::vector<std::shared_ptr<Matrix>> all;
  uint32_t rows = 0, columns = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    all.push_back(in.Many(i));
    rows = Down ? rows + all.back()->Rows : std::max(rows, all.back()->Rows);
    columns = Down ? std::max(columns, all.back()->Columns) : columns + all.back()->Columns;
  }
  auto out = std::make_shared<Matrix>(rows, columns);
  std::fill(out->Cells.begin(), out->Cells.end(), Value(Fault::NA));
  uint32_t at = 0;
  for (const auto &m : all) {
    for (uint32_t r = 0; r < m->Rows; ++r)
      for (uint32_t c = 0; c < m->Columns; ++c)
        out->At(Down ? at + r : r, Down ? c : at + c) = m->At(r, c);
    at += Down ? m->Rows : m->Columns;
  }
  return Value::Of(out);
}

// A field of what a cell stands for: a currency's price, a stock's name.
static Value FieldValue(Frame &f, Args &a) {
  In in(f, a);
  const Workbook &book = in.C.Book();
  const Area &w = in.Where(0);
  const Cell *cell = book.Sheets[w.Sheet].CellAt({w.Where.Row0, w.Where.Column0});
  const auto it = cell && cell->Kind == CellKind::Text ? book.Rich.find(cell->Text) : book.Rich.end();
  if (it == book.Rich.end())
    return Fault::Value;
  const std::string wanted = Folded(in.Text(1));
  for (const RichField &field : it->second) {
    if (Folded(field.Name) != wanted)
      continue;
    if (field.Type == 's')
      return field.Text;
    if (field.Type == 'b')
      return Value::Truth(field.Number != 0);
    if (field.Type == 'e')
      return FaultOf(field.Text).value_or(Fault::Value);
    return field.Number;
  }
  return Fault::Value; // (Excel's own is #FIELD!)
}

// What a pivot table shows for some of its fields' items. Its rows and
// columns each say which items they're of; what's wanted is the one of
// just those, which is a subtotal or the total when some fields aren't
// named.
Value PivotValue(Calculator &calc, const Area &in, const std::string &data, const std::vector<std::pair<std::string, Value>> &items) {
  for (const Pivot &p : calc.Book().Pivots) {
    if (p.Sheet != in.Sheet || !p.Where.Contains({in.Where.Row0, in.Where.Column0}))
      continue;
    // The data field, by its name or its column's.
    int field = -1;
    const std::string low = Folded(data);
    for (size_t i = 0; i < p.Data.size(); ++i)
      if (Folded(p.Data[i].Name) == low)
        field = static_cast<int>(i);
    for (size_t i = 0; i < p.Data.size() && field < 0; ++i)
      if (p.Data[i].Field < p.Fields.size() && Folded(p.Fields[p.Data[i].Field].Name) == low)
        field = static_cast<int>(i);
    if (field < 0)
      return Fault::Ref;
    // Each wanted item, as the pivot table numbers it.
    std::map<int, std::set<int>> wanted;
    for (const auto &[name, value] : items) {
      int which = -1;
      for (size_t i = 0; i < p.Fields.size(); ++i)
        if (Folded(p.Fields[i].Name) == Folded(name))
          which = static_cast<int>(i);
      if (which < 0)
        return Fault::Ref;
      const std::vector<std::string> &all = p.Fields[static_cast<size_t>(which)].Items;
      const std::string text = Folded(calc.ToText(value));
      std::set<int> same;
      for (size_t i = 0; i < all.size(); ++i)
        if (Folded(all[i]) == text)
          same.insert(static_cast<int>(i));
      if (same.empty())
        return Fault::Ref;
      wanted[which] = std::move(same);
    }
    auto find = [&](const std::vector<int> &fields, const std::vector<Pivot::Line> &lines, bool hasData) -> int {
      int found = -1;
      for (size_t n = 0; n < lines.size(); ++n) {
        const Pivot::Line &line = lines[n];
        if (hasData && line.Data != field)
          continue;
        bool fits = true;
        for (size_t i = 0; i < fields.size() && fits; ++i) {
          if (fields[i] < 0)
            continue; // Where the data fields are
          const auto it = wanted.find(fields[i]);
          const int item = i < line.Items.size() ? line.Items[i] : -1;
          fits = it == wanted.end() ? item < 0 : it->second.count(item) > 0;
        }
        if (fits && (found < 0 || line.Total))
          found = static_cast<int>(n);
      }
      return found;
    };
    auto hasData = [](const std::vector<int> &fields) { return std::find(fields.begin(), fields.end(), -2) != fields.end(); };
    // One named that's in neither the rows nor the columns isn't to be had.
    for (const auto &[which, same] : wanted)
      if (std::find(p.RowFields.begin(), p.RowFields.end(), which) == p.RowFields.end() &&
          std::find(p.ColumnFields.begin(), p.ColumnFields.end(), which) == p.ColumnFields.end())
        return Fault::Ref;
    int row = p.Rows.empty() ? 0 : find(p.RowFields, p.Rows, hasData(p.RowFields));
    int column = p.Columns.empty() ? 0 : find(p.ColumnFields, p.Columns, hasData(p.ColumnFields));
    if (row < 0 || column < 0)
      return Fault::Ref;
    const CellRef at{p.Where.Row0 + p.FirstRow + static_cast<uint32_t>(row), p.Where.Column0 + p.FirstColumn + static_cast<uint32_t>(column)};
    if (!p.Where.Contains(at))
      return Fault::Ref;
    const Value v = calc.Read(in.Sheet, at);
    return v.IsBlank() ? Value(0.0) : v;
  }
  return Fault::Ref;
}

static Value CellInfo(Frame &f, Args &a) {
  In in(f, a);
  const std::string what = Folded(in.Text(0));
  const Area at = in.Has(1) ? in.Where(1) : Area{f.Sheet, {f.At.Row, f.At.Column, f.At.Row, f.At.Column}};
  const CellRef cell{at.Where.Row0, at.Where.Column0};
  if (what == "row")
    return double(cell.Row) + 1;
  if (what == "col")
    return double(cell.Column) + 1;
  if (what == "address")
    return "$" + DocumentCore::ColumnName(cell.Column) + "$" + std::to_string(cell.Row + 1);
  const Value v = in.C.Read(at.Sheet, cell);
  if (what == "contents")
    return v.IsBlank() ? Value(0.0) : v;
  if (what == "type")
    return std::string(v.IsBlank() ? "b" : v.Is(Kind::Text) ? "l" : "v");
  if (what == "width")
    return std::round(in.C.Book().Sheets[at.Sheet].Along.SizeOf(cell.Column) / 0.75 / in.C.Book().DigitWidth);
  if (what == "filename")
    return "[" + in.C.Book().FileName + "]" + in.C.Book().Sheets[at.Sheet].Name;
  return Fault::Value;
}

#define FN [](Frame & f, Args & a) -> Value
const std::vector<Function> &LookupFunctions() {
  static constexpr uint8_t V = Function_Volatile, N = Function_New, W = Function_Newer, R = Function_Arrays;
  static constexpr Special S = Special::None;
  static const std::vector<Function> all = {
      {"VLOOKUP", 3, 4, "svss", 0, S, TableLookup<true>},
      {"HLOOKUP", 3, 4, "svss", 0, S, TableLookup<false>},
      {"LOOKUP", 2, 3, "saa", 0, S, LookupOld},
      {"MATCH", 2, 3, "sas", 0, S, Match},
      {"XMATCH", 2, 4, "sass", N, S, XMatch},
      {"XLOOKUP", 3, 6, "saavss", N, S, XLookup},
      {"INDEX", 2, 4, "asss", 0, S, Index},
      {"OFFSET", 3, 5, "pssss", V, S, Offset},
      {"INDIRECT", 1, 2, "ss", V, S, Indirect},
      {"ADDRESS", 2, 5, "sssss", 0, S, Address},
      {"ROW", 0, 1, "p", 0, S, FN {
         In in(f, a);
         if (!in.Has(0))
           return double(f.At.Row) + 1;
         const CellRange &w = in.Where(0).Where;
         if (w.Row0 == w.Row1 || !f.Arrays)
           return double(w.Row0) + 1;
         if (f.Spread)
           *f.Spread = true;
         return MatrixOf(w.Row1 - w.Row0 + 1, 1, [&](uint32_t r, uint32_t) { return Value(double(w.Row0 + r) + 1); });
       }},
      {"COLUMN", 0, 1, "p", 0, S, FN {
         In in(f, a);
         if (!in.Has(0))
           return double(f.At.Column) + 1;
         const CellRange &w = in.Where(0).Where;
         if (w.Column0 == w.Column1 || !f.Arrays)
           return double(w.Column0) + 1;
         if (f.Spread)
           *f.Spread = true;
         return MatrixOf(1, w.Column1 - w.Column0 + 1, [&](uint32_t, uint32_t c) { return Value(double(w.Column0 + c) + 1); });
       }},
      {"ROWS", 1, 1, "p", 0, S, FN { In in(f, a); uint32_t r = 0, c = 0; Shape(in, 0, r, c); return double(r); }},
      {"COLUMNS", 1, 1, "p", 0, S, FN { In in(f, a); uint32_t r = 0, c = 0; Shape(in, 0, r, c); return double(c); }},
      {"SINGLE", 1, 1, "a", N, S, FN {
         Frame alone = f;
         alone.Arrays = false;
         if (a[0].Is(Kind::Array))
           return Value(a[0].Many->Cells[0]);
         return f.Calc.Single(a[0], alone);
       }},
      {"ANCHORARRAY", 1, 1, "v", N, S, FN {
         In in(f, a);
         const Area &w = in.Where(0);
         const Sheet &s = in.C.Book().Sheets[w.Sheet];
         const CellRef at{w.Where.Row0, w.Where.Column0};
         const Cell *c = s.CellAt(at);
         return c && c->Formula && s.Formulas[c->Formula].Array ? CellsAt(w.Sheet, s.SpreadFrom(at)) : Value(Fault::Ref);
       }},
      {"AREAS", 1, 1, "p", 0, S, FN { (void)f; return a[0].Is(Kind::Cells) ? Value(double(a[0].Where.size())) : Value(Fault::Value); }},
      {"SHEET", 0, 1, "p", N, S, FN {
         In in(f, a);
         if (!in.Has(0))
           return double(f.Sheet) + 1;
         if (a[0].Is(Kind::Cells))
           return double(a[0].Where[0].Sheet) + 1;
         const std::string name = Folded(in.Text(0));
         for (size_t i = 0; i < in.C.Book().Sheets.size(); ++i)
           if (Folded(in.C.Book().Sheets[i].Name) == name)
             return double(i) + 1;
         return Fault::NA;
       }},
      {"SHEETS", 0, 1, "p", N, S, FN { return double(a.empty() ? f.Calc.Book().Sheets.size() : a[0].Where.size()); }},
      {"HYPERLINK", 1, 2, "ss", 0, S, FN { (void)f; return a.back().IsBlank() ? Value(0.0) : a.back(); }},
      {"FORMULATEXT", 1, 1, "v", N, S, FN {
         In in(f, a);
         const Area &w = in.Where(0);
         const Sheet &s = in.C.Book().Sheets[w.Sheet];
         const Cell *c = s.CellAt({w.Where.Row0, w.Where.Column0});
         if (!c || !c->Formula)
           return Fault::NA;
         const std::string text = "=" + FormulaToShow(in.C.Book().FormulaOf(s, *c));
         const Formula &how = s.Formulas[c->Formula];
         return how.Array && !how.Spills ? "{" + text + "}" : text;
       }},
      {"CELL", 1, 2, "sp", V, S, CellInfo},
      {"GETPIVOTDATA", 2, 254, "sp|ss", 0, S, FN {
         In in(f, a);
         if (a.size() % 2)
           return Fault::Ref;
         std::vector<std::pair<std::string, Value>> items;
         for (size_t i = 2; i < a.size(); i += 2) {
           if (a[i + 1].IsError())
             return a[i + 1];
           items.emplace_back(in.Text(i), a[i + 1]);
         }
         return PivotValue(in.C, in.Where(1), in.Text(0), items);
       }},
      {"_FV", 2, 3, "vsv", 0, S, FieldValue},
      {"FIELDVALUE", 2, 2, "vs", N, S, FieldValue},
      {"UNIQUE", 1, 3, "ass", N | R, S, Unique},
      {"FILTER", 2, 3, "aav", W | R, S, Filter},
      {"SORT", 1, 4, "aaas", W | R, S, Sort},
      {"SORTBY", 2, 255, "a|as", N | R, S, SortBy},
      {"TRANSPOSE", 1, 1, "a", R, S, FN {
         const auto m = In(f, a).Many(0);
         return MatrixOf(m->Columns, m->Rows, [&](uint32_t r, uint32_t c) { return m->At(c, r); });
       }},
      {"TAKE", 2, 3, "ass", N | R, S, TakeDrop<true>},
      {"DROP", 2, 3, "ass", N | R, S, TakeDrop<false>},
      {"CHOOSEROWS", 2, 254, "a|a", N | R, S, ChooseLines<false>},
      {"CHOOSECOLS", 2, 254, "a|a", N | R, S, ChooseLines<true>},
      {"TOROW", 1, 3, "ass", N | R, S, ToLine<true>},
      {"TOCOL", 1, 3, "ass", N | R, S, ToLine<false>},
      {"WRAPROWS", 2, 3, "ass", N | R, S, Wrap<true>},
      {"WRAPCOLS", 2, 3, "ass", N | R, S, Wrap<false>},
      {"VSTACK", 1, 254, "|a", N | R, S, Stack<true>},
      {"HSTACK", 1, 254, "|a", N | R, S, Stack<false>},
      {"EXPAND", 2, 4, "asss", N | R, S, FN {
         In in(f, a);
         const auto m = in.Many(0);
         const double rows = in.Whole(1, m->Rows), columns = in.Whole(2, m->Columns);
         if (rows < m->Rows || columns < m->Columns)
           return Fault::Value;
         if (rows * columns > 5e6)
           return Fault::Num;
         const Value fill = in.Has(3) ? a[3] : Value(Fault::NA);
         return MatrixOf(static_cast<uint32_t>(rows), static_cast<uint32_t>(columns), [&](uint32_t r, uint32_t c) { return r < m->Rows && c < m->Columns ? m->At(r, c) : fill; });
       }},
  };
  return all;
}

} // namespace XLSX
