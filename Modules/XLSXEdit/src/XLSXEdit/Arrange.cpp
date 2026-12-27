// Cells copied, moved, filled from others and sorted.
#include "XLSXEdit/CellEdit.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace XLSXEdit {

using DocumentCore::GridPaste;
using XLSX::Cell;
using XLSX::CellKind;
using XLSX::Sheet;
using XLSX::Table;

static constexpr uint64_t MostCells = 1000000; // Changed at once

static uint64_t CountOf(const CellRange &r) { return uint64_t(r.Row1 - r.Row0 + 1) * (r.Column1 - r.Column0 + 1); }

// ---------------------------------------------------------------------------
// Copying

bool CellEdit::CopyCells(uint32_t sheet, const CellRange &range, bool cut, std::string &error) {
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet has no cells";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  CellRange from = range;
  // (No further than there's anything.)
  from.Row1 = std::max(from.Row0, std::min(from.Row1, std::max(s.UsedRows, 1u) - 1));
  from.Column1 = std::max(from.Column0, std::min(from.Column1, std::max(s.UsedColumns, 1u) - 1));
  if (CountOf(from) > MostCells) {
    error = "That's too many cells to copy at once";
    return false;
  }
  if (cut && !Check(sheet, from, SpillsOf(sheet), false, error))
    return false;
  auto clip = std::make_unique<Clip>();
  clip->Sheet = s.Id;
  clip->Name = s.Name;
  clip->From = from;
  clip->Cut = cut;
  clip->Version = m_Version;
  clip->Moves = m_Log.size();
  for (uint32_t r = from.Row0; r <= from.Row1; ++r)
    if (cut || !IsFilteredOut(s, r, from.Column0))
      clip->Rows.push_back(r - from.Row0);
  const std::vector<Spill> spills = SpillsOf(sheet);
  for (uint32_t row : clip->Rows)
    for (uint32_t c = from.Column0; c <= from.Column1; ++c) {
      const CellRef at{from.Row0 + row, c};
      clip->Looks.push_back(m_Book.LookIdAt(s, at));
      const Cell *cell = s.CellAt(at);
      if (!cell || (cell->Kind == CellKind::Empty && !cell->Formula))
        continue;
      // An answer spread from a formula that's copied too comes with it.
      if (!cell->Formula && std::any_of(spills.begin(), spills.end(), [&](const Spill &f) { return f.Fills.Contains(at) && from.Contains(f.At); }))
        continue;
      Clip::Item item;
      item.Row = row, item.Column = c - from.Column0;
      item.Cell = *cell;
      item.Formula = m_Book.FormulaOf(s, *cell);
      item.Spills = cell->Formula && s.Formulas[cell->Formula].Array;
      clip->Items.push_back(std::move(item));
    }
  if (clip->Rows.size() == from.Row1 - from.Row0 + 1)
    for (const CellRange &m : s.Merged)
      if (from.Contains({m.Row0, m.Column0}) && from.Contains({m.Row1, m.Column1}))
        clip->Merged.push_back({m.Row0 - from.Row0, m.Column0 - from.Column0, m.Row1 - from.Row0, m.Column1 - from.Column0});
  m_Clip = std::move(clip);
  return true;
}

bool CellEdit::PasteCells(uint32_t sheet, const CellRange &range, GridPaste what, CellRange &pasted, std::string &error) {
  if (!m_Clip || m_Clip->Moves != m_Log.size()) {
    error = m_Clip ? "Rows, columns or sheets have changed since these cells were copied: copy them again" : "Nothing has been copied";
    return false;
  }
  if (sheet >= m_Book.Sheets.size()) {
    error = "There's no such sheet";
    return false;
  }
  const Clip &clip = *m_Clip;
  const bool cut = clip.Cut;
  if (cut && clip.Version != m_Version) {
    error = "The workbook has changed since these cells were cut: cut them again";
    return false;
  }
  if (cut)
    what = GridPaste::All;
  const uint32_t tall = static_cast<uint32_t>(clip.Rows.size()), wide = clip.From.Column1 - clip.From.Column0 + 1;
  if (!tall)
    return true;
  uint32_t down = 1, along = 1;
  const uint32_t rows = range.Row1 - range.Row0 + 1, columns = range.Column1 - range.Column0 + 1;
  if (!cut && rows % tall == 0 && columns % wide == 0)
    down = rows / tall, along = columns / wide;
  else if (!cut && rows % tall == 0 && columns < wide)
    down = rows / tall;
  else if (!cut && columns % wide == 0 && rows < tall)
    along = columns / wide;
  const uint64_t count = uint64_t(tall) * down * wide * along;
  if (count > MostCells) {
    error = "That's too many cells to put in at once";
    return false;
  }
  const CellRange to{range.Row0, range.Column0, range.Row0 + tall * down - 1, range.Column0 + wide * along - 1};
  const std::vector<Spill> spills = SpillsOf(sheet);
  if (!Check(sheet, to, spills, false, error))
    return false;
  const Sheet &s = m_Book.Sheets[sheet];
  uint32_t source = UINT32_MAX;
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i)
    if (m_Book.Sheets[i].Id == clip.Sheet)
      source = i;
  if (cut) {
    if (sheet == source && to == clip.From)
      return true;
    if (source == UINT32_MAX || !Check(source, clip.From, SpillsOf(source), false, error))
      return false;
    if (sheet != source)
      for (const Table &t : m_Book.Sheets[source].Tables)
        if (clip.From.Contains({t.Where.Row0, t.Where.Column0}) && clip.From.Contains({t.Where.Row1, t.Where.Column1})) {
          error = "A table can only be moved within its sheet for now: copy it instead";
          return false;
        }
    if (sheet == source)
      for (const Table &t : s.Tables)
        if (clip.From.Contains({t.Where.Row0, t.Where.Column0}) && clip.From.Contains({t.Where.Row1, t.Where.Column1}))
          for (const Table &o : s.Tables)
            if (&o != &t && o.Where.Meets(to)) {
              error = "The table " + o.Name + " is in the way";
              return false;
            }
  }
  // Merged cells there: only as a whole.
  const bool merges = what == GridPaste::All || what == GridPaste::Formats;
  bool unmerged = false;
  for (const CellRange &m : s.Merged) {
    if (!m.Meets(to))
      continue;
    const bool inside = to.Contains({m.Row0, m.Column0}) && to.Contains({m.Row1, m.Column1});
    if (!inside || !merges) {
      // (One cell into one that's merged is fine.)
      if (count == 1 && CellRef{m.Row0, m.Column0} == CellRef{to.Row0, to.Column0})
        continue;
      error = "Merged cells are in the way, at " + DocumentCore::CellName({m.Row0, m.Column0}) + ":" + DocumentCore::CellName({m.Row1, m.Column1});
      return false;
    }
    unmerged = true;
  }

  // What each cell gets, by where it is in what was copied.
  std::vector<const Clip::Item *> at(size_t(tall) * wide, nullptr);
  std::vector<uint32_t> place(clip.From.Row1 - clip.From.Row0 + 1, 0);
  for (uint32_t i = 0; i < tall; ++i)
    place[clip.Rows[i]] = i;
  for (const Clip::Item &item : clip.Items)
    at[size_t(place[item.Row]) * wide + item.Column] = &item;
  std::vector<Entry> entries, cleared;
  entries.reserve(count);
  for (uint32_t r = to.Row0; r <= to.Row1; ++r)
    for (uint32_t c = to.Column0; c <= to.Column1; ++c) {
      const uint32_t row = (r - to.Row0) % tall, column = (c - to.Column0) % wide;
      const Clip::Item *item = at[size_t(row) * wide + column];
      const uint16_t look = clip.Looks[size_t(row) * wide + column];
      Entry e;
      e.At = {r, c};
      if (item)
        e.Cell = item->Cell;
      e.Cell.Formula = 0;
      e.Cell.Column = static_cast<uint16_t>(c);
      e.Cell.Look = merges ? look : m_Book.LookIdAt(s, {r, c});
      if (what == GridPaste::Formats) {
        e.Keeps = true;
      } else if (item && !item->Formula.empty() && what != GridPaste::Values) {
        const CellRef from{clip.From.Row0 + item->Row, clip.From.Column0 + item->Column};
        e.Formula = cut ? (sheet == source ? item->Formula : Qualified(item->Formula, clip.Name))
                        : XLSX::Shift(item->Formula, int64_t(r) - from.Row, int64_t(c) - from.Column);
        e.Spills = item->Spills;
      }
      entries.push_back(std::move(e));
    }
  if (cut)
    for (const uint32_t row : clip.Rows)
      for (uint32_t c = clip.From.Column0; c <= clip.From.Column1; ++c) {
        const CellRef here{clip.From.Row0 + row, c};
        if (!m_Book.Sheets[source].CellAt(here) || (sheet == source && to.Contains(here)))
          continue;
        Entry e;
        e.At = here;
        e.Cell.Column = static_cast<uint16_t>(c);
        e.Cell.Look = UsualLook(source, here);
        cleared.push_back(std::move(e));
      }

  Begin(sheet, to);
  if (cut)
    m_Step.Back = DocumentCore::GridChange{source, clip.From};
  if (unmerged || (merges && !clip.Merged.empty())) {
    Keep(sheet);
    Was(sheet).Merges = true;
    std::vector<CellRange> &merged = m_Book.Sheets[sheet].Merged;
    std::erase_if(merged, [&](const CellRange &m) { return m.Meets(to); });
    if (cut && !clip.Merged.empty()) {
      Keep(source);
      Was(source).Merges = true;
      Sheet &from = m_Book.Sheets[source];
      std::erase_if(from.Merged, [&](const CellRange &m) { return clip.From.Contains({m.Row0, m.Column0}) && clip.From.Contains({m.Row1, m.Column1}); });
      from.IndexMerged();
    }
    for (uint32_t r = to.Row0; r <= to.Row1; r += tall)
      for (uint32_t c = to.Column0; c <= to.Column1; c += wide)
        for (const CellRange &m : clip.Merged)
          m_Book.Sheets[sheet].Merged.push_back({r + m.Row0, c + m.Column0, r + m.Row1, c + m.Column1});
    m_Book.Sheets[sheet].IndexMerged();
  }
  bool fine = true;
  if (cut) {
    // What named those cells names where they are now. (First, so that
    // what's about to be written over isn't there to be renamed.)
    Move move;
    move.What = Move::Kind::Cells;
    move.Id = clip.Sheet, move.Sheet = m_Book.Sheets[source].Name;
    move.ToId = m_Book.Sheets[sheet].Id, move.ToSheet = m_Book.Sheets[sheet].Name;
    move.From = clip.From;
    move.To = {to.Row0, to.Column0};
    for (Entry &e : entries)
      if (!e.Formula.empty())
        e.Formula = FormulaAfter(move, e.Formula, m_Book.Sheets[sheet].Id);
    // Headings in tables that go along keep their names.
    std::vector<Entry> none;
    fine = Enter(source, cleared, error);
    if (fine) {
      Follow(move);
      fine = Enter(sheet, entries, error);
    }
  } else {
    fine = Enter(sheet, entries, error);
  }
  if (!fine) {
    Abort();
    return false;
  }
  Settle();
  End();
  pasted = to;
  if (cut)
    m_Clip.reset(); // Once
  return true;
}

// ---------------------------------------------------------------------------
// Filling

namespace {

const std::vector<std::vector<std::string>> &Lists() {
  static const std::vector<std::vector<std::string>> lists{
      {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"},
      {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"},
      {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"},
      {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"}};
  return lists;
}

// A text with a number at its end (or its start: "1st" isn't): "Item 3".
bool Numbered(const std::string &text, std::string &stem, int64_t &number, size_t &digits) {
  size_t at = text.size();
  while (at > 0 && std::isdigit(static_cast<unsigned char>(text[at - 1])))
    --at;
  digits = text.size() - at;
  if (!digits || digits > 15 || at == 0)
    return false;
  stem = text.substr(0, at);
  number = std::strtoll(text.c_str() + at, nullptr, 10);
  return true;
}

} // namespace

bool CellEdit::FillCells(uint32_t sheet, const CellRange &from, const CellRange &range, bool series, std::string &error) {
  if (sheet >= m_Book.Sheets.size()) {
    error = "There's no such sheet";
    return false;
  }
  const bool down = from.Column0 == range.Column0 && from.Column1 == range.Column1;
  if ((!down && !(from.Row0 == range.Row0 && from.Row1 == range.Row1)) || !range.Contains({from.Row0, from.Column0}) || !range.Contains({from.Row1, from.Column1})) {
    error = "Cells can only be filled one way at a time";
    return false;
  }
  if (from == range)
    return true;
  if (CountOf(range) > MostCells) {
    error = "That's too many cells to fill at once";
    return false;
  }
  const std::vector<Spill> spills = SpillsOf(sheet);
  // Those before what it's from, and those after.
  CellRange before = range, after = range;
  bool any[2] = {down ? from.Row0 > range.Row0 : from.Column0 > range.Column0, down ? from.Row1 < range.Row1 : from.Column1 < range.Column1};
  if (any[0])
    down ? before.Row1 = from.Row0 - 1 : before.Column1 = from.Column0 - 1;
  if (any[1])
    down ? after.Row0 = from.Row1 + 1 : after.Column0 = from.Column1 + 1;
  if ((any[0] && !Check(sheet, before, spills, false, error)) || (any[1] && !Check(sheet, after, spills, false, error)))
    return false;
  const Sheet &s = m_Book.Sheets[sheet];
  for (const CellRange &m : s.Merged)
    if (m.Meets(range)) {
      error = "Merged cells can't be filled over";
      return false;
    }
  m_Book.InternShared();
  const uint32_t first = down ? from.Row0 : from.Column0, last = down ? from.Row1 : from.Column1, period = last - first + 1;
  const uint32_t start = down ? range.Row0 : range.Column0, stop = down ? range.Row1 : range.Column1;
  std::vector<Entry> entries;
  for (uint32_t line = down ? range.Column0 : range.Row0; line <= (down ? range.Column1 : range.Row1); ++line) {
    auto ref = [&](uint32_t i) { return down ? CellRef{i, line} : CellRef{line, i}; };
    // What the cells it's from are, as a series.
    std::vector<const Cell *> source;
    bool numbers = true, dates = true, formulas = false;
    for (uint32_t i = first; i <= last; ++i) {
      const Cell *cell = s.CellAt(ref(i));
      source.push_back(cell);
      formulas |= cell && cell->Formula;
      numbers &= cell && !cell->Formula && cell->Kind == CellKind::Number;
      dates &= cell && m_Book.Formats[m_Book.Looks[cell->Look].Format].IsDate();
    }
    double base = 0, step = 0; // The number i past the first is base + i * step
    int months = 0;            // Or, for dates, that many months after each other
    XLSX::Day day;
    if (series && numbers && (period > 1 || dates)) {
      if (period == 1) {
        base = source[0]->Number, step = base < 1 ? 1.0 / 24 : 1; // (A time: hours)
      } else {
        // The straight line nearest them.
        double x = 0, y = 0, xx = 0, xy = 0;
        for (uint32_t i = 0; i < period; ++i) {
          x += i, y += source[i]->Number;
          xx += double(i) * i, xy += i * source[i]->Number;
        }
        step = (period * xy - x * y) / (period * xx - x * x);
        base = (y - step * x) / period;
        bool even = true;
        for (uint32_t i = 1; i < period; ++i)
          even &= std::fabs(source[i]->Number - source[i - 1]->Number - (source[1]->Number - source[0]->Number)) <= 1e-9 * std::max(1.0, std::fabs(source[i]->Number));
        if (even)
          base = source[0]->Number, step = source[1]->Number - source[0]->Number;
        if (dates) {
          day = XLSX::DayOf(std::floor(source[0]->Number), m_Book.From1904);
          int each = 0;
          bool monthly = true;
          for (uint32_t i = 1; i < period; ++i) {
            const XLSX::Day d = XLSX::DayOf(std::floor(source[i]->Number), m_Book.From1904);
            const XLSX::Day p = XLSX::DayOf(std::floor(source[i - 1]->Number), m_Book.From1904);
            const int apart = (d.Year - p.Year) * 12 + d.Month - p.Month;
            monthly &= d.Day == day.Day && source[i]->Number == std::floor(source[i]->Number) && (i == 1 || apart == each);
            each = apart;
          }
          if (monthly)
            months = each;
        }
      }
    }
    const bool counts = series && numbers && (period > 1 || dates);
    // Texts one after another: names of days and months, "Item 1".
    const std::vector<std::string> *list = nullptr;
    int64_t listAt = 0, listStep = 1, number = 0, numberStep = 1;
    std::string stem;
    size_t digits = 0;
    bool numbered = series && !formulas && !numbers;
    if (numbered) {
      for (uint32_t i = 0; i < period && numbered; ++i) {
        const Cell *cell = source[i];
        std::string text = cell && cell->Kind == CellKind::Text ? m_Book.Texts[cell->Text].Text : "", its;
        if (text.empty()) {
          numbered = false;
          break;
        }
        if (i == 0)
          for (const auto &one : Lists())
            for (size_t k = 0; k < one.size(); ++k)
              if (!list && XLSX::Folded(one[k]) == XLSX::Folded(text))
                list = &one, listAt = static_cast<int64_t>(k);
        if (list) {
          const auto k = std::find_if(list->begin(), list->end(), [&](const std::string &n) { return XLSX::Folded(n) == XLSX::Folded(text); });
          const int64_t size = static_cast<int64_t>(list->size());
          if (k == list->end()) {
            numbered = false;
          } else if (i > 0) {
            const int64_t now = k - list->begin();
            if (i == 1)
              listStep = ((now - listAt) % size + size) % size;
            numbered = ((listAt + listStep * i) % size) == now;
          }
          continue;
        }
        int64_t n = 0;
        size_t d = 0;
        if (!Numbered(text, its, n, d)) {
          numbered = false;
        } else if (i == 0) {
          stem = its, number = n, digits = d;
        } else {
          if (i == 1)
            numberStep = n - number;
          numbered = its == stem && n == number + numberStep * i;
        }
      }
    }
    for (uint32_t i = start; i <= stop; ++i) {
      if (i >= first && i <= last)
        continue;
      const CellRef here = ref(i);
      if (IsFilteredOut(s, here.Row, here.Column))
        continue;
      const int64_t past = int64_t(i) - first; // Before the first, less than 0
      const uint32_t which = static_cast<uint32_t>(((past % period) + period) % period);
      const Cell *like = source[which];
      Entry e;
      e.At = here;
      if (like)
        e.Cell = *like;
      e.Cell.Formula = 0;
      e.Cell.Column = static_cast<uint16_t>(here.Column);
      e.Cell.Look = m_Book.LookIdAt(s, ref(first + which));
      if (like && like->Formula) {
        const CellRef at = ref(first + which);
        if (const XLSX::Formula &f = s.Formulas[like->Formula]; f.Array && !IsOne(f.Fills)) {
          error = "A formula with answers in more than one cell can't be filled from";
          return false;
        } else {
          e.Spills = f.Array;
        }
        e.Formula = XLSX::Shift(m_Book.FormulaOf(s, *like), int64_t(here.Row) - at.Row, int64_t(here.Column) - at.Column);
      } else if (counts) {
        if (months) {
          const int64_t month = int64_t(day.Year) * 12 + day.Month - 1 + past * months;
          const int64_t year = month / 12, of = month % 12 + 1;
          // (The 31st of a shorter month is its last day.)
          const double next = XLSX::SerialOf(of == 12 ? year + 1 : year, of == 12 ? 1 : of + 1, 1, m_Book.From1904);
          e.Cell.Number = std::min(XLSX::SerialOf(year, of, day.Day, m_Book.From1904), next - 1);
        } else {
          e.Cell.Number = std::strtod(XLSX::NumberText(base + double(past) * step).c_str(), nullptr); // To 15 digits
        }
        e.Cell.Kind = CellKind::Number;
      } else if (numbered && list) {
        const int64_t size = static_cast<int64_t>(list->size());
        const int64_t k = (((listAt + listStep * past) % size) + size) % size;
        std::string name = (*list)[static_cast<size_t>(k)];
        const std::string &spelled = m_Book.Texts[source[0]->Text].Text; // As that one: MON, mon
        if (std::none_of(spelled.begin(), spelled.end(), [](char c) { return std::islower(static_cast<unsigned char>(c)); }))
          std::transform(name.begin(), name.end(), name.begin(), ::toupper);
        else if (std::islower(static_cast<unsigned char>(spelled[0])))
          name[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
        e.Cell.Text = m_Book.TextId(name);
      } else if (numbered) {
        std::string n = std::to_string(std::llabs(number + numberStep * past));
        while (n.size() < digits)
          n = "0" + n;
        e.Cell.Text = m_Book.TextId(stem + n);
      }
      entries.push_back(std::move(e));
    }
  }
  return Apply(sheet, entries, range, false, error);
}

// ---------------------------------------------------------------------------
// Sorting

static bool IsFilled(const Sheet &s, CellRef at) {
  const Cell *cell = s.CellAt(at);
  return cell && (cell->Kind != CellKind::Empty || cell->Formula);
}

CellRange CellEdit::GetSortRange(uint32_t sheet, const CellRange &chosen, bool &headings) {
  headings = false;
  if (sheet >= m_Book.Sheets.size())
    return chosen;
  const Sheet &s = m_Book.Sheets[sheet];
  CellRange r = chosen;
  for (const Table &t : s.Tables)
    if (t.Where.Contains({chosen.Row0, chosen.Column0}) && (IsOne(chosen) || chosen == t.Where)) {
      headings = t.Header;
      r = t.Where;
      r.Row1 -= t.Totals && r.Row1 > r.Row0;
      return r;
    }
  r.Row1 = std::min(r.Row1, std::max(s.UsedRows, r.Row0 + 1) - 1);
  r.Column1 = std::min(r.Column1, std::max(s.UsedColumns, r.Column0 + 1) - 1);
  if (IsOne(chosen)) {
    // As far as cells with something in them go on, each way.
    for (bool grew = true; grew;) {
      grew = false;
      auto any = [&](uint32_t r0, uint32_t c0, uint32_t r1, uint32_t c1) {
        for (uint32_t row = r0; row <= r1; ++row)
          for (uint32_t c = c0; c <= c1; ++c)
            if (IsFilled(s, {row, c}))
              return true;
        return false;
      };
      const uint32_t left = r.Column0 ? r.Column0 - 1 : 0, right = std::min(r.Column1 + 1, LastColumn);
      while (r.Row0 > 0 && any(r.Row0 - 1, left, r.Row0 - 1, right))
        --r.Row0, grew = true;
      while (r.Row1 + 1 < s.UsedRows && any(r.Row1 + 1, left, r.Row1 + 1, right))
        ++r.Row1, grew = true;
      const uint32_t up = r.Row0 ? r.Row0 - 1 : 0, below = std::min(r.Row1 + 1, LastRow);
      while (r.Column0 > 0 && any(up, r.Column0 - 1, below, r.Column0 - 1))
        --r.Column0, grew = true;
      while (r.Column1 + 1 < s.UsedColumns && any(up, r.Column1 + 1, below, r.Column1 + 1))
        ++r.Column1, grew = true;
    }
  }
  // Headings: texts all along the first row, that aren't all along the next
  // too, or look otherwise.
  if (r.Row1 > r.Row0) {
    bool texts = true, other = false;
    for (uint32_t c = r.Column0; c <= r.Column1; ++c) {
      const Cell *top = s.CellAt({r.Row0, c}), *next = s.CellAt({r.Row0 + 1, c});
      if (!top || top->Kind == CellKind::Empty)
        continue;
      texts &= top->Kind == CellKind::Text;
      if (!next || next->Kind == CellKind::Empty)
        continue;
      other |= next->Kind != CellKind::Text;
      const XLSX::Look &a = m_Book.Looks[top->Look], &b = m_Book.Looks[next->Look];
      other |= a.Text.Bold != b.Text.Bold || a.Back.Colour != b.Back.Colour;
    }
    headings = texts && other;
  }
  return r;
}

bool CellEdit::SortCells(uint32_t sheet, const CellRange &range, const std::vector<DocumentCore::GridSortKey> &keys, std::string &error) {
  if (sheet >= m_Book.Sheets.size()) {
    error = "There's no such sheet";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  if (keys.empty() || range.Row1 <= range.Row0)
    return true;
  if (CountOf(range) > 5 * MostCells) {
    error = "That's too many cells to sort at once";
    return false;
  }
  if (!Check(sheet, range, SpillsOf(sheet), false, error))
    return false;
  for (const CellRange &m : s.Merged)
    if (m.Meets(range)) {
      error = "Merged cells are in the way, at " + DocumentCore::CellName({m.Row0, m.Column0}) + ": cells that are sorted have to be the same size";
      return false;
    }
  for (const Spill &f : SpillsOf(sheet))
    if (!IsOne(f.Fills) && f.Fills.Meets(range)) {
      error = "The formula in " + DocumentCore::CellName(f.At) + " has its answer in more than one of these cells, so they can't be sorted";
      return false;
    }
  for (const Table &t : s.Tables)
    if (t.Header && range.Contains({t.Where.Row0, std::max(t.Where.Column0, range.Column0)}) && t.Where.Meets(range)) {
      error = "A table's headings can't be sorted with its rows";
      return false;
    }
  std::vector<uint32_t> rows; // Those a filter hides stay where they are
  for (uint32_t r = range.Row0; r <= range.Row1; ++r)
    if (!IsFilteredOut(s, r, range.Column0))
      rows.push_back(r);
  // Numbers, texts, truths, errors; and nothing, always last.
  struct Key {
    int Rank = 4;
    double Number = 0;
    std::string Text;
  };
  std::vector<std::vector<Key>> values(keys.size());
  for (size_t k = 0; k < keys.size(); ++k)
    for (uint32_t r : rows) {
      Key key;
      if (const Cell *cell = s.CellAt({r, keys[k].Column}); cell && cell->Kind != CellKind::Empty) {
        key.Rank = cell->Kind == CellKind::Number ? 0 : cell->Kind == CellKind::Text ? 1 : cell->Kind == CellKind::Bool ? 2 : 3;
        key.Number = cell->Number;
        if (cell->Kind == CellKind::Text) {
          gchar *folded = g_utf8_casefold(m_Book.Texts[cell->Text].Text.c_str(), -1);
          gchar *order = g_utf8_collate_key(folded, -1);
          key.Text = order;
          g_free(order);
          g_free(folded);
        }
      }
      values[k].push_back(std::move(key));
    }
  std::vector<uint32_t> order(rows.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
    for (size_t k = 0; k < keys.size(); ++k) {
      const Key &x = values[k][a], &y = values[k][b];
      if (x.Rank == 4 || y.Rank == 4) {
        if (x.Rank != y.Rank)
          return x.Rank < y.Rank;
        continue;
      }
      int less = x.Rank != y.Rank ? (x.Rank < y.Rank ? -1 : 1) : x.Rank == 1 ? x.Text.compare(y.Text) : x.Rank == 3 ? 0 : x.Number < y.Number ? -1 : x.Number > y.Number;
      if (less)
        return keys[k].Descending ? less > 0 : less < 0;
    }
    return false;
  });
  std::vector<Entry> entries;
  for (size_t i = 0; i < order.size(); ++i) {
    const uint32_t from = rows[order[i]], to = rows[i];
    if (from == to)
      continue;
    for (uint32_t c = range.Column0; c <= range.Column1; ++c) {
      const Cell *cell = s.CellAt({from, c}), *there = s.CellAt({to, c});
      if (!cell && !there)
        continue;
      Entry e;
      e.At = {to, c};
      if (cell)
        e.Cell = *cell;
      e.Cell.Formula = 0;
      e.Cell.Column = static_cast<uint16_t>(c);
      e.Cell.Look = m_Book.LookIdAt(s, {from, c});
      if (cell && cell->Formula) {
        e.Formula = XLSX::Shift(m_Book.FormulaOf(s, *cell), int64_t(to) - from, 0);
        e.Spills = s.Formulas[cell->Formula].Array;
      }
      entries.push_back(std::move(e));
    }
  }
  return Apply(sheet, entries, range, false, error);
}

} // namespace XLSXEdit
