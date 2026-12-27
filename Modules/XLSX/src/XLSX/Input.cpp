// What's typed into cells: numbers, dates and times in the ways people
// write them. Months come before days, as in the rest of the app.
#include "XLSX/Formula.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace XLSX {

// Days from 1 January 1970, of the calendar as it is.
static int64_t DaysOf(int64_t y, int64_t m, int64_t d) {
  y += (m - 1 >= 0 ? (m - 1) / 12 : -((12 - m) / 12));
  m = ((m - 1) % 12 + 12) % 12 + 1;
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  const int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468 + d - 1;
}

double SerialOf(int64_t year, int64_t month, int64_t day, bool from1904) {
  const int64_t days = DaysOf(year, month, day) + 25568; // 1 January 1900 is 1... from its 0
  if (from1904)
    return double(days - 1461);
  if (year == 1900 && month == 2 && day == 29)
    return 60;
  return double(days + (days >= 60 ? 1 : 0)); // Its 29 February 1900
}

Day DayOf(double serial, bool from1904) {
  int64_t n = static_cast<int64_t>(std::floor(serial));
  if (from1904)
    n += 1462;
  if (n == 60)
    return {1900, 2, 29};
  if (n == 0)
    return {1900, 1, 0};
  int64_t z = n - (n > 60) - 25568 + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9;
  return {static_cast<int>(yoe + era * 400 + (m <= 2)), static_cast<int>(m), static_cast<int>(doy - (153 * mp + 2) / 5 + 1)};
}

double Today(bool from1904, bool withTime) {
  const std::time_t now = std::time(nullptr);
  std::tm t{};
  localtime_r(&now, &t);
  const double day = SerialOf(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, from1904);
  return withTime ? day + (t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec) / 86400.0 : day;
}

namespace {

struct Reading {
  const std::string &S;
  size_t At = 0;
  void Spaces() {
    while (At < S.size() && S[At] == ' ')
      ++At;
  }
  bool End() {
    Spaces();
    return At >= S.size();
  }
  bool Take(char c) {
    if (At >= S.size() || S[At] != c)
      return false;
    ++At;
    return true;
  }
  // Digits, at most most of them.
  bool Whole(int64_t &out, size_t most, size_t *count = nullptr) {
    const size_t from = At;
    out = 0;
    while (At < S.size() && S[At] >= '0' && S[At] <= '9' && At - from <= most)
      out = out * 10 + (S[At++] - '0');
    if (count)
      *count = At - from;
    return At > from && At - from <= most;
  }
  bool Month(int64_t &out) {
    static const char *names[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};
    size_t end = At;
    while (end < S.size() && std::isalpha(static_cast<unsigned char>(S[end])))
      ++end;
    const std::string word = S.substr(At, end - At);
    if (word.size() < 3)
      return false;
    for (int i = 0; i < 12; ++i)
      if (strncasecmp(names[i], word.c_str(), word.size()) == 0 && word.size() <= std::strlen(names[i])) {
        out = i + 1;
        At = end;
        At += At < S.size() && S[At] == '.';
        return true;
      }
    if (strcasecmp(word.c_str(), "sept") == 0) {
      out = 9;
      At = end;
      return true;
    }
    return false;
  }
};

bool RealDay(int64_t y, int64_t m, int64_t d) {
  return m >= 1 && m <= 12 && d >= 1 && y >= 1900 && y <= 9999 && d <= (DaysOf(y, m + 1, 1) - DaysOf(y, m, 1));
}
int64_t FullYear(int64_t y, size_t digits) { return digits > 2 ? y : y < 30 ? 2000 + y : 1900 + y; }

// A date at a place, moving past it.
bool ReadDate(Reading &r, bool from1904, double &out, uint32_t &format) {
  const size_t start = r.At;
  int64_t a = 0, b = 0, c = 0;
  size_t digits = 0;
  const int64_t thisYear = DayOf(Today(false, false), false).Year;
  auto made = [&](int64_t y, int64_t m, int64_t d, uint32_t f) {
    if (!RealDay(y, m, d)) {
      r.At = start;
      return false;
    }
    out = SerialOf(y, m, d, from1904);
    format = f;
    return true;
  };
  auto mark = [&] {
    r.Spaces();
    const bool any = r.Take('-') || r.Take('/') || r.Take(',');
    r.Spaces();
    return any;
  };
  if (r.Month(a)) { // Jan 5, 2026; Jan 2026; Jan 5
    r.Spaces();
    mark();
    if (!r.Whole(b, 4, &digits)) {
      r.At = start;
      return false;
    }
    if (digits > 2)
      return made(b, a, 1, 17);
    const size_t here = r.At;
    r.Spaces();
    r.Take(',');
    r.Spaces();
    if (r.Whole(c, 4, &digits) && digits != 3 && digits != 1 && (r.At >= r.S.size() || r.S[r.At] != ':'))
      return made(FullYear(c, digits), a, b, 15);
    r.At = here;
    return RealDay(thisYear, a, b) ? made(thisYear, a, b, 16) : made(FullYear(b, 2), a, 1, 17);
  }
  if (!r.Whole(a, 4, &digits)) {
    r.At = start;
    return false;
  }
  const size_t first = digits;
  const size_t here = r.At;
  r.Spaces();
  r.Take('-');
  r.Spaces();
  if (first <= 2 && r.Month(b)) { // 5 Jan 2026
    const size_t after = r.At;
    mark();
    if (r.Whole(c, 4, &digits) && digits != 3 && digits != 1 && (r.At >= r.S.size() || r.S[r.At] != ':'))
      return made(FullYear(c, digits), b, a, 15);
    r.At = after;
    return made(thisYear, b, a, 16);
  }
  r.At = here;
  char between = 0;
  if (r.Take('/'))
    between = '/';
  else if (r.Take('-'))
    between = '-';
  if (!between || !r.Whole(b, first == 4 ? 2 : 4, &digits)) {
    r.At = start;
    return false;
  }
  if (first == 4) { // 2026-01-05
    if (!r.Take(between) || !r.Whole(c, 2)) {
      r.At = start;
      return false;
    }
    return made(a, b, c, 14);
  }
  if (r.Take(between)) { // 1/5/2026
    if (!r.Whole(c, 4, &digits) || digits == 3 || digits == 1) {
      r.At = start;
      return false;
    }
    c = FullYear(c, digits);
    return RealDay(c, a, b) ? made(c, a, b, 14) : made(c, b, a, 14);
  }
  if (digits == 4)
    return made(b, a, 1, 17);
  return made(thisYear, a, b, 16);
}

// 14:30, 2:30 PM, 1:02:03.5, 9 am.
bool ReadTime(Reading &r, double &out, uint32_t &format) {
  const size_t start = r.At;
  int64_t h = 0, m = 0, s = 0;
  double part = 0;
  bool seconds = false, minutes = false;
  if (!r.Whole(h, 4)) {
    r.At = start;
    return false;
  }
  if (r.Take(':')) {
    minutes = true;
    if (!r.Whole(m, 2) || m > 59) {
      r.At = start;
      return false;
    }
    if (r.Take(':')) {
      seconds = true;
      if (!r.Whole(s, 2) || s > 59) {
        r.At = start;
        return false;
      }
      if (r.At < r.S.size() && r.S[r.At] == '.') {
        char *end = nullptr;
        part = std::strtod(r.S.c_str() + r.At, &end);
        r.At = static_cast<size_t>(end - r.S.c_str());
      }
    }
  }
  const size_t here = r.At;
  r.Spaces();
  char half = 0;
  if (r.At < r.S.size() && std::strchr("aApP", r.S[r.At])) {
    half = static_cast<char>(r.S[r.At] | 32);
    ++r.At;
    if (r.At < r.S.size() && (r.S[r.At] | 32) == 'm')
      ++r.At;
    if (r.At < r.S.size() && std::isalpha(static_cast<unsigned char>(r.S[r.At])))
      half = 0;
  }
  if (!half)
    r.At = here;
  if ((!half && !minutes) || (half && (h > 12 || h < 1))) {
    r.At = start;
    return false;
  }
  if (half)
    h = h % 12 + (half == 'p' ? 12 : 0);
  out = (double(h * 3600 + m * 60 + s) + part) / 86400;
  format = half ? (seconds ? 19 : 18) : h > 23 ? 46 : seconds ? 21 : 20;
  return true;
}

// 1,234.5, $3, 5%, (20), 1.5E+3, 1 1/2.
bool ReadNumber(const std::string &s, double &out, uint32_t &format) {
  Reading r{s};
  r.Spaces();
  bool minus = false, bracket = false, dollar = false, percent = false, commas = false, power = false, point = false;
  if (r.Take('('))
    bracket = true;
  auto sign = [&] {
    if (bracket)
      return;
    if (r.Take('-'))
      minus = !minus;
    else
      r.Take('+');
    r.Spaces();
  };
  sign();
  if (r.Take('$')) {
    dollar = true;
    r.Spaces();
    if (!minus)
      sign();
  }
  std::string digits;
  const size_t from = r.At;
  size_t group = 0;
  while (r.At < s.size()) {
    const char c = s[r.At];
    if (c >= '0' && c <= '9') {
      digits += c;
      group += commas && !point;
    } else if (c == ',' && !point && !digits.empty() && (!commas || group == 3)) {
      commas = true;
      group = 0;
    } else if (c == '.' && !point) {
      point = true;
      digits += c;
    } else {
      break;
    }
    ++r.At;
  }
  if (r.At == from || digits == "." || (commas && group != 3))
    return false;
  if (r.At + 1 < s.size() && (s[r.At] == 'E' || s[r.At] == 'e')) {
    size_t k = r.At + 1;
    k += s[k] == '+' || s[k] == '-';
    const size_t first = k;
    while (k < s.size() && s[k] >= '0' && s[k] <= '9')
      ++k;
    if (k == first)
      return false;
    digits += s.substr(r.At, k - r.At);
    r.At = k;
    power = true;
  }
  out = std::strtod(digits.c_str(), nullptr);
  if (!std::isfinite(out))
    return false;
  // A fraction after a whole number.
  if (!point && !power && !commas && r.At < s.size() && s[r.At] == ' ') {
    Reading f{s, r.At};
    f.Spaces();
    int64_t up = 0, down = 0;
    size_t many = 0;
    if (f.Whole(up, 5) && f.Take('/') && f.Whole(down, 5, &many) && down > 0 && f.End() && !dollar && !bracket) {
      out = (out + double(up) / double(down)) * (minus ? -1 : 1);
      format = many > 1 ? 13 : 12;
      return true;
    }
  }
  r.Spaces();
  if (r.Take('%'))
    percent = true;
  if (bracket) {
    r.Spaces();
    if (!r.Take(')'))
      return false;
    minus = true;
  }
  if (!r.End())
    return false;
  if (percent)
    out /= 100;
  if (minus)
    out = -out;
  const bool decimals = point && digits.back() != '.';
  if (dollar)
    format = decimals ? 8 : 6;
  else if (percent)
    format = decimals ? 10 : 9;
  else if (power)
    format = 11;
  else if (commas)
    format = decimals ? 4 : 3;
  else
    format = 0;
  return !(dollar && percent);
}

bool ReadAny(const std::string &s, bool from1904, double &out, uint32_t &format) {
  if (s.empty() || s.size() > 60)
    return false;
  if (ReadNumber(s, out, format))
    return true;
  Reading r{s};
  r.Spaces();
  double day = 0, time = 0;
  uint32_t f = 0;
  if (ReadDate(r, from1904, day, f)) {
    if (r.End()) {
      out = day, format = f;
      return true;
    }
    if (s[r.At - 1] == ' ' && ReadTime(r, time, f) && r.End() && time < 1) {
      out = day + time, format = 22;
      return true;
    }
    return false;
  }
  if (ReadTime(r, time, f) && r.End()) {
    out = time, format = f;
    return true;
  }
  return false;
}

} // namespace

Typed ReadTyped(const std::string &text, bool from1904) {
  Typed out;
  if (text.empty()) {
    out.Kind = CellKind::Empty;
    return out;
  }
  if (text[0] == '\'') {
    out.Text = text.substr(1);
    return out;
  }
  if (ReadAny(text, from1904, out.Number, out.Format)) {
    out.Kind = CellKind::Number;
    return out;
  }
  const char *s = text.c_str();
  if (strcasecmp(s, "true") == 0 || strcasecmp(s, "false") == 0) {
    out.Kind = CellKind::Bool;
    out.Number = (s[0] | 32) == 't';
    return out;
  }
  if (text[0] == '#')
    if (const auto fault = FaultOf(text)) {
      out.Kind = CellKind::Error;
      out.Text = FaultText(*fault);
      return out;
    }
  out.Text = text;
  return out;
}

std::optional<double> NumberIn(const std::string &text, bool from1904) {
  // (Most that are asked for aren't numbers at all.)
  if (text.find_first_of("0123456789") == std::string::npos)
    return {};
  double n = 0;
  uint32_t format = 0;
  if (!ReadAny(text, from1904, n, format))
    return {};
  return n;
}

} // namespace XLSX
