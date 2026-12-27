#include "XLSXEdit/Moves.h"

#include "XLSX/Formula.h"

#include <algorithm>
#include <cctype>

namespace XLSXEdit {

using Kind = Move::Kind;

std::optional<uint32_t> LineAfter(const Move &move, uint32_t line) {
  if (line < move.At)
    return line;
  if (!move.IsDrop())
    return line + move.Count;
  if (line < move.At + move.Count)
    return {};
  return line - move.Count;
}

std::optional<uint32_t> LineBefore(const Move &move, uint32_t line) {
  if (line < move.At)
    return line;
  if (move.IsDrop())
    return line + move.Count;
  if (line < move.At + move.Count)
    return {};
  return line - move.Count;
}

// Lines from a to b: false if none are left. (All of them stay all.)
static bool SpanAfter(const Move &move, uint32_t &a, uint32_t &b, uint32_t last) {
  if (a == 0 && b == last)
    return true;
  if (!move.IsDrop()) {
    if (a >= move.At)
      a += move.Count;
    if (b >= move.At)
      b = std::min(b + move.Count, last);
    return a <= last;
  }
  const uint32_t end = move.At + move.Count;
  if (a >= move.At && b < end)
    return false;
  a = a < move.At ? a : a < end ? move.At : a - move.Count;
  b = b < move.At ? b : b < end ? move.At - 1 : b == last ? last : b - move.Count;
  return true;
}

static CellRange Target(const Move &m) {
  return {m.To.Row, m.To.Column, m.To.Row + m.From.Row1 - m.From.Row0, m.To.Column + m.From.Column1 - m.From.Column0};
}
static bool Holds(const CellRange &out, const CellRange &in) {
  return out.Contains({in.Row0, in.Column0}) && out.Contains({in.Row1, in.Column1});
}

std::optional<CellRange> RangeAfter(const Move &move, const CellRange &range) {
  CellRange r = range;
  if (move.IsLines()) {
    if (!(move.IsRows() ? SpanAfter(move, r.Row0, r.Row1, LastRow) : SpanAfter(move, r.Column0, r.Column1, LastColumn)))
      return {};
  } else if (move.What == Kind::Cells && move.ToId == move.Id && Holds(move.From, r)) {
    r = {r.Row0 - move.From.Row0 + move.To.Row, r.Column0 - move.From.Column0 + move.To.Column,
         r.Row1 - move.From.Row0 + move.To.Row, r.Column1 - move.From.Column0 + move.To.Column};
  }
  return r;
}

std::optional<CellRef> CellAfter(const Move &move, CellRef at) {
  const auto r = RangeAfter(move, {at.Row, at.Column, at.Row, at.Column});
  return r ? std::optional(CellRef{r->Row0, r->Column0}) : std::nullopt;
}

// ---------------------------------------------------------------------------
// Formulas gone through for what they name

namespace {

struct Found {
  std::string First, Last; // Sheets, "" for the formula's own; Last of "Jan:Mar!"
  enum { Cells, Rows, Columns, Other } Type = Other; // Other: a name after a sheet's
  CellRange Where;
  bool One = false; // A cell, not a range of one
  bool Fixed[4] = {false, false, false, false}; // Row0, Column0, Row1, Column1
};
enum class Answer : uint8_t { Same, Changed, Gone };

bool IsWord(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$' || c == '\\' || c == '?' || (c & 0x80);
}

// "$A$1", "$A" or "$1", all of a word: which of them it is, by what's in it.
bool ReadCorner(const std::string &word, bool &hasColumn, bool &hasRow, uint32_t &column, uint32_t &row, bool &fixedColumn, bool &fixedRow) {
  size_t k = 0;
  uint64_t c = 0, r = 0;
  bool dollar = false;
  hasColumn = hasRow = fixedColumn = fixedRow = false;
  if (k < word.size() && word[k] == '$')
    dollar = true, ++k;
  const size_t letters = k;
  for (; k < word.size() && std::isalpha(static_cast<unsigned char>(word[k])) && k - letters < 4; ++k)
    c = c * 26 + static_cast<uint64_t>(std::toupper(static_cast<unsigned char>(word[k])) - 'A' + 1);
  hasColumn = k > letters;
  if (hasColumn) {
    fixedColumn = dollar;
    dollar = k < word.size() && word[k] == '$';
    k += dollar;
  }
  const size_t digits = k;
  for (; k < word.size() && std::isdigit(static_cast<unsigned char>(word[k])) && k - digits < 8; ++k)
    r = r * 10 + static_cast<uint64_t>(word[k] - '0');
  hasRow = k > digits;
  fixedRow = hasRow && dollar;
  if (k != word.size() || (!hasColumn && !hasRow) || (dollar && !hasRow) || (hasColumn && c > LastColumn + 1) || (hasRow && (r < 1 || r > LastRow + 1)))
    return false;
  column = hasColumn ? static_cast<uint32_t>(c - 1) : 0;
  row = hasRow ? static_cast<uint32_t>(r - 1) : 0;
  return true;
}

std::string Written(const Found &f) {
  std::string out;
  if (!f.First.empty())
    out = f.Last.empty() ? QuotedSheet(f.First) + "!" : [&] {
      const std::string a = QuotedSheet(f.First), b = QuotedSheet(f.Last);
      if (a[0] != '\'' && b[0] != '\'')
        return a + ":" + b + "!";
      auto inside = [](const std::string &q) { return q[0] == '\'' ? q.substr(1, q.size() - 2) : q; };
      return "'" + inside(a) + ":" + inside(b) + "'!";
    }();
  auto column = [&](uint32_t c, bool fixed) { return (fixed ? "$" : "") + DocumentCore::ColumnName(c); };
  auto row = [&](uint32_t r, bool fixed) { return (fixed ? "$" : "") + std::to_string(r + 1); };
  const CellRange &w = f.Where;
  if (f.Type == Found::Columns)
    return out + column(w.Column0, f.Fixed[1]) + ":" + column(w.Column1, f.Fixed[3]);
  if (f.Type == Found::Rows)
    return out + row(w.Row0, f.Fixed[0]) + ":" + row(w.Row1, f.Fixed[2]);
  out += column(w.Column0, f.Fixed[1]) + row(w.Row0, f.Fixed[0]);
  if (!f.One)
    out += ":" + column(w.Column1, f.Fixed[3]) + row(w.Row1, f.Fixed[2]);
  return out;
}

// Goes through what a formula names, each to be changed or left; what isn't
// changed stays as it's written.
template <typename F> std::string Each(const std::string &text, F &&edit) {
  std::string out;
  size_t i = 0;
  auto word = [&](size_t from) {
    size_t end = from;
    while (end < text.size() && IsWord(text[end]))
      ++end;
    return end;
  };
  while (i < text.size()) {
    const char c = text[i];
    if (c == '"') {
      size_t end = text.find('"', i + 1);
      end = end == std::string::npos ? text.size() : end + 1;
      out.append(text, i, end - i);
      i = end;
      continue;
    }
    if (c == '#') { // "#REF!", or the mark after a spilled cell
      size_t end = i + 1;
      while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '/'))
        ++end;
      if (end > i + 1 && end < text.size() && (text[end] == '!' || text[end] == '?'))
        ++end;
      out.append(text, i, end - i);
      i = end;
      continue;
    }
    if (c == '[') { // A table's column; or another workbook, whose cells aren't ours
      int depth = 0;
      size_t end = i;
      do {
        if (text[end] == '\'' && depth > 0 && end + 1 < text.size())
          ++end; // A sign spelled out
        else
          depth += text[end] == '[' ? 1 : text[end] == ']' ? -1 : 0;
        ++end;
      } while (end < text.size() && depth > 0);
      const size_t name = word(end);
      if (name > end && name < text.size() && text[name] == '!') {
        end = name + 1;
        end = word(end);
        if (end < text.size() && text[end] == ':')
          end = word(end + 1);
      }
      out.append(text, i, end - i);
      i = end;
      continue;
    }
    const size_t start = i;
    Found f;
    bool other = false; // Another workbook's
    if (c == '\'') {
      std::string name;
      size_t end = i + 1;
      for (; end < text.size(); ++end) {
        if (text[end] == '\'') {
          if (end + 1 >= text.size() || text[end + 1] != '\'')
            break;
          ++end;
        }
        name += text[end];
      }
      ++end;
      if (end >= text.size() || text[end] != '!') {
        out.append(text, i, std::min(end, text.size()) - i);
        i = std::min(end, text.size());
        continue;
      }
      i = end + 1;
      other = name.find('[') != std::string::npos;
      const size_t colon = name.find(':');
      f.First = name.substr(0, colon);
      if (colon != std::string::npos)
        f.Last = name.substr(colon + 1);
    } else if (IsWord(c)) {
      const size_t end = word(i);
      if (end < text.size() && text[end] == '!') {
        f.First = text.substr(i, end - i);
        i = end + 1;
      } else if (end < text.size() && text[end] == ':') {
        if (const size_t two = word(end + 1); two > end + 1 && two < text.size() && text[two] == '!') {
          // "Jan:Mar!A1", or "A1:Sheet1!B2"
          bool a = false, b = false, x = false, y = false;
          uint32_t n = 0, m = 0;
          if (!ReadCorner(text.substr(i, end - i), a, b, n, m, x, y) || !a || !b) {
            f.First = text.substr(i, end - i);
            f.Last = text.substr(end + 1, two - end - 1);
            i = two + 1;
          }
        }
      }
    } else {
      out += c;
      ++i;
      continue;
    }
    // What's named: a cell, some, or something with a name.
    const size_t end = word(i);
    if (end == i) { // "Sheet1!#REF!"
      if (!f.First.empty() && !other && edit(f) == Answer::Gone) {
        out += "#REF!";
        size_t rest = i;
        if (text.compare(rest, 5, "#REF!") == 0)
          rest += 5;
        i = rest;
        continue;
      }
      if (!f.First.empty() && !other) {
        std::string named = Written([&] { Found n = f; n.Type = Found::Cells; n.One = true; return n; }());
        out += named.substr(0, named.rfind('!') + 1);
      } else {
        out.append(text, start, i - start);
      }
      continue;
    }
    size_t stop = end;
    bool hasColumn = false, hasRow = false, fixedColumn = false, fixedRow = false;
    uint32_t column = 0, row = 0;
    const char next = end < text.size() ? text[end] : 0;
    if (next != '(' && next != '!' && next != '[' && ReadCorner(text.substr(i, end - i), hasColumn, hasRow, column, row, fixedColumn, fixedRow)) {
      f.Where = {row, column, row, column};
      f.Fixed[0] = f.Fixed[2] = fixedRow;
      f.Fixed[1] = f.Fixed[3] = fixedColumn;
      if (hasColumn && hasRow)
        f.Type = Found::Cells, f.One = true;
      if (next == ':') {
        const size_t to = word(end + 1);
        bool hasColumn1 = false, hasRow1 = false, fixedColumn1 = false, fixedRow1 = false;
        uint32_t column1 = 0, row1 = 0;
        const char after = to < text.size() ? text[to] : 0;
        if (to > end + 1 && after != '(' && after != '!' && after != '[' &&
            ReadCorner(text.substr(end + 1, to - end - 1), hasColumn1, hasRow1, column1, row1, fixedColumn1, fixedRow1) &&
            hasColumn1 == hasColumn && hasRow1 == hasRow) {
          f.Type = !hasRow ? Found::Columns : !hasColumn ? Found::Rows : Found::Cells;
          f.One = false;
          f.Where = {std::min(row, row1), std::min(column, column1), std::max(row, row1), std::max(column, column1)};
          if (row > row1)
            f.Fixed[0] = fixedRow1;
          else
            f.Fixed[2] = fixedRow1;
          if (column > column1)
            f.Fixed[1] = fixedColumn1;
          else
            f.Fixed[3] = fixedColumn1;
          if (!hasRow)
            f.Where.Row0 = 0, f.Where.Row1 = LastRow;
          if (!hasColumn)
            f.Where.Column0 = 0, f.Where.Column1 = LastColumn;
          stop = to;
        }
      }
    }
    const Answer answer = other || (f.First.empty() && f.Type == Found::Other) ? Answer::Same : edit(f);
    if (answer == Answer::Same) {
      out.append(text, start, stop - start);
    } else if (answer == Answer::Gone) {
      out += "#REF!";
    } else if (f.Type == Found::Other) {
      Found n = f;
      n.Type = Found::Cells, n.One = true;
      const std::string named = Written(n);
      out += named.substr(0, named.rfind('!') + 1) + text.substr(i, stop - i);
    } else {
      out += Written(f);
    }
    i = stop;
  }
  return out;
}

bool SameName(const std::string &a, const std::string &b) { return XLSX::Folded(a) == XLSX::Folded(b); }

} // namespace

std::string QuotedSheet(const std::string &name) {
  bool plain = !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0])) && name[0] != '.';
  for (char c : name)
    plain &= std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || (c & 0x80);
  // What could be a cell: "AB12", "R1C1".
  bool column = false, row = false, a = false, b = false;
  uint32_t n = 0, m = 0;
  if (plain && ReadCorner(name, column, row, n, m, a, b))
    plain = false;
  if (plain && (name[0] == 'R' || name[0] == 'r' || name[0] == 'C' || name[0] == 'c') &&
      std::all_of(name.begin() + 1, name.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) || c == 'C' || c == 'c'; }))
    plain = false;
  if (plain && (SameName(name, "true") || SameName(name, "false")))
    plain = false;
  if (plain)
    return name;
  std::string out = "'";
  for (char c : name)
    out += c == '\'' ? "''" : std::string(1, c);
  return out + "'";
}

std::string SheetNameFault(const std::string &name) {
  size_t length = 0;
  for (char c : name)
    length += (c & 0xC0) != 0x80;
  if (name.empty() || name.find_first_not_of(' ') == std::string::npos)
    return "A sheet needs a name";
  if (length > 31)
    return "A sheet's name can be 31 letters at most";
  if (name.find_first_of(":\\/?*[]") != std::string::npos)
    return "A sheet's name can't have : \\ / ? * [ or ] in it";
  if (name.front() == '\'' || name.back() == '\'')
    return "A sheet's name can't start or end with '";
  if (SameName(name, "history"))
    return "Excel keeps the name \"History\" for itself";
  return {};
}

// "[Price]" and "[[#This Row],[Price]]" after some columns were renamed, or
// taken out ("" then).
static std::string BracketsAfter(const Move &move, const std::string &in) {
  auto spelled = [](const std::string &name) {
    std::string out;
    for (char c : name)
      out += (c == '[' || c == ']' || c == '#' || c == '\'' ? "'" : "") + std::string(1, c);
    return out;
  };
  auto one = [&](const std::string &written) -> std::optional<std::string> {
    std::string name;
    for (size_t i = 0; i < written.size(); ++i) {
      if (written[i] == '\'' && i + 1 < written.size())
        ++i;
      name += written[i];
    }
    for (const auto &[from, to] : move.Named)
      if (SameName(name, from))
        return to ? std::optional(spelled(*to)) : std::nullopt;
    return written;
  };
  if (in.size() < 3 || in[1] == '#')
    return in;
  if (in[1] != '[' && in.find('[', 1) == std::string::npos) {
    const auto now = one(in.substr(1, in.size() - 2));
    return now ? "[" + *now + "]" : "";
  }
  std::string out = "[";
  for (size_t i = 1; i + 1 < in.size();) {
    if (in[i] != '[') {
      out += in[i++];
      continue;
    }
    size_t end = i + 1;
    while (end < in.size() && in[end] != ']')
      end += in[end] == '\'' ? 2 : 1;
    const std::string name = in.substr(i + 1, std::min(end, in.size()) - i - 1);
    const auto now = name.empty() || name[0] == '#' ? std::optional(name) : one(name);
    if (!now)
      return {};
    out += "[" + *now + "]";
    i = end + 1;
  }
  return out + "]";
}

static std::string HeadingsAfter(const Move &move, const std::string &formula) {
  std::string out;
  for (size_t i = 0; i < formula.size();) {
    size_t end = i + 1;
    if (formula[i] == '"') {
      end = formula.find('"', end);
      end = end == std::string::npos ? formula.size() : end + 1;
    } else if (IsWord(formula[i])) {
      while (end < formula.size() && IsWord(formula[end]))
        ++end;
      const char next = end < formula.size() ? formula[end] : 0;
      if (next != '(' && next != '!' && SameName(formula.substr(i, end - i), move.Name)) {
        size_t stop = end;
        if (next == '[') {
          int depth = 0;
          do {
            if (formula[stop] == '\'' && stop + 1 < formula.size())
              ++stop;
            else
              depth += formula[stop] == '[' ? 1 : formula[stop] == ']' ? -1 : 0;
            ++stop;
          } while (stop < formula.size() && depth > 0);
        }
        const std::string brackets = formula.substr(end, stop - end);
        const std::string now = brackets.empty() || move.Named.empty() ? brackets : BracketsAfter(move, brackets);
        out += move.Named.empty() || (now.empty() && !brackets.empty()) ? "#REF!" : formula.substr(i, end - i) + now;
        i = stop;
        continue;
      }
    }
    out.append(formula, i, end - i);
    i = end;
  }
  return out;
}

std::string FormulaAfter(const Move &move, const std::string &formula, uint32_t on) {
  if (move.What == Kind::CopySheet || move.IsObject())
    return formula;
  if (move.What == Kind::Headings)
    return HeadingsAfter(move, formula);
  const bool own = on == move.Id;
  // (Most name no other sheet, and can't be about this one.)
  if (!own && !(move.What == Kind::Cells && on == move.ToId) && formula.find('!') == std::string::npos)
    return formula;
  const CellRange target = move.What == Kind::Cells ? Target(move) : CellRange{};
  return Each(formula, [&](Found &f) {
    const bool here = f.First.empty() ? own : f.Last.empty() && SameName(f.First, move.Sheet);
    switch (move.What) {
    case Kind::Rename: {
      bool changed = false;
      for (std::string *name : {&f.First, &f.Last})
        if (!name->empty() && SameName(*name, move.Sheet) && *name != move.Name)
          *name = move.Name, changed = true;
      return changed ? Answer::Changed : Answer::Same;
    }
    case Kind::DropSheet: {
      if (f.Last.empty())
        return !f.First.empty() && here ? Answer::Gone : Answer::Same;
      // From one sheet to another: those left between them.
      const bool first = SameName(f.First, move.Sheet), last = SameName(f.Last, move.Sheet);
      if (!first && !last)
        return Answer::Same;
      std::string &end = first ? f.First : f.Last;
      end = first ? move.After : move.Before;
      return (first && last) || end.empty() ? Answer::Gone : Answer::Changed;
    }
    case Kind::Cells: {
      const bool there = f.First.empty() ? on == move.ToId : f.Last.empty() && SameName(f.First, move.ToSheet);
      if (f.Type != Found::Cells)
        return Answer::Same;
      if (here && Holds(move.From, f.Where)) {
        f.Where = {f.Where.Row0 - move.From.Row0 + move.To.Row, f.Where.Column0 - move.From.Column0 + move.To.Column,
                   f.Where.Row1 - move.From.Row0 + move.To.Row, f.Where.Column1 - move.From.Column0 + move.To.Column};
        if (move.Id != move.ToId)
          f.First = move.ToSheet;
        return Answer::Changed;
      }
      return there && Holds(target, f.Where) ? Answer::Gone : Answer::Same;
    }
    default: {
      if (!here || f.Type == Found::Other)
        return Answer::Same;
      const auto after = RangeAfter(move, f.Where);
      if (!after)
        return Answer::Gone;
      if (*after == f.Where)
        return Answer::Same;
      f.Where = *after;
      return Answer::Changed;
    }
    }
  });
}

bool RuleAfter(const Move &move, std::vector<CellRange> &where, const std::vector<std::string *> &formulas, uint32_t on) {
  const bool own = on == move.Id;
  if (own && !where.empty() && (move.IsLines() || move.What == Kind::Cells)) {
    const CellRef base{where[0].Row0, where[0].Column0};
    std::optional<CellRef> now; // The first cell left, where it was
    std::vector<CellRange> after;
    for (const CellRange &w : where) {
      const auto r = RangeAfter(move, w);
      if (!r)
        continue;
      if (!now) {
        now = CellRef{w.Row0, w.Column0};
        if (move.IsDrop()) {
          uint32_t &line = move.IsRows() ? now->Row : now->Column;
          if (line >= move.At && line < move.At + move.Count)
            line = move.At + move.Count;
        }
      }
      after.push_back(*r);
    }
    where = std::move(after);
    if (!now)
      return false;
    if (!(*now == base))
      for (std::string *f : formulas)
        *f = XLSX::Shift(*f, int64_t(now->Row) - base.Row, int64_t(now->Column) - base.Column);
  }
  for (std::string *f : formulas)
    if (!f->empty() && f->front() != '"')
      *f = FormulaAfter(move, *f, on);
  return true;
}

void Through(const std::vector<Move> &log, uint32_t id, const std::function<void(const Move &, uint32_t)> &each) {
  // Each sheet it was a copy of, the last first; and since when.
  std::vector<std::pair<uint32_t, size_t>> line{{id, 0}};
  for (size_t i = log.size(); i-- > 0;)
    if (log[i].What == Kind::CopySheet && log[i].ToId == line.back().first) {
      line.back().second = i;
      line.push_back({log[i].Id, 0});
    }
  for (size_t i = 0; i < log.size(); ++i) {
    while (line.size() > 1 && i >= line[line.size() - 2].second)
      line.pop_back();
    each(log[i], line.back().first);
  }
}

uint32_t SourceOf(const std::vector<Move> &log, uint32_t id) {
  for (size_t i = log.size(); i-- > 0;)
    if (log[i].What == Kind::CopySheet && log[i].ToId == id)
      id = log[i].Id;
  return id;
}

bool HasMoved(const std::vector<Move> &log) {
  return std::any_of(log.begin(), log.end(), [](const Move &m) { return !m.IsObject(); });
}

std::string FormulaNow(const std::vector<Move> &log, uint32_t id, std::string formula, bool follows, size_t since) {
  Through(log, id, [&](const Move &move, uint32_t on) {
    if (move.IsObject() || static_cast<size_t>(&move - log.data()) < since)
      return;
    if (move.What == Kind::CopySheet && on == move.ToId && follows) {
      Move named;
      named.What = Kind::Rename;
      named.Id = move.Id, named.Sheet = move.Sheet, named.Name = move.Name;
      formula = FormulaAfter(named, formula, NoSheet);
    } else {
      formula = FormulaAfter(move, formula, on);
    }
  });
  return formula;
}

std::string Qualified(const std::string &formula, const std::string &sheet) {
  return Each(formula, [&](Found &f) {
    if (!f.First.empty() || f.Type == Found::Other)
      return Answer::Same;
    f.First = sheet;
    return Answer::Changed;
  });
}

std::string TableRenamed(const std::string &formula, const std::string &from, const std::string &to) {
  std::string out;
  for (size_t i = 0; i < formula.size();) {
    const char c = formula[i];
    size_t end = i + 1;
    if (c == '"' || c == '\'') {
      end = formula.find(c, i + 1);
      end = end == std::string::npos ? formula.size() : end + 1;
    } else if (IsWord(c)) {
      while (end < formula.size() && IsWord(formula[end]))
        ++end;
      if (SameName(formula.substr(i, end - i), from) && (end == formula.size() || (formula[end] != '(' && formula[end] != '!'))) {
        out += to;
        i = end;
        continue;
      }
    } else if (c == '[') {
      int depth = 0;
      end = i;
      do {
        depth += formula[end] == '[' ? 1 : formula[end] == ']' ? -1 : 0;
        ++end;
      } while (end < formula.size() && depth > 0);
    }
    out.append(formula, i, end - i);
    i = end;
  }
  return out;
}

bool AnchorAfter(const Move &move, Corner &from, Corner &to, bool sizes) {
  if (!move.IsLines())
    return true;
  const bool rows = move.IsRows();
  uint32_t &a = rows ? from.Row : from.Column, &b = rows ? to.Row : to.Column;
  int64_t &x = rows ? from.Y : from.X, &y = rows ? to.Y : to.X;
  const uint32_t last = rows ? LastRow : LastColumn, end = move.At + move.Count, tall = b - std::min(a, b);
  if (!move.IsDrop()) {
    if (a >= move.At) {
      a = std::min(a + move.Count, last);
      b = std::min(b + move.Count, last);
    } else if (sizes && (b > move.At || (b == move.At && y > 0))) {
      b = std::min(b + move.Count, last);
    }
    return true;
  }
  if (sizes && a >= move.At && (b < end || (b == end && y == 0)))
    return false;
  if (a >= end)
    a -= move.Count;
  else if (a >= move.At)
    a = move.At, x = 0;
  if (!sizes)
    b = std::min(a + tall, last);
  else if (b >= end)
    b -= move.Count;
  else if (b >= move.At)
    b = move.At, y = 0;
  return true;
}

} // namespace XLSXEdit
