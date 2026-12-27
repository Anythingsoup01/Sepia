// Functions for dates and times.
#include "XLSX/FunctionHelp.h"

#include <algorithm>
#include <cstdio>
#include <set>

namespace XLSX {

static Day Of(In &in, double serial) {
  serial = std::floor(serial);
  if (serial < 0 || serial > 2958465)
    throw Fault::Num;
  return DayOf(serial, in.C.From1904());
}
static double Made(In &in, double year, double month, double day) {
  const double v = SerialOf(static_cast<int64_t>(year), static_cast<int64_t>(month), static_cast<int64_t>(day), in.C.From1904());
  if (v < 0 || v > 2958465)
    throw Fault::Num;
  return v;
}
static double LastDay(int year, int month) {
  static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  // (1900's too: Excel has it so.)
  return month == 2 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0 || year == 1900)) ? 29 : days[month - 1];
}
static double MonthsOn(In &in, double serial, double months, bool end) {
  const Day d = Of(in, serial);
  const double all = d.Year * 12.0 + d.Month - 1 + months;
  const int year = static_cast<int>(std::floor(all / 12)), month = static_cast<int>(all - std::floor(all / 12) * 12) + 1;
  if (year < 1899 || year > 9999)
    throw Fault::Num;
  const double last = LastDay(year, month);
  return Made(in, year, month, end ? last : std::min(last, double(d.Day)));
}
// Sunday 0 to Saturday 6. (1 January 1900 was made a Sunday, as Excel has it.)
static int WeekdayOf(In &in, double serial) { return static_cast<int>(std::fmod(std::floor(serial) + 6 + (in.C.From1904() ? 1462 : 0), 7)); }

static double Days360(In &in, double from, double to, bool european) {
  Day a = Of(in, from), b = Of(in, to);
  if (european) {
    a.Day = std::min(a.Day, 30), b.Day = std::min(b.Day, 30);
  } else {
    if (a.Day == static_cast<int>(LastDay(a.Year, a.Month)))
      a.Day = 30;
    if (b.Day == 31 && a.Day >= 30)
      b.Day = 30;
    else if (b.Day == 31)
      b.Day = 1, ++b.Month;
  }
  return (b.Year - a.Year) * 360.0 + (b.Month - a.Month) * 30 + b.Day - a.Day;
}

double YearShare(In &in, double from, double to, int basis) {
  from = std::floor(from), to = std::floor(to);
  if (from > to)
    std::swap(from, to);
  const Day a = Of(in, from), b = Of(in, to);
  switch (basis) {
  case 0: {
    // (February's last day is a 30th on both sides.)
    Day x = a, y = b;
    const bool endA = x.Month == 2 && x.Day == LastDay(x.Year, 2), endB = y.Month == 2 && y.Day == LastDay(y.Year, 2);
    if (endA && endB)
      y.Day = 30;
    if (endA)
      x.Day = 30;
    if (y.Day == 31 && x.Day >= 30)
      y.Day = 30;
    x.Day = std::min(x.Day, 30);
    return ((y.Year - x.Year) * 360.0 + (y.Month - x.Month) * 30 + y.Day - x.Day) / 360;
  }
  case 1: {
    auto leap = [](int y) { return LastDay(y, 2) == 29; };
    const bool within = a.Year == b.Year || (b.Year == a.Year + 1 && (b.Month < a.Month || (b.Month == a.Month && b.Day <= a.Day)));
    double year = 0;
    if (within) {
      bool has = false;
      if (a.Year == b.Year)
        has = leap(a.Year);
      else
        has = (leap(a.Year) && (a.Month < 3)) || (leap(b.Year) && (b.Month > 2 || (b.Month == 2 && b.Day == 29)));
      year = has ? 366 : 365;
    } else {
      for (int y = a.Year; y <= b.Year; ++y)
        year += leap(y) ? 366 : 365;
      year /= b.Year - a.Year + 1;
    }
    return (to - from) / year;
  }
  case 2: return (to - from) / 360;
  case 3: return (to - from) / 365;
  case 4: return Days360(in, from, to, true) / 360;
  }
  throw Fault::Num;
}

static std::set<double> Holidays(In &in, size_t i) {
  std::set<double> out;
  if (in.Has(i))
    for (const Value &v : in.Many(i)->Cells)
      if (!v.IsBlank())
        out.insert(std::floor(in.Number(v)));
  return out;
}
// Which weekdays aren't worked, Sunday first.
static std::array<bool, 7> Weekend(In &in, size_t i) {
  std::array<bool, 7> off{};
  if (in.Has(i) && in.A[i].Is(Kind::Text)) {
    const std::string s = in.A[i].Text;
    if (s.size() != 7 || s.find_first_not_of("01") != std::string::npos)
      throw Fault::Value;
    for (size_t d = 0; d < 7; ++d)
      off[(d + 1) % 7] = s[d] == '1';
    return off;
  }
  const double n = in.Has(i) ? in.Whole(i) : 1;
  if (n >= 1 && n <= 7)
    off[static_cast<size_t>(n + 5) % 7] = off[static_cast<size_t>(n + 6) % 7] = true;
  else if (n >= 11 && n <= 17)
    off[static_cast<size_t>(n - 11)] = true;
  else
    throw Fault::Num;
  return off;
}
static Value Workdays(In &in, size_t weekend, size_t holidays) {
  double from = std::floor(in.Num(0)), to = std::floor(in.Num(1));
  Of(in, from), Of(in, to);
  const auto off = weekend == SIZE_MAX ? std::array<bool, 7>{true, false, false, false, false, false, true} : Weekend(in, weekend);
  const auto free = Holidays(in, holidays);
  const double sign = from > to ? -1 : 1;
  if (from > to)
    std::swap(from, to);
  double n = 0;
  for (double d = from; d <= to; ++d)
    n += !off[static_cast<size_t>(WeekdayOf(in, d))] && !free.count(d);
  return n * sign;
}
static Value WorkdayOn(In &in, size_t weekend, size_t holidays) {
  double day = std::floor(in.Num(0)), left = in.Whole(1);
  Of(in, day);
  const auto off = weekend == SIZE_MAX ? std::array<bool, 7>{true, false, false, false, false, false, true} : Weekend(in, weekend);
  if (std::all_of(off.begin(), off.end(), [](bool b) { return b; }))
    return Fault::Value;
  const auto free = Holidays(in, holidays);
  const double step = left < 0 ? -1 : 1;
  for (left = std::fabs(left); left > 0;) {
    day += step;
    if (day < 0 || day > 2958465)
      return Fault::Num;
    left -= !off[static_cast<size_t>(WeekdayOf(in, day))] && !free.count(day);
  }
  return day;
}

static Value Between(In &in) {
  const double from = std::floor(in.Num(0)), to = std::floor(in.Num(1));
  if (from > to)
    return Fault::Num;
  const Day a = Of(in, from), b = Of(in, to);
  const std::string unit = Folded(in.Text(2));
  const int months = (b.Year - a.Year) * 12 + b.Month - a.Month - (b.Day < a.Day);
  if (unit == "d")
    return to - from;
  if (unit == "m")
    return double(months);
  if (unit == "y")
    return double(months / 12);
  if (unit == "ym")
    return double(months % 12);
  if (unit == "md") {
    if (b.Day >= a.Day)
      return double(b.Day - a.Day);
    const int before = b.Month == 1 ? 12 : b.Month - 1;
    return LastDay(b.Month == 1 ? b.Year - 1 : b.Year, before) - a.Day + b.Day;
  }
  if (unit == "yd") {
    const bool past = b.Month > a.Month || (b.Month == a.Month && b.Day >= a.Day);
    return to - Made(in, past ? b.Year : b.Year - 1, a.Month, a.Day);
  }
  return Fault::Num;
}

static double WeekOf(In &in, double serial) { // ISO's
  serial = std::floor(serial);
  const int day = (WeekdayOf(in, serial) + 6) % 7; // Monday 0
  const double thursday = serial - day + 3;
  return std::floor((thursday - Made(in, Of(in, std::max(0.0, thursday)).Year, 1, 1)) / 7) + 1;
}

static Value WeekNumber(In &in) {
  const double serial = std::floor(in.Num(0)), kind = in.Whole(1, 1);
  if (kind == 21)
    return WeekOf(in, serial);
  if (!(kind == 1 || kind == 2 || (kind >= 11 && kind <= 17)))
    return Fault::Num;
  const int first = kind == 1 || kind == 17 ? 0 : kind == 2 ? 1 : static_cast<int>(kind) - 10;
  const double start = Made(in, Of(in, serial).Year, 1, 1);
  const int shift = (WeekdayOf(in, start) - first + 7) % 7;
  return std::floor((serial - start + shift) / 7) + 1;
}

static double Clock(In &in, char what) {
  const double v = in.Num(0);
  if (v < 0)
    throw Fault::Num;
  const double seconds = std::floor((v - std::floor(v)) * 86400 + 0.5);
  return what == 'h' ? std::fmod(std::floor(seconds / 3600), 24) : what == 'm' ? std::fmod(std::floor(seconds / 60), 60) : std::fmod(seconds, 60);
}

#define FN [](Frame & f, Args & a) -> Value
#define USE(expression) FN { In in(f, a); return expression; }
const std::vector<Function> &DateFunctions() {
  static constexpr uint8_t V = Function_Volatile, N = Function_New;
  static constexpr Special S = Special::None;
  static const std::vector<Function> all = {
      {"TODAY", 0, 0, "s", V, S, FN { (void)a; return Today(f.Calc.From1904(), false); }},
      {"NOW", 0, 0, "s", V, S, FN { (void)a; return Today(f.Calc.From1904(), true); }},
      {"DATE", 3, 3, "sss", 0, S, FN {
         In in(f, a);
         double y = in.Whole(0);
         if (y < 0 || y > 9999 || std::fabs(in.Num(1)) > 1e6 || std::fabs(in.Num(2)) > 1e7)
           return Fault::Num;
         if (y < 1900)
           y += 1900;
         return Made(in, y, std::floor(in.Num(1)), std::floor(in.Num(2)));
       }},
      {"TIME", 3, 3, "sss", 0, S, FN {
         In in(f, a);
         const double s = in.Whole(0) * 3600 + in.Whole(1) * 60 + in.Whole(2);
         return s < 0 ? Value(Fault::Num) : Value(std::fmod(s, 86400) / 86400);
       }},
      {"YEAR", 1, 1, "s", 0, S, USE(double(Of(in, in.Num(0)).Year))},
      {"MONTH", 1, 1, "s", 0, S, USE(double(Of(in, in.Num(0)).Month))},
      {"DAY", 1, 1, "s", 0, S, USE(double(Of(in, in.Num(0)).Day))},
      {"HOUR", 1, 1, "s", 0, S, USE(Clock(in, 'h'))},
      {"MINUTE", 1, 1, "s", 0, S, USE(Clock(in, 'm'))},
      {"SECOND", 1, 1, "s", 0, S, USE(Clock(in, 's'))},
      {"WEEKDAY", 1, 2, "ss", 0, S, FN {
         In in(f, a);
         const double kind = in.Whole(1, 1);
         Of(in, in.Num(0));
         const int d = WeekdayOf(in, in.Num(0));
         if (kind == 1 || kind == 17)
           return double(d + 1);
         if (kind == 2 || kind == 11)
           return double((d + 6) % 7 + 1);
         if (kind == 3)
           return double((d + 6) % 7);
         if (kind >= 12 && kind <= 16)
           return double((d - (static_cast<int>(kind) - 10) + 7) % 7 + 1);
         return Fault::Num;
       }},
      {"WEEKNUM", 1, 2, "ss", 0, S, USE(WeekNumber(in))},
      {"ISOWEEKNUM", 1, 1, "s", N, S, USE(WeekOf(in, in.Num(0)))},
      {"DATEVALUE", 1, 1, "s", 0, S, FN {
         In in(f, a);
         if (!a[0].Is(Kind::Text))
           return Fault::Value;
         const Typed t = ReadTyped(a[0].Text, in.C.From1904());
         return t.Kind == CellKind::Number && t.Format >= 14 && t.Format <= 22 ? Value(std::floor(t.Number)) : Value(Fault::Value);
       }},
      {"TIMEVALUE", 1, 1, "s", 0, S, FN {
         In in(f, a);
         if (!a[0].Is(Kind::Text))
           return Fault::Value;
         const Typed t = ReadTyped(a[0].Text, in.C.From1904());
         return t.Kind == CellKind::Number && ((t.Format >= 14 && t.Format <= 22) || t.Format == 46) ? Value(t.Number - std::floor(t.Number)) : Value(Fault::Value);
       }},
      {"EDATE", 2, 2, "ss", 0, S, USE(MonthsOn(in, in.Num(0), in.Whole(1), false))},
      {"EOMONTH", 2, 2, "ss", 0, S, USE(MonthsOn(in, in.Num(0), in.Whole(1), true))},
      {"DATEDIF", 3, 3, "sss", 0, S, USE(Between(in))},
      {"DAYS", 2, 2, "ss", N, S, USE(std::floor(in.Num(0)) - std::floor(in.Num(1)))},
      {"DAYS360", 2, 3, "sss", 0, S, USE(Days360(in, in.Num(0), in.Num(1), in.Truth(2)))},
      {"YEARFRAC", 2, 3, "sss", 0, S, USE(YearShare(in, in.Num(0), in.Num(1), static_cast<int>(in.Whole(2, 0))))},
      {"NETWORKDAYS", 2, 3, "ssv", 0, S, USE(Workdays(in, SIZE_MAX, 2))},
      {"NETWORKDAYS.INTL", 2, 4, "sssv", 0, S, USE(Workdays(in, 2, 3))},
      {"WORKDAY", 2, 3, "ssv", 0, S, USE(WorkdayOn(in, SIZE_MAX, 2))},
      {"WORKDAY.INTL", 2, 4, "sssv", 0, S, USE(WorkdayOn(in, 2, 3))},
  };
  return all;
}

} // namespace XLSX
