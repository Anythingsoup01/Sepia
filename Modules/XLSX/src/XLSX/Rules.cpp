// What a cell looks like in the end: its own look, then its table's where
// it has none, then the conditional formatting that holds.
#include "XLSX/XLSXDocument.h"

#include <algorithm>
#include <cmath>

namespace XLSX {

void XLSXDocument::ApplyTables(const Sheet &s, CellRef at, Seen &seen) {
  for (const Table &t : s.Tables) {
    if (!t.Where.Contains(at) || t.Style.empty())
      continue;
    const auto custom = m_Book.TableStyles.find(t.Style);
    const CellRange &w = t.Where;
    const uint32_t firstBody = w.Row0 + t.Header, lastBody = w.Row1 - (t.Totals && w.Row1 > w.Row0);
    LookChange &c = seen.Change;
    auto apply = [&](const char *part, const CellRange &where) {
      LookChange p;
      if (custom != m_Book.TableStyles.end()) {
        const auto it = custom->second.find(part);
        if (it == custom->second.end())
          return;
        p = it->second;
      } else {
        p = BuiltInTablePart(m_Book, t.Style, part);
      }
      auto over = [](auto &to, const auto &from) {
        if (from)
          to = from;
      };
      over(c.Colour, p.Colour);
      over(c.Back, p.Back);
      over(c.Bold, p.Bold);
      over(c.Italic, p.Italic);
      over(c.Strike, p.Strike);
      over(c.Underline, p.Underline);
      over(c.Left, at.Column == where.Column0 ? p.Left : p.InsideV);
      over(c.Right, at.Column == where.Column1 ? p.Right : p.InsideV);
      over(c.Top, at.Row == where.Row0 ? p.Top : p.InsideH);
      over(c.Bottom, at.Row == where.Row1 ? p.Bottom : p.InsideH);
    };
    const bool header = t.Header && at.Row == w.Row0, totals = t.Totals && at.Row == w.Row1;
    apply("wholeTable", w);
    if (!header && !totals) {
      if (t.ColumnBands) {
        const CellRange column{firstBody, at.Column, lastBody, at.Column};
        apply((at.Column - w.Column0) % 2 ? "secondColumnStripe" : "firstColumnStripe", column);
      }
      if (t.RowBands) {
        const CellRange row{at.Row, w.Column0, at.Row, w.Column1};
        apply((at.Row - firstBody) % 2 ? "secondRowStripe" : "firstRowStripe", row);
      }
    }
    if (t.Last && at.Column == w.Column1)
      apply("lastColumn", {w.Row0, w.Column1, w.Row1, w.Column1});
    if (t.First && at.Column == w.Column0)
      apply("firstColumn", {w.Row0, w.Column0, w.Row1, w.Column0});
    if (header)
      apply("headerRow", {w.Row0, w.Column0, w.Row0, w.Column1});
    if (totals)
      apply("totalRow", {w.Row1, w.Column0, w.Row1, w.Column1});
    // What the cell says itself comes first.
    const Look &own = *seen.Own;
    if (own.Back.Colour >= 0 || own.Back.Ink >= 0)
      c.Back.reset();
    if (own.Text.Colour != m_Book.Looks[0].Text.Colour)
      c.Colour.reset();
    if (own.Text.Bold)
      c.Bold.reset();
    if (own.Edges.Left.Style != Line::None)
      c.Left.reset();
    if (own.Edges.Right.Style != Line::None)
      c.Right.reset();
    if (own.Edges.Top.Style != Line::None)
      c.Top.reset();
    if (own.Edges.Bottom.Style != Line::None)
      c.Bottom.reset();
    return;
  }
}

static std::string Lower(const std::string &s) {
  char *f = g_utf8_casefold(s.c_str(), static_cast<gssize>(s.size()));
  std::string out = f;
  g_free(f);
  return out;
}

const XLSXDocument::RuleFacts &XLSXDocument::FactsOf(uint32_t sheet, size_t set) {
  RuleFacts &facts = m_Facts[sheet][set];
  if (facts.Known)
    return facts;
  facts.Known = true;
  const Sheet &s = m_Book.Sheets[sheet];
  const RuleSet &rules = s.Rules[set];
  const bool counted = std::any_of(rules.Rules.begin(), rules.Rules.end(), [](const Rule &r) {
    return r.Type == "duplicateValues" || r.Type == "uniqueValues";
  });
  for (const CellRange &where : rules.Where) {
    auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), where.Row0,
                                [](const Row &r, uint32_t i) { return r.Index < i; });
    for (; row != s.Rows.end() && row->Index <= where.Row1; ++row)
      for (const Cell &cell : row->Cells) {
        if (cell.Column < where.Column0 || cell.Column > where.Column1)
          continue;
        if (cell.Kind == CellKind::Number)
          facts.Sorted.push_back(cell.Number);
        if (counted && cell.Kind != CellKind::Empty)
          ++facts.Counts[cell.Kind == CellKind::Text ? Lower(m_Book.Texts[cell.Text].Text) : General(cell.Number, 15)];
      }
  }
  std::sort(facts.Sorted.begin(), facts.Sorted.end());
  for (double v : facts.Sorted)
    facts.Mean += v / double(facts.Sorted.size());
  for (double v : facts.Sorted)
    facts.Deviation += (v - facts.Mean) * (v - facts.Mean);
  facts.Deviation = facts.Sorted.size() > 1 ? std::sqrt(facts.Deviation / double(facts.Sorted.size() - 1)) : 0;
  return facts;
}

// A rule's formula, when it's only a value or a cell: anything more needs
// formulas worked out, and the rule doesn't hold.
std::optional<Cell> XLSXDocument::Operand(const Sheet &s, const std::string &formula, CellRef from, CellRef at) {
  Cell out;
  if (formula.empty())
    return {};
  char *end = nullptr;
  out.Number = std::strtod(formula.c_str(), &end);
  if (!*end) {
    out.Kind = CellKind::Number;
    return out;
  }
  if (formula.size() > 1 && formula.front() == '"' && formula.back() == '"') {
    std::string text = formula.substr(1, formula.size() - 2);
    for (size_t i = 0; (i = text.find("\"\"", i)) != std::string::npos; ++i)
      text.erase(i, 1);
    // Kept among the workbook's texts, once each.
    out.Kind = CellKind::Text;
    for (uint32_t i = m_FirstOperand; i < m_Book.Texts.size(); ++i)
      if (m_Book.Texts[i].Text == text) {
        out.Text = i;
        return out;
      }
    m_Book.Texts.push_back({text, {}});
    out.Text = static_cast<uint32_t>(m_Book.Texts.size() - 1);
    return out;
  }
  std::string moved = Shift(formula, int64_t(at.Row) - from.Row, int64_t(at.Column) - from.Column);
  std::erase(moved, '$');
  const auto range = DocumentCore::ReadCellName(moved);
  if (!range || range->Row0 != range->Row1 || range->Column0 != range->Column1)
    return {};
  if (const Cell *cell = s.CellAt({range->Row0, range->Column0}))
    return *cell;
  return out;
}

bool XLSXDocument::Holds(const Sheet &s, const RuleSet &set, const Rule &rule, const RuleFacts &facts, CellRef at,
                         const Cell *cell) {
  const CellKind kind = cell ? cell->Kind : CellKind::Empty;
  const std::string &type = rule.Type;
  if (type == "cellIs") {
    CellRef from{UINT32_MAX, UINT32_MAX};
    for (const CellRange &w : set.Where)
      from = {std::min(from.Row, w.Row0), std::min(from.Column, w.Column0)};
    const auto a = rule.Formulas.empty() ? std::nullopt : Operand(s, rule.Formulas[0], from, at);
    const auto b = rule.Formulas.size() < 2 ? std::nullopt : Operand(s, rule.Formulas[1], from, at);
    if (!a || kind == CellKind::Error)
      return false;
    // Numbers come before texts; an empty cell is 0, or "".
    auto compare = [&](const Cell &other) {
      const bool text = kind == CellKind::Text, otherText = other.Kind == CellKind::Text;
      const std::string mine = text ? m_Book.Texts[cell->Text].Text : "";
      if (text || (otherText && kind == CellKind::Empty)) {
        if (!otherText && other.Kind != CellKind::Empty)
          return 1;
        const std::string l = Lower(mine), r = Lower(otherText ? m_Book.Texts[other.Text].Text : "");
        return l < r ? -1 : l > r ? 1 : 0;
      }
      if (otherText)
        return -1;
      const double v = cell ? cell->Number : 0;
      return v < other.Number ? -1 : v > other.Number ? 1 : 0;
    };
    const int c = compare(*a);
    const std::string &op = rule.Operator;
    if (op == "between" || op == "notBetween") {
      if (!b)
        return false;
      const int d = compare(*b);
      const bool in = (c >= 0 && d <= 0) || (c <= 0 && d >= 0);
      return in == (op == "between");
    }
    // Nothing isn't less than something: only equal to it, or not.
    if (kind == CellKind::Empty && op != "equal" && op != "notEqual")
      return false;
    return op == "equal"                ? c == 0
           : op == "notEqual"           ? c != 0
           : op == "greaterThan"        ? c > 0
           : op == "lessThan"           ? c < 0
           : op == "greaterThanOrEqual" ? c >= 0
           : op == "lessThanOrEqual"    ? c <= 0
                                        : false;
  }
  if (type == "containsBlanks" || type == "notContainsBlanks") {
    const bool blank = kind == CellKind::Empty ||
                       (kind == CellKind::Text &&
                        m_Book.Texts[cell->Text].Text.find_first_not_of(' ') == std::string::npos);
    return blank == (type == "containsBlanks");
  }
  if (type == "containsErrors" || type == "notContainsErrors")
    return (kind == CellKind::Error) == (type == "containsErrors");
  if (type == "containsText" || type == "notContainsText" || type == "beginsWith" || type == "endsWith") {
    if (rule.Text.empty())
      return false;
    const std::string text = cell ? Lower(m_Book.ShownOf(s, *cell, m_Book.Looks[cell->Look]).Text) : "";
    const std::string want = Lower(rule.Text);
    if (type == "beginsWith")
      return text.starts_with(want);
    if (type == "endsWith")
      return text.ends_with(want);
    return (text.find(want) != std::string::npos) == (type == "containsText");
  }
  if (type == "duplicateValues" || type == "uniqueValues") {
    if (kind == CellKind::Empty)
      return false;
    const auto it =
        facts.Counts.find(kind == CellKind::Text ? Lower(m_Book.Texts[cell->Text].Text) : General(cell->Number, 15));
    return it != facts.Counts.end() && (it->second > 1) == (type == "duplicateValues");
  }
  if (kind != CellKind::Number || facts.Sorted.empty())
    return false;
  const double v = cell->Number;
  if (type == "top10") {
    size_t n = static_cast<size_t>(rule.Rank);
    if (rule.Percent)
      n = std::max<size_t>(1, facts.Sorted.size() * n / 100);
    n = std::min(n, facts.Sorted.size());
    return rule.Bottom ? v <= facts.Sorted[n - 1] : v >= facts.Sorted[facts.Sorted.size() - n];
  }
  if (type == "aboveAverage") {
    const double line = facts.Mean + (rule.Above ? 1 : -1) * rule.Deviations * facts.Deviation;
    return (rule.Above ? v > line : v < line) || (rule.Equal && v == line);
  }
  return false;
}

static double StepValue(const Rule::Step &step, const std::vector<double> &sorted) {
  const double low = sorted.front(), high = sorted.back();
  if (step.Type == "min" || step.Type == "autoMin")
    return low;
  if (step.Type == "max" || step.Type == "autoMax")
    return high;
  if (step.Type == "percent")
    return low + (high - low) * step.Value / 100;
  if (step.Type == "percentile") {
    const double at = std::clamp(step.Value / 100, 0.0, 1.0) * double(sorted.size() - 1);
    const size_t i = static_cast<size_t>(at);
    return i + 1 < sorted.size() ? sorted[i] + (sorted[i + 1] - sorted[i]) * (at - double(i)) : sorted[i];
  }
  return step.Value;
}

static int32_t Between(int32_t a, int32_t b, double t) {
  int32_t out = 0;
  for (int shift : {16, 8, 0}) {
    const double x = (a >> shift) & 255, y = (b >> shift) & 255;
    out |= static_cast<int32_t>(std::lround(x + (y - x) * std::clamp(t, 0.0, 1.0))) << shift;
  }
  return out;
}

void XLSXDocument::FindRules(uint32_t sheet, const CellRange &cells) {
  m_Rules.clear();
  const Sheet &s = m_Book.Sheets[sheet];
  for (uint32_t i = 0; i < s.Rules.size(); ++i)
    if (std::any_of(s.Rules[i].Where.begin(), s.Rules[i].Where.end(),
                    [&](const CellRange &w) { return w.Meets(cells); }))
      for (uint32_t k = 0; k < s.Rules[i].Rules.size(); ++k)
        m_Rules.emplace_back(i, k);
  std::stable_sort(m_Rules.begin(), m_Rules.end(), [&](const auto &a, const auto &b) {
    return s.Rules[a.first].Rules[a.second].Priority < s.Rules[b.first].Rules[b.second].Priority;
  });
}

void XLSXDocument::ApplyRules(uint32_t sheet, CellRef at, Seen &seen) {
  const Sheet &s = m_Book.Sheets[sheet];
  LookChange found;
  auto fill = [](auto &to, const auto &from) {
    if (!to)
      to = from;
  };
  for (const auto &[i, k] : m_Rules) {
    const RuleSet &set = s.Rules[i];
    if (std::none_of(set.Where.begin(), set.Where.end(), [&](const CellRange &w) { return w.Contains(at); }))
      continue;
    const Rule &rule = set.Rules[k];
    const RuleFacts &facts = FactsOf(sheet, i);
    if (rule.Type == "colorScale" || rule.Type == "dataBar" || rule.Type == "iconSet") {
      if (!seen.What || seen.What->Kind != CellKind::Number || facts.Sorted.empty() || rule.Steps.size() < 2)
        continue;
      const double v = seen.What->Number;
      const std::vector<Rule::Step> &steps = rule.Steps;
      if (rule.Type == "colorScale") {
        if (found.Back)
          continue;
        int32_t colour = steps.back().Colour;
        for (size_t n = 0; n < steps.size(); ++n) {
          const double here = StepValue(steps[n], facts.Sorted);
          if (v > here)
            continue;
          if (n == 0) {
            colour = steps[0].Colour;
          } else {
            const double before = StepValue(steps[n - 1], facts.Sorted);
            colour = Between(steps[n - 1].Colour, steps[n].Colour, here > before ? (v - before) / (here - before) : 1);
          }
          break;
        }
        found.Back = colour;
      } else if (rule.Type == "dataBar") {
        if (seen.Bar >= 0)
          continue;
        const double low = StepValue(steps[0], facts.Sorted), high = StepValue(steps[1], facts.Sorted);
        // (The shortest bar is a tenth of the cell, the longest nine.)
        seen.Bar = 0.1 + 0.8 * (high > low ? std::clamp((v - low) / (high - low), 0.0, 1.0) : 1);
        seen.BarColour = steps[0].Colour;
        seen.HideValue |= !rule.ShowValue;
      } else {
        if (seen.Icon >= 0)
          continue;
        int icon = 0;
        for (size_t n = 1; n < steps.size(); ++n) {
          const double from = StepValue(steps[n], facts.Sorted);
          if (steps[n].AtLeast ? v >= from : v > from)
            icon = static_cast<int>(n);
        }
        seen.Icons = static_cast<int>(steps.size());
        seen.Icon = rule.Reversed ? seen.Icons - 1 - icon : icon;
        const std::string &name = rule.Icons;
        auto has = [&](const char *what) { return name.find(what) != std::string::npos; };
        seen.IconKind = has("ArrowsGray") ? 'g' : has("Arrows") ? 'a' : has("Flags") ? 'f' : has("Symbols") ? 's'
                        : has("Rating")   ? 'r' : has("Quarters") ? 'q' : 't';
        seen.HideValue |= !rule.ShowValue;
      }
    } else {
      if (!Holds(s, set, rule, facts, at, seen.What))
        continue;
      const LookChange &c = rule.Change;
      fill(found.Colour, c.Colour);
      fill(found.Back, c.Back);
      fill(found.Bold, c.Bold);
      fill(found.Italic, c.Italic);
      fill(found.Strike, c.Strike);
      fill(found.Underline, c.Underline);
      fill(found.Format, c.Format);
      fill(found.Left, c.Left);
      fill(found.Right, c.Right);
      fill(found.Top, c.Top);
      fill(found.Bottom, c.Bottom);
    }
    if (rule.Stop)
      break;
  }
  LookChange &to = seen.Change;
  auto over = [](auto &a, const auto &b) {
    if (b)
      a = b;
  };
  over(to.Colour, found.Colour);
  over(to.Back, found.Back);
  over(to.Bold, found.Bold);
  over(to.Italic, found.Italic);
  over(to.Strike, found.Strike);
  over(to.Underline, found.Underline);
  over(to.Format, found.Format);
  over(to.Left, found.Left);
  over(to.Right, found.Right);
  over(to.Top, found.Top);
  over(to.Bottom, found.Bottom);
}

XLSXDocument::Seen XLSXDocument::See(uint32_t sheet, CellRef at, const Row *row, const Cell *cell) {
  Seen seen;
  const Sheet &s = m_Book.Sheets[sheet];
  seen.What = cell;
  seen.Own = &m_Book.LookAt(s, at, row, cell);
  if (!s.Tables.empty())
    ApplyTables(s, at, seen);
  if (!m_Rules.empty())
    ApplyRules(sheet, at, seen);
  return seen;
}

} // namespace XLSX
