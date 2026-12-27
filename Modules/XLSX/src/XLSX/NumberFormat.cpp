#include "XLSX/NumberFormat.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace XLSX {

static size_t CharLength(const std::string &s, size_t at) {
  const unsigned char c = static_cast<unsigned char>(s[at]);
  const size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
  return std::min(n, s.size() - at);
}

static std::string Lower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// ---------------------------------------------------------------------------
// Digits

// The 15 significant digits a value is kept to, and where its point goes:
// 0.d1d2d3... times ten to the exponent.
static std::string Digits15(double value, int &exponent) {
  char text[40];
  std::snprintf(text, sizeof text, "%.14e", std::fabs(value));
  std::string digits(1, text[0]);
  digits.append(text + 2, 14);
  exponent = std::atoi(std::strchr(text, 'e') + 1) + 1;
  return digits;
}

std::string Rounded(double value, int decimals) {
  if (value == 0)
    return decimals > 0 ? "0." + std::string(static_cast<size_t>(decimals), '0') : "0";
  int exponent = 0;
  std::string digits = Digits15(value, exponent);
  // As one row of digits with the point after whole.
  if (exponent < 0)
    digits.insert(0, static_cast<size_t>(std::min(-exponent, 400)), '0');
  int whole = std::max(exponent, 0);
  if (static_cast<size_t>(whole) > digits.size())
    digits.append(static_cast<size_t>(whole) - digits.size(), '0');
  const size_t keep = static_cast<size_t>(whole + decimals);
  if (digits.size() > keep) {
    const bool up = digits[keep] >= '5';
    digits.resize(keep);
    if (up) {
      size_t i = keep;
      while (i > 0 && digits[i - 1] == '9')
        digits[--i] = '0';
      if (i > 0) {
        ++digits[i - 1];
      } else {
        digits.insert(digits.begin(), '1');
        ++whole;
      }
    }
  } else {
    digits.append(keep - digits.size(), '0');
  }
  std::string out = whole ? digits.substr(0, static_cast<size_t>(whole)) : "0";
  if (decimals > 0)
    out += "." + digits.substr(static_cast<size_t>(whole));
  return out;
}

static void DropZeros(std::string &s) {
  if (s.find('.') == std::string::npos)
    return;
  while (s.back() == '0')
    s.pop_back();
  if (s.back() == '.')
    s.pop_back();
}

std::string General(double value, int digits) {
  if (value == 0 || !std::isfinite(value))
    return "0";
  const std::string sign = value < 0 ? "-" : "";
  int exponent = 0;
  Digits15(value, exponent);
  auto scientific = [&] {
    // The number of decimals left by "1.", "E+" and the exponent.
    int power = exponent - 1;
    const int places = std::max(0, digits - (std::abs(power) >= 100 ? 7 : 6));
    std::string m = Rounded(std::fabs(value) / std::pow(10.0, power), places);
    if (!std::isfinite(std::pow(10.0, power)) || std::pow(10.0, power) == 0)
      m = Rounded(std::fabs(value) * 1e200 / std::pow(10.0, power + 200), places);
    if (m.rfind("10", 0) == 0) {
      m = Rounded(1, places);
      ++power;
    }
    DropZeros(m);
    char e[16];
    std::snprintf(e, sizeof e, "E%c%02d", power < 0 ? '-' : '+', std::abs(power));
    return sign + m + e;
  };
  if (exponent > digits || exponent < -3)
    return scientific();
  std::string s = Rounded(value, std::max(0, digits - std::max(exponent, 1) - 1));
  DropZeros(s);
  if (s.size() > static_cast<size_t>(digits) && s.find('.') == std::string::npos)
    return scientific(); // Rounded up to one digit more
  return s == "0" ? s : sign + s;
}

// ---------------------------------------------------------------------------
// Dates

bool DateOf(double value, bool from1904, int decimals, Date &out) {
  if (!(value >= 0) || value >= 2958466)
    return false;
  // Rounded to what's shown, so 23:59:59.9999 isn't the day before.
  const double unit = std::pow(10.0, decimals);
  double ticks = std::floor(value * 86400.0 * unit + 0.5);
  long day = static_cast<long>(ticks / (86400.0 * unit));
  double rest = ticks / unit - day * 86400.0;
  if (rest < 0)
    rest = 0;
  out.Hour = static_cast<int>(rest / 3600);
  out.Minute = static_cast<int>((rest - out.Hour * 3600.0) / 60);
  out.Second = std::max(0.0, rest - out.Hour * 3600.0 - out.Minute * 60.0);
  if (from1904)
    day += 1462;
  out.Weekday = static_cast<int>((day + 6) % 7);
  if (day == 60) {
    out.Year = 1900, out.Month = 2, out.Day = 29;
    return true;
  }
  if (day == 0) {
    out.Year = 1900, out.Month = 1, out.Day = 0;
    return true;
  }
  if (day > 60)
    --day;
  // Days since 1 March of year 0 (Howard Hinnant's civil_from_days).
  const long z = day + 693900; // 1900-01-01 is day 1
  const long era = z / 146097;
  const long doe = z - era * 146097;
  const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const long mp = (5 * doy + 2) / 153;
  out.Day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  out.Month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  out.Year = static_cast<int>(yoe + era * 400 + (out.Month <= 2 ? 1 : 0));
  return true;
}

// ---------------------------------------------------------------------------
// Reading a format

std::string NumberFormat::BuiltIn(uint32_t id) {
  switch (id) {
  case 1: return "0";
  case 2: return "0.00";
  case 3: return "#,##0";
  case 4: return "#,##0.00";
  case 5: return "\"$\"#,##0_);(\"$\"#,##0)";
  case 6: return "\"$\"#,##0_);[Red](\"$\"#,##0)";
  case 7: return "\"$\"#,##0.00_);(\"$\"#,##0.00)";
  case 8: return "\"$\"#,##0.00_);[Red](\"$\"#,##0.00)";
  case 9: return "0%";
  case 10: return "0.00%";
  case 11: return "0.00E+00";
  case 12: return "# ?/?";
  case 13: return "# ?\?/??";
  case 14: return "m/d/yyyy";
  case 15: return "d-mmm-yy";
  case 16: return "d-mmm";
  case 17: return "mmm-yy";
  case 18: return "h:mm AM/PM";
  case 19: return "h:mm:ss AM/PM";
  case 20: return "h:mm";
  case 21: return "h:mm:ss";
  case 22: return "m/d/yyyy h:mm";
  case 37: return "#,##0_);(#,##0)";
  case 38: return "#,##0_);[Red](#,##0)";
  case 39: return "#,##0.00_);(#,##0.00)";
  case 40: return "#,##0.00_);[Red](#,##0.00)";
  case 41: return "_(* #,##0_);_(* (#,##0);_(* \"-\"_);_(@_)";
  case 42: return "_(\"$\"* #,##0_);_(\"$\"* (#,##0);_(\"$\"* \"-\"_);_(@_)";
  case 43: return "_(* #,##0.00_);_(* (#,##0.00);_(* \"-\"?\?_);_(@_)";
  case 44: return "_(\"$\"* #,##0.00_);_(\"$\"* (#,##0.00);_(\"$\"* \"-\"?\?_);_(@_)";
  case 45: return "mm:ss";
  case 46: return "[h]:mm:ss";
  case 47: return "mm:ss.0";
  case 48: return "##0.0E+0";
  case 49: return "@";
  default: return "General";
  }
}

NumberFormat::NumberFormat(const std::string &code) : m_Code(code.empty() ? "General" : code) {
  // Split at semicolons that aren't quoted.
  std::string part;
  std::vector<std::string> parts;
  for (size_t i = 0; i < m_Code.size(); ++i) {
    const char c = m_Code[i];
    if (c == '"') {
      const size_t end = std::min(m_Code.find('"', i + 1), m_Code.size() - 1);
      part += m_Code.substr(i, end - i + 1);
      i = end;
    } else if ((c == '\\' || c == '_' || c == '*') && i + 1 < m_Code.size()) {
      const size_t n = CharLength(m_Code, i + 1);
      part += m_Code.substr(i, n + 1);
      i += n;
    } else if (c == ';') {
      parts.push_back(std::exchange(part, {}));
    } else {
      part += c;
    }
  }
  parts.push_back(part);
  for (size_t i = 0; i < parts.size() && i < 4; ++i)
    m_Sections.push_back(Read(parts[i]));
}

NumberFormat::Section NumberFormat::Read(const std::string &code) {
  Section s;
  auto add = [&](Kind type, std::string text = {}, int value = 0) {
    s.Tokens.push_back({type, std::move(text), value});
  };
  auto literal = [&](const std::string &text) {
    if (!s.Tokens.empty() && s.Tokens.back().Type == Kind::Literal)
      s.Tokens.back().Text += text;
    else
      add(Kind::Literal, text);
  };
  const std::string lower = Lower(code);
  bool afterPoint = false, afterExponent = false;
  for (size_t i = 0; i < code.size(); ++i) {
    const char c = code[i], l = lower[i];
    if (c == '"') {
      const size_t end = std::min(code.find('"', i + 1), code.size());
      literal(code.substr(i + 1, end - i - 1));
      i = end;
    } else if (c == '\\' && i + 1 < code.size()) {
      const size_t n = CharLength(code, i + 1);
      literal(code.substr(i + 1, n));
      i += n;
    } else if (c == '_' && i + 1 < code.size()) {
      literal(" "); // As wide as the character after it: near enough
      i += CharLength(code, i + 1);
    } else if (c == '*' && i + 1 < code.size()) {
      const size_t n = CharLength(code, i + 1);
      add(Kind::Fill, code.substr(i + 1, n));
      i += n;
    } else if (c == '[') {
      const size_t end = std::min(code.find(']', i), code.size());
      const std::string in = lower.substr(i + 1, end - i - 1);
      static const struct {
        const char *Name;
        int32_t Colour;
      } colours[] = {{"black", 0},          {"blue", 0x0000FF},    {"cyan", 0x00FFFF}, {"green", 0x00FF00},
                     {"magenta", 0xFF00FF}, {"red", 0xFF0000},     {"white", 0xFFFFFF}, {"yellow", 0xFFFF00}};
      bool known = false;
      for (const auto &k : colours)
        if (in == k.Name)
          s.Colour = k.Colour, known = true;
      if (known || in.empty()) {
      } else if (in[0] == '$') { // A currency sign and a language: [$€-407]
        literal(code.substr(i + 2, std::min(in.find('-'), in.size()) - 1));
      } else if (in[0] == '<' || in[0] == '>' || in[0] == '=') {
        size_t at = 1;
        s.Condition = in[0];
        if (in.size() > 1 && in[1] == '=')
          s.Condition = in[0] == '<' ? 'l' : 'g', ++at;
        else if (in.size() > 1 && in[1] == '>')
          s.Condition = 'n', ++at;
        s.Against = std::strtod(in.c_str() + at, nullptr);
      } else if (in.find_first_not_of(in[0]) == std::string::npos &&
                 (in[0] == 'h' || in[0] == 'm' || in[0] == 's')) {
        s.Date = true;
        add(in[0] == 'h' ? Kind::Hours : in[0] == 'm' ? Kind::Minutes : Kind::Seconds, {},
            static_cast<int>(in.size()));
      } else if (in.rfind("color", 0) == 0) { // [Color10]: from the old palette
        static constexpr int32_t palette[] = {
            0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000,
            0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF,
            0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000,
            0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
            0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696, 0x003366, 0x339966,
            0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};
        const int n = std::atoi(in.c_str() + 5);
        if (n >= 1 && n <= 56)
          s.Colour = palette[n - 1];
      }
      i = end;
    } else if (lower.compare(i, 7, "general") == 0) {
      s.General = true;
      add(Kind::General);
      i += 6;
    } else if (c == '@') {
      s.HasText = true;
      add(Kind::Text);
    } else if (c == '0' || c == '#' || c == '?') {
      // Seconds' decimals: "ss.00"
      if (afterPoint && s.Date) {
        int n = 0;
        while (i + n < code.size() && code[i + n] == '0')
          ++n;
        if (n) {
          add(Kind::Fraction, {}, n);
          i += n - 1;
          continue;
        }
      }
      add(Kind::Digit, {}, c);
      if (!afterExponent)
        ++(afterPoint ? s.Decimals : s.Whole);
    } else if (c == '.') {
      if (s.Date) {
        // Decimals of a second, or just a full stop ("d.m.yyyy").
        if (i + 1 < code.size() && code[i + 1] == '0')
          afterPoint = true;
        else
          literal(".");
      } else if (afterPoint) {
        literal(".");
      } else {
        afterPoint = true;
        add(Kind::Point);
      }
    } else if (c == ',') {
      // Between digits: groups of thousands. After them: a thousand times
      // smaller, each.
      const size_t next = code.find_first_not_of(',', i);
      if (s.Whole + s.Decimals == 0)
        literal(",");
      else if (next != std::string::npos && (code[next] == '0' || code[next] == '#' || code[next] == '?'))
        s.Grouped = true;
      else
        ++s.Thousands;
    } else if (c == '%') {
      ++s.Percents;
      add(Kind::Percent);
    } else if (l == 'e' && i + 1 < code.size() && (code[i + 1] == '+' || code[i + 1] == '-') &&
               s.Whole + s.Decimals > 0) {
      s.HasExponent = afterExponent = true;
      add(Kind::Exponent, {}, code[i + 1]);
      ++i;
    } else if (c == '/' && !s.Date && s.Whole > 0 && !s.HasFraction) {
      s.HasFraction = true;
      add(Kind::Slash);
    } else if (lower.compare(i, 5, "am/pm") == 0 || lower.compare(i, 3, "a/p") == 0) {
      const bool longer = l == 'a' && lower[i + 1] == 'm';
      s.Date = s.Clock12 = true;
      add(Kind::AmPm, {}, longer ? 2 : 1);
      i += longer ? 4 : 2;
    } else if (l == 'y' || l == 'm' || l == 'd' || l == 'h' || l == 's' || l == 'e') {
      size_t n = 1;
      while (i + n < code.size() && lower[i + n] == l)
        ++n;
      s.Date = true;
      afterPoint = false;
      add(l == 'y' || l == 'e' ? Kind::Year
          : l == 'm'           ? Kind::Month
          : l == 'd'           ? Kind::Day
          : l == 'h'           ? Kind::Hour
                               : Kind::Second,
          {}, l == 'e' ? 4 : static_cast<int>(n));
      i += n - 1;
    } else {
      const size_t n = CharLength(code, i);
      literal(code.substr(i, n));
      i += n - 1;
    }
  }
  // Which m's are minutes: those after hours or before seconds.
  for (size_t i = 0; i < s.Tokens.size(); ++i) {
    if (s.Tokens[i].Type != Kind::Month || s.Tokens[i].Value > 2)
      continue;
    auto beside = [&](int step) {
      for (int k = static_cast<int>(i) + step; k >= 0 && k < static_cast<int>(s.Tokens.size()); k += step)
        if (const Kind t = s.Tokens[static_cast<size_t>(k)].Type; t != Kind::Literal && t != Kind::AmPm)
          return t;
      return Kind::Literal;
    };
    const Kind before = beside(-1), after = beside(1);
    if (before == Kind::Hour || before == Kind::Hours || after == Kind::Second || after == Kind::Seconds)
      s.Tokens[i].Type = Kind::Minute;
  }
  return s;
}

bool NumberFormat::IsDate() const { return m_Sections[0].Date; }
bool NumberFormat::IsPercent() const { return m_Sections[0].Percents > 0; }

// ---------------------------------------------------------------------------
// Showing

Shown NumberFormat::Text(const std::string &text) const {
  Shown out;
  // The fourth section, or one that only has text in it.
  const Section *s = m_Sections.size() == 4 ? &m_Sections[3] : nullptr;
  if (!s && m_Sections.back().HasText)
    s = &m_Sections.back();
  if (!s) {
    out.Text = text;
    return out;
  }
  out.Colour = s->Colour;
  for (const Token &t : s->Tokens) {
    if (t.Type == Kind::Text || t.Type == Kind::General)
      out.Text += text;
    else if (t.Type == Kind::Literal)
      out.Text += t.Text;
    else if (t.Type == Kind::Fill)
      out.Fill = out.Text.size(), out.FillWith = t.Text;
  }
  return out;
}

Shown NumberFormat::Number(double value, bool from1904) const {
  Shown out;
  auto holds = [&](const Section &s) {
    switch (s.Condition) {
    case '<': return value < s.Against;
    case '>': return value > s.Against;
    case '=': return value == s.Against;
    case 'l': return value <= s.Against;
    case 'g': return value >= s.Against;
    case 'n': return value != s.Against;
    default: return true;
    }
  };
  // Sections that are for numbers.
  size_t count = std::min<size_t>(m_Sections.size(), 3);
  if (count > 1 && m_Sections.size() < 4 && m_Sections[count - 1].HasText)
    --count;
  const Section *s = &m_Sections[0];
  bool unsign = false; // The section says how a negative looks
  if (m_Sections[0].Condition || (count > 1 && m_Sections[1].Condition)) {
    s = nullptr;
    for (size_t i = 0; i < count && !s; ++i)
      if (m_Sections[i].Condition ? holds(m_Sections[i]) : (i + 1 == count || (i == 1 && value < 0)))
        s = &m_Sections[i];
    if (!s) {
      out.Text = std::string(8, '#');
      return out;
    }
    unsign = value < 0 && s != &m_Sections[0] && s->Condition && s->Against <= 0;
    if (!s->Condition && value < 0 && s == &m_Sections[1] && count > 2)
      unsign = true;
  } else if (count > 1 && value < 0) {
    s = &m_Sections[1];
    unsign = true;
  } else if (count > 2 && value == 0) {
    s = &m_Sections[2];
  }
  out.Colour = s->Colour;
  if (unsign)
    value = std::fabs(value);
  if (s->HasText && s->Whole == 0 && !s->Date) {
    for (const Token &t : s->Tokens)
      out.Text += t.Type == Kind::Text ? General(value) : t.Type == Kind::Literal ? t.Text : std::string();
    out.General = s->Tokens.size() == 1;
    return out;
  }
  if (s->Date)
    ShowDate(*s, value, from1904, out);
  else if (s->HasFraction)
    ShowFraction(*s, value, out);
  else
    ShowNumber(*s, value, out);
  return out;
}

void NumberFormat::ShowNumber(const Section &s, double value, Shown &out) const {
  if (s.General) {
    out.General = s.Tokens.size() == 1;
    for (const Token &t : s.Tokens) {
      if (t.Type == Kind::General)
        out.Text += General(value);
      else if (t.Type == Kind::Literal)
        out.Text += t.Text;
      else if (t.Type == Kind::Fill)
        out.Fill = out.Text.size(), out.FillWith = t.Text;
    }
    return;
  }
  double v = std::fabs(value) * std::pow(100.0, s.Percents) / std::pow(1000.0, s.Thousands);
  int exponent = 0;
  if (s.HasExponent && v != 0) {
    // Steps of as many powers as there are places before the point.
    const int step = std::max(1, s.Whole);
    exponent = static_cast<int>(std::floor(std::log10(v)));
    auto down = [&](int e) { return static_cast<int>(std::floor(double(e) / step)) * step; };
    exponent = down(exponent);
    double m = v / std::pow(10.0, exponent);
    if (std::strtod(Rounded(m, s.Decimals).c_str(), nullptr) >= std::pow(10.0, step)) {
      exponent += step;
      m = v / std::pow(10.0, exponent);
    }
    v = m;
  }
  const std::string digits = Rounded(v, s.Decimals);
  const size_t point = std::min(digits.find('.'), digits.size());
  std::string whole = digits.substr(0, point);
  const std::string decimals = point < digits.size() ? digits.substr(point + 1) : "";
  if (whole == "0")
    whole.clear();
  if (value < 0)
    out.Text += '-';

  // The digits put in their places, from the right; those there's no place
  // for go before the first.
  int places = s.Whole, decimal = 0, place = 0;
  bool pointed = false, powered = false;
  std::string power = std::to_string(std::abs(exponent));
  int powerPlaces = 0;
  for (size_t i = 0, seen = 0; i < s.Tokens.size(); ++i) {
    seen |= s.Tokens[i].Type == Kind::Exponent;
    powerPlaces += seen && s.Tokens[i].Type == Kind::Digit;
  }
  bool powerShown = false;
  const int size = static_cast<int>(whole.size());
  auto put = [&](int fromRight, char pad) { // The digit fromRight places from the point
    if (fromRight < size)
      out.Text += whole[static_cast<size_t>(size - 1 - fromRight)];
    else if (pad == '0')
      out.Text += '0';
    else if (pad == '?')
      out.Text += ' ';
    else
      return;
    if (s.Grouped && fromRight > 0 && fromRight % 3 == 0)
      out.Text += pad == '?' && fromRight >= size ? ' ' : ',';
  };
  for (const Token &t : s.Tokens) {
    switch (t.Type) {
    case Kind::Digit:
      if (powered) {
        if (!powerShown) {
          if (static_cast<int>(power.size()) < powerPlaces)
            power.insert(0, static_cast<size_t>(powerPlaces) - power.size(), '0');
          out.Text += power;
          powerShown = true;
        }
      } else if (pointed) {
        const size_t at = static_cast<size_t>(decimal++);
        const bool zeros = decimals.find_first_not_of('0', at) == std::string::npos;
        if (at < decimals.size() && (t.Value == '0' || !zeros))
          out.Text += decimals[at];
        else if (t.Value == '?')
          out.Text += ' ';
      } else {
        if (place == 0)
          for (int k = size - 1; k >= places; --k)
            put(k, '#');
        put(places - 1 - place++, static_cast<char>(t.Value));
      }
      break;
    case Kind::Point:
      if (s.Whole == 0)
        out.Text += whole;
      pointed = true;
      out.Text += '.';
      break;
    case Kind::Exponent:
      powered = true;
      out.Text += 'E';
      if (exponent < 0)
        out.Text += '-';
      else if (t.Value == '+')
        out.Text += '+';
      break;
    case Kind::Percent:
      out.Text += '%';
      break;
    case Kind::Fill:
      out.Fill = out.Text.size();
      out.FillWith = t.Text;
      break;
    case Kind::Literal:
      out.Text += t.Text;
      break;
    default:
      break;
    }
  }
}

void NumberFormat::ShowFraction(const Section &s, double value, Shown &out) const {
  // Tokens: [whole places] literal [numerator places] / [denominator]
  size_t slash = 0;
  while (s.Tokens[slash].Type != Kind::Slash)
    ++slash;
  size_t top = slash; // Where the numerator's places start
  while (top > 0 && s.Tokens[top - 1].Type == Kind::Digit)
    --top;
  bool hasWhole = false;
  for (size_t i = 0; i < top; ++i)
    hasWhole |= s.Tokens[i].Type == Kind::Digit;
  // A fixed denominator ("# ?/8", or 16 as a literal and digits), or how
  // many digits it may have.
  std::string fixed;
  int places = 0;
  size_t end = slash + 1;
  for (; end < s.Tokens.size(); ++end) {
    const Token &t = s.Tokens[end];
    if (t.Type == Kind::Digit)
      ++places, fixed += t.Value == '0' ? "0" : "";
    else if (t.Type == Kind::Literal && !t.Text.empty() &&
             t.Text.find_first_not_of("0123456789") == std::string::npos)
      fixed += t.Text;
    else
      break;
  }
  const double v = std::fabs(value);
  double whole = hasWhole ? std::floor(v) : 0;
  const double rest = v - whole;
  long n = 0, d = 1;
  if (const long f = std::atol(fixed.c_str()); f > 0) {
    d = f;
    n = std::lround(rest * d);
  } else {
    long most = 1;
    for (int i = 0; i < std::clamp(places, 1, 5); ++i)
      most *= 10;
    // The last of its continued fraction's steps that has room.
    long p0 = 0, q0 = 1, p1 = 1, q1 = 0;
    double x = rest;
    for (int step = 0; step < 24; ++step) {
      const double a = std::floor(x);
      if (a > 1e6 || a * double(q1) + double(q0) >= double(most))
        break;
      const long p2 = long(a) * p1 + p0, q2 = long(a) * q1 + q0;
      p0 = std::exchange(p1, p2), q0 = std::exchange(q1, q2);
      if (std::fabs(rest - double(p1) / double(q1)) < 1e-9 || x - a < 1e-9)
        break;
      x = 1.0 / (x - a);
    }
    n = p1, d = std::max(q1, 1L);
  }
  if (hasWhole && n == d)
    ++whole, n = 0;
  if (value < 0 && (whole > 0 || n > 0))
    out.Text += '-';
  bool wrote = false;
  for (size_t i = 0; i < top; ++i) {
    const Token &t = s.Tokens[i];
    if (t.Type == Kind::Digit && !std::exchange(wrote, true)) {
      if (whole > 0 || n == 0 || t.Value == '0')
        out.Text += Rounded(whole, 0);
    } else if (t.Type == Kind::Literal) {
      out.Text += t.Text;
    }
  }
  std::string a = std::to_string(n), b = std::to_string(d);
  const size_t before = slash - top;
  if (a.size() < before)
    a.insert(0, before - a.size(), ' ');
  if (static_cast<int>(b.size()) < places)
    b.append(static_cast<size_t>(places) - b.size(), ' ');
  if (n == 0 && hasWhole)
    out.Text += std::string(a.size() + 1 + b.size(), ' ');
  else
    out.Text += a + "/" + b;
  for (size_t i = end; i < s.Tokens.size(); ++i)
    if (s.Tokens[i].Type == Kind::Literal)
      out.Text += s.Tokens[i].Text;
}

void NumberFormat::ShowDate(const Section &s, double value, bool from1904, Shown &out) const {
  int decimals = 0;
  bool spans = false; // [h]: a length of time
  for (const Token &t : s.Tokens) {
    if (t.Type == Kind::Fraction)
      decimals = std::min(t.Value, 3);
    spans |= t.Type == Kind::Hours || t.Type == Kind::Minutes || t.Type == Kind::Seconds;
  }
  Date d;
  if (value < 0 && (from1904 || spans)) {
    out.Text += '-';
    value = -value;
  }
  if (!DateOf(value, spans ? false : from1904, decimals, d)) {
    out.Impossible = true;
    return;
  }
  static const char *months[] = {"January", "February", "March",     "April",   "May",      "June",
                                 "July",    "August",   "September", "October", "November", "December"};
  static const char *days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  const double all = std::floor(value * 86400.0 + 0.5 / std::pow(10.0, decimals) + 1e-6);
  auto number = [&](double n, int digits) {
    char text[32];
    std::snprintf(text, sizeof text, "%0*.0f", digits, n);
    out.Text += text;
  };
  for (const Token &t : s.Tokens) {
    switch (t.Type) {
    case Kind::Year:
      t.Value > 2 ? number(d.Year, 4) : number(d.Year % 100, 2);
      break;
    case Kind::Month: {
      const std::string name = months[d.Month - 1];
      t.Value <= 2   ? number(d.Month, t.Value)
      : t.Value == 3 ? void(out.Text += name.substr(0, 3))
      : t.Value == 5 ? void(out.Text += name[0])
                     : void(out.Text += name);
      break;
    }
    case Kind::Day:
      t.Value <= 2   ? number(d.Day, t.Value)
      : t.Value == 3 ? void(out.Text += std::string(days[d.Weekday]).substr(0, 3))
                     : void(out.Text += days[d.Weekday]);
      break;
    case Kind::Hour:
      number(s.Clock12 ? (d.Hour + 11) % 12 + 1 : d.Hour, std::min(t.Value, 2));
      break;
    case Kind::Minute:
      number(d.Minute, std::min(t.Value, 2));
      break;
    case Kind::Second:
      number(std::floor(d.Second + 1e-6), std::min(t.Value, 2));
      break;
    case Kind::Fraction: {
      const double unit = std::pow(10.0, decimals);
      const double part = std::fmod(std::floor(d.Second * unit + 0.5), unit);
      out.Text += '.';
      number(part, decimals);
      break;
    }
    case Kind::AmPm:
      out.Text += t.Value == 2 ? (d.Hour < 12 ? "AM" : "PM") : (d.Hour < 12 ? "A" : "P");
      break;
    case Kind::Hours:
      number(std::floor(all / 3600), t.Value);
      break;
    case Kind::Minutes:
      number(std::floor(all / 60), t.Value);
      break;
    case Kind::Seconds:
      number(all, t.Value);
      break;
    case Kind::Fill:
      out.Fill = out.Text.size();
      out.FillWith = t.Text;
      break;
    case Kind::Literal:
      out.Text += t.Text;
      break;
    case Kind::Digit:
      out.Text += static_cast<char>(t.Value);
      break;
    case Kind::Slash:
      out.Text += '/';
      break;
    default:
      break;
    }
  }
}

} // namespace XLSX
