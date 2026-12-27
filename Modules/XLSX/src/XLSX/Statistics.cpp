// Functions about many numbers, and what they're likely to be.
#include "XLSX/FunctionHelp.h"

#include <algorithm>
#include <map>
#include <numeric>

namespace XLSX {

// ---------------------------------------------------------------------------
// Special mathematics

double NormalCumulative(double z) { return 0.5 * std::erfc(-z / M_SQRT2); }

double NormalInverse(double p) {
  if (!(p > 0 && p < 1))
    throw Fault::Num;
  // Acklam's, then made exact by two steps of Halley's.
  static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00};
  static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01};
  static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00};
  static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00};
  double x;
  if (p < 0.02425 || p > 1 - 0.02425) {
    const double q = std::sqrt(-2 * std::log(p < 0.5 ? p : 1 - p));
    x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
    if (p > 0.5)
      x = -x;
  } else {
    const double q = p - 0.5, r = q * q;
    x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q / (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1);
  }
  for (int i = 0; i < 2; ++i) {
    const double e = x < 0 ? NormalCumulative(x) - p : (1 - p) - 0.5 * std::erfc(x / M_SQRT2);
    const double u = e * std::sqrt(2 * M_PI) * std::exp(x * x / 2);
    x -= u / (1 + x * u / 2);
  }
  return x;
}

double GammaPart(double a, double x) {
  if (x <= 0)
    return 0;
  const double front = std::exp(-x + a * std::log(x) - std::lgamma(a));
  if (x < a + 1) {
    double term = 1 / a, sum = term;
    for (double n = a + 1; std::fabs(term) > std::fabs(sum) * 1e-17 && n < a + 100000; ++n)
      sum += term *= x / n;
    return sum * front;
  }
  double b = x + 1 - a, c = 1e300, d = 1 / b, h = d;
  for (int i = 1; i < 100000; ++i) {
    const double an = -i * (i - a);
    b += 2;
    d = an * d + b;
    d = std::fabs(d) < 1e-300 ? 1e-300 : d;
    c = b + an / c;
    c = std::fabs(c) < 1e-300 ? 1e-300 : c;
    d = 1 / d;
    h *= d * c;
    if (std::fabs(d * c - 1) < 1e-16)
      break;
  }
  return 1 - front * h;
}

double LogBeta(double a, double b) { return std::lgamma(a) + std::lgamma(b) - std::lgamma(a + b); }

double BetaPart(double x, double a, double b) {
  if (x <= 0)
    return 0;
  if (x >= 1)
    return 1;
  if (x > (a + 1) / (a + b + 2))
    return 1 - BetaPart(1 - x, b, a);
  double c = 1, d = 1 - (a + b) * x / (a + 1);
  auto safe = [](double v) { return std::fabs(v) < 1e-300 ? 1e-300 : v; };
  d = 1 / safe(d);
  double h = d;
  for (int m = 1; m < 100000; ++m) {
    double k = m * (b - m) * x / ((a + 2 * m - 1) * (a + 2 * m));
    d = 1 / safe(1 + k * d), c = safe(1 + k / c);
    h *= d * c;
    k = -(a + m) * (a + b + m) * x / ((a + 2 * m) * (a + 2 * m + 1));
    d = 1 / safe(1 + k * d), c = safe(1 + k / c);
    h *= d * c;
    if (std::fabs(d * c - 1) < 1e-16)
      break;
  }
  return std::exp(a * std::log(x) + b * std::log1p(-x) - LogBeta(a, b)) / a * h;
}

double Inverse(double p, double low, double high, const std::function<double(double)> &of) {
  if (!std::isfinite(high))
    for (high = std::max(1.0, low + 1); of(high) < p && high < 1e300;)
      high *= 2;
  if (!std::isfinite(low))
    for (low = -1; of(low) > p && low > -1e300;)
      low *= 2;
  for (int i = 0; i < 400; ++i) {
    const double mid = low + (high - low) / 2;
    if (mid == low || mid == high)
      break;
    (of(mid) < p ? low : high) = mid;
  }
  return (low + high) / 2;
}

double TCumulative(double t, double df) {
  const double half = 0.5 * BetaPart(df / (df + t * t), df / 2, 0.5);
  return t > 0 ? 1 - half : half;
}
static double TRight(double t, double df) { return t >= 0 ? 0.5 * BetaPart(df / (df + t * t), df / 2, 0.5) : 1 - TRight(-t, df); }
static double FRight(double x, double a, double b) { return x <= 0 ? 1 : BetaPart(b / (b + a * x), b / 2, a / 2); }
static double ChiRight(double x, double df) { return x <= 0 ? 1 : 1 - GammaPart(df / 2, x / 2); }
static double LogChoose(double n, double k) { return std::lgamma(n + 1) - std::lgamma(k + 1) - std::lgamma(n - k + 1); }
static double Binomial(double k, double n, double p) {
  if (k < 0 || k > n)
    return 0;
  if (p <= 0)
    return k == 0;
  if (p >= 1)
    return k == n;
  return std::exp(LogChoose(n, k) + k * std::log(p) + (n - k) * std::log1p(-p));
}

// ---------------------------------------------------------------------------

static double Mean(const std::vector<double> &v) {
  if (v.empty())
    throw Fault::Div;
  const double m = std::accumulate(v.begin(), v.end(), 0.0) / double(v.size());
  double rest = 0;
  for (double x : v)
    rest += x - m;
  return m + rest / double(v.size());
}
static double Squares(const std::vector<double> &v) {
  const double m = Mean(v);
  double s = 0;
  for (double x : v)
    s += (x - m) * (x - m);
  return s;
}
static double Variance(const std::vector<double> &v, bool sample) {
  if (v.size() < 1 + size_t(sample))
    throw Fault::Div;
  return Squares(v) / double(v.size() - sample);
}
static double Percentile(std::vector<double> v, double p, bool inclusive) {
  if (v.empty())
    throw Fault::Num;
  std::sort(v.begin(), v.end());
  const double n = double(v.size()), at = inclusive ? p * (n - 1) : p * (n + 1) - 1;
  if (p < 0 || p > 1 || at < -1e-12 || at > n - 1 + 1e-12)
    throw Fault::Num;
  const size_t i = static_cast<size_t>(std::clamp(std::floor(at + 1e-12), 0.0, n - 1));
  return i + 1 < v.size() ? v[i] + (v[i + 1] - v[i]) * std::max(0.0, at - double(i)) : v[i];
}
static double Mode(const std::vector<double> &v, std::vector<double> *all = nullptr) {
  std::map<double, int> counts;
  int most = 1;
  for (double x : v)
    most = std::max(most, ++counts[x]);
  if (most < 2)
    throw Fault::NA;
  for (double x : v)
    if (counts[x] == most) {
      if (!all)
        return x;
      all->push_back(x);
      counts[x] = 0;
    }
  return 0;
}
static double Nth(std::vector<double> v, double k, bool large) {
  if (k < 1 || std::ceil(k) > double(v.size()))
    throw Fault::Num;
  const auto at = v.begin() + static_cast<long>(std::ceil(k)) - 1;
  if (large)
    std::nth_element(v.begin(), at, v.end(), std::greater<>());
  else
    std::nth_element(v.begin(), at, v.end());
  return *at;
}

double Reduced(In &, int how, std::vector<double> v, double k) {
  switch (how) {
  case 1: return Mean(v);
  case 2: return double(v.size());
  case 4: return v.empty() ? 0 : *std::max_element(v.begin(), v.end());
  case 5: return v.empty() ? 0 : *std::min_element(v.begin(), v.end());
  case 6: return v.empty() ? 0 : std::accumulate(v.begin(), v.end(), 1.0, std::multiplies<>());
  case 7: return std::sqrt(Variance(v, true));
  case 8: return std::sqrt(Variance(v, false));
  case 9: return std::accumulate(v.begin(), v.end(), 0.0);
  case 10: return Variance(v, true);
  case 11: return Variance(v, false);
  case 12: return Percentile(std::move(v), 0.5, true);
  case 13: return Mode(v);
  case 14: return Nth(std::move(v), k, true);
  case 15: return Nth(std::move(v), k, false);
  case 16: return Percentile(std::move(v), k, true);
  case 17: return Percentile(std::move(v), std::trunc(k) / 4, true);
  case 18: return Percentile(std::move(v), k, false);
  case 19: return Percentile(std::move(v), std::trunc(k) / 4, false);
  }
  throw Fault::Value;
}

struct Two { // Of pairs: sums about their means
  double N = 0, MX = 0, MY = 0, XX = 0, YY = 0, XY = 0;
};
// y first, as SLOPE and its like take them.
static Two Together(In &in, size_t yAt, size_t xAt) {
  std::vector<double> x, y;
  in.Pairs(xAt, yAt, x, y);
  Two t;
  t.N = double(x.size());
  if (x.empty())
    throw Fault::Div;
  t.MX = Mean(x), t.MY = Mean(y);
  for (size_t i = 0; i < x.size(); ++i) {
    t.XX += (x[i] - t.MX) * (x[i] - t.MX);
    t.YY += (y[i] - t.MY) * (y[i] - t.MY);
    t.XY += (x[i] - t.MX) * (y[i] - t.MY);
  }
  return t;
}
static Value Over(double a, double b) { return b == 0 ? Value(Fault::Div) : Value(a / b); }

static Value RankOf(In &in, bool average) {
  const double x = in.Num(0);
  const bool up = in.Num(2, 0) != 0;
  double before = 0, same = 0;
  for (double v : in.Numbers(1, 2))
    before += up ? v < x : v > x, same += v == x;
  return same == 0 ? Value(Fault::NA) : Value(before + 1 + (average ? (same - 1) / 2 : 0));
}

static Value PercentRank(In &in, bool inclusive) {
  std::vector<double> v = in.Numbers(0, 1);
  const double x = in.Num(1), digits = in.Whole(2, 3);
  std::sort(v.begin(), v.end());
  if (v.empty() || digits < 1)
    return Fault::Num;
  if (x < v.front() || x > v.back())
    return Fault::NA;
  const auto up = std::lower_bound(v.begin(), v.end(), x);
  double at = double(up - v.begin());
  if (*up != x)
    at = at - 1 + (x - *(up - 1)) / (*up - *(up - 1));
  const double n = double(v.size());
  const double p = inclusive ? (n == 1 ? 1 : at / (n - 1)) : (at + 1) / (n + 1);
  const double by = std::pow(10, digits);
  return std::floor(p * by + 1e-9) / by;
}

// Least squares: y = b0 + b1 x1 + ...; coefficients, the constant last.
struct Fit {
  std::vector<double> B, Error;
  double R2 = 0, Residual = 0, F = 0, Freedom = 0, Explained = 0, Rest = 0;
};
static Fit FitOf(const std::vector<double> &y, const std::vector<std::vector<double>> &x, bool constant) {
  const size_t n = y.size(), k = x.size();
  // About the means, which keeps it exact.
  std::vector<double> mx(k, 0);
  double my = 0;
  if (constant) {
    my = Mean(y);
    for (size_t i = 0; i < k; ++i)
      mx[i] = Mean(x[i]);
  }
  std::vector<std::vector<double>> m(k, std::vector<double>(k * 2 + 1, 0));
  for (size_t i = 0; i < k; ++i) {
    for (size_t j = 0; j < k; ++j)
      for (size_t r = 0; r < n; ++r)
        m[i][j] += (x[i][r] - mx[i]) * (x[j][r] - mx[j]);
    m[i][k + i] = 1;
    for (size_t r = 0; r < n; ++r)
      m[i][k * 2] += (x[i][r] - mx[i]) * (y[r] - my);
  }
  std::vector<bool> dead(k, false);
  for (size_t i = 0; i < k; ++i) {
    size_t p = i;
    for (size_t r = i + 1; r < k; ++r)
      if (std::fabs(m[r][i]) > std::fabs(m[p][i]))
        p = r;
    if (std::fabs(m[p][i]) < 1e-280) { // (One that says nothing new gets 0.)
      dead[i] = true;
      continue;
    }
    std::swap(m[p], m[i]);
    const double by = m[i][i];
    for (double &v : m[i])
      v /= by;
    for (size_t r = 0; r < k; ++r)
      if (r != i && m[r][i] != 0) {
        const double f = m[r][i];
        for (size_t c = 0; c < m[r].size(); ++c)
          m[r][c] -= f * m[i][c];
      }
  }
  Fit fit;
  fit.B.resize(k + 1, 0);
  fit.B[k] = my;
  for (size_t i = 0; i < k; ++i) {
    fit.B[i] = dead[i] ? 0 : m[i][k * 2];
    fit.B[k] -= fit.B[i] * mx[i];
  }
  if (!constant)
    fit.B[k] = 0;
  for (size_t r = 0; r < n; ++r) {
    double e = y[r] - fit.B[k];
    for (size_t i = 0; i < k; ++i)
      e -= fit.B[i] * x[i][r];
    fit.Rest += e * e;
    fit.Explained += (y[r] - my) * (y[r] - my);
  }
  const double total = fit.Explained;
  fit.Explained = std::max(0.0, total - fit.Rest);
  fit.R2 = total == 0 ? 1 : 1 - fit.Rest / total;
  fit.Freedom = double(n) - double(k) - constant;
  const double s2 = fit.Freedom > 0 ? fit.Rest / fit.Freedom : 0;
  fit.Residual = std::sqrt(s2);
  fit.F = s2 > 0 ? fit.Explained / double(k) / s2 : INFINITY;
  double c0 = 1 / double(n);
  for (size_t i = 0; i < k; ++i) {
    fit.Error.push_back(std::sqrt(std::max(0.0, s2 * m[i][k + i])));
    for (size_t j = 0; j < k; ++j)
      c0 += mx[i] * m[i][k + j] * mx[j];
  }
  fit.Error.push_back(std::sqrt(std::max(0.0, s2 * c0)));
  return fit;
}

// What LINEST, TREND and the rest are given: y, and the x's as lists.
static void Known(In &in, std::vector<double> &y, std::vector<std::vector<double>> &x, bool &across, uint32_t &rows, uint32_t &columns) {
  const auto m = in.Many(0);
  for (const Value &v : m->Cells) {
    if (!v.Is(Kind::Number))
      throw v.IsError() ? v.Error : Fault::Value;
    y.push_back(v.Number);
  }
  rows = m->Rows, columns = m->Columns;
  across = m->Rows == 1 && m->Columns > 1;
  if (!in.Has(1)) {
    x.emplace_back();
    for (size_t i = 0; i < y.size(); ++i)
      x[0].push_back(double(i + 1));
    return;
  }
  const auto k = in.Many(1);
  for (const Value &v : k->Cells)
    if (!v.Is(Kind::Number))
      throw v.IsError() ? v.Error : Fault::Value;
  if (k->Rows == m->Rows && k->Columns == m->Columns) {
    x.emplace_back();
    for (const Value &v : k->Cells)
      x[0].push_back(v.Number);
  } else if (!across && k->Rows == m->Rows) {
    for (uint32_t c = 0; c < k->Columns; ++c) {
      x.emplace_back();
      for (uint32_t r = 0; r < k->Rows; ++r)
        x[c].push_back(k->At(r, c).Number);
    }
  } else if (across && k->Columns == m->Columns) {
    for (uint32_t r = 0; r < k->Rows; ++r) {
      x.emplace_back();
      for (uint32_t c = 0; c < k->Columns; ++c)
        x[r].push_back(k->At(r, c).Number);
    }
  } else {
    throw Fault::Ref;
  }
}

template <bool Log> static Value Line(Frame &f, Args &a) {
  In in(f, a);
  std::vector<double> y;
  std::vector<std::vector<double>> x;
  bool across = false;
  uint32_t rows = 0, columns = 0;
  Known(in, y, x, across, rows, columns);
  if (Log)
    for (double &v : y) {
      if (v <= 0)
        return Fault::Num;
      v = std::log(v);
    }
  const Fit fit = FitOf(y, x, in.Truth(2, true));
  const uint32_t k = static_cast<uint32_t>(x.size());
  const bool more = in.Truth(3), constant = in.Truth(2, true);
  return MatrixOf(more ? 5 : 1, k + 1, [&](uint32_t r, uint32_t c) -> Value {
    const size_t i = c == k ? k : k - 1 - c;
    switch (r) {
    case 0: return Log ? std::exp(fit.B[i]) : fit.B[i];
    case 1: return i == k && !constant ? Value(Fault::NA) : Value(fit.Error[i]);
    case 2: return c == 0 ? Value(fit.R2) : c == 1 ? Value(fit.Residual) : Value(Fault::NA);
    case 3: return c == 0 ? Value(fit.F) : c == 1 ? Value(fit.Freedom) : Value(Fault::NA);
    default: return c == 0 ? Value(fit.Explained) : c == 1 ? Value(fit.Rest) : Value(Fault::NA);
    }
  });
}

template <bool Log> static Value Trend(Frame &f, Args &a) {
  In in(f, a);
  std::vector<double> y;
  std::vector<std::vector<double>> x;
  bool across = false;
  uint32_t rows = 0, columns = 0;
  Known(in, y, x, across, rows, columns);
  if (Log)
    for (double &v : y) {
      if (v <= 0)
        return Fault::Num;
      v = std::log(v);
    }
  const Fit fit = FitOf(y, x, in.Truth(3, true));
  const size_t k = x.size();
  auto at = [&](auto &&value) {
    double v = fit.B[k];
    for (size_t i = 0; i < k; ++i)
      v += fit.B[i] * value(i);
    return Value(Log ? std::exp(v) : v);
  };
  if (!in.Has(2))
    return MatrixOf(rows, columns, [&](uint32_t r, uint32_t c) { return at([&](size_t i) { return x[i][size_t(r) * columns + c]; }); });
  const auto n = in.Many(2);
  auto number = [&](uint32_t r, uint32_t c) {
    const Value &v = n->At(r, c);
    if (!v.Is(Kind::Number))
      throw v.IsError() ? v.Error : Fault::Value;
    return v.Number;
  };
  if (k == 1)
    return MatrixOf(n->Rows, n->Columns, [&](uint32_t r, uint32_t c) { return at([&](size_t) { return number(r, c); }); });
  if (across ? n->Rows != k : n->Columns != k)
    return Fault::Ref;
  return across ? MatrixOf(1, n->Columns, [&](uint32_t, uint32_t c) { return at([&](size_t i) { return number(static_cast<uint32_t>(i), c); }); })
                : MatrixOf(n->Rows, 1, [&](uint32_t r, uint32_t) { return at([&](size_t i) { return number(r, static_cast<uint32_t>(i)); }); });
}

static double Positive(double v) {
  if (v <= 0)
    throw Fault::Num;
  return v;
}
static double Chance(double p) {
  if (p < 0 || p > 1)
    throw Fault::Num;
  return p;
}
static double Freedom(double v) {
  v = std::trunc(v);
  if (v < 1 || v > 1e10)
    throw Fault::Num;
  return v;
}

// Of a table's cells and what's expected of them.
static Value ChiTest(In &in) {
  const auto p = in.Many(0), q = in.Many(1);
  if (p->Rows != q->Rows || p->Columns != q->Columns)
    return Fault::NA;
  double sum = 0;
  for (size_t i = 0; i < p->Cells.size(); ++i)
    if (p->Cells[i].Is(Kind::Number) && q->Cells[i].Is(Kind::Number)) {
      if (q->Cells[i].Number == 0)
        return Fault::Div;
      sum += (p->Cells[i].Number - q->Cells[i].Number) * (p->Cells[i].Number - q->Cells[i].Number) / q->Cells[i].Number;
    }
  const double df = p->Rows > 1 && p->Columns > 1 ? double(p->Rows - 1) * (p->Columns - 1) : double(p->Cells.size()) - 1;
  return df < 1 ? Value(Fault::NA) : Value(ChiRight(sum, df));
}

static Value TTest(In &in) {
  const double tails = in.Whole(2), kind = in.Whole(3);
  if ((tails != 1 && tails != 2) || kind < 1 || kind > 3)
    return Fault::Num;
  double t = 0, df = 0;
  if (kind == 1) {
    std::vector<double> x, y;
    in.Pairs(0, 1, x, y);
    for (size_t i = 0; i < x.size(); ++i)
      x[i] -= y[i];
    df = double(x.size()) - 1;
    t = Mean(x) / std::sqrt(Variance(x, true) / double(x.size()));
  } else {
    const auto x = in.Numbers(0, 1), y = in.Numbers(1, 2);
    const double n = double(x.size()), m = double(y.size()), v = Variance(x, true), w = Variance(y, true);
    if (kind == 2) {
      df = n + m - 2;
      t = (Mean(x) - Mean(y)) / std::sqrt((v * (n - 1) + w * (m - 1)) / df * (1 / n + 1 / m));
    } else {
      const double p = v / n, q = w / m;
      df = (p + q) * (p + q) / (p * p / (n - 1) + q * q / (m - 1));
      t = (Mean(x) - Mean(y)) / std::sqrt(p + q);
    }
  }
  return std::isfinite(t) ? Value(tails * TRight(std::fabs(t), df)) : Value(Fault::Div);
}

static Value ZTest(In &in) {
  const auto v = in.Numbers(0, 1);
  const double s = in.Has(2) ? in.Num(2) : std::sqrt(Variance(v, true));
  if (s == 0)
    return Fault::Div;
  return NormalCumulative(-(Mean(v) - in.Num(1)) / (s / std::sqrt(double(v.size()))));
}

static Value FTest(In &in) {
  const auto x = in.Numbers(0, 1), y = in.Numbers(1, 2);
  const double v = Variance(x, true), w = Variance(y, true);
  if (v == 0 || w == 0)
    return Fault::Div;
  const double p = FRight(v / w, double(x.size()) - 1, double(y.size()) - 1);
  return 2 * std::min(p, 1 - p);
}

static Value Poisson(In &in) {
  const double k = in.Whole(0), m = in.Num(1);
  if (k < 0 || m < 0)
    return Fault::Num;
  if (in.Truth(2))
    return m == 0 ? 1.0 : 1 - GammaPart(k + 1, m);
  return m == 0 ? double(k == 0) : std::exp(k * std::log(m) - m - std::lgamma(k + 1));
}
static Value Gammas(In &in) {
  const double x = in.Num(0), a = Positive(in.Num(1)), b = Positive(in.Num(2));
  if (x < 0)
    return Fault::Num;
  return in.Truth(3) ? GammaPart(a, x / b) : std::exp((a - 1) * std::log(x) - x / b - a * std::log(b) - std::lgamma(a));
}
static Value Weibull(In &in) {
  const double x = in.Num(0), a = Positive(in.Num(1)), b = Positive(in.Num(2));
  if (x < 0)
    return Fault::Num;
  return in.Truth(3) ? -std::expm1(-std::pow(x / b, a)) : a / std::pow(b, a) * std::pow(x, a - 1) * std::exp(-std::pow(x / b, a));
}
static Value Exponential(In &in) {
  const double x = in.Num(0), l = Positive(in.Num(1));
  return x < 0 ? Value(Fault::Num) : Value(in.Truth(2) ? -std::expm1(-l * x) : l * std::exp(-l * x));
}
static Value Normal(In &in) {
  const double s = Positive(in.Num(2)), z = (in.Num(0) - in.Num(1)) / s;
  return in.Truth(3) ? NormalCumulative(z) : std::exp(-z * z / 2) / (s * std::sqrt(2 * M_PI));
}
static Value Binomials(In &in) {
  const double k = in.Whole(0), n = in.Whole(1), p = Chance(in.Num(2));
  if (k < 0 || k > n)
    return Fault::Num;
  if (!in.Truth(3))
    return Binomial(k, n, p);
  return k == n ? 1.0 : BetaPart(1 - p, n - k, k + 1);
}
static Value BinomialInverse(In &in) {
  const double n = in.Whole(0), p = Chance(in.Num(1)), alpha = Chance(in.Num(2));
  if (n < 0)
    return Fault::Num;
  if (alpha == 1)
    return n;
  double sum = 0;
  for (double k = 0; k <= n; ++k)
    if ((sum += Binomial(k, n, p)) >= alpha)
      return k;
  return n;
}
static Value Frequencies(In &in) {
  const std::vector<double> bins = in.Numbers(1, 2);
  // In order, each knowing which it was: they're answered as they were given.
  std::vector<std::pair<double, size_t>> sorted;
  for (size_t i = 0; i < bins.size(); ++i)
    sorted.emplace_back(bins[i], i);
  std::sort(sorted.begin(), sorted.end());
  std::vector<double> counts(bins.size() + 1, 0);
  for (double v : in.Numbers(0, 1)) {
    const auto it = std::lower_bound(sorted.begin(), sorted.end(), std::pair<double, size_t>(v, 0));
    ++counts[it == sorted.end() ? bins.size() : it->second];
  }
  return MatrixOf(static_cast<uint32_t>(counts.size()), 1, [&](uint32_t r, uint32_t) { return Value(counts[r]); });
}

#define FN [](Frame & f, Args & a) -> Value
#define USE(name, expression) FN { In in(f, a); return expression; }
const std::vector<Function> &StatisticFunctions() {
  static constexpr uint8_t N = Function_New, R = Function_Arrays;
  static constexpr Special S = Special::None;
  static const std::vector<Function> all = {
      {"COUNT", 1, 255, "|v", 0, S, FN {
         In in(f, a);
         double n = 0;
         for (const Value &v : a)
           in.C.ForEach(v, [&](const Value &x, bool direct) {
             std::optional<Fault> fault;
             if (x.Is(Kind::Number) || (direct && !x.IsError() && (in.C.ToNumber(x, fault), !fault)))
               ++n;
             return true;
           });
         return n;
       }},
      {"COUNTA", 1, 255, "|v", 0, S, FN {
         double n = 0;
         for (const Value &v : a)
           f.Calc.ForEach(v, [&](const Value &x, bool) { n += x.Type != Kind::Blank; return true; });
         return n;
       }},
      {"COUNTBLANK", 1, 1, "v", 0, S, FN {
         In in(f, a);
         const CellRange &w = in.Where(0).Where;
         double n = double(w.Row1 - w.Row0 + 1) * (w.Column1 - w.Column0 + 1);
         in.C.ForEach(a[0], [&](const Value &x, bool) { n -= !(x.Is(Kind::Text) && x.Text.empty()); return true; });
         return n;
       }},
      {"AVERAGE", 1, 255, "|v", 0, S, USE(, Mean(in.Numbers(0)))},
      {"AVERAGEA", 1, 255, "|v", 0, S, USE(, Mean(in.Numbers(0, SIZE_MAX, true)))},
      {"MIN", 1, 255, "|v", 0, S, USE(, Reduced(in, 5, in.Numbers(0), 0))},
      {"MAX", 1, 255, "|v", 0, S, USE(, Reduced(in, 4, in.Numbers(0), 0))},
      {"MINA", 1, 255, "|v", 0, S, USE(, Reduced(in, 5, in.Numbers(0, SIZE_MAX, true), 0))},
      {"MAXA", 1, 255, "|v", 0, S, USE(, Reduced(in, 4, in.Numbers(0, SIZE_MAX, true), 0))},
      {"MEDIAN", 1, 255, "|v", 0, S, USE(, Percentile(in.Numbers(0), 0.5, true))},
      {"MODE", 1, 255, "|v", 0, S, USE(, Mode(in.Numbers(0)))},
      {"MODE.SNGL", 1, 255, "|v", N, S, USE(, Mode(in.Numbers(0)))},
      {"MODE.MULT", 1, 255, "|v", N | R, S, FN {
         std::vector<double> all;
         Mode(In(f, a).Numbers(0), &all);
         return MatrixOf(static_cast<uint32_t>(all.size()), 1, [&](uint32_t r, uint32_t) { return Value(all[r]); });
       }},
      {"LARGE", 2, 2, "as", 0, S, USE(, Nth(in.Numbers(0, 1), in.Num(1), true))},
      {"SMALL", 2, 2, "as", 0, S, USE(, Nth(in.Numbers(0, 1), in.Num(1), false))},
      {"RANK", 2, 3, "svs", 0, S, USE(, RankOf(in, false))},
      {"RANK.EQ", 2, 3, "svs", N, S, USE(, RankOf(in, false))},
      {"RANK.AVG", 2, 3, "svs", N, S, USE(, RankOf(in, true))},
      {"PERCENTILE", 2, 2, "as", 0, S, USE(, Percentile(in.Numbers(0, 1), in.Num(1), true))},
      {"PERCENTILE.INC", 2, 2, "as", N, S, USE(, Percentile(in.Numbers(0, 1), in.Num(1), true))},
      {"PERCENTILE.EXC", 2, 2, "as", N, S, USE(, Percentile(in.Numbers(0, 1), in.Num(1), false))},
      {"QUARTILE", 2, 2, "as", 0, S, USE(, Percentile(in.Numbers(0, 1), in.Whole(1) / 4, true))},
      {"QUARTILE.INC", 2, 2, "as", N, S, USE(, Percentile(in.Numbers(0, 1), in.Whole(1) / 4, true))},
      {"QUARTILE.EXC", 2, 2, "as", N, S, USE(, Percentile(in.Numbers(0, 1), in.Whole(1) / 4, false))},
      {"PERCENTRANK", 2, 3, "ass", 0, S, USE(, PercentRank(in, true))},
      {"PERCENTRANK.INC", 2, 3, "ass", N, S, USE(, PercentRank(in, true))},
      {"PERCENTRANK.EXC", 2, 3, "ass", N, S, USE(, PercentRank(in, false))},
      {"STDEV", 1, 255, "|v", 0, S, USE(, std::sqrt(Variance(in.Numbers(0), true)))},
      {"STDEV.S", 1, 255, "|v", N, S, USE(, std::sqrt(Variance(in.Numbers(0), true)))},
      {"STDEVP", 1, 255, "|v", 0, S, USE(, std::sqrt(Variance(in.Numbers(0), false)))},
      {"STDEV.P", 1, 255, "|v", N, S, USE(, std::sqrt(Variance(in.Numbers(0), false)))},
      {"STDEVA", 1, 255, "|v", 0, S, USE(, std::sqrt(Variance(in.Numbers(0, SIZE_MAX, true), true)))},
      {"STDEVPA", 1, 255, "|v", 0, S, USE(, std::sqrt(Variance(in.Numbers(0, SIZE_MAX, true), false)))},
      {"VAR", 1, 255, "|v", 0, S, USE(, Variance(in.Numbers(0), true))},
      {"VAR.S", 1, 255, "|v", N, S, USE(, Variance(in.Numbers(0), true))},
      {"VARP", 1, 255, "|v", 0, S, USE(, Variance(in.Numbers(0), false))},
      {"VAR.P", 1, 255, "|v", N, S, USE(, Variance(in.Numbers(0), false))},
      {"VARA", 1, 255, "|v", 0, S, USE(, Variance(in.Numbers(0, SIZE_MAX, true), true))},
      {"VARPA", 1, 255, "|v", 0, S, USE(, Variance(in.Numbers(0, SIZE_MAX, true), false))},
      {"AVEDEV", 1, 255, "|v", 0, S, FN {
         const auto v = In(f, a).Numbers(0);
         const double m = Mean(v);
         double s = 0;
         for (double x : v)
           s += std::fabs(x - m);
         return s / double(v.size());
       }},
      {"DEVSQ", 1, 255, "|v", 0, S, USE(, Squares(in.Numbers(0)))},
      {"GEOMEAN", 1, 255, "|v", 0, S, FN {
         double s = 0;
         const auto v = In(f, a).Numbers(0);
         for (double x : v)
           s += std::log(Positive(x));
         return v.empty() ? Value(Fault::Num) : Value(std::exp(s / double(v.size())));
       }},
      {"HARMEAN", 1, 255, "|v", 0, S, FN {
         double s = 0;
         const auto v = In(f, a).Numbers(0);
         for (double x : v)
           s += 1 / Positive(x);
         return v.empty() ? Value(Fault::NA) : Value(double(v.size()) / s);
       }},
      {"TRIMMEAN", 2, 2, "as", 0, S, FN {
         In in(f, a);
         auto v = in.Numbers(0, 1);
         const double p = in.Num(1);
         if (p < 0 || p >= 1 || v.empty())
           return Fault::Num;
         std::sort(v.begin(), v.end());
         const long cut = static_cast<long>(std::floor(double(v.size()) * p / 2 + 1e-9));
         return Mean(std::vector<double>(v.begin() + cut, v.end() - cut));
       }},
      {"SKEW", 1, 255, "|v", 0, S, FN {
         const auto v = In(f, a).Numbers(0);
         const double n = double(v.size());
         if (n < 3)
           return Fault::Div;
         const double m = Mean(v), s = std::sqrt(Variance(v, true));
         if (s == 0)
           return Fault::Div;
         double sum = 0;
         for (double x : v)
           sum += std::pow((x - m) / s, 3);
         return n / ((n - 1) * (n - 2)) * sum;
       }},
      {"SKEW.P", 1, 255, "|v", N, S, FN {
         const auto v = In(f, a).Numbers(0);
         if (v.size() < 3)
           return Fault::Div;
         const double m = Mean(v), s = std::sqrt(Variance(v, false));
         if (s == 0)
           return Fault::Div;
         double sum = 0;
         for (double x : v)
           sum += std::pow((x - m) / s, 3);
         return sum / double(v.size());
       }},
      {"KURT", 1, 255, "|v", 0, S, FN {
         const auto v = In(f, a).Numbers(0);
         const double n = double(v.size());
         if (n < 4)
           return Fault::Div;
         const double m = Mean(v), s = std::sqrt(Variance(v, true));
         if (s == 0)
           return Fault::Div;
         double sum = 0;
         for (double x : v)
           sum += std::pow((x - m) / s, 4);
         return n * (n + 1) / ((n - 1) * (n - 2) * (n - 3)) * sum - 3 * (n - 1) * (n - 1) / ((n - 2) * (n - 3));
       }},
      {"CORREL", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return Over(t.XY, std::sqrt(t.XX * t.YY)); }},
      {"PEARSON", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return Over(t.XY, std::sqrt(t.XX * t.YY)); }},
      {"RSQ", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return Over(t.XY * t.XY, t.XX * t.YY); }},
      {"COVAR", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return t.XY / t.N; }},
      {"COVARIANCE.P", 2, 2, "aa", N, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return t.XY / t.N; }},
      {"COVARIANCE.S", 2, 2, "aa", N, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return Over(t.XY, t.N - 1); }},
      {"SLOPE", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return Over(t.XY, t.XX); }},
      {"INTERCEPT", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return t.XX == 0 ? Value(Fault::Div) : Value(t.MY - t.XY / t.XX * t.MX); }},
      {"STEYX", 2, 2, "aa", 0, S, FN { In in(f, a); const Two t = Together(in, 0, 1); return t.N < 3 || t.XX == 0 ? Value(Fault::Div) : Value(std::sqrt((t.YY - t.XY * t.XY / t.XX) / (t.N - 2))); }},
      {"FORECAST", 3, 3, "saa", 0, S, FN { In in(f, a); const Two t = Together(in, 1, 2); return t.XX == 0 ? Value(Fault::Div) : Value(t.MY + t.XY / t.XX * (in.Num(0) - t.MX)); }},
      {"FORECAST.LINEAR", 3, 3, "saa", N, S, FN { In in(f, a); const Two t = Together(in, 1, 2); return t.XX == 0 ? Value(Fault::Div) : Value(t.MY + t.XY / t.XX * (in.Num(0) - t.MX)); }},
      {"LINEST", 1, 4, "aass", R, S, Line<false>},
      {"LOGEST", 1, 4, "aass", R, S, Line<true>},
      {"TREND", 1, 4, "aaas", R, S, Trend<false>},
      {"GROWTH", 1, 4, "aaas", R, S, Trend<true>},
      {"FREQUENCY", 2, 2, "aa", R, S, USE(, Frequencies(in))},
      {"PROB", 3, 4, "aass", 0, S, FN {
         In in(f, a);
         std::vector<double> x, p;
         in.Pairs(0, 1, x, p);
         const double low = in.Num(2), high = in.Num(3, low);
         double sum = 0, all = 0;
         for (size_t i = 0; i < x.size(); ++i)
           sum += x[i] >= low && x[i] <= high ? p[i] : 0, all += Chance(p[i]);
         return std::fabs(all - 1) > 1e-7 ? Value(Fault::Num) : Value(sum);
       }},
      {"STANDARDIZE", 3, 3, "sss", 0, S, USE(, (in.Num(0) - in.Num(1)) / Positive(in.Num(2)))},
      {"NORMDIST", 4, 4, "ssss", 0, S, USE(, Normal(in))},
      {"NORM.DIST", 4, 4, "ssss", N, S, USE(, Normal(in))},
      {"NORMSDIST", 1, 1, "s", 0, S, USE(, NormalCumulative(in.Num(0)))},
      {"NORM.S.DIST", 2, 2, "ss", N, S, USE(, in.Truth(1) ? NormalCumulative(in.Num(0)) : std::exp(-in.Num(0) * in.Num(0) / 2) / std::sqrt(2 * M_PI))},
      {"NORMINV", 3, 3, "sss", 0, S, USE(, NormalInverse(in.Num(0)) * Positive(in.Num(2)) + in.Num(1))},
      {"NORM.INV", 3, 3, "sss", N, S, USE(, NormalInverse(in.Num(0)) * Positive(in.Num(2)) + in.Num(1))},
      {"NORMSINV", 1, 1, "s", 0, S, USE(, NormalInverse(in.Num(0)))},
      {"NORM.S.INV", 1, 1, "s", N, S, USE(, NormalInverse(in.Num(0)))},
      {"PHI", 1, 1, "s", N, S, USE(, std::exp(-in.Num(0) * in.Num(0) / 2) / std::sqrt(2 * M_PI))},
      {"GAUSS", 1, 1, "s", N, S, USE(, NormalCumulative(in.Num(0)) - 0.5)},
      {"CONFIDENCE", 3, 3, "sss", 0, S, USE(, NormalInverse(1 - in.Num(0) / 2) * Positive(in.Num(1)) / std::sqrt(Freedom(in.Num(2))))},
      {"CONFIDENCE.NORM", 3, 3, "sss", N, S, USE(, NormalInverse(1 - in.Num(0) / 2) * Positive(in.Num(1)) / std::sqrt(Freedom(in.Num(2))))},
      {"CONFIDENCE.T", 3, 3, "sss", N, S, FN {
         In in(f, a);
         const double alpha = in.Num(0), n = Freedom(in.Num(2));
         if (alpha <= 0 || alpha >= 1)
           return Fault::Num;
         if (n == 1)
           return Fault::Div;
         return Inverse(1 - alpha / 2, 0, INFINITY, [&](double t) { return TCumulative(t, n - 1); }) * Positive(in.Num(1)) / std::sqrt(n);
       }},
      {"T.DIST", 3, 3, "sss", N, S, FN {
         In in(f, a);
         const double t = in.Num(0), df = Freedom(in.Num(1));
         return in.Truth(2) ? TCumulative(t, df) : std::exp(-LogBeta(df / 2, 0.5) - (df + 1) / 2 * std::log1p(t * t / df)) / std::sqrt(df);
       }},
      {"T.DIST.RT", 2, 2, "ss", N, S, USE(, TRight(in.Num(0), Freedom(in.Num(1))))},
      {"T.DIST.2T", 2, 2, "ss", N, S, USE(, in.Num(0) < 0 ? Value(Fault::Num) : Value(2 * TRight(in.Num(0), Freedom(in.Num(1)))))},
      {"TDIST", 3, 3, "sss", 0, S, FN {
         In in(f, a);
         const double t = in.Num(0), tails = in.Whole(2);
         return t < 0 || (tails != 1 && tails != 2) ? Value(Fault::Num) : Value(tails * TRight(t, Freedom(in.Num(1))));
       }},
      {"T.INV", 2, 2, "ss", N, S, FN {
         In in(f, a);
         const double p = in.Num(0), df = Freedom(in.Num(1));
         if (p <= 0 || p >= 1)
           return Fault::Num;
         const double t = p == 0.5 ? 0 : Inverse(std::max(p, 1 - p), 0, INFINITY, [&](double x) { return TCumulative(x, df); });
         return p < 0.5 ? -t : t;
       }},
#define T2 FN {                                                                                             \
         In in(f, a);                                                                                       \
         const double p = in.Num(0), df = Freedom(in.Num(1));                                               \
         if (p <= 0 || p > 1)                                                                               \
           return Fault::Num;                                                                               \
         return p == 1 ? 0.0 : Inverse(-p, 0, INFINITY, [&](double x) { return -2 * TRight(x, df); });       \
       }
      {"T.INV.2T", 2, 2, "ss", N, S, T2},
      {"TINV", 2, 2, "ss", 0, S, T2},
#undef T2
      {"T.TEST", 4, 4, "aass", N, S, USE(, TTest(in))},
      {"TTEST", 4, 4, "aass", 0, S, USE(, TTest(in))},
      {"Z.TEST", 2, 3, "ass", N, S, USE(, ZTest(in))},
      {"ZTEST", 2, 3, "ass", 0, S, USE(, ZTest(in))},
      {"F.TEST", 2, 2, "aa", N, S, USE(, FTest(in))},
      {"FTEST", 2, 2, "aa", 0, S, USE(, FTest(in))},
      {"F.DIST", 4, 4, "ssss", N, S, FN {
         In in(f, a);
         const double x = in.Num(0), p = Freedom(in.Num(1)), q = Freedom(in.Num(2));
         if (x < 0)
           return Fault::Num;
         if (in.Truth(3))
           return BetaPart(p * x / (p * x + q), p / 2, q / 2);
         return std::exp(p / 2 * std::log(p) + q / 2 * std::log(q) + (p / 2 - 1) * std::log(x) - (p + q) / 2 * std::log(q + p * x) - LogBeta(p / 2, q / 2));
       }},
      {"F.DIST.RT", 3, 3, "sss", N, S, USE(, in.Num(0) < 0 ? Value(Fault::Num) : Value(FRight(in.Num(0), Freedom(in.Num(1)), Freedom(in.Num(2)))))},
      {"FDIST", 3, 3, "sss", 0, S, USE(, in.Num(0) < 0 ? Value(Fault::Num) : Value(FRight(in.Num(0), Freedom(in.Num(1)), Freedom(in.Num(2)))))},
      {"F.INV", 3, 3, "sss", N, S, FN {
         In in(f, a);
         const double p = Chance(in.Num(0)), m = Freedom(in.Num(1)), n = Freedom(in.Num(2));
         return p == 0 ? 0.0 : Inverse(p, 0, INFINITY, [&](double x) { return BetaPart(m * x / (m * x + n), m / 2, n / 2); });
       }},
#define F2 FN {                                                                                             \
         In in(f, a);                                                                                       \
         const double p = Chance(in.Num(0)), m = Freedom(in.Num(1)), n = Freedom(in.Num(2));                \
         if (p == 0)                                                                                        \
           return Fault::Num;                                                                               \
         return p == 1 ? 0.0 : Inverse(-p, 0, INFINITY, [&](double x) { return -FRight(x, m, n); });         \
       }
      {"F.INV.RT", 3, 3, "sss", N, S, F2},
      {"FINV", 3, 3, "sss", 0, S, F2},
#undef F2
      {"CHISQ.DIST", 3, 3, "sss", N, S, FN {
         In in(f, a);
         const double x = in.Num(0), df = Freedom(in.Num(1));
         if (x < 0)
           return Fault::Num;
         return in.Truth(2) ? GammaPart(df / 2, x / 2) : std::exp((df / 2 - 1) * std::log(x) - x / 2 - df / 2 * M_LN2 - std::lgamma(df / 2));
       }},
      {"CHISQ.DIST.RT", 2, 2, "ss", N, S, USE(, in.Num(0) < 0 ? Value(Fault::Num) : Value(ChiRight(in.Num(0), Freedom(in.Num(1)))))},
      {"CHIDIST", 2, 2, "ss", 0, S, USE(, in.Num(0) < 0 ? Value(Fault::Num) : Value(ChiRight(in.Num(0), Freedom(in.Num(1)))))},
      {"CHISQ.INV", 2, 2, "ss", N, S, FN {
         In in(f, a);
         const double p = in.Num(0), df = Freedom(in.Num(1));
         if (p < 0 || p >= 1)
           return Fault::Num;
         return p == 0 ? 0.0 : Inverse(p, 0, INFINITY, [&](double x) { return GammaPart(df / 2, x / 2); });
       }},
#define C2 FN {                                                                                             \
         In in(f, a);                                                                                       \
         const double p = in.Num(0), df = Freedom(in.Num(1));                                               \
         if (p <= 0 || p > 1)                                                                               \
           return Fault::Num;                                                                               \
         return p == 1 ? 0.0 : Inverse(-p, 0, INFINITY, [&](double x) { return -ChiRight(x, df); });         \
       }
      {"CHISQ.INV.RT", 2, 2, "ss", N, S, C2},
      {"CHIINV", 2, 2, "ss", 0, S, C2},
#undef C2
      {"CHISQ.TEST", 2, 2, "aa", N, S, USE(, ChiTest(in))},
      {"CHITEST", 2, 2, "aa", 0, S, USE(, ChiTest(in))},
      {"BINOMDIST", 4, 4, "ssss", 0, S, USE(, Binomials(in))},
      {"BINOM.DIST", 4, 4, "ssss", N, S, USE(, Binomials(in))},
      {"BINOM.INV", 3, 3, "sss", N, S, USE(, BinomialInverse(in))},
      {"CRITBINOM", 3, 3, "sss", 0, S, USE(, BinomialInverse(in))},
      {"BINOM.DIST.RANGE", 3, 4, "ssss", N, S, FN {
         In in(f, a);
         const double n = in.Whole(0), p = Chance(in.Num(1)), low = in.Whole(2), high = in.Whole(3, low);
         if (low < 0 || low > n || high < low || high > n)
           return Fault::Num;
         double sum = 0;
         for (double k = low; k <= high; ++k)
           sum += Binomial(k, n, p);
         return sum;
       }},
      {"NEGBINOMDIST", 3, 3, "sss", 0, S, FN {
         In in(f, a);
         const double x = in.Whole(0), r = in.Whole(1), p = Chance(in.Num(2));
         return x < 0 || r < 1 ? Value(Fault::Num) : Value(std::exp(LogChoose(x + r - 1, r - 1) + r * std::log(p) + x * std::log1p(-p)));
       }},
      {"NEGBINOM.DIST", 4, 4, "ssss", N, S, FN {
         In in(f, a);
         const double x = in.Whole(0), r = in.Whole(1), p = Chance(in.Num(2));
         if (x < 0 || r < 1)
           return Fault::Num;
         return in.Truth(3) ? BetaPart(p, r, x + 1) : std::exp(LogChoose(x + r - 1, r - 1) + r * std::log(p) + x * std::log1p(-p));
       }},
#define HYPER(cumulative) FN {                                                                              \
         In in(f, a);                                                                                       \
         const double x = in.Whole(0), n = in.Whole(1), m = in.Whole(2), all = in.Whole(3);                 \
         if (x < 0 || n <= 0 || n > all || m <= 0 || m > all || x > std::min(n, m) || x < n - all + m)       \
           return Fault::Num;                                                                               \
         auto one = [&](double k) { return std::exp(LogChoose(m, k) + LogChoose(all - m, n - k) - LogChoose(all, n)); }; \
         if (!(cumulative))                                                                                 \
           return one(x);                                                                                   \
         double sum = 0;                                                                                    \
         for (double k = std::max(0.0, n - all + m); k <= x; ++k)                                           \
           sum += one(k);                                                                                   \
         return sum;                                                                                        \
       }
      {"HYPGEOMDIST", 4, 4, "ssss", 0, S, HYPER(false)},
      {"HYPGEOM.DIST", 5, 5, "sssss", N, S, HYPER(in.Truth(4))},
#undef HYPER
      {"POISSON", 3, 3, "sss", 0, S, USE(, Poisson(in))},
      {"POISSON.DIST", 3, 3, "sss", N, S, USE(, Poisson(in))},
      {"EXPONDIST", 3, 3, "sss", 0, S, USE(, Exponential(in))},
      {"EXPON.DIST", 3, 3, "sss", N, S, USE(, Exponential(in))},
      {"GAMMA", 1, 1, "s", N, S, FN { const double x = In(f, a).Num(0); return x <= 0 && x == std::floor(x) ? Value(Fault::Num) : Value(std::tgamma(x)); }},
      {"GAMMALN", 1, 1, "s", 0, S, USE(, std::lgamma(Positive(in.Num(0))))},
      {"GAMMALN.PRECISE", 1, 1, "s", N, S, USE(, std::lgamma(Positive(in.Num(0))))},
      {"GAMMADIST", 4, 4, "ssss", 0, S, USE(, Gammas(in))},
      {"GAMMA.DIST", 4, 4, "ssss", N, S, USE(, Gammas(in))},
#define G2 FN {                                                                                             \
         In in(f, a);                                                                                       \
         const double p = in.Num(0), k = Positive(in.Num(1)), b = Positive(in.Num(2));                      \
         if (p < 0 || p >= 1)                                                                               \
           return Fault::Num;                                                                               \
         return p == 0 ? 0.0 : b * Inverse(p, 0, INFINITY, [&](double x) { return GammaPart(k, x); });       \
       }
      {"GAMMAINV", 3, 3, "sss", 0, S, G2},
      {"GAMMA.INV", 3, 3, "sss", N, S, G2},
#undef G2
#define BETA(cumulative, from)                                                                              \
  FN {                                                                                                      \
    In in(f, a);                                                                                            \
    const double p = Positive(in.Num(1)), q = Positive(in.Num(2)), low = in.Num(from, 0), high = in.Num(from + 1, 1); \
    const double x = (in.Num(0) - low) / (high - low);                                                      \
    if (high <= low || x < 0 || x > 1)                                                                      \
      return Fault::Num;                                                                                    \
    return cumulative ? BetaPart(x, p, q) : std::exp((p - 1) * std::log(x) + (q - 1) * std::log1p(-x) - LogBeta(p, q)) / (high - low); \
  }
      {"BETADIST", 3, 5, "sssss", 0, S, BETA(true, 3)},
      {"BETA.DIST", 4, 6, "ssssss", N, S, BETA(in.Truth(3), 4)},
#undef BETA
#define B2 FN {                                                                                             \
         In in(f, a);                                                                                       \
         const double t = in.Num(0), p = Positive(in.Num(1)), q = Positive(in.Num(2)), low = in.Num(3, 0), high = in.Num(4, 1); \
         if (t <= 0 || t > 1 || high <= low)                                                                \
           return Fault::Num;                                                                               \
         if (t == 1)                                                                                        \
           return high;                                                                                     \
         return low + (high - low) * Inverse(t, 0, 1, [&](double x) { return BetaPart(x, p, q); });          \
       }
      {"BETAINV", 3, 5, "sssss", 0, S, B2},
      {"BETA.INV", 3, 5, "sssss", N, S, B2},
#undef B2
      {"WEIBULL", 4, 4, "ssss", 0, S, USE(, Weibull(in))},
      {"WEIBULL.DIST", 4, 4, "ssss", N, S, USE(, Weibull(in))},
      {"LOGNORMDIST", 3, 3, "sss", 0, S, USE(, NormalCumulative((std::log(Positive(in.Num(0))) - in.Num(1)) / Positive(in.Num(2))))},
      {"LOGNORM.DIST", 4, 4, "ssss", N, S, FN {
         In in(f, a);
         const double x = Positive(in.Num(0)), s = Positive(in.Num(2)), z = (std::log(x) - in.Num(1)) / s;
         return in.Truth(3) ? NormalCumulative(z) : std::exp(-z * z / 2) / (x * s * std::sqrt(2 * M_PI));
       }},
      {"LOGINV", 3, 3, "sss", 0, S, USE(, std::exp(in.Num(1) + Positive(in.Num(2)) * NormalInverse(in.Num(0))))},
      {"LOGNORM.INV", 3, 3, "sss", N, S, USE(, std::exp(in.Num(1) + Positive(in.Num(2)) * NormalInverse(in.Num(0))))},
      {"FISHER", 1, 1, "s", 0, S, USE(, std::atanh(in.Num(0)))},
      {"FISHERINV", 1, 1, "s", 0, S, USE(, std::tanh(in.Num(0)))},
  };
  return all;
}

} // namespace XLSX
