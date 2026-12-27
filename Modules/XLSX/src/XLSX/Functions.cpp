// The functions formulas can use: how they're found, what they share, and
// mathematics, logic and information.
#include "XLSX/FunctionHelp.h"

#include <algorithm>
#include <cstring>
#include <numeric>
#include <random>
#include <set>

namespace XLSX {

double In::Number(const Value &v) const {
  std::optional<Fault> fault;
  const double n = C.ToNumber(v, fault);
  if (fault)
    throw *fault;
  return n;
}

bool In::Truth(size_t i, bool otherwise) const {
  if (!Has(i))
    return otherwise;
  if (A[i].Is(Kind::Text)) {
    const std::string low = Folded(A[i].Text);
    if (low == "true" || low == "false")
      return low == "true";
    throw Fault::Value;
  }
  return Number(A[i]) != 0;
}

std::string In::Text(size_t i) const {
  if (A[i].IsError())
    throw A[i].Error;
  return C.ToText(A[i]);
}

std::vector<double> In::Numbers(size_t from, size_t to, bool all) const {
  std::vector<double> out;
  for (size_t i = from; i < std::min(to, A.size()); ++i)
    C.ForEach(A[i], [&](const Value &v, bool direct) {
      if (v.IsError())
        throw v.Error;
      if (v.Is(Kind::Number))
        out.push_back(v.Number);
      else if (direct && !(v.IsBlank() && !v.Is(Kind::Missing)))
        out.push_back(Number(v));
      else if (all && v.Is(Kind::Bool))
        out.push_back(v.Number);
      else if (all && v.Is(Kind::Text))
        out.push_back(0);
      return true;
    });
  return out;
}

void In::Pairs(size_t a, size_t b, std::vector<double> &x, std::vector<double> &y) const {
  const auto p = Many(a), q = Many(b);
  if (p->Cells.size() != q->Cells.size())
    throw Fault::NA;
  for (size_t i = 0; i < p->Cells.size(); ++i) {
    for (const Value *v : {&p->Cells[i], &q->Cells[i]})
      if (v->IsError())
        throw v->Error;
    if (p->Cells[i].Is(Kind::Number) && q->Cells[i].Is(Kind::Number))
      x.push_back(p->Cells[i].Number), y.push_back(q->Cells[i].Number);
  }
}

// ---------------------------------------------------------------------------
// Criteria

static size_t NextLetter(const std::string &s, size_t i) {
  for (++i; i < s.size() && (s[i] & 0xC0) == 0x80; ++i) {
  }
  return i;
}

bool Wild(const std::string &p, const std::string &t, bool whole) {
  // Back to the last * each time what's after it doesn't fit.
  size_t i = 0, k = 0, star = std::string::npos, from = 0;
  for (;;) {
    if (i >= p.size() && (!whole || k >= t.size()))
      return true;
    if (i < p.size() && p[i] == '*') {
      star = ++i;
      from = k;
      continue;
    }
    if (k < t.size() && i < p.size()) {
      if (p[i] == '?') {
        ++i;
        k = NextLetter(t, k);
        continue;
      }
      const bool escaped = p[i] == '~' && i + 1 < p.size() && std::strchr("*?~", p[i + 1]);
      if (p[i + escaped] == t[k]) {
        i += 1 + escaped;
        ++k;
        continue;
      }
    }
    if (star == std::string::npos || from >= t.size())
      return false;
    i = star;
    k = from = NextLetter(t, from);
  }
}

Criterion CriterionOf(Calculator &c, const Value &v) {
  Criterion out;
  if (!v.Is(Kind::Text)) {
    out.Of = v.IsBlank() ? Value(0.0) : v;
    return out;
  }
  std::string s = v.Text;
  bool said = true;
  if (s.starts_with("<>"))
    out.Op = 'n', s = s.substr(2);
  else if (s.starts_with("<="))
    out.Op = 'l', s = s.substr(2);
  else if (s.starts_with(">="))
    out.Op = 'g', s = s.substr(2);
  else if (!s.empty() && std::strchr("=<>", s[0]))
    out.Op = s[0], s = s.substr(1);
  else
    said = false;
  (void)said;
  const std::string low = Folded(s);
  if (s.empty())
    out.Blank = true, out.Of = s;
  else if (const auto n = NumberIn(s, c.From1904()))
    out.Of = *n;
  else if (low == "true" || low == "false")
    out.Of = Value::Truth(low == "true");
  else if (const auto fault = FaultOf(s))
    out.Of = *fault;
  else
    out.Of = s;
  out.Folded = low;
  out.Pattern = out.Of.Is(Kind::Text) && HasWild(low) && (out.Op == '=' || out.Op == 'n');
  return out;
}

bool Criterion::Holds(Calculator &c, const Value &v) const {
  if (Op == '=' || Op == 'n') {
    bool same = false;
    if (Blank)
      same = v.IsBlank() || (Op == '=' && v.Is(Kind::Text) && v.Text.empty());
    else if (Of.IsError())
      same = v.IsError() && v.Error == Of.Error;
    else if (Pattern)
      same = v.Is(Kind::Text) && Wild(Folded, XLSX::Folded(v.Text));
    else if (Of.Is(Kind::Number) && v.Is(Kind::Text)) {
      const auto n = NumberIn(v.Text, c.From1904());
      same = n && *n == Of.Number;
    } else if (v.Type == Of.Type)
      same = c.Compare(v, Of) == 0;
    return same == (Op == '=');
  }
  if (v.Type != Of.Type || v.IsError())
    return false;
  const int k = c.Compare(v, Of);
  return Op == '<' ? k < 0 : Op == '>' ? k > 0 : Op == 'l' ? k <= 0 : k >= 0;
}

std::vector<uint64_t> Matching(In &in, size_t from, size_t to, CellRange &shape) {
  struct One {
    Area Where;
    Criterion What;
  };
  std::vector<One> all;
  uint32_t rows = 1, columns = 1;
  for (const Sheet &s : in.C.Book().Sheets)
    rows = std::max(rows, s.UsedRows), columns = std::max(columns, s.UsedColumns);
  for (size_t i = from; i + 1 < std::min(to, in.Count()); i += 2) {
    One one{in.Where(i), CriterionOf(in.C, in.A[i + 1])};
    const CellRange &w = one.Where.Where, &f = all.empty() ? w : all[0].Where.Where;
    if (w.Row1 - w.Row0 != f.Row1 - f.Row0 || w.Column1 - w.Column0 != f.Column1 - f.Column0)
      throw Fault::Value;
    all.push_back(std::move(one));
  }
  shape = all[0].Where.Where;
  const uint64_t across = shape.Column1 - shape.Column0 + 1;
  // Those of the first that only some hold for, then the others among them.
  std::vector<uint64_t> out;
  size_t first = SIZE_MAX;
  bool listed = false;
  for (size_t i = 0; i < all.size() && !listed; ++i)
    if (const Criterion &c = all[i].What; c.Op == '=' && !c.Blank && !c.Pattern && !c.Of.IsError()) {
      out = in.C.Places(c.Of, all[i].Where);
      first = i;
      listed = true;
    }
  for (size_t i = 0; i < all.size() && first == SIZE_MAX; ++i)
    if (!all[i].What.HoldsForBlank()) {
      first = i;
      in.C.EachCell(all[i].Where, [&](CellRef at, const Value &v) {
        if (all[i].What.Holds(in.C, v))
          out.push_back((at.Row - shape.Row0 + uint64_t(0) + (shape.Row0 - all[i].Where.Where.Row0)) * across + (at.Column - all[i].Where.Where.Column0));
      });
    }
  if (first == SIZE_MAX) { // Empty cells count: all there are
    const uint32_t end = std::min(shape.Row1 - shape.Row0, shape.Row1 == 1048575 ? rows : UINT32_MAX);
    const uint32_t side = std::min(shape.Column1 - shape.Column0, shape.Column1 == 16383 ? columns : UINT32_MAX);
    for (uint64_t r = 0; r <= end; ++r)
      for (uint64_t c = 0; c <= side; ++c)
        out.push_back(r * across + c);
  }
  std::erase_if(out, [&](uint64_t at) {
    for (size_t i = 0; i < all.size(); ++i) {
      if (i == first)
        continue;
      const CellRange &w = all[i].Where.Where;
      if (!all[i].What.Holds(in.C, in.C.Read(all[i].Where.Sheet, {w.Row0 + static_cast<uint32_t>(at / across), w.Column0 + static_cast<uint32_t>(at % across)})))
        return true;
    }
    return false;
  });
  return out;
}

// ---------------------------------------------------------------------------
// Mathematics

double RoundTo(double x, double digits, char way) {
  digits = std::clamp(digits, -308.0, 308.0);
  const double p = std::pow(10, std::fabs(digits));
  double y = digits >= 0 ? x * p : x / p;
  if (!std::isfinite(y))
    return x;
  if (std::fabs(y) >= 1e15)
    return x;
  // As the 15 digits it's shown with say: 2.675 is no 2.67499999.
  char s[40];
  std::snprintf(s, sizeof s, "%.15g", y);
  y = std::strtod(s, nullptr);
  double a = std::fabs(y);
  if (const double near = std::floor(a + 0.5); way != 'n' && std::fabs(a - near) <= a * 2e-14)
    a = near; // 8.94-8 is 0.94
  const double r = way == 'n' ? std::floor(a + 0.5) : way == 'u' ? std::ceil(a) : std::floor(a);
  return std::copysign(digits >= 0 ? r / p : r * p, x) + 0.0;
}

// To a multiple, up or down.
static double Step(double x, double step, bool up) {
  if (step == 0)
    return 0;
  double n = x / step;
  if (std::fabs(n - std::round(n)) < 1e-9 * std::max(1.0, std::fabs(n)) && std::fabs(n) < 1e15)
    n = std::round(n);
  return (up ? std::ceil(n) : std::floor(n)) * step;
}

static std::mt19937_64 &Dice() {
  static std::mt19937_64 dice{std::random_device{}()};
  return dice;
}
static double Random() { return std::uniform_real_distribution<double>(0, 1)(Dice()); }

static double Factorial(double n) {
  if (n < 0 || n > 170)
    throw Fault::Num;
  double r = 1;
  for (double i = 2; i <= std::floor(n); ++i)
    r *= i;
  return r;
}
static double Choose(double n, double k) {
  n = std::trunc(n), k = std::trunc(k);
  if (n < 0 || k < 0 || k > n)
    throw Fault::Num;
  k = std::min(k, n - k);
  double r = 1;
  for (double i = 1; i <= k; ++i)
    r = r * (n - k + i) / i;
  return r < 1e15 ? std::round(r) : r;
}

template <double (*F)(double)> static Value Plain(Frame &f, Args &a) { return F(In(f, a).Num(0)); }

static Value Truths(Frame &f, Args &a, char how) {
  In in(f, a);
  bool any = false, all = true, odd = false, some = false;
  for (const Value &v : a)
    in.C.ForEach(v, [&](const Value &x, bool direct) {
      if (x.IsError())
        throw x.Error;
      if (x.Is(Kind::Text) && !direct)
        return true;
      if (x.IsBlank() && !x.Is(Kind::Missing))
        return true;
      bool yes = false;
      if (x.Is(Kind::Text)) {
        const std::string low = Folded(x.Text);
        if (low != "true" && low != "false")
          throw Fault::Value;
        yes = low == "true";
      } else {
        yes = x.Number != 0;
      }
      some = true;
      any |= yes, all &= yes, odd ^= yes;
      return true;
    });
  if (!some)
    return Fault::Value;
  return Value::Truth(how == 'a' ? all : how == 'o' ? any : odd);
}

static double Product(const std::vector<double> &v) {
  double r = v.empty() ? 0 : 1;
  for (double x : v)
    r *= x;
  return r;
}

double Reduced(In &in, int how, std::vector<double> v, double k); // In Statistics.cpp

// SUBTOTAL and AGGREGATE: without the rows filtered away, and other
// subtotals.
static Value Subtotal(In &in, int how, size_t from, bool hidden, bool errors, bool nested, double k = 0) {
  if (how < 1 || how > 19)
    throw Fault::Value;
  std::vector<double> numbers;
  double filled = 0;
  for (size_t i = from; i < in.Count(); ++i) {
    if (in.A[i].IsError())
      throw in.A[i].Error;
    if (!in.A[i].Is(Kind::Cells)) {
      if (how < 14)
        throw Fault::Value;
      for (const Value &v : in.Many(i)->Cells) {
        if (v.IsError() && !errors)
          throw v.Error;
        if (v.Is(Kind::Number))
          numbers.push_back(v.Number), ++filled;
      }
      continue;
    }
    for (const Area &a : in.A[i].Where) {
      const Sheet &s = in.C.Book().Sheets[a.Sheet];
      const Row *row = nullptr;
      in.C.EachCell(a, [&](CellRef at, const Value &v) {
        if (!row || row->Index != at.Row)
          row = s.RowAt(at.Row);
        if (row && row->Hidden && (hidden || std::any_of(s.Filtered.begin(), s.Filtered.end(), [&](const CellRange &w) { return at.Row > w.Row0 && at.Row <= w.Row1; })))
          return;
        if (nested)
          if (const Cell *c = s.CellAt(at); c && c->Formula) {
            const std::string text = in.C.Book().FormulaOf(s, *c);
            if (text.find("SUBTOTAL(") != std::string::npos || text.find("AGGREGATE(") != std::string::npos)
              return;
          }
        ++filled;
        if (v.IsError() && how != 2 && how != 3) {
          if (errors) {
            --filled;
            return;
          }
          throw v.Error;
        }
        if (v.IsError() && errors)
          --filled;
        if (v.Is(Kind::Number))
          numbers.push_back(v.Number);
      });
    }
  }
  if (how == 3)
    return filled;
  return Reduced(in, how, std::move(numbers), k);
}

static std::vector<std::vector<double>> Square(In &in, size_t i) {
  const auto m = in.Many(i);
  std::vector<std::vector<double>> out(m->Rows, std::vector<double>(m->Columns));
  for (uint32_t r = 0; r < m->Rows; ++r)
    for (uint32_t c = 0; c < m->Columns; ++c) {
      if (m->At(r, c).IsError())
        throw m->At(r, c).Error;
      if (!m->At(r, c).Is(Kind::Number))
        throw Fault::Value;
      out[r][c] = m->At(r, c).Number;
    }
  return out;
}

// Of rows, to the identity on the left; what's on the right goes along.
static double Eliminate(std::vector<std::vector<double>> &m, size_t n) {
  double det = 1;
  for (size_t i = 0; i < n; ++i) {
    size_t p = i;
    for (size_t r = i + 1; r < n; ++r)
      if (std::fabs(m[r][i]) > std::fabs(m[p][i]))
        p = r;
    if (std::fabs(m[p][i]) < 1e-300)
      return 0;
    if (p != i)
      std::swap(m[p], m[i]), det = -det;
    det *= m[i][i];
    const double by = m[i][i];
    for (double &x : m[i])
      x /= by;
    for (size_t r = 0; r < n; ++r)
      if (r != i && m[r][i] != 0) {
        const double k = m[r][i];
        for (size_t c = 0; c < m[r].size(); ++c)
          m[r][c] -= k * m[i][c];
      }
  }
  return det;
}

static double DigitsOf(const std::string &s, int base) {
  double v = 0;
  for (char c : s) {
    const int d = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::isalpha(static_cast<unsigned char>(c)) ? std::toupper(c) - 'A' + 10 : 99;
    if (d >= base)
      throw Fault::Num;
    v = v * base + d;
  }
  return v;
}
static std::string InBase(double v, int base, size_t least = 0) {
  std::string out;
  for (; v >= 1; v = std::floor(v / base))
    out.insert(out.begin(), "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[static_cast<int>(std::fmod(v, base))]);
  while (out.size() < std::max<size_t>(least, 1))
    out.insert(out.begin(), '0');
  return out;
}
// Ten digits, the first a sign: DEC2BIN and its like.
template <int From, int To> static Value Rebase(Frame &f, Args &a) {
  In in(f, a);
  double v = 0;
  if constexpr (From == 10) {
    v = in.Whole(0);
  } else {
    const std::string s = in.Text(0);
    if (s.size() > 10)
      throw Fault::Num;
    v = DigitsOf(s, From);
    const double whole = std::pow(From, 10);
    if (v >= whole / 2)
      v -= whole;
  }
  if constexpr (To == 10) {
    return v;
  } else {
    const double whole = std::pow(To, 10);
    if (v < -whole / 2 || v >= whole / 2)
      throw Fault::Num;
    if (v < 0)
      return InBase(v + whole, To);
    const std::string s = InBase(v, To);
    const double places = in.Whole(1, double(s.size()));
    if (places < double(s.size()) || places > 10)
      throw Fault::Num;
    return InBase(v, To, static_cast<size_t>(places));
  }
}

template <char Op> static Value Bits(Frame &f, Args &a) {
  In in(f, a);
  const double x = in.Num(0), y = in.Num(1);
  if (x < 0 || x >= 281474976710656.0 || x != std::floor(x) || (Op != 'l' && Op != 'r' && (y < 0 || y >= 281474976710656.0 || y != std::floor(y))))
    throw Fault::Num;
  const uint64_t p = static_cast<uint64_t>(x);
  if constexpr (Op == 'l' || Op == 'r') {
    const double by = Op == 'l' ? y : -y;
    if (std::fabs(by) > 53)
      throw Fault::Num;
    const double r = by >= 0 ? x * std::pow(2, by) : std::floor(x / std::pow(2, -by));
    if (r >= 281474976710656.0)
      throw Fault::Num;
    return r;
  }
  const uint64_t q = static_cast<uint64_t>(std::max(0.0, y));
  return double(Op == '&' ? p & q : Op == '|' ? p | q : p ^ q);
}

static Value ConvertUnits(Frame &f, Args &a) {
  In in(f, a);
  struct Unit {
    const char *Name;
    char Of;
    double Size;
    bool Prefixes;
  };
  static const Unit units[] = {
      {"g", 'm', 1, true}, {"kg", 'm', 1000, false}, {"lbm", 'm', 453.59237, false}, {"ozm", 'm', 28.349523125, false}, {"u", 'm', 1.66053886e-24, true},
      {"stone", 'm', 6350.29318, false}, {"ton", 'm', 907184.74, false}, {"grain", 'm', 0.06479891, false}, {"sg", 'm', 14593.9029372064, false},
      {"cwt", 'm', 45359.237, false}, {"uk_ton", 'm', 1016046.9088, false},
      {"m", 'l', 1, true}, {"mi", 'l', 1609.344, false}, {"Nmi", 'l', 1852, false}, {"in", 'l', 0.0254, false}, {"ft", 'l', 0.3048, false},
      {"yd", 'l', 0.9144, false}, {"ang", 'l', 1e-10, true}, {"ell", 'l', 1.143, false}, {"ly", 'l', 9.46073047258080e15, true}, {"parsec", 'l', 3.08567758128155e16, true},
      {"pc", 'l', 3.08567758128155e16, true}, {"Picapt", 'l', 0.0254 / 72, false}, {"Pica", 'l', 0.0254 / 72, false}, {"pica", 'l', 0.0254 / 6, false},
      {"yr", 't', 31557600, false}, {"day", 't', 86400, false}, {"d", 't', 86400, false}, {"hr", 't', 3600, false}, {"mn", 't', 60, false}, {"min", 't', 60, false},
      {"sec", 't', 1, true}, {"s", 't', 1, true},
      {"Pa", 'p', 1, true}, {"p", 'p', 1, true}, {"atm", 'p', 101325, true}, {"at", 'p', 101325, true}, {"mmHg", 'p', 133.322, true}, {"psi", 'p', 6894.75729316836, false}, {"Torr", 'p', 133.322368421053, false},
      {"N", 'f', 1, true}, {"dyn", 'f', 1e-5, true}, {"dy", 'f', 1e-5, true}, {"lbf", 'f', 4.4482216152605, false}, {"pond", 'f', 0.00980665, true},
      {"J", 'e', 1, true}, {"e", 'e', 1e-7, true}, {"c", 'e', 4.184, true}, {"cal", 'e', 4.1868, true}, {"eV", 'e', 1.60217646e-19, true}, {"ev", 'e', 1.60217646e-19, true},
      {"HPh", 'e', 2684519.53769617, false}, {"hh", 'e', 2684519.53769617, false}, {"Wh", 'e', 3600, true}, {"wh", 'e', 3600, true}, {"flb", 'e', 1.3558179483314, false}, {"BTU", 'e', 1055.05585262, false}, {"btu", 'e', 1055.05585262, false},
      {"HP", 'w', 745.69987158227, false}, {"h", 'w', 745.69987158227, false}, {"W", 'w', 1, true}, {"w", 'w', 1, true}, {"PS", 'w', 735.49875, false},
      {"T", 'g', 1, true}, {"ga", 'g', 1e-4, true},
      {"tsp", 'v', 4.92892159375e-6, false}, {"tspm", 'v', 5e-6, false}, {"tbs", 'v', 1.478676478125e-5, false}, {"oz", 'v', 2.95735295625e-5, false}, {"cup", 'v', 2.365882365e-4, false},
      {"pt", 'v', 4.73176473e-4, false}, {"us_pt", 'v', 4.73176473e-4, false}, {"uk_pt", 'v', 5.6826125e-4, false}, {"qt", 'v', 9.46352946e-4, false}, {"uk_qt", 'v', 1.1365225e-3, false},
      {"gal", 'v', 3.785411784e-3, false}, {"uk_gal", 'v', 4.54609e-3, false}, {"l", 'v', 1e-3, true}, {"L", 'v', 1e-3, true}, {"lt", 'v', 1e-3, true}, {"m3", 'v', 1, false}, {"m^3", 'v', 1, false},
      {"ft3", 'v', 0.028316846592, false}, {"in3", 'v', 1.6387064e-5, false}, {"yd3", 'v', 0.764554857984, false}, {"barrel", 'v', 0.158987294928, false}, {"mi3", 'v', 4168181825.44058, false},
      {"m2", 'a', 1, false}, {"m^2", 'a', 1, false}, {"ft2", 'a', 0.09290304, false}, {"in2", 'a', 0.00064516, false}, {"yd2", 'a', 0.83612736, false}, {"mi2", 'a', 2589988.110336, false},
      {"ha", 'a', 10000, false}, {"uk_acre", 'a', 4046.8564224, false}, {"us_acre", 'a', 4046.87260987425, false}, {"ar", 'a', 100, true},
      {"bit", 'i', 1, true}, {"byte", 'i', 8, true},
      {"m/s", 's', 1, true}, {"m/sec", 's', 1, true}, {"m/h", 's', 1.0 / 3600, true}, {"m/hr", 's', 1.0 / 3600, true}, {"mph", 's', 0.44704, false}, {"kn", 's', 1852.0 / 3600, false}, {"admkn", 's', 0.514773333333333, false},
      {"C", 'T', 0, false}, {"cel", 'T', 0, false}, {"F", 'T', 1, false}, {"fah", 'T', 1, false}, {"K", 'T', 2, false}, {"kel", 'T', 2, false}, {"Rank", 'T', 3, false}, {"Reau", 'T', 4, false}};
  static const std::pair<const char *, double> prefixes[] = {
      {"da", 1e1}, {"Yi", 1208925819614629174706176.0}, {"Zi", 1180591620717411303424.0}, {"Ei", 1152921504606846976.0}, {"Pi", 1125899906842624.0}, {"Ti", 1099511627776.0},
      {"Gi", 1073741824.0}, {"Mi", 1048576.0}, {"ki", 1024.0}, {"Y", 1e24}, {"Z", 1e21}, {"E", 1e18}, {"P", 1e15}, {"T", 1e12}, {"G", 1e9}, {"M", 1e6}, {"k", 1e3}, {"h", 1e2},
      {"e", 1e1}, {"d", 1e-1}, {"c", 1e-2}, {"m", 1e-3}, {"u", 1e-6}, {"n", 1e-9}, {"p", 1e-12}, {"f", 1e-15}, {"a", 1e-18}, {"z", 1e-21}, {"y", 1e-24}};
  auto find = [&](const std::string &name, double &size) -> const Unit & {
    for (const Unit &u : units)
      if (name == u.Name) {
        size = u.Size;
        return u;
      }
    for (const auto &[prefix, by] : prefixes)
      if (name.starts_with(prefix))
        for (const Unit &u : units)
          if (u.Prefixes && name.substr(std::strlen(prefix)) == u.Name) {
            size = u.Size * by;
            return u;
          }
    return units[0];
  };
  // "ft2", "m^3": of lengths.
  auto any = [&](const std::string &name, double &size) {
    size = 0;
    const Unit &whole = find(name, size);
    if (size != 0 || whole.Of == 'T')
      return whole;
    if (name.size() > 1 && (name.back() == '2' || name.back() == '3')) {
      const std::string base = name.substr(0, name.size() - (name[name.size() - 2] == '^' ? 2 : 1));
      if (const Unit &length = find(base, size); size != 0 && length.Of == 'l') {
        size = std::pow(size, name.back() - '0');
        return Unit{"", name.back() == '2' ? 'a' : 'v', size, false};
      }
    }
    throw Fault::NA;
  };
  double x = in.Num(0), p = 0, q = 0;
  const Unit from = any(in.Text(1), p), to = any(in.Text(2), q);
  if (from.Of != to.Of)
    throw Fault::NA;
  if (from.Of != 'T')
    return x * p / q;
  x = p == 0 ? x + 273.15 : p == 1 ? (x + 459.67) * 5 / 9 : p == 3 ? x * 5 / 9 : p == 4 ? x * 1.25 + 273.15 : x;
  return RoundTo(q == 0 ? x - 273.15 : q == 1 ? x * 9 / 5 - 459.67 : q == 3 ? x * 9 / 5 : q == 4 ? (x - 273.15) * 0.8 : x, 10, 'n');
}

#define FN [](Frame & f, Args & a) -> Value
const std::vector<Function> &MathFunctions() {
  static constexpr uint8_t V = Function_Volatile, N = Function_New, R = Function_Arrays;
  static constexpr Special S = Special::None;
  static const std::vector<Function> all = {
      {"IF", 2, 3, "vvv", 0, Special::If, nullptr},
      {"IFS", 2, 254, "vvv", N, Special::Ifs, nullptr},
      {"SWITCH", 3, 254, "vvv", N, Special::Switch, nullptr},
      {"CHOOSE", 2, 254, "vvv", 0, Special::Choose, nullptr},
      {"IFERROR", 2, 2, "vv", 0, Special::IfError, nullptr},
      {"IFNA", 2, 2, "vv", N, Special::IfNA, nullptr},
      {"LET", 3, 253, "vvv", N, Special::Let, nullptr},
      {"AND", 1, 255, "|v", 0, S, FN { return Truths(f, a, 'a'); }},
      {"OR", 1, 255, "|v", 0, S, FN { return Truths(f, a, 'o'); }},
      {"XOR", 1, 254, "|v", N, S, FN { return Truths(f, a, 'x'); }},
      {"NOT", 1, 1, "s", 0, S, FN { return Value::Truth(!In(f, a).Truth(0)); }},
      {"TRUE", 0, 0, "s", 0, S, FN { (void)f, (void)a; return Value::Truth(true); }},
      {"FALSE", 0, 0, "s", 0, S, FN { (void)f, (void)a; return Value::Truth(false); }},
      {"NA", 0, 0, "s", 0, S, FN { (void)f, (void)a; return Fault::NA; }},

      {"ABS", 1, 1, "s", 0, S, Plain<std::fabs>},
      {"SIGN", 1, 1, "s", 0, S, FN { const double x = In(f, a).Num(0); return double((x > 0) - (x < 0)); }},
      {"SQRT", 1, 1, "s", 0, S, FN { return std::sqrt(In(f, a).Num(0)); }},
      {"SQRTPI", 1, 1, "s", 0, S, FN { return std::sqrt(In(f, a).Num(0) * M_PI); }},
      {"EXP", 1, 1, "s", 0, S, Plain<std::exp>},
      {"LN", 1, 1, "s", 0, S, Plain<std::log>},
      {"LOG10", 1, 1, "s", 0, S, Plain<std::log10>},
      {"LOG", 1, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), b = in.Num(1, 10);
         if (x <= 0 || b <= 0)
           return Fault::Num;
         if (b == 1)
           return Fault::Div;
         return b == 10 ? std::log10(x) : b == 2 ? std::log2(x) : std::log(x) / std::log(b);
       }},
      {"POWER", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), y = in.Num(1);
         if (x == 0 && y <= 0)
           return y == 0 ? Fault::Num : Fault::Div;
         return std::pow(x, y);
       }},
      {"MOD", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), y = in.Num(1);
         if (y == 0)
           return Fault::Div;
         double r = x - y * std::floor(x / y);
         if (std::fabs(r) < std::fabs(x) * 1e-15 || std::fabs(r - y) < std::fabs(x) * 1e-15)
           r = 0;
         return r;
       }},
      {"QUOTIENT", 2, 2, "ss", 0, S, FN { In in(f, a); const double y = in.Num(1); return y == 0 ? Value(Fault::Div) : Value(std::trunc(in.Num(0) / y)); }},
      {"INT", 1, 1, "s", 0, S, Plain<std::floor>},
      {"TRUNC", 1, 2, "ss", 0, S, FN { In in(f, a); return RoundTo(in.Num(0), in.Whole(1, 0), 'd'); }},
      {"ROUND", 2, 2, "ss", 0, S, FN { In in(f, a); return RoundTo(in.Num(0), in.Whole(1), 'n'); }},
      {"ROUNDUP", 2, 2, "ss", 0, S, FN { In in(f, a); return RoundTo(in.Num(0), in.Whole(1), 'u'); }},
      {"ROUNDDOWN", 2, 2, "ss", 0, S, FN { In in(f, a); return RoundTo(in.Num(0), in.Whole(1), 'd'); }},
      {"MROUND", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), y = in.Num(1);
         if (y == 0 || x == 0)
           return 0.0;
         if (x * y < 0)
           return Fault::Num;
         return RoundTo(x / y, 0, 'n') * y;
       }},
      {"CEILING", 2, 2, "ss", 0, S, FN { In in(f, a); const double x = in.Num(0), s = in.Num(1); return x > 0 && s < 0 ? Value(Fault::Num) : Value(Step(x, s, true)); }},
      {"FLOOR", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), s = in.Num(1);
         if (x > 0 && s < 0)
           return Fault::Num;
         return s == 0 && x != 0 ? Value(Fault::Div) : Value(Step(x, s, false));
       }},
      {"CEILING.MATH", 1, 3, "sss", N, S, FN {
         In in(f, a);
         const double x = in.Num(0), s = std::fabs(in.Num(1, 1));
         return x < 0 && in.Num(2, 0) != 0 ? Step(x, s, false) : Step(x, s, true);
       }},
      {"FLOOR.MATH", 1, 3, "sss", N, S, FN {
         In in(f, a);
         const double x = in.Num(0), s = std::fabs(in.Num(1, 1));
         return x < 0 && in.Num(2, 0) != 0 ? Step(x, s, true) : Step(x, s, false);
       }},
      {"CEILING.PRECISE", 1, 2, "ss", N, S, FN { In in(f, a); return Step(in.Num(0), std::fabs(in.Num(1, 1)), true); }},
      {"ISO.CEILING", 1, 2, "ss", 0, S, FN { In in(f, a); return Step(in.Num(0), std::fabs(in.Num(1, 1)), true); }},
      {"FLOOR.PRECISE", 1, 2, "ss", N, S, FN { In in(f, a); return Step(in.Num(0), std::fabs(in.Num(1, 1)), false); }},
      {"EVEN", 1, 1, "s", 0, S, FN { const double x = In(f, a).Num(0); return std::copysign(std::ceil(std::fabs(x) / 2) * 2, x) + 0.0; }},
      {"ODD", 1, 1, "s", 0, S, FN {
         const double x = In(f, a).Num(0);
         return std::copysign(std::max(1.0, std::ceil((std::fabs(x) - 1) / 2) * 2 + 1), x);
       }},
      {"FACT", 1, 1, "s", 0, S, FN { return Factorial(In(f, a).Num(0)); }},
      {"FACTDOUBLE", 1, 1, "s", 0, S, FN {
         const double n = In(f, a).Whole(0);
         if (n < -1)
           return Fault::Num;
         double r = 1;
         for (double i = n; i > 1 && std::isfinite(r); i -= 2)
           r *= i;
         return r;
       }},
      {"COMBIN", 2, 2, "ss", 0, S, FN { In in(f, a); return Choose(in.Num(0), in.Num(1)); }},
      {"COMBINA", 2, 2, "ss", N, S, FN {
         In in(f, a);
         const double n = in.Whole(0), k = in.Whole(1);
         return n == 0 && k == 0 ? 1.0 : Choose(n + k - 1, k);
       }},
      {"PERMUT", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double n = in.Whole(0), k = in.Whole(1);
         if (n < 0 || k < 0 || k > n)
           return Fault::Num;
         double r = 1;
         for (double i = n - k + 1; i <= n && std::isfinite(r); ++i)
           r *= i;
         return r;
       }},
      {"PERMUTATIONA", 2, 2, "ss", N, S, FN {
         In in(f, a);
         const double n = in.Whole(0), k = in.Whole(1);
         return n < 0 || k < 0 ? Value(Fault::Num) : Value(std::pow(n, k));
       }},
      {"GCD", 1, 255, "|v", 0, S, FN {
         double g = 0;
         for (double x : In(f, a).Numbers(0)) {
           if (x < 0 || x >= 9007199254740992.0)
             return Fault::Num;
           g = double(std::gcd(static_cast<uint64_t>(g), static_cast<uint64_t>(x)));
         }
         return g;
       }},
      {"LCM", 1, 255, "|v", 0, S, FN {
         double l = 1;
         for (double x : In(f, a).Numbers(0)) {
           x = std::floor(x);
           if (x < 0 || l >= 9007199254740992.0 || x >= 9007199254740992.0)
             return Fault::Num;
           if (x == 0)
             return 0.0;
           l = l / double(std::gcd(static_cast<uint64_t>(l), static_cast<uint64_t>(x))) * x;
         }
         return l;
       }},
      {"MULTINOMIAL", 1, 255, "|v", 0, S, FN {
         double sum = 0, r = 1;
         for (double x : In(f, a).Numbers(0)) {
           if (x < 0)
             return Fault::Num;
           sum += std::floor(x);
           r *= Choose(sum, std::floor(x));
         }
         return r;
       }},
      {"PI", 0, 0, "s", 0, S, FN { (void)f, (void)a; return M_PI; }},
      {"RAND", 0, 0, "s", V, S, FN { (void)f, (void)a; return Random(); }},
      {"RANDBETWEEN", 2, 2, "ss", V, S, FN {
         In in(f, a);
         const double low = std::ceil(in.Num(0)), high = std::floor(in.Num(1));
         return high < low ? Value(Fault::Num) : Value(low + std::floor(Random() * (high - low + 1)));
       }},
      {"RANDARRAY", 0, 5, "sssss", V | N | R, S, FN {
         In in(f, a);
         const double rows = in.Whole(0, 1), columns = in.Whole(1, 1), low = in.Num(2, 0), high = in.Num(3, 1);
         const bool whole = in.Truth(4);
         if (rows < 1 || columns < 1 || rows * columns > 5e6 || high < low)
           return Fault::Value;
         return MatrixOf(static_cast<uint32_t>(rows), static_cast<uint32_t>(columns), [&](uint32_t, uint32_t) {
           return Value(whole ? std::ceil(low) + std::floor(Random() * (std::floor(high) - std::ceil(low) + 1)) : low + Random() * (high - low));
         });
       }},
      {"SEQUENCE", 1, 4, "ssss", N | R, S, FN {
         In in(f, a);
         const double rows = in.Whole(0, 1), columns = in.Whole(1, 1), start = in.Num(2, 1), step = in.Num(3, 1);
         if (rows < 1 || columns < 1)
           return rows == 0 || columns == 0 ? Fault::Calc : Fault::Value;
         if (rows * columns > 5e6)
           return Fault::Value;
         return MatrixOf(static_cast<uint32_t>(rows), static_cast<uint32_t>(columns), [&](uint32_t r, uint32_t c) { return Value(start + (r * columns + c) * step); });
       }},
      {"SIN", 1, 1, "s", 0, S, Plain<std::sin>},
      {"COS", 1, 1, "s", 0, S, Plain<std::cos>},
      {"TAN", 1, 1, "s", 0, S, Plain<std::tan>},
      {"ASIN", 1, 1, "s", 0, S, Plain<std::asin>},
      {"ACOS", 1, 1, "s", 0, S, Plain<std::acos>},
      {"ATAN", 1, 1, "s", 0, S, Plain<std::atan>},
      {"ATAN2", 2, 2, "ss", 0, S, FN { In in(f, a); const double x = in.Num(0), y = in.Num(1); return x == 0 && y == 0 ? Value(Fault::Div) : Value(std::atan2(y, x)); }},
      {"SINH", 1, 1, "s", 0, S, Plain<std::sinh>},
      {"COSH", 1, 1, "s", 0, S, Plain<std::cosh>},
      {"TANH", 1, 1, "s", 0, S, Plain<std::tanh>},
      {"ASINH", 1, 1, "s", 0, S, Plain<std::asinh>},
      {"ACOSH", 1, 1, "s", 0, S, Plain<std::acosh>},
      {"ATANH", 1, 1, "s", 0, S, Plain<std::atanh>},
      {"COT", 1, 1, "s", N, S, FN { const double x = In(f, a).Num(0); return x == 0 ? Value(Fault::Div) : Value(1 / std::tan(x)); }},
      {"COTH", 1, 1, "s", N, S, FN { const double x = In(f, a).Num(0); return x == 0 ? Value(Fault::Div) : Value(1 / std::tanh(x)); }},
      {"SEC", 1, 1, "s", N, S, FN { return 1 / std::cos(In(f, a).Num(0)); }},
      {"SECH", 1, 1, "s", N, S, FN { return 1 / std::cosh(In(f, a).Num(0)); }},
      {"CSC", 1, 1, "s", N, S, FN { const double x = In(f, a).Num(0); return x == 0 ? Value(Fault::Div) : Value(1 / std::sin(x)); }},
      {"CSCH", 1, 1, "s", N, S, FN { const double x = In(f, a).Num(0); return x == 0 ? Value(Fault::Div) : Value(1 / std::sinh(x)); }},
      {"ACOT", 1, 1, "s", N, S, FN { return M_PI / 2 - std::atan(In(f, a).Num(0)); }},
      {"ACOTH", 1, 1, "s", N, S, FN { const double x = In(f, a).Num(0); return std::fabs(x) <= 1 ? Value(Fault::Num) : Value(std::atanh(1 / x)); }},
      {"DEGREES", 1, 1, "s", 0, S, FN { return In(f, a).Num(0) * 180 / M_PI; }},
      {"RADIANS", 1, 1, "s", 0, S, FN { return In(f, a).Num(0) * M_PI / 180; }},

      {"SUM", 1, 255, "|v", 0, S, FN {
         In in(f, a);
         double sum = 0, lost = 0; // Neumaier's, as long columns of cents need
         for (const Value &v : a)
           in.C.ForEach(v, [&](const Value &x, bool direct) {
             if (x.IsError())
               throw x.Error;
             if (!x.Is(Kind::Number) && (!direct || x.IsBlank()))
               return true;
             const double n = x.Is(Kind::Number) ? x.Number : in.Number(x);
             const double t = sum + n;
             lost += std::fabs(sum) >= std::fabs(n) ? (sum - t) + n : (n - t) + sum;
             sum = t;
             return true;
           });
         return std::isfinite(lost) ? sum + lost : sum;
       }},
      {"SUMSQ", 1, 255, "|v", 0, S, FN { double s = 0; for (double x : In(f, a).Numbers(0)) s += x * x; return s; }},
      {"PRODUCT", 1, 255, "|v", 0, S, FN { return Product(In(f, a).Numbers(0)); }},
      {"SUMPRODUCT", 1, 255, "|a", 0, S, FN {
         In in(f, a);
         std::vector<std::shared_ptr<Matrix>> m;
         for (size_t i = 0; i < a.size(); ++i) {
           m.push_back(in.Many(i));
           if (m[i]->Rows != m[0]->Rows || m[i]->Columns != m[0]->Columns)
             return Fault::Value;
         }
         double sum = 0;
         for (size_t k = 0; k < m[0]->Cells.size(); ++k) {
           double p = 1;
           for (const auto &one : m) {
             const Value &v = one->Cells[k];
             if (v.IsError())
               throw v.Error;
             p *= v.Is(Kind::Number) ? v.Number : 0;
           }
           sum += p;
         }
         return sum;
       }},
      {"SUBTOTAL", 2, 255, "s|v", 0, S, FN {
         In in(f, a);
         const int how = static_cast<int>(in.Whole(0));
         return how > 0 && how % 100 <= 11 && how < 112 ? Subtotal(in, how % 100, 1, how > 100, false, true) : Value(Fault::Value);
       }},
      {"AGGREGATE", 3, 255, "ss|v", N, S, FN {
         In in(f, a);
         const int how = static_cast<int>(in.Whole(0)), without = static_cast<int>(in.Whole(1, 0));
         if (without < 0 || without > 7)
           return Fault::Value;
         double k = 0;
         if (how >= 14) {
           if (a.size() < 4)
             return Fault::Value;
           k = in.Number(in.C.Single(a.back(), f));
           a.pop_back();
         }
         return Subtotal(in, how, 2, without % 2 == 1 || without == 7, without == 2 || without == 3 || without == 6 || without == 7, without < 4, k);
       }},
      {"SUMIF", 2, 3, "vsv", 0, S, FN {
         In in(f, a);
         CellRange shape;
         const auto at = Matching(in, 0, 2, shape);
         const Area from = in.Has(2) ? in.Where(2) : in.Where(0);
         const uint64_t across = shape.Column1 - shape.Column0 + 1;
         double sum = 0;
         for (uint64_t i : at) {
           const Value v = in.C.Read(from.Sheet, {from.Where.Row0 + static_cast<uint32_t>(i / across), from.Where.Column0 + static_cast<uint32_t>(i % across)});
           if (v.IsError())
             throw v.Error;
           if (v.Is(Kind::Number))
             sum += v.Number;
         }
         return sum;
       }},
      {"COUNTIF", 2, 2, "vs", 0, S, FN {
         In in(f, a);
         CellRange shape;
         if (const Criterion c = CriterionOf(in.C, a[1]); c.HoldsForBlank()) {
           // Of whole columns too, without going through them.
           const CellRange &w = in.Where(0).Where;
           double n = double(w.Row1 - w.Row0 + 1) * (w.Column1 - w.Column0 + 1);
           in.C.EachCell(in.Where(0), [&](CellRef, const Value &v) { n -= !c.Holds(in.C, v); });
           return n;
         }
         return double(Matching(in, 0, 2, shape).size());
       }},
      {"COUNTIFS", 2, 254, "|vs", 0, S, FN { In in(f, a); CellRange shape; return double(Matching(in, 0, SIZE_MAX, shape).size()); }},
      {"AVERAGEIF", 2, 3, "vsv", 0, S, FN {
         In in(f, a);
         CellRange shape;
         const auto at = Matching(in, 0, 2, shape);
         const Area from = in.Has(2) ? in.Where(2) : in.Where(0);
         const uint64_t across = shape.Column1 - shape.Column0 + 1;
         double sum = 0, n = 0;
         for (uint64_t i : at) {
           const Value v = in.C.Read(from.Sheet, {from.Where.Row0 + static_cast<uint32_t>(i / across), from.Where.Column0 + static_cast<uint32_t>(i % across)});
           if (v.IsError())
             throw v.Error;
           if (v.Is(Kind::Number))
             sum += v.Number, ++n;
         }
         return n == 0 ? Value(Fault::Div) : Value(sum / n);
       }},
#define OFMATCHING(result)                                                                                                    \
  FN {                                                                                                                        \
    In in(f, a);                                                                                                              \
    CellRange shape;                                                                                                          \
    const auto at = Matching(in, 1, SIZE_MAX, shape);                                                                         \
    const Area &from = in.Where(0);                                                                                           \
    if (from.Where.Row1 - from.Where.Row0 != shape.Row1 - shape.Row0 || from.Where.Column1 - from.Where.Column0 != shape.Column1 - shape.Column0) \
      return Fault::Value;                                                                                                    \
    const uint64_t across = shape.Column1 - shape.Column0 + 1;                                                                \
    double sum = 0, n = 0, low = 0, high = 0;                                                                                 \
    for (uint64_t i : at) {                                                                                                   \
      const Value v = in.C.Read(from.Sheet, {from.Where.Row0 + static_cast<uint32_t>(i / across), from.Where.Column0 + static_cast<uint32_t>(i % across)}); \
      if (v.IsError())                                                                                                        \
        throw v.Error;                                                                                                        \
      if (!v.Is(Kind::Number))                                                                                                \
        continue;                                                                                                             \
      low = n ? std::min(low, v.Number) : v.Number, high = n ? std::max(high, v.Number) : v.Number;                           \
      sum += v.Number, ++n;                                                                                                   \
    }                                                                                                                         \
    (void)low, (void)high;                                                                                                    \
    return result;                                                                                                            \
  }
      {"SUMIFS", 3, 255, "v|vs", 0, S, OFMATCHING(sum)},
      {"AVERAGEIFS", 3, 255, "v|vs", 0, S, OFMATCHING(n == 0 ? Value(Fault::Div) : Value(sum / n))},
      {"MAXIFS", 3, 255, "v|vs", N, S, OFMATCHING(high)},
      {"MINIFS", 3, 255, "v|vs", N, S, OFMATCHING(low)},
#undef OFMATCHING
      {"SUMX2MY2", 2, 2, "aa", 0, S, FN { std::vector<double> x, y; In(f, a).Pairs(0, 1, x, y); double s = 0; for (size_t i = 0; i < x.size(); ++i) s += x[i] * x[i] - y[i] * y[i]; return s; }},
      {"SUMX2PY2", 2, 2, "aa", 0, S, FN { std::vector<double> x, y; In(f, a).Pairs(0, 1, x, y); double s = 0; for (size_t i = 0; i < x.size(); ++i) s += x[i] * x[i] + y[i] * y[i]; return s; }},
      {"SUMXMY2", 2, 2, "aa", 0, S, FN { std::vector<double> x, y; In(f, a).Pairs(0, 1, x, y); double s = 0; for (size_t i = 0; i < x.size(); ++i) s += (x[i] - y[i]) * (x[i] - y[i]); return s; }},
      {"SERIESSUM", 4, 4, "sssa", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), n = in.Num(1), m = in.Num(2);
         double s = 0, i = 0;
         for (double k : in.Numbers(3))
           s += k * std::pow(x, n + m * i++);
         return s;
       }},
      {"ROMAN", 1, 2, "ss", 0, S, FN {
         In in(f, a);
         double n = in.Whole(0);
         const double form = in.Num(1, 0);
         if (n < 0 || n > 3999 || form < 0 || form > 4)
           return Fault::Value;
         static const std::pair<int, const char *> marks[] = {{1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"}, {50, "L"}, {40, "XL"}, {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"}};
         static const std::tuple<int, const char *, int> shorter[] = {{950, "LM", 1}, {990, "XM", 2}, {995, "VM", 3}, {999, "IM", 4}, {450, "LD", 1}, {490, "XD", 2}, {495, "VD", 3}, {499, "ID", 4}, {95, "VC", 1}, {99, "IC", 2}, {45, "VL", 1}, {49, "IL", 2}};
         std::string out;
         while (n > 0) {
           int best = 0;
           const char *mark = "";
           for (const auto &[v, s] : marks)
             if (v <= n) {
               best = v, mark = s;
               break;
             }
           for (const auto &[v, s, least] : shorter)
             if (v <= n && v > best && least <= form)
               best = v, mark = s;
           out += mark, n -= best;
         }
         return out;
       }},
      {"ARABIC", 1, 1, "s", N, S, FN {
         std::string s = In(f, a).Text(0);
         double sum = 0, last = 0;
         const bool minus = s.starts_with("-");
         for (size_t i = s.size(); i-- > size_t(minus);) {
           const char *at = std::strchr("IVXLCDM", std::toupper(static_cast<unsigned char>(s[i])));
           if (!at || !*at)
             return Fault::Value;
           const double v = std::array<double, 7>{1, 5, 10, 50, 100, 500, 1000}[static_cast<size_t>(at - "IVXLCDM") % 7];
           sum += v < last ? -v : v;
           last = std::max(last, v);
         }
         return minus ? -sum : sum;
       }},
      {"BASE", 2, 3, "sss", N, S, FN {
         In in(f, a);
         const double n = in.Whole(0), b = in.Whole(1), least = in.Whole(2, 0);
         if (n < 0 || n >= 9007199254740992.0 || b < 2 || b > 36 || least < 0 || least > 255)
           return Fault::Num;
         return InBase(n, static_cast<int>(b), static_cast<size_t>(least));
       }},
      {"DECIMAL", 2, 2, "ss", N, S, FN {
         In in(f, a);
         const double b = in.Whole(1);
         if (b < 2 || b > 36)
           return Fault::Num;
         return DigitsOf(in.Text(0), static_cast<int>(b));
       }},
      {"MMULT", 2, 2, "aa", R, S, FN {
         In in(f, a);
         const auto x = Square(in, 0), y = Square(in, 1);
         if (x[0].size() != y.size())
           return Fault::Value;
         return MatrixOf(static_cast<uint32_t>(x.size()), static_cast<uint32_t>(y[0].size()), [&](uint32_t r, uint32_t c) {
           double s = 0;
           for (size_t k = 0; k < y.size(); ++k)
             s += x[r][k] * y[k][c];
           return Value(s);
         });
       }},
      {"MINVERSE", 1, 1, "a", R, S, FN {
         In in(f, a);
         auto m = Square(in, 0);
         const size_t n = m.size();
         if (m[0].size() != n)
           return Fault::Value;
         for (size_t i = 0; i < n; ++i) {
           m[i].resize(n * 2);
           m[i][n + i] = 1;
         }
         if (Eliminate(m, n) == 0)
           return Fault::Num;
         return MatrixOf(static_cast<uint32_t>(n), static_cast<uint32_t>(n), [&](uint32_t r, uint32_t c) { return Value(m[r][n + c]); });
       }},
      {"MDETERM", 1, 1, "a", 0, S, FN {
         In in(f, a);
         auto m = Square(in, 0);
         return m[0].size() != m.size() ? Value(Fault::Value) : Value(Eliminate(m, m.size()));
       }},
      {"MUNIT", 1, 1, "s", N | R, S, FN {
         const double n = In(f, a).Whole(0);
         return n < 1 || n > 2000 ? Value(Fault::Value) : MatrixOf(static_cast<uint32_t>(n), static_cast<uint32_t>(n), [](uint32_t r, uint32_t c) { return Value(double(r == c)); });
       }},

      {"DEC2BIN", 1, 2, "ss", 0, S, Rebase<10, 2>},
      {"DEC2OCT", 1, 2, "ss", 0, S, Rebase<10, 8>},
      {"DEC2HEX", 1, 2, "ss", 0, S, Rebase<10, 16>},
      {"BIN2DEC", 1, 1, "s", 0, S, Rebase<2, 10>},
      {"BIN2OCT", 1, 2, "ss", 0, S, Rebase<2, 8>},
      {"BIN2HEX", 1, 2, "ss", 0, S, Rebase<2, 16>},
      {"OCT2BIN", 1, 2, "ss", 0, S, Rebase<8, 2>},
      {"OCT2DEC", 1, 1, "s", 0, S, Rebase<8, 10>},
      {"OCT2HEX", 1, 2, "ss", 0, S, Rebase<8, 16>},
      {"HEX2BIN", 1, 2, "ss", 0, S, Rebase<16, 2>},
      {"HEX2OCT", 1, 2, "ss", 0, S, Rebase<16, 8>},
      {"HEX2DEC", 1, 1, "s", 0, S, Rebase<16, 10>},
      {"BITAND", 2, 2, "ss", N, S, Bits<'&'>},
      {"BITOR", 2, 2, "ss", N, S, Bits<'|'>},
      {"BITXOR", 2, 2, "ss", N, S, Bits<'x'>},
      {"BITLSHIFT", 2, 2, "ss", N, S, Bits<'l'>},
      {"BITRSHIFT", 2, 2, "ss", N, S, Bits<'r'>},
      {"DELTA", 1, 2, "ss", 0, S, FN { In in(f, a); return double(in.Num(0) == in.Num(1, 0)); }},
      {"GESTEP", 1, 2, "ss", 0, S, FN { In in(f, a); return double(in.Num(0) >= in.Num(1, 0)); }},
      {"ERF", 1, 2, "ss", 0, S, FN { In in(f, a); return in.Has(1) ? std::erf(in.Num(1)) - std::erf(in.Num(0)) : std::erf(in.Num(0)); }},
      {"ERF.PRECISE", 1, 1, "s", N, S, Plain<std::erf>},
      {"ERFC", 1, 1, "s", 0, S, Plain<std::erfc>},
      {"ERFC.PRECISE", 1, 1, "s", N, S, Plain<std::erfc>},
      {"CONVERT", 3, 3, "sss", 0, S, ConvertUnits},

      {"ISBLANK", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].IsBlank()); }},
      {"ISERROR", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].IsError()); }},
      {"ISERR", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].IsError() && a[0].Error != Fault::NA); }},
      {"ISNA", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].IsError() && a[0].Error == Fault::NA); }},
      {"ISNUMBER", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].Is(Kind::Number)); }},
      {"ISTEXT", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].Is(Kind::Text)); }},
      {"ISNONTEXT", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(!a[0].Is(Kind::Text)); }},
      {"ISLOGICAL", 1, 1, "s", 0, S, FN { (void)f; return Value::Truth(a[0].Is(Kind::Bool)); }},
      {"ISREF", 1, 1, "v", 0, S, FN { (void)f; return Value::Truth(a[0].Is(Kind::Cells)); }},
      {"ISEVEN", 1, 1, "s", 0, S, FN { return Value::Truth(std::fmod(In(f, a).Whole(0), 2) == 0); }},
      {"ISODD", 1, 1, "s", 0, S, FN { return Value::Truth(std::fmod(In(f, a).Whole(0), 2) != 0); }},
      {"ISFORMULA", 1, 1, "v", N, S, FN {
         In in(f, a);
         const Area &w = in.Where(0);
         const Cell *c = in.C.Book().Sheets[w.Sheet].CellAt({w.Where.Row0, w.Where.Column0});
         return Value::Truth(c && c->Formula);
       }},
      {"N", 1, 1, "s", 0, S, FN { (void)f; return a[0].IsError() ? a[0] : a[0].Is(Kind::Number) || a[0].Is(Kind::Bool) ? Value(a[0].Number) : Value(0.0); }},
      {"T", 1, 1, "s", 0, S, FN { (void)f; return a[0].IsError() || a[0].Is(Kind::Text) ? a[0] : Value(std::string()); }},
      {"TYPE", 1, 1, "v", 0, S, FN {
         if (a[0].Is(Kind::Array))
           return 64.0;
         const Value v = f.Calc.Single(a[0], f);
         return v.Is(Kind::Text) ? 2.0 : v.Is(Kind::Bool) ? 4.0 : v.IsError() ? 16.0 : 1.0;
       }},
      {"ERROR.TYPE", 1, 1, "s", 0, S, FN {
         (void)f;
         if (!a[0].IsError())
           return Fault::NA;
         switch (a[0].Error) {
         case Fault::Null: return 1.0;
         case Fault::Div: return 2.0;
         case Fault::Value: return 3.0;
         case Fault::Ref: return 4.0;
         case Fault::Name: return 5.0;
         case Fault::Num: return 6.0;
         case Fault::NA: return 7.0;
         case Fault::Data: return 8.0;
         case Fault::Spill: return 9.0;
         case Fault::Calc: return 14.0;
         }
         return Fault::NA;
       }},
  };
  return all;
}

// ---------------------------------------------------------------------------
// Finding them

const Function *FindFunction(const std::string &name) {
  static const auto all = [] {
    std::unordered_map<std::string, const Function *> out;
    for (const auto *list : {&MathFunctions(), &StatisticFunctions(), &LookupFunctions(), &TextFunctions(), &DateFunctions(), &MoneyFunctions()})
      for (const Function &f : *list)
        out.emplace(f.Name, &f);
    return out;
  }();
  const auto it = all.find(name);
  return it == all.end() ? nullptr : it->second;
}

bool IsKnownElsewhere(const std::string &name) {
  static const std::set<std::string> others = {
      "ACCRINT", "ACCRINTM", "AMORDEGRC", "AMORLINC", "ASC", "BAHTTEXT", "BESSELI", "BESSELJ", "BESSELK", "BESSELY", "BYCOL", "BYROW", "CALL",
      "COMPLEX", "COPILOT", "COUPDAYBS", "COUPDAYS", "COUPDAYSNC", "COUPNCD", "COUPNUM", "COUPPCD", "CUBEKPIMEMBER", "CUBEMEMBER", "CUBEMEMBERPROPERTY",
      "CUBERANKEDMEMBER", "CUBESET", "CUBESETCOUNT", "CUBEVALUE", "DBCS", "DETECTLANGUAGE", "DISC", "DURATION", "ENCODEURL", "EUROCONVERT", "FILTERXML",
      "FORECAST.ETS", "FORECAST.ETS.CONFINT", "FORECAST.ETS.SEASONALITY", "FORECAST.ETS.STAT", "GROUPBY", "IMABS", "IMAGE", "IMAGINARY", "IMARGUMENT",
      "IMCONJUGATE", "IMCOS", "IMCOSH", "IMCOT", "IMCSC", "IMCSCH", "IMDIV", "IMEXP", "IMLN", "IMLOG10", "IMLOG2", "IMPOWER", "IMPRODUCT", "IMREAL",
      "IMSEC", "IMSECH", "IMSIN", "IMSINH", "IMSQRT", "IMSUB", "IMSUM", "IMTAN", "INFO", "INTRATE", "ISOMITTED", "JIS", "LAMBDA", "MAKEARRAY", "MAP",
      "MDURATION", "ODDFPRICE", "ODDFYIELD", "ODDLPRICE", "ODDLYIELD", "PERCENTOF", "PHONETIC", "PIVOTBY", "PRICE", "PRICEDISC", "PRICEMAT", "RECEIVED",
      "REDUCE", "REGEXEXTRACT", "REGEXREPLACE", "REGEXTEST", "REGISTER.ID", "RTD", "SCAN", "STOCKHISTORY", "TBILLEQ", "TBILLPRICE", "TBILLYIELD",
      "TRANSLATE", "TRIMRANGE", "WEBSERVICE", "YIELD", "YIELDDISC", "YIELDMAT"};
  return others.count(name) > 0;
}

const std::vector<FunctionInfo> &CommonFunctions() {
  static const std::vector<FunctionInfo> all = {
      {"Numbers", "SUM", "SUM(numbers)", "Adds them up"},
      {"Numbers", "AVERAGE", "AVERAGE(numbers)", "Their average"},
      {"Numbers", "COUNT", "COUNT(cells)", "How many are numbers"},
      {"Numbers", "COUNTA", "COUNTA(cells)", "How many aren't empty"},
      {"Numbers", "MIN", "MIN(numbers)", "The smallest"},
      {"Numbers", "MAX", "MAX(numbers)", "The largest"},
      {"Numbers", "ROUND", "ROUND(number, decimals)", "Rounded"},
      {"With conditions", "SUMIF", "SUMIF(cells, condition, sum cells)", "Adds up those a condition holds for"},
      {"With conditions", "SUMIFS", "SUMIFS(sum cells, cells, condition, ...)", "The same with several conditions"},
      {"With conditions", "COUNTIF", "COUNTIF(cells, condition)", "How many a condition holds for"},
      {"With conditions", "COUNTIFS", "COUNTIFS(cells, condition, ...)", "The same with several conditions"},
      {"With conditions", "AVERAGEIF", "AVERAGEIF(cells, condition, average cells)", "The average of those a condition holds for"},
      {"Logic", "IF", "IF(condition, then, otherwise)", "One of two values"},
      {"Logic", "IFS", "IFS(condition, value, ...)", "The first whose condition holds"},
      {"Logic", "AND", "AND(conditions)", "Whether all hold"},
      {"Logic", "OR", "OR(conditions)", "Whether any holds"},
      {"Logic", "IFERROR", "IFERROR(value, instead)", "Something else for an error"},
      {"Looking up", "XLOOKUP", "XLOOKUP(value, look in, give from, if not found)", "Finds a value and gives what's beside it"},
      {"Looking up", "VLOOKUP", "VLOOKUP(value, table, column, FALSE)", "Finds a row by its first column"},
      {"Looking up", "INDEX", "INDEX(cells, row, column)", "A cell by its place"},
      {"Looking up", "MATCH", "MATCH(value, cells, 0)", "The place a value is at"},
      {"Looking up", "FILTER", "FILTER(cells, conditions)", "The rows a condition holds for"},
      {"Looking up", "UNIQUE", "UNIQUE(cells)", "Each value once"},
      {"Looking up", "SORT", "SORT(cells)", "In order"},
      {"Texts", "CONCAT", "CONCAT(texts)", "Joins them"},
      {"Texts", "TEXTJOIN", "TEXTJOIN(between, TRUE, texts)", "Joins them with something between"},
      {"Texts", "LEFT", "LEFT(text, letters)", "Its first letters"},
      {"Texts", "RIGHT", "RIGHT(text, letters)", "Its last letters"},
      {"Texts", "MID", "MID(text, from, letters)", "Some from its middle"},
      {"Texts", "LEN", "LEN(text)", "How long it is"},
      {"Texts", "TRIM", "TRIM(text)", "Without extra spaces"},
      {"Texts", "TEXT", "TEXT(value, format)", "A number as a text"},
      {"Dates", "TODAY", "TODAY()", "Today's date"},
      {"Dates", "NOW", "NOW()", "The date and time"},
      {"Dates", "DATE", "DATE(year, month, day)", "A date"},
      {"Dates", "YEAR", "YEAR(date)", "Its year"},
      {"Dates", "MONTH", "MONTH(date)", "Its month"},
      {"Dates", "DATEDIF", "DATEDIF(from, to, \"d\")", "Days, months or years between dates"},
      {"Dates", "NETWORKDAYS", "NETWORKDAYS(from, to)", "Working days between dates"},
      {"Money", "PMT", "PMT(rate, payments, -loan)", "What's paid each time on a loan"},
      {"Money", "PV", "PV(rate, payments, payment)", "What payments are worth now"},
      {"Money", "FV", "FV(rate, payments, payment)", "What savings come to"},
      {"Money", "NPV", "NPV(rate, amounts)", "What future amounts are worth now"},
      {"Money", "IRR", "IRR(amounts)", "The return on an investment"},
  };
  return all;
}

} // namespace XLSX
