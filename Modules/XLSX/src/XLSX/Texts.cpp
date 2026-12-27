// Functions for texts.
#include "XLSX/FunctionHelp.h"

#include <glib.h>

#include <algorithm>

namespace XLSX {

// Texts by letters, as they're counted here.
static std::vector<size_t> Letters(const std::string &s) {
  std::vector<size_t> out;
  for (size_t i = 0; i < s.size(); ++i)
    if ((s[i] & 0xC0) != 0x80)
      out.push_back(i);
  out.push_back(s.size());
  return out;
}
static std::string Part(const std::string &s, double from, double count) {
  const auto at = Letters(s);
  const double n = double(at.size()) - 1;
  if (from >= n || count <= 0)
    return {};
  return s.substr(at[static_cast<size_t>(from)], at[static_cast<size_t>(std::min(n, from + count))] - at[static_cast<size_t>(from)]);
}
static double Length(const std::string &s) { return double(Letters(s).size()) - 1; }
static std::string Given(char *s) {
  std::string out = s ? s : "";
  g_free(s);
  return out;
}
static std::string Upper(const std::string &s) { return Given(g_utf8_strup(s.c_str(), static_cast<gssize>(s.size()))); }
static std::string Lower(const std::string &s) { return Given(g_utf8_strdown(s.c_str(), static_cast<gssize>(s.size()))); }
static std::string Letter(double code) {
  char out[8] = {};
  if (code < 1 || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000))
    throw Fault::Value;
  out[g_unichar_to_utf8(static_cast<gunichar>(code), out)] = 0;
  return out;
}

static Value Find(Frame &f, Args &a, bool wild) {
  In in(f, a);
  std::string what = in.Text(0), text = in.Text(1);
  const double from = in.Whole(2, 1);
  const auto at = Letters(text);
  if (from < 1 || from > double(at.size()))
    return Fault::Value;
  if (!wild) {
    const size_t found = text.find(what, at[static_cast<size_t>(from) - 1]);
    return found == std::string::npos ? Value(Fault::Value) : Value(double(std::lower_bound(at.begin(), at.end(), found) - at.begin()) + 1);
  }
  // (Capitals alone don't change where letters are.)
  what = Folded(what);
  for (size_t i = static_cast<size_t>(from) - 1; i < at.size(); ++i)
    if (Wild(what, Folded(text.substr(at[i])), false))
      return double(i) + 1;
  return Fault::Value;
}

static std::string Proper(const std::string &s) {
  std::string out;
  bool inside = false;
  const auto at = Letters(s);
  for (size_t i = 0; i + 1 < at.size(); ++i) {
    const std::string one = s.substr(at[i], at[i + 1] - at[i]);
    const bool letter = g_unichar_isalpha(g_utf8_get_char(one.c_str()));
    out += !letter ? one : inside ? Lower(one) : Upper(one);
    inside = letter;
  }
  return out;
}

static std::string Fixed(double x, double decimals, bool commas) {
  const std::string digits = Rounded(std::fabs(RoundTo(x, decimals, 'n')), static_cast<int>(std::max(0.0, decimals)));
  std::string out = digits;
  if (commas)
    for (size_t point = std::min(out.find('.'), out.size()), i = point; i > 3; i -= 3)
      out.insert(i - 3, 1, ',');
  return (RoundTo(x, decimals, 'n') < 0 ? "-" : "") + out;
}

static std::string Joined(In &in, const Value &v, bool strict) {
  auto text = [&](const Value &x) {
    const std::string s = in.C.ToText(x);
    if (!strict || !x.Is(Kind::Text))
      return s;
    std::string out = "\"";
    for (char c : s)
      out += c == '"' ? "\"\"" : std::string(1, c);
    return out + "\"";
  };
  const auto m = in.C.Spread(v);
  if (m->Cells.size() == 1 && !strict)
    return text(m->Cells[0]);
  std::string out = strict ? "{" : "";
  for (uint32_t r = 0; r < m->Rows; ++r)
    for (uint32_t c = 0; c < m->Columns; ++c)
      out += (c ? (strict ? "," : ", ") : r ? (strict ? ";" : ", ") : "") + text(m->At(r, c));
  return out + (strict ? "}" : "");
}

// TEXTBEFORE and TEXTAFTER: at the nth of a mark, or from the end.
template <bool Before> static Value Around(Frame &f, Args &a) {
  In in(f, a);
  const std::string text = in.Text(0);
  const double nth = in.Whole(2, 1);
  const bool folded = in.Truth(3), atEnd = in.Truth(4);
  if (nth == 0)
    return Fault::Value;
  std::vector<std::string> marks;
  for (const Value &v : in.Many(1)->Cells)
    marks.push_back(folded ? Folded(in.C.ToText(v)) : in.C.ToText(v));
  const std::string look = folded ? Folded(text) : text;
  if (std::any_of(marks.begin(), marks.end(), [](const auto &m) { return m.empty(); }))
    return (nth > 0) == Before ? Value(std::string()) : Value(text);
  std::vector<std::pair<size_t, size_t>> found;
  for (size_t i = 0; i < look.size();) {
    size_t length = 0;
    for (const std::string &m : marks)
      if (look.compare(i, m.size(), m) == 0)
        length = std::max(length, m.size());
    if (length)
      found.emplace_back(i, length);
    i += std::max<size_t>(1, length);
  }
  if (atEnd) {
    found.emplace_back(text.size(), 0);
    if (nth < 0) {
      found.pop_back();
      found.insert(found.begin(), {0, 0});
    }
  }
  const double i = nth > 0 ? nth - 1 : double(found.size()) + nth;
  if (i < 0 || i >= double(found.size()))
    return in.Has(5) ? a[5] : Value(Fault::NA);
  const auto [at, length] = found[static_cast<size_t>(i)];
  return Before ? text.substr(0, at) : text.substr(std::min(text.size(), at + length));
}

static Value Split(Frame &f, Args &a) {
  In in(f, a);
  const std::string text = in.Text(0);
  const bool skip = in.Truth(3), folded = in.Truth(4);
  auto marks = [&](size_t i) {
    std::vector<std::string> out;
    if (in.Has(i))
      for (const Value &v : in.Many(i)->Cells)
        out.push_back(folded ? Folded(in.C.ToText(v)) : in.C.ToText(v));
    return out;
  };
  auto apart = [&](const std::string &s, const std::vector<std::string> &by) {
    std::vector<std::string> out(1);
    const std::string look = folded ? Folded(s) : s;
    for (size_t i = 0; i < s.size();) {
      size_t length = 0;
      for (const std::string &m : by)
        if (look.compare(i, m.size(), m) == 0)
          length = std::max(length, m.size());
      if (length) {
        out.emplace_back();
        i += length;
      } else {
        out.back() += s[i++];
      }
    }
    if (skip)
      std::erase_if(out, [](const std::string &x) { return x.empty(); });
    return out;
  };
  std::vector<std::vector<std::string>> rows;
  size_t columns = 1;
  const auto across = marks(1);
  for (const std::string &row : apart(text, marks(2))) {
    rows.push_back(apart(row, across));
    columns = std::max(columns, rows.back().size());
  }
  if (rows.empty())
    return Fault::Calc;
  const Value fill = in.Has(5) ? a[5] : Value(Fault::NA);
  return MatrixOf(static_cast<uint32_t>(rows.size()), static_cast<uint32_t>(columns), [&](uint32_t r, uint32_t c) { return c < rows[r].size() ? Value(rows[r][c]) : fill; });
}

static Value Substitute(In &in) {
  const std::string text = in.Text(0), old = in.Text(1), with = in.Text(2);
  const double nth = in.Has(3) ? in.Whole(3) : 0;
  if (in.Has(3) && nth < 1)
    return Fault::Value;
  if (old.empty())
    return text;
  std::string out;
  double n = 0;
  for (size_t i = 0;;) {
    const size_t at = text.find(old, i);
    if (at == std::string::npos)
      return out + text.substr(i);
    out += text.substr(i, at - i);
    out += nth && ++n != nth ? old : with;
    i = at + old.size();
  }
}

#define FN [](Frame & f, Args & a) -> Value
#define USE(expression) FN { In in(f, a); return expression; }
const std::vector<Function> &TextFunctions() {
  static constexpr uint8_t N = Function_New, R = Function_Arrays;
  static constexpr Special S = Special::None;
  static constexpr const char *Longest = nullptr;
  (void)Longest;
#define COUNTED(name, expression) {name, 1, 2, "ss", 0, S, FN {        \
         In in(f, a);                                                 \
         const std::string s = in.Text(0);                            \
         const double n = a.size() > 1 ? in.Whole(1) : 1;              \
         if (n < 0)                                                   \
           return Fault::Value;                                       \
         return expression;                                           \
       }}
#define MIDDLE(name) {name, 3, 3, "sss", 0, S, FN {                    \
         In in(f, a);                                                 \
         const double from = in.Whole(1), n = in.Whole(2);            \
         return from < 1 || n < 0 ? Value(Fault::Value) : Value(Part(in.Text(0), from - 1, n)); \
       }}
  static const std::vector<Function> all = {
      {"LEN", 1, 1, "s", 0, S, USE(Length(in.Text(0)))},
      {"LENB", 1, 1, "s", 0, S, USE(Length(in.Text(0)))},
      COUNTED("LEFT", Part(s, 0, n)),
      COUNTED("LEFTB", Part(s, 0, n)),
      COUNTED("RIGHT", Part(s, std::max(0.0, Length(s) - n), n)),
      COUNTED("RIGHTB", Part(s, std::max(0.0, Length(s) - n), n)),
      MIDDLE("MID"),
      MIDDLE("MIDB"),
      {"UPPER", 1, 1, "s", 0, S, USE(Upper(in.Text(0)))},
      {"LOWER", 1, 1, "s", 0, S, USE(Lower(in.Text(0)))},
      {"PROPER", 1, 1, "s", 0, S, USE(Proper(in.Text(0)))},
      {"TRIM", 1, 1, "s", 0, S, FN {
         std::string out;
         for (char c : In(f, a).Text(0))
           if (c != ' ' || (!out.empty() && out.back() != ' '))
             out += c;
         if (!out.empty() && out.back() == ' ')
           out.pop_back();
         return out;
       }},
      {"CLEAN", 1, 1, "s", 0, S, FN {
         std::string out = In(f, a).Text(0);
         std::erase_if(out, [](unsigned char c) { return c < 32; });
         return out;
       }},
      {"CONCATENATE", 1, 255, "|s", 0, S, FN {
         In in(f, a);
         std::string out;
         for (size_t i = 0; i < a.size(); ++i)
           out += in.Text(i);
         return out;
       }},
      {"CONCAT", 1, 254, "|a", N, S, FN {
         In in(f, a);
         std::string out;
         for (const Value &v : a)
           in.C.ForEach(v, [&](const Value &x, bool) {
             if (x.IsError())
               throw x.Error;
             out += in.C.ToText(x);
             return true;
           });
         return out.size() > 32767 ? Value(Fault::Value) : Value(out);
       }},
      {"TEXTJOIN", 3, 254, "as|a", N, S, FN {
         In in(f, a);
         const auto marks = in.Many(0);
         const bool skip = in.Truth(1);
         std::string out;
         size_t n = 0;
         for (size_t i = 2; i < a.size(); ++i)
           for (const Value &x : in.Many(i)->Cells) {
             if (x.IsError())
               throw x.Error;
             const std::string s = in.C.ToText(x);
             if (skip && s.empty())
               continue;
             if (n)
               out += in.C.ToText(marks->Cells[(n - 1) % marks->Cells.size()]);
             out += s;
             ++n;
           }
         return out.size() > 32767 ? Value(Fault::Value) : Value(out);
       }},
      {"REPT", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const std::string s = in.Text(0);
         const double n = in.Whole(1);
         if (n < 0 || n * double(s.size()) > 32767 * 4)
           return Fault::Value;
         std::string out;
         for (double i = 0; i < n; ++i)
           out += s;
         return out;
       }},
      {"FIND", 2, 3, "sss", 0, S, FN { return Find(f, a, false); }},
      {"FINDB", 2, 3, "sss", 0, S, FN { return Find(f, a, false); }},
      {"SEARCH", 2, 3, "sss", 0, S, FN { return Find(f, a, true); }},
      {"SEARCHB", 2, 3, "sss", 0, S, FN { return Find(f, a, true); }},
      {"SUBSTITUTE", 3, 4, "ssss", 0, S, USE(Substitute(in))},
      {"REPLACE", 4, 4, "ssss", 0, S, FN {
         In in(f, a);
         const std::string s = in.Text(0);
         const double from = in.Whole(1), n = in.Whole(2);
         if (from < 1 || n < 0)
           return Fault::Value;
         return Part(s, 0, from - 1) + in.Text(3) + Part(s, from - 1 + n, 1e9);
       }},
      {"EXACT", 2, 2, "ss", 0, S, USE(Value::Truth(in.Text(0) == in.Text(1)))},
      {"CHAR", 1, 1, "s", 0, S, FN {
         // Windows' own letters between 128 and 159.
         static const int own[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
                                     0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
         const double n = In(f, a).Whole(0);
         if (n < 1 || n > 255)
           return Fault::Value;
         return Letter(n >= 128 && n < 160 ? own[static_cast<int>(n) - 128] : n);
       }},
      {"UNICHAR", 1, 1, "s", N, S, USE(Letter(in.Whole(0)))},
      {"CODE", 1, 1, "s", 0, S, FN {
         const std::string s = In(f, a).Text(0);
         if (s.empty())
           return Fault::Value;
         const gunichar c = g_utf8_get_char_validated(s.c_str(), -1);
         for (int i = 128; i < 160; ++i) {
           Args one{Value(double(i))};
           if (FindFunction("CHAR")->Run(f, one).Text == Part(s, 0, 1))
             return double(i);
         }
         return c < 256 ? double(c) : 63.0;
       }},
      {"UNICODE", 1, 1, "s", N, S, FN {
         const std::string s = In(f, a).Text(0);
         return s.empty() ? Value(Fault::Value) : Value(double(g_utf8_get_char(s.c_str())));
       }},
      {"VALUE", 1, 1, "s", 0, S, USE(a[0].Is(Kind::Bool) ? Value(Fault::Value) : Value(in.Num(0)))},
      {"NUMBERVALUE", 1, 3, "sss", N, S, FN {
         In in(f, a);
         const std::string s = in.Text(0), point = in.Text(1, "."), group = in.Text(2, ",");
         if (point.empty() || (in.Has(2) && group.empty()))
           return Fault::Value;
         std::string plain;
         bool past = false;
         for (char c : s) {
           if (c == ' ')
             continue;
           if (c == point[0]) {
             past = true;
             plain += '.';
           } else if (c == group[0]) {
             if (past)
               return Fault::Value;
           } else {
             plain += c;
           }
         }
         if (plain.empty())
           return 0.0;
         const auto n = NumberIn(plain, in.C.From1904());
         return n ? Value(*n) : Value(Fault::Value);
       }},
      {"TEXT", 2, 2, "ss", 0, S, FN {
         In in(f, a);
         const std::string code = in.Text(1);
         if (a[0].IsError())
           return a[0];
         if (code.empty())
           return a[0].Is(Kind::Text) ? a[0].Text : std::string();
         const NumberFormat format(code);
         std::optional<Fault> fault;
         const double n = a[0].Is(Kind::Bool) ? 0 : in.C.ToNumber(a[0], fault);
         if (a[0].Is(Kind::Bool))
           return in.C.ToText(a[0]);
         const Shown shown = fault ? format.Text(in.C.ToText(a[0])) : format.Number(n, in.C.From1904());
         return shown.Impossible ? Value(Fault::Value) : Value(shown.General ? NumberText(RoundTo(n, 9, 'n') == n ? n : std::strtod(General(n).c_str(), nullptr)) : shown.Text);
       }},
      {"DOLLAR", 1, 2, "ss", 0, S, FN {
         In in(f, a);
         const double x = in.Num(0), d = in.Whole(1, 2);
         const std::string s = Fixed(std::fabs(x), d, true);
         return x < 0 ? "($" + s + ")" : "$" + s;
       }},
      {"FIXED", 1, 3, "sss", 0, S, USE(Fixed(in.Num(0), in.Whole(1, 2), !in.Truth(2)))},
      {"TEXTBEFORE", 2, 6, "sassss", N, S, Around<true>},
      {"TEXTAFTER", 2, 6, "sassss", N, S, Around<false>},
      {"TEXTSPLIT", 2, 6, "saasss", N | R, S, Split},
      {"VALUETOTEXT", 1, 2, "ss", N, S, FN {
         In in(f, a);
         if (in.Num(1, 0) != 1 || !a[0].Is(Kind::Text))
           return in.C.ToText(a[0]);
         const std::string s = Joined(in, a[0], true);
         return s.substr(1, s.size() - 2);
       }},
      {"ARRAYTOTEXT", 1, 2, "as", N, S, USE(Joined(in, a[0], in.Num(1, 0) == 1))},
  };
#undef COUNTED
#undef MIDDLE
  return all;
}

} // namespace XLSX
