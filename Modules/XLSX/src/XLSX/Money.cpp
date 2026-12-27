// Functions for loans, savings and investments, and those that go through
// a table as a database.
#include "XLSX/FunctionHelp.h"

#include <algorithm>
#include <numeric>

namespace XLSX {

double Reduced(In &in, int how, std::vector<double> v, double k); // In Statistics.cpp

static double Grown(double r, double n) { return std::pow(1 + r, n); }
// (Grown - 1) / r, exact for the smallest rates too.
static double Added(double r, double n) { return r == 0 ? n : r <= -1 ? (Grown(r, n) - 1) / r : std::expm1(n * std::log1p(r)) / r; }
static double Payment(double r, double n, double pv, double fv, bool first) {
  if (n == 0)
    throw Fault::Num;
  return -(pv * Grown(r, n) + fv) / (Added(r, n) * (first ? 1 + r : 1));
}
static double Future(double r, double n, double pmt, double pv, bool first) {
  return -(pv * Grown(r, n) + pmt * (first ? 1 + r : 1) * Added(r, n));
}
static double InterestIn(double r, double k, double n, double pv, double fv, bool first) {
  if (k < 1 || k >= n + 1)
    throw Fault::Num;
  const double pmt = Payment(r, n, pv, fv, first);
  if (first && k == 1)
    return 0;
  const double owed = Future(r, k - 1, pmt, pv, first);
  return (first ? owed / (1 + r) : owed) * r;
}

// Where of comes to 0, from a guess on: Newton's, then halving between
// ends of either sign.
static Value Solve(double guess, double low, const std::function<double(double)> &of) {
  double x = guess;
  for (int i = 0; i < 60; ++i) {
    const double y = of(x);
    if (!std::isfinite(y))
      break;
    if (x < low + 1e-3)
      break; // Everything's nothing by there: no answer.
    if (std::fabs(y) < 1e-11)
      return x;
    const double h = std::max(1e-7, std::fabs(x) * 1e-7), slope = (of(x + h) - of(x - h)) / (2 * h);
    if (slope == 0 || !std::isfinite(slope))
      break;
    const double next = std::max(x - y / slope, (x + low) / 2);
    if (std::fabs(next - x) < 1e-14 * std::max(1.0, std::fabs(x))) {
      if (std::fabs(of(next)) < 1e-8)
        return next;
      break;
    }
    x = next;
  }
  double a = 0, b = 0, last = low + 1e-9, was = of(last);
  bool found = false;
  for (double at : {-0.99, -0.9, -0.75, -0.5, -0.25, -0.1, -0.05, -0.01, 0.0, 0.01, 0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 100.0, 1000.0}) {
    const double y = of(at);
    if (std::isfinite(was) && std::isfinite(y) && was * y <= 0 && at > low) {
      // The one nearest the guess.
      if (!found || std::fabs((last + at) / 2 - guess) < std::fabs((a + b) / 2 - guess))
        a = last, b = at;
      found = true;
    }
    last = at, was = y;
  }
  if (!found)
    return Fault::Num;
  const bool rises = of(a) < 0;
  for (int i = 0; i < 200; ++i) {
    const double mid = (a + b) / 2;
    ((of(mid) < 0) == rises ? a : b) = mid;
  }
  return (a + b) / 2;
}

static Value Rate(In &in) {
  const double n = in.Num(0), pmt = in.Num(1), pv = in.Num(2), fv = in.Num(3, 0);
  const bool first = in.Num(4, 0) != 0;
  if (n <= 0)
    return Fault::Num;
  const double size = std::fabs(pv) + std::fabs(pmt) + std::fabs(fv);
  if (size == 0)
    return Fault::Num;
  return Solve(in.Num(5, 0.1), -1, [&](double r) {
    return (pv * Grown(r, n) + pmt * (first ? 1 + r : 1) * Added(r, n) + fv) / std::max(1.0, Grown(r, n)) / size;
  });
}

static Value Periods(In &in) {
  const double r = in.Num(0), pmt = in.Num(1), pv = in.Num(2), fv = in.Num(3, 0);
  if (r == 0)
    return pmt == 0 ? Value(Fault::Num) : Value(-(pv + fv) / pmt);
  const double k = pmt * (in.Num(4, 0) != 0 ? 1 + r : 1) / r;
  const double share = (k - fv) / (k + pv);
  return share <= 0 ? Value(Fault::Num) : Value(std::log(share) / std::log1p(r));
}

static Value Returns(In &in) {
  const auto v = in.Numbers(0, 1);
  if (std::none_of(v.begin(), v.end(), [](double x) { return x > 0; }) || std::none_of(v.begin(), v.end(), [](double x) { return x < 0; }))
    return Fault::Num;
  const double size = std::accumulate(v.begin(), v.end(), 0.0, [](double s, double x) { return s + std::fabs(x); });
  return Solve(in.Num(1, 0.1), -1, [&](double r) {
    double s = 0;
    for (size_t i = 0; i < v.size(); ++i)
      s += v[i] / Grown(r, double(i));
    return s / size;
  });
}

static void Dated(In &in, size_t values, std::vector<double> &v, std::vector<double> &d) {
  for (const Value &x : in.Many(values)->Cells)
    v.push_back(in.Number(x));
  for (const Value &x : in.Many(values + 1)->Cells)
    d.push_back(std::floor(in.Number(x)));
  if (v.size() != d.size() || v.empty() || *std::min_element(d.begin(), d.end()) < d[0])
    throw Fault::Num;
}

static Value Declining(In &in, bool variable) {
  // VDB from one time to another, or DDB in one period.
  const double cost = in.Num(0), salvage = in.Num(1), life = in.Num(2);
  const double from = variable ? in.Num(3) : in.Num(3) - 1, to = variable ? in.Num(4) : in.Num(3);
  const double factor = in.Num(variable ? 5 : 4, 2);
  const bool straight = variable && !in.Truth(6);
  if (cost < 0 || salvage < 0 || life <= 0 || from < 0 || to < from || to > life || factor <= 0)
    return Fault::Num;
  double left = cost, sum = 0;
  bool line = false;
  double each = 0;
  for (double k = 0; k < std::ceil(to); ++k) {
    double cut = std::min(left * std::min(1.0, factor / life), std::max(0.0, left - salvage));
    if (straight) {
      if (!line && life - k > 0 && (left - salvage) / (life - k) > cut)
        line = true, each = (left - salvage) / (life - k);
      if (line)
        cut = std::max(0.0, std::min(each, left - salvage));
    }
    const double share = std::min(to, k + 1) - std::max(from, k);
    if (share > 0)
      sum += cut * share;
    left -= cut;
  }
  return sum;
}

double YearShare(In &in, double from, double to, int basis); // In Dates.cpp

// A database function: the rows of a table some criteria hold for.
template <int How> static Value Database(Frame &f, Args &a) {
  In in(f, a);
  const auto table = in.Many(0), criteria = in.Many(2);
  auto column = [&](const Value &v) -> int64_t {
    const std::string name = Folded(in.C.ToText(v));
    for (uint32_t c = 0; c < table->Columns; ++c)
      if (Folded(in.C.ToText(table->At(0, c))) == name)
        return c;
    return -1;
  };
  int64_t field = -1;
  if (in.Has(1)) {
    field = a[1].Is(Kind::Number) ? static_cast<int64_t>(a[1].Number) - 1 : column(a[1]);
    if (field < 0 || field >= table->Columns)
      return Fault::Value;
  } else if (How != 2 && How != 3) {
    return Fault::Value;
  }
  std::vector<std::pair<int64_t, std::vector<std::optional<Criterion>>>> wanted;
  for (uint32_t c = 0; c < criteria->Columns; ++c) {
    wanted.emplace_back(column(criteria->At(0, c)), std::vector<std::optional<Criterion>>{});
    for (uint32_t r = 1; r < criteria->Rows; ++r) {
      const Value &v = criteria->At(r, c);
      std::optional<Criterion> one;
      if (!v.IsBlank()) {
        one = CriterionOf(in.C, v);
        // (A text here is how the cell's begins.)
        if (v.Is(Kind::Text) && one->Op == '=' && one->Of.Is(Kind::Text) && !v.Text.starts_with("=") && !one->Blank)
          one->Folded += "*", one->Pattern = true;
      }
      wanted.back().second.push_back(std::move(one));
    }
  }
  std::vector<double> numbers;
  std::vector<Value> found;
  for (uint32_t r = 1; r < table->Rows; ++r) {
    bool any = criteria->Rows < 2;
    for (uint32_t k = 0; k + 1 < criteria->Rows && !any; ++k) {
      any = true;
      for (const auto &[at, list] : wanted)
        if (list[k])
          any &= at >= 0 && list[k]->Holds(in.C, table->At(r, static_cast<uint32_t>(at)));
    }
    if (!any)
      continue;
    const Value v = field < 0 ? Value(1.0) : table->At(r, static_cast<uint32_t>(field));
    if (v.IsError())
      return v;
    if (!v.IsBlank())
      found.push_back(v);
    if (v.Is(Kind::Number))
      numbers.push_back(v.Number);
  }
  if (How == 0) // DGET
    return found.empty() ? Value(Fault::Value) : found.size() > 1 ? Value(Fault::Num) : found[0];
  return How == 3 ? double(found.size()) : Reduced(in, How, std::move(numbers), 0);
}

#define FN [](Frame & f, Args & a) -> Value
#define USE(expression) FN { In in(f, a); return expression; }
const std::vector<Function> &MoneyFunctions() {
  static constexpr uint8_t N = Function_New;
  static constexpr Special S = Special::None;
  static const std::vector<Function> all = {
      {"PMT", 3, 5, "sssss", 0, S, USE(Payment(in.Num(0), in.Num(1), in.Num(2), in.Num(3, 0), in.Num(4, 0) != 0))},
      {"IPMT", 4, 6, "ssssss", 0, S, USE(InterestIn(in.Num(0), in.Num(1), in.Num(2), in.Num(3), in.Num(4, 0), in.Num(5, 0) != 0))},
      {"PPMT", 4, 6, "ssssss", 0, S, USE(Payment(in.Num(0), in.Num(2), in.Num(3), in.Num(4, 0), in.Num(5, 0) != 0) - InterestIn(in.Num(0), in.Num(1), in.Num(2), in.Num(3), in.Num(4, 0), in.Num(5, 0) != 0))},
      {"FV", 3, 5, "sssss", 0, S, USE(Future(in.Num(0), in.Num(1), in.Num(2), in.Num(3, 0), in.Num(4, 0) != 0))},
      {"PV", 3, 5, "sssss", 0, S, FN {
         In in(f, a);
         const double r = in.Num(0), n = in.Num(1), pmt = in.Num(2), fv = in.Num(3, 0);
         return -(fv + pmt * (in.Num(4, 0) != 0 ? 1 + r : 1) * Added(r, n)) / Grown(r, n);
       }},
      {"NPER", 3, 5, "sssss", 0, S, USE(Periods(in))},
      {"RATE", 3, 6, "ssssss", 0, S, USE(Rate(in))},
      {"NPV", 2, 255, "s|v", 0, S, FN {
         In in(f, a);
         const double r = in.Num(0);
         if (r == -1)
           return Fault::Div;
         double s = 0, i = 1;
         for (double v : in.Numbers(1))
           s += v / Grown(r, i++);
         return s;
       }},
      {"IRR", 1, 2, "as", 0, S, USE(Returns(in))},
      {"MIRR", 3, 3, "ass", 0, S, FN {
         In in(f, a);
         const auto v = in.Numbers(0, 1);
         const double r = in.Num(1), s = in.Num(2), n = double(v.size());
         double out = 0, back = 0;
         for (size_t i = 0; i < v.size(); ++i)
           (v[i] < 0 ? out : back) += v[i] / Grown(v[i] < 0 ? r : s, double(i));
         if (out == 0 || back == 0 || n < 2)
           return Fault::Div;
         return std::pow(-back * Grown(s, n - 1) / out, 1 / (n - 1)) - 1;
       }},
      {"XNPV", 3, 3, "saa", 0, S, FN {
         In in(f, a);
         const double r = in.Num(0);
         std::vector<double> v, d;
         Dated(in, 1, v, d);
         if (r <= -1)
           return Fault::Num;
         double s = 0;
         for (size_t i = 0; i < v.size(); ++i)
           s += v[i] / Grown(r, (d[i] - d[0]) / 365);
         return s;
       }},
      {"XIRR", 2, 3, "aas", 0, S, FN {
         In in(f, a);
         std::vector<double> v, d;
         Dated(in, 0, v, d);
         if (std::none_of(v.begin(), v.end(), [](double x) { return x > 0; }) || std::none_of(v.begin(), v.end(), [](double x) { return x < 0; }))
           return Fault::Num;
         const double size = std::accumulate(v.begin(), v.end(), 0.0, [](double s, double x) { return s + std::fabs(x); });
         return Solve(in.Num(2, 0.1), -1, [&](double r) {
           double s = 0;
           for (size_t i = 0; i < v.size(); ++i)
             s += v[i] / Grown(r, (d[i] - d[0]) / 365);
           return s / size;
         });
       }},
      {"SLN", 3, 3, "sss", 0, S, FN { In in(f, a); const double n = in.Num(2); return n == 0 ? Value(Fault::Div) : Value((in.Num(0) - in.Num(1)) / n); }},
      {"SYD", 4, 4, "ssss", 0, S, FN {
         In in(f, a);
         const double n = in.Num(2), k = in.Num(3);
         return n <= 0 || k < 1 || k > n ? Value(Fault::Num) : Value((in.Num(0) - in.Num(1)) * (n - k + 1) * 2 / (n * (n + 1)));
       }},
      {"DB", 4, 5, "sssss", 0, S, FN {
         In in(f, a);
         const double cost = in.Num(0), salvage = in.Num(1), life = in.Num(2), k = in.Whole(3), months = in.Whole(4, 12);
         if (cost < 0 || salvage < 0 || life <= 0 || k < 1 || months < 1 || months > 12 || k > life + (months < 12))
           return Fault::Num;
         if (cost == 0)
           return 0.0;
         const double rate = RoundTo(1 - std::pow(salvage / cost, 1 / life), 3, 'n');
         double gone = cost * rate * months / 12;
         if (k == 1)
           return gone;
         double cut = 0;
         for (double i = 2; i <= k; ++i) {
           cut = (cost - gone) * rate * (i > life ? (12 - months) / 12 : 1);
           gone += cut;
         }
         return cut;
       }},
      {"DDB", 4, 5, "sssss", 0, S, USE(Declining(in, false))},
      {"VDB", 5, 7, "sssssss", 0, S, USE(Declining(in, true))},
#define BETWEEN(part)                                                                                               \
  FN {                                                                                                              \
    In in(f, a);                                                                                                    \
    const double r = in.Num(0), n = in.Num(1), pv = in.Num(2), from = std::ceil(in.Num(3)), to = std::floor(in.Num(4)), kind = in.Num(5); \
    if (r <= 0 || n <= 0 || pv <= 0 || from < 1 || to < from || to > n || (kind != 0 && kind != 1))                 \
      return Fault::Num;                                                                                            \
    const double pmt = Payment(r, n, pv, 0, kind == 1);                                                             \
    (void)pmt;                                                                                                      \
    double s = 0;                                                                                                   \
    for (double k = from; k <= to; ++k)                                                                             \
      s += part;                                                                                                    \
    return s;                                                                                                       \
  }
      {"CUMIPMT", 6, 6, "ssssss", 0, S, BETWEEN(InterestIn(r, k, n, pv, 0, kind == 1))},
      {"CUMPRINC", 6, 6, "ssssss", 0, S, BETWEEN(pmt - InterestIn(r, k, n, pv, 0, kind == 1))},
#undef BETWEEN
      {"ISPMT", 4, 4, "ssss", 0, S, USE(-in.Num(3) * in.Num(0) * (1 - in.Num(1) / in.Num(2)))},
      {"EFFECT", 2, 2, "ss", 0, S, FN { In in(f, a); const double r = in.Num(0), n = in.Whole(1); return r <= 0 || n < 1 ? Value(Fault::Num) : Value(Grown(r / n, n) - 1); }},
      {"NOMINAL", 2, 2, "ss", 0, S, FN { In in(f, a); const double r = in.Num(0), n = in.Whole(1); return r <= 0 || n < 1 ? Value(Fault::Num) : Value((std::pow(1 + r, 1 / n) - 1) * n); }},
      {"RRI", 3, 3, "sss", N, S, FN { In in(f, a); const double n = in.Num(0), pv = in.Num(1); return n <= 0 || pv == 0 ? Value(Fault::Num) : Value(std::pow(in.Num(2) / pv, 1 / n) - 1); }},
      {"PDURATION", 3, 3, "sss", N, S, FN { In in(f, a); const double r = in.Num(0), pv = in.Num(1), fv = in.Num(2); return r <= 0 || pv <= 0 || fv <= 0 ? Value(Fault::Num) : Value((std::log(fv) - std::log(pv)) / std::log1p(r)); }},
      {"FVSCHEDULE", 2, 2, "sa", 0, S, FN {
         In in(f, a);
         double v = in.Num(0);
         for (const Value &r : in.Many(1)->Cells)
           v *= 1 + (r.IsBlank() ? 0 : in.Number(r));
         return v;
       }},
      {"DOLLARDE", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), by = in.Whole(1);
         if (by < 1)
           return by < 0 ? Fault::Num : Fault::Div;
         return std::trunc(x) + (x - std::trunc(x)) * std::pow(10, std::ceil(std::log10(by))) / by;
       }},
      {"DOLLARFR", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), by = in.Whole(1);
         if (by < 1)
           return by < 0 ? Fault::Num : Fault::Div;
         return std::trunc(x) + (x - std::trunc(x)) * by / std::pow(10, std::ceil(std::log10(by)));
       }},
      {"DSUM", 3, 3, "asa", 0, S, Database<9>},
      {"DAVERAGE", 3, 3, "asa", 0, S, Database<1>},
      {"DCOUNT", 3, 3, "asa", 0, S, Database<2>},
      {"DCOUNTA", 3, 3, "asa", 0, S, Database<3>},
      {"DMAX", 3, 3, "asa", 0, S, Database<4>},
      {"DMIN", 3, 3, "asa", 0, S, Database<5>},
      {"DPRODUCT", 3, 3, "asa", 0, S, Database<6>},
      {"DSTDEV", 3, 3, "asa", 0, S, Database<7>},
      {"DSTDEVP", 3, 3, "asa", 0, S, Database<8>},
      {"DVAR", 3, 3, "asa", 0, S, Database<10>},
      {"DVARP", 3, 3, "asa", 0, S, Database<11>},
      {"DGET", 3, 3, "asa", 0, S, Database<0>},
  };
  return all;
}

} // namespace XLSX
