#pragma once

#include "XLSX/Calculate.h"

#include <cmath>
#include <deque>
#include <functional>
#include <string>
#include <vector>

// What the functions share. One stops by throwing the Fault it gives.
namespace XLSX {

using Kind = Value::Kind;
using Args = std::vector<Value>;

struct In {
  Frame &F;
  Args &A;
  Calculator &C;
  In(Frame &f, Args &a) : F(f), A(a), C(f.Calc) {}
  size_t Count() const { return A.size(); }
  bool Has(size_t i) const { return i < A.size() && !A[i].Is(Kind::Missing); }
  double Number(const Value &v) const;
  double Num(size_t i) const { return Number(A[i]); }
  double Num(size_t i, double otherwise) const { return Has(i) ? Number(A[i]) : otherwise; }
  // Towards zero, as Excel takes counts and places.
  double Whole(size_t i) const { return std::trunc(Num(i)); }
  double Whole(size_t i, double otherwise) const { return std::trunc(Num(i, otherwise)); }
  bool Truth(size_t i, bool otherwise = false) const;
  std::string Text(size_t i) const;
  std::string Text(size_t i, const std::string &otherwise) const { return Has(i) ? Text(i) : otherwise; }
  // An argument's values, there for as long as this is.
  const std::shared_ptr<Matrix> &Many(size_t i) const { return m_Kept.emplace_back(C.Spread(A[i])); }
  const Area &Where(size_t i) const { // Cells, or a fault
    if (A[i].IsError())
      throw A[i].Error;
    if (!A[i].Is(Kind::Cells) || A[i].Where.size() != 1)
      throw Fault::Value;
    return A[i].Where[0];
  }
  // The numbers in some arguments: those in cells only if they're numbers,
  // those written in the formula whatever says one. all: texts are 0 and
  // truths 0 or 1 (AVERAGEA and the like).
  std::vector<double> Numbers(size_t from, size_t to = SIZE_MAX, bool all = false) const;
  // Two lists of numbers as long as each other, without the pairs that
  // aren't both numbers.
  void Pairs(size_t a, size_t b, std::vector<double> &x, std::vector<double> &y) const;

private:
  mutable std::deque<std::shared_ptr<Matrix>> m_Kept;
};

inline Value MatrixOf(uint32_t rows, uint32_t columns, const std::function<Value(uint32_t, uint32_t)> &each) {
  auto m = std::make_shared<Matrix>(rows, columns);
  for (uint32_t r = 0; r < rows; ++r)
    for (uint32_t c = 0; c < columns; ++c)
      m->At(r, c) = each(r, c);
  return Value::Of(m);
}

// "a*b?c" against a text, both folded; ~ before a mark means itself.
bool Wild(const std::string &pattern, const std::string &text, bool whole = true);
inline bool HasWild(const std::string &s) { return s.find_first_of("*?~") != std::string::npos; }

// What COUNTIF and the like ask of a cell: ">5", "a*", 3.
struct Criterion {
  char Op = '='; // = n < > l g
  Value Of;
  std::string Folded;
  bool Pattern = false, Blank = false; // Blank: "" or "="
  bool Holds(Calculator &c, const Value &v) const;
  bool HoldsForBlank() const { return Op == 'n' ? !Blank : Op == '=' && Blank; }
};
Criterion CriterionOf(Calculator &c, const Value &v);
// The places (row by row in the ranges) where every range and criterion
// from an argument on hold.
std::vector<uint64_t> Matching(In &in, size_t from, size_t to, CellRange &shape);

// Special mathematics.
double NormalCumulative(double z);
double NormalInverse(double p);
double GammaPart(double a, double x);           // Lower, regularized
double BetaPart(double x, double a, double b); // Regularized
double LogBeta(double a, double b);
// Where a growing function comes to p.
double Inverse(double p, double low, double high, const std::function<double(double)> &of);
double TCumulative(double t, double df);
double RoundTo(double x, double digits, char way); // 'n'ear, 'u'p, 'd'own

const std::vector<Function> &MathFunctions();
const std::vector<Function> &StatisticFunctions();
const std::vector<Function> &LookupFunctions();
const std::vector<Function> &TextFunctions();
const std::vector<Function> &DateFunctions();
const std::vector<Function> &MoneyFunctions();

} // namespace XLSX
