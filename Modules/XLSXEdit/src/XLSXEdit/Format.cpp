// How cells look, and changing it.
#include "XLSXEdit/CellEdit.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace XLSXEdit {

using DocumentCore::GridFormat;
using DocumentCore::GridStyle;
using DocumentCore::TextAlign;
using DocumentCore::TextFormat;
using DocumentCore::TextScript;
using XLSX::Across;
using XLSX::Cell;
using XLSX::Look;
using XLSX::LookEdit;
using XLSX::Sheet;

static constexpr uint64_t MostCells = 1000000; // Changed at once
static constexpr uint32_t MostRows = 200000;

GridStyle CellEdit::GetStyle(uint32_t sheet, CellRef cell) {
  GridStyle out;
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart)
    return out;
  const Look &look = m_Book.Looks[m_Book.LookIdAt(m_Book.Sheets[sheet], cell)];
  out.Text.Font = look.Text.Family;
  out.Text.Size = look.Text.Size;
  out.Text.Bold = look.Text.Bold;
  out.Text.Italic = look.Text.Italic;
  out.Text.Strike = look.Text.Strike;
  out.Text.Underline = look.Text.Underline > 0;
  out.Text.Script = look.Text.Script > 0 ? TextScript::Superscript : look.Text.Script < 0 ? TextScript::Subscript : TextScript::Normal;
  if (look.Text.Colour >= 0)
    out.Text.Color = static_cast<uint32_t>(look.Text.Colour);
  if (look.Back.Colour >= 0)
    out.Text.Highlight = static_cast<uint32_t>(look.Back.Colour);
  out.Usual = look.H == Across::General || look.H == Across::Fill;
  out.Text.Align = look.H == Across::Center || look.H == Across::Continuous ? TextAlign::Center
                   : look.H == Across::Right                               ? TextAlign::Right
                   : look.H == Across::Justify                             ? TextAlign::Justify
                                                                           : TextAlign::Left;
  out.Indent = look.Indent;
  out.Wrap = look.Wrap;
  out.Number = m_Book.Formats[look.Format].Code();
  return out;
}

// A number format's code with a digit more after the point, or one fewer:
// in each of its parts that has any.
static std::string WithDecimals(const std::string &code, int by, const std::string &shown) {
  if (code == "General") {
    // From as many as there are now.
    const size_t point = shown.find('.');
    size_t digits = 0;
    while (point != std::string::npos && point + 1 + digits < shown.size() && std::isdigit(static_cast<unsigned char>(shown[point + 1 + digits])))
      ++digits;
    const long now = std::max(0l, static_cast<long>(digits) + by);
    return now ? "0." + std::string(static_cast<size_t>(std::min(now, 30l)), '0') : "0";
  }
  std::string out;
  size_t last = std::string::npos, point = std::string::npos; // Of this part's digits, in out
  auto end = [&] {
    if (last == std::string::npos)
      return;
    if (by > 0) {
      if (point == std::string::npos)
        out.insert(last + 1, ".0");
      else if (last - point < 30)
        out.insert(last + 1, "0");
    } else if (point != std::string::npos) {
      if (last - point <= 1)
        out.erase(point, last - point + 1);
      else
        out.erase(last, 1);
    }
    last = point = std::string::npos;
  };
  bool exponent = false, fraction = false;
  for (size_t i = 0; i < code.size(); ++i) {
    const char c = code[i];
    if (c == '"' || c == '[') {
      const size_t close = std::min(code.find(c == '[' ? ']' : '"', i + 1), code.size() - 1);
      out.append(code, i, close - i + 1);
      i = close;
      continue;
    }
    if ((c == '\\' || c == '_' || c == '*') && i + 1 < code.size()) {
      out.append(code, i, 2);
      ++i;
      continue;
    }
    if (c == ';') {
      end();
      exponent = false;
    }
    fraction |= c == '/';
    exponent |= c == 'E' || c == 'e';
    if (c == '.' && !exponent)
      point = out.size();
    else if ((c == '0' || c == '#' || c == '?') && !exponent)
      last = out.size();
    out += c;
  }
  end();
  // ("# ?/?" has none to have more of; nor has a date.)
  return fraction || XLSX::NumberFormat(code).IsDate() ? code : out;
}

bool CellEdit::FormatCells(uint32_t sheet, const CellRange &range, const GridFormat &format, std::string &error) {
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet has no cells";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  if (s.Protected) {
    error = "This sheet is protected, so how its cells look can't be changed";
    return false;
  }
  const bool columns = range.Row0 == 0 && range.Row1 >= LastRow, rows = !columns && range.Column0 == 0 && range.Column1 >= LastColumn;
  if ((rows && range.Row1 - range.Row0 >= MostRows) ||
      (!rows && !columns && uint64_t(range.Row1 - range.Row0 + 1) * (range.Column1 - range.Column0 + 1) > MostCells)) {
    error = "That's too many cells to change at once: choose whole columns instead";
    return false;
  }

  LookEdit change;
  const TextFormat &t = format.Text;
  if (t.Set & TextFormat::SetBold)
    change.Bold = t.Bold;
  if (t.Set & TextFormat::SetItalic)
    change.Italic = t.Italic;
  if (t.Set & TextFormat::SetStrike)
    change.Strike = t.Strike;
  if (t.Set & TextFormat::SetUnderline)
    change.Underline = static_cast<uint8_t>(t.Underline);
  if (t.Set & TextFormat::SetScript)
    change.Script = static_cast<int8_t>(t.Script == TextScript::Superscript ? 1 : t.Script == TextScript::Subscript ? -1 : 0);
  if ((t.Set & TextFormat::SetFont) && !t.Font.empty())
    change.Family = t.Font;
  if (t.Set & TextFormat::SetSize)
    change.Size = std::clamp(std::round(t.Size * 2) / 2, 1.0f, 409.0f);
  if (t.Set & TextFormat::SetColor)
    change.Colour = t.Color ? static_cast<int32_t>(*t.Color) : -1;
  if (t.Set & TextFormat::SetHighlight)
    change.Back = t.Highlight ? static_cast<int32_t>(*t.Highlight) : -1;
  if (format.AlignUsual)
    change.H = Across::General;
  else if (format.Align)
    change.H = *format.Align == TextAlign::Center    ? Across::Center
               : *format.Align == TextAlign::Right   ? Across::Right
               : *format.Align == TextAlign::Justify ? Across::Justify
                                                     : Across::Left;
  change.Wrap = format.Wrap;
  if (format.Number)
    change.Format = m_Book.FormatIdOf(*format.Number);

  // Each look there is, and what's made of it.
  std::map<std::pair<uint16_t, std::string>, uint16_t> made;
  auto changed = [&](uint16_t look, const Cell *cell) {
    // (Only "General" goes by what's in the cell.)
    std::string shown;
    if (format.Decimals && cell && cell->Kind == XLSX::CellKind::Number && m_Book.Formats[m_Book.Looks[look].Format].Code() == "General")
      shown = m_Book.ShownOf(s, *cell, m_Book.Looks[look]).Text;
    const auto [it, isNew] = made.try_emplace({look, shown}, 0);
    if (!isNew)
      return it->second;
    const uint16_t from = format.Clear ? 0 : look;
    LookEdit is = change;
    const Look now = m_Book.Looks[from];
    if (format.Decimals)
      is.Format = m_Book.FormatIdOf(WithDecimals(m_Book.Formats[now.Format].Code(), format.Decimals, shown));
    if (format.Indent) {
      is.Indent = static_cast<uint8_t>(std::clamp(now.Indent + format.Indent, 0, 15));
      // (Only what's against a side can be away from it.)
      if (*is.Indent > 0 && now.H != Across::Left && now.H != Across::Right)
        is.H = Across::Left;
    }
    if (is.H && *is.H != Across::Left && *is.H != Across::Right && now.Indent && !is.Indent)
      is.Indent = 0;
    // (Justified text is always on as many lines as it takes.)
    if (is.H.value_or(now.H) == Across::Justify)
      is.Wrap = true;
    return it->second = m_Book.LookLike(from, is);
  };

  // What each cell gets, while they're all still as they were.
  std::vector<Entry> entries;
  std::map<uint32_t, uint32_t> texts; // Those with fonts of their own
  auto enter = [&](CellRef at) {
    Entry e;
    e.At = at;
    e.Keeps = true;
    const Cell *cell = s.CellAt(at);
    e.Cell.Look = changed(m_Book.LookIdAt(s, at), cell);
    if (cell && cell->Kind == XLSX::CellKind::Text && (format.Clear || change.HasFont()) && !m_Book.Texts[cell->Text].Runs.empty()) {
      const auto [it, isNew] = texts.try_emplace(cell->Text, cell->Text);
      if (isNew) {
        XLSX::CellText text = m_Book.Texts[cell->Text];
        if (format.Clear)
          text.Runs.clear();
        for (XLSX::TextRun &run : text.Runs)
          if (!run.Style.Family.empty()) // (Else it's the cell's.)
            change.Apply(run.Style);
        m_Book.InternShared();
        it->second = m_Book.TextId(std::move(text));
      }
      e.Text = it->second;
    }
    entries.push_back(std::move(e));
  };
  std::map<uint32_t, ColumnSaid> across;
  std::map<uint32_t, RowSaid> down;
  if (columns) {
    const std::vector<ColumnSaid> was = ColumnsOf(sheet);
    for (uint32_t c = range.Column0; c <= range.Column1; ++c) {
      ColumnSaid said = was[c];
      const uint16_t look = changed(static_cast<uint16_t>(std::max(0, said.Look)), nullptr);
      if (look != 0 || said.Look >= 0)
        said.Look = look;
      across[c] = said;
    }
    for (const XLSX::Row &row : s.Rows) {
      if (row.Look >= 0) // It would say how the others look
        for (uint32_t c = range.Column0; c <= range.Column1; ++c)
          enter({row.Index, c});
      else
        for (const Cell &cell : row.Cells)
          if (cell.Column >= range.Column0 && cell.Column <= range.Column1)
            enter({row.Index, cell.Column});
      if (entries.size() > 4 * MostCells) {
        error = "That's too many cells to change at once";
        return false;
      }
    }
  } else if (rows) {
    const std::vector<ColumnSaid> was = ColumnsOf(sheet);
    for (uint32_t r = range.Row0; r <= range.Row1; ++r) {
      RowSaid said = RowOf(sheet, r);
      // (Its columns' own looks are for cells of their own.)
      if (said.Look < 0)
        for (uint32_t c = 0; c < was.size(); ++c)
          if (was[c].Look > 0 && !s.CellAt({r, c}))
            enter({r, c});
      if (!said.There)
        said.There = said.Measured = true, said.Height = s.DefaultHeight;
      said.Look = changed(static_cast<uint16_t>(std::max(0, said.Look)), nullptr);
      down[r] = said;
      if (const XLSX::Row *row = s.RowAt(r))
        for (const Cell &cell : row->Cells)
          enter({r, cell.Column});
    }
  } else {
    for (uint32_t r = range.Row0; r <= range.Row1; ++r)
      for (uint32_t c = range.Column0; c <= range.Column1; ++c)
        enter({r, c});
  }

  Begin(sheet, range);
  if (!across.empty())
    SetColumns(sheet, across);
  for (const auto &[row, said] : down)
    SetRow(sheet, row, said);
  if (!Enter(sheet, entries, error)) {
    Abort();
    return false;
  }
  Settle();
  if (format.Clear || change.Size || change.Family) {
    std::set<uint32_t> fit;
    for (const auto &[row, said] : down)
      fit.insert(row);
    Refit(sheet, fit);
  }
  End();
  return true;
}

} // namespace XLSXEdit
