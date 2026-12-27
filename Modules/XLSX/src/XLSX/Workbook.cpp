#include "XLSX/Workbook.h"
#include "XLSX/Formula.h"
#include "XLSX/Nodes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace XLSX {

using DocumentCore::OpenError;

// ---------------------------------------------------------------------------
// Finding things

const Row *Sheet::RowAt(uint32_t row) const {
  auto it = std::lower_bound(Rows.begin(), Rows.end(), row, [](const Row &r, uint32_t i) { return r.Index < i; });
  return it != Rows.end() && it->Index == row ? &*it : nullptr;
}

const Cell *Sheet::CellAt(CellRef at) const {
  const Row *row = RowAt(at.Row);
  if (!row)
    return nullptr;
  auto it = std::lower_bound(row->Cells.begin(), row->Cells.end(), at.Column,
                             [](const XLSX::Cell &c, uint32_t i) { return c.Column < i; });
  return it != row->Cells.end() && it->Column == at.Column ? &*it : nullptr;
}

CellRange Sheet::SpreadFrom(CellRef at) const {
  if (const XLSX::Cell *cell = CellAt(at); cell && cell->Formula && Formulas[cell->Formula].Array)
    return Formulas[cell->Formula].Fills;
  return {at.Row, at.Column, at.Row, at.Column};
}

void Sheet::Put(CellRef at, const std::optional<XLSX::Cell> &cell) {
  auto row = std::lower_bound(Rows.begin(), Rows.end(), at.Row, [](const Row &r, uint32_t i) { return r.Index < i; });
  if (row == Rows.end() || row->Index != at.Row) {
    if (!cell)
      return;
    Row made;
    made.Index = at.Row;
    made.Height = DefaultHeight;
    made.Measured = true;
    row = Rows.insert(row, std::move(made));
  }
  auto it = std::lower_bound(row->Cells.begin(), row->Cells.end(), at.Column,
                             [](const XLSX::Cell &c, uint32_t i) { return c.Column < i; });
  const bool there = it != row->Cells.end() && it->Column == at.Column;
  if (!cell) {
    if (there)
      row->Cells.erase(it);
    return;
  }
  if (!there)
    it = row->Cells.insert(it, *cell);
  else
    *it = *cell;
  it->Column = static_cast<uint16_t>(at.Column);
}

void Sheet::IndexMerged() {
  MergedByRow.clear();
  TallestMerge = 0;
  for (uint32_t i = 0; i < Merged.size(); ++i) {
    MergedByRow.push_back(i);
    TallestMerge = std::max(TallestMerge, Merged[i].Row1 - Merged[i].Row0);
  }
  std::stable_sort(MergedByRow.begin(), MergedByRow.end(), [&](uint32_t a, uint32_t b) { return Merged[a].Row0 < Merged[b].Row0; });
}

void Workbook::InternShared() {
  if (m_SharedInterned)
    return;
  m_SharedInterned = true;
  for (uint32_t i = 0; i < SharedTexts; ++i)
    if (Texts[i].Runs.empty())
      m_Interned.try_emplace(Texts[i].Text, i);
}

uint32_t Workbook::TextId(const std::string &text) {
  const auto [it, isNew] = m_Interned.try_emplace(text, 0);
  if (isNew)
    it->second = AddText(text);
  return it->second;
}

uint32_t Workbook::TextId(CellText text) {
  if (text.Runs.empty())
    return TextId(text.Text);
  Texts.push_back(std::move(text));
  return static_cast<uint32_t>(Texts.size() - 1);
}

const CellRange *Sheet::MergedAt(CellRef at) const {
  // Those starting at or above it, and near enough to reach it.
  auto it = std::upper_bound(MergedByRow.begin(), MergedByRow.end(), at.Row,
                             [&](uint32_t row, uint32_t i) { return row < Merged[i].Row0; });
  while (it != MergedByRow.begin()) {
    const CellRange &m = Merged[*--it];
    if (m.Row0 + TallestMerge < at.Row)
      break;
    if (m.Contains(at))
      return &m;
  }
  return nullptr;
}

const Look &Workbook::LookAt(const Sheet &sheet, CellRef at, const Row *row, const Cell *cell) const {
  int32_t look = cell ? cell->Look : row ? row->Look : -1;
  if (look < 0) {
    auto it = std::upper_bound(sheet.Columns.begin(), sheet.Columns.end(), at.Column,
                               [](uint32_t c, const ColumnLook &l) { return c < l.First; });
    if (it != sheet.Columns.begin() && (--it)->Last >= at.Column)
      look = it->Look;
  }
  return Looks[look >= 0 && static_cast<size_t>(look) < Looks.size() ? static_cast<size_t>(look) : 0];
}

uint16_t Workbook::LookIdAt(const Sheet &sheet, CellRef at) const {
  return static_cast<uint16_t>(&LookAt(sheet, at, sheet.RowAt(at.Row), sheet.CellAt(at)) - Looks.data());
}

Shown Workbook::ShownOf(const Sheet &sheet, const Cell &cell, const Look &look) const {
  Shown out;
  if (sheet.ShowFormulas && cell.Formula) {
    out.Text = "=" + FormulaToShow(FormulaOf(sheet, cell));
    return out;
  }
  switch (cell.Kind) {
  case CellKind::Number:
    if (cell.Number == 0 && !sheet.Zeros)
      return out;
    return Formats[look.Format].Number(cell.Number, From1904);
  case CellKind::Text:
    return Formats[look.Format].Text(Texts[cell.Text].Text);
  case CellKind::Error:
    out.Text = Texts[cell.Text].Text;
    break;
  case CellKind::Bool:
    out.Text = cell.Number ? "TRUE" : "FALSE";
    break;
  case CellKind::Empty:
    break;
  }
  return out;
}

std::string Shift(const std::string &formula, int64_t rows, int64_t columns) {
  std::string out;
  auto isWord = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$' || (c & 0x80); };
  for (size_t i = 0; i < formula.size();) {
    const char c = formula[i];
    if (c == '"' || c == '\'') { // Text, or a sheet's name
      size_t end = i + 1;
      while (end < formula.size() && formula[end] != c)
        ++end;
      out.append(formula, i, end - i + 1);
      i = std::min(formula.size(), end + 1);
      continue;
    }
    if (c == '[') { // A table's column, or another workbook
      int depth = 0;
      size_t end = i;
      do {
        depth += formula[end] == '[' ? 1 : formula[end] == ']' ? -1 : 0;
        ++end;
      } while (end < formula.size() && depth > 0);
      out.append(formula, i, end - i);
      i = end;
      continue;
    }
    if (!isWord(c)) {
      out += c;
      ++i;
      continue;
    }
    size_t end = i;
    while (end < formula.size() && isWord(formula[end]))
      ++end;
    const std::string word = formula.substr(i, end - i);
    const char next = end < formula.size() ? formula[end] : 0;
    i = end;
    // $A$1, or whole columns and rows on either side of a colon.
    size_t k = 0;
    const bool fixedColumn = word[0] == '$' && word.size() > 1 && std::isalpha(static_cast<unsigned char>(word[1]));
    k += fixedColumn;
    int64_t column = 0, row = 0;
    const size_t letters = k;
    for (; k < word.size() && std::isalpha(static_cast<unsigned char>(word[k])) && k - letters < 4; ++k)
      column = column * 26 + (std::toupper(static_cast<unsigned char>(word[k])) - 'A' + 1);
    const bool hasColumn = k > letters;
    const bool fixedRow = k < word.size() && word[k] == '$';
    k += fixedRow;
    const size_t digits = k;
    for (; k < word.size() && std::isdigit(static_cast<unsigned char>(word[k])) && k - digits < 8; ++k)
      row = row * 10 + (word[k] - '0');
    const bool hasRow = k > digits;
    const bool range = next == ':' || (!out.empty() && out.back() == ':');
    const bool reference = k == word.size() && next != '(' && next != '!' && column <= 16384 && row <= 1048576 &&
                           ((hasColumn && hasRow && row > 0) || (range && hasColumn != hasRow));
    if (!reference) {
      out += word;
      continue;
    }
    if (hasColumn && !fixedColumn)
      column += columns;
    if (hasRow && !fixedRow)
      row += rows;
    if ((hasColumn && (column < 1 || column > 16384)) || (hasRow && (row < 1 || row > 1048576))) {
      out += "#REF!";
      continue;
    }
    if (hasColumn)
      out += (fixedColumn ? "$" : "") + DocumentCore::ColumnName(static_cast<uint32_t>(column - 1));
    if (hasRow)
      out += (fixedRow ? "$" : "") + std::to_string(row);
  }
  return out;
}

std::string Workbook::FormulaOf(const Sheet &sheet, const Cell &cell) const {
  if (!cell.Formula || cell.Formula >= sheet.Formulas.size())
    return {};
  const Formula &f = sheet.Formulas[cell.Formula];
  if (!f.Text.empty() || f.Shared < 0)
    return f.Text;
  const Formula &first = sheet.Formulas[static_cast<size_t>(f.Shared)];
  return Shift(first.Text, int64_t(f.At.Row) - first.At.Row, int64_t(f.At.Column) - first.At.Column);
}

std::string Workbook::InputOf(const Sheet &sheet, const Cell &cell) const {
  if (cell.Formula)
    return "=" + FormulaToShow(FormulaOf(sheet, cell));
  char text[40];
  switch (cell.Kind) {
  case CellKind::Number: {
    const NumberFormat &format = Formats[Looks[std::min<size_t>(cell.Look, Looks.size() - 1)].Format];
    if (format.IsDate() && cell.Number >= 0) {
      const bool day = cell.Number >= 1, time = cell.Number != std::floor(cell.Number);
      static const NumberFormat both("m/d/yyyy h:mm:ss AM/PM"), date("m/d/yyyy"), clock("h:mm:ss AM/PM");
      return (day && time ? both : day ? date : clock).Number(cell.Number, From1904).Text;
    }
    std::snprintf(text, sizeof text, "%.15g", format.IsPercent() ? cell.Number * 100 : cell.Number);
    return format.IsPercent() ? std::string(text) + "%" : text;
  }
  case CellKind::Text: {
    // One that would be taken for something else when typed has a ' first.
    const std::string &words = Texts[cell.Text].Text;
    if (words.empty() || Formats[Looks[std::min<size_t>(cell.Look, Looks.size() - 1)].Format].Code() == "@")
      return words;
    const bool other = words[0] == '\'' || TypedFormula(words, {*this, static_cast<uint32_t>(&sheet - Sheets.data()), {}, true}) ||
                       ReadTyped(words, From1904).Kind != CellKind::Text;
    return other ? "'" + words : words;
  }
  case CellKind::Error:
    return Texts[cell.Text].Text;
  case CellKind::Bool:
    return cell.Number ? "TRUE" : "FALSE";
  case CellKind::Empty:
    break;
  }
  return {};
}

// ---------------------------------------------------------------------------
// The workbook

bool Workbook::Open(const std::filesystem::path &path, const Measuring &measured, OpenError &error,
                    std::string &message) {
  if (!Package.Open(path, error, message, "Excel", "xl/workbook.xml"))
    return false;
  const DOCX::ParsedPart parsed(Package, Package.MainPart());
  const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
  if (!root || !Named(root, "workbook")) {
    error = OpenError::InvalidFormat;
    message = Package.MainPart().ends_with(".bin") ? "Binary Excel workbooks (.xlsb) can't be opened yet."
                                                   : "This file has no Excel workbook in it.";
    return false;
  }
  FileName = path.filename().string();
  Theme = DOCX::ReadTheme(Package);
  From1904 = Flag(Sub(root, "workbookPr"), "date1904", false);
  Iterates = Flag(Sub(root, "calcPr"), "iterate", false);
  KeepsSheets = Flag(Sub(root, "workbookProtection"), "lockStructure", false);
  ReadStyles();
  ReadTexts();
  ReadRich();
  if (const float digit = measured.Digit(Looks[0].Text); digit >= 1)
    DigitWidth = digit;
  for (const xmlNode *s = Sub(Sub(root, "sheets"), "sheet"); s; s = After(s, "sheet")) {
    Sheet sheet;
    sheet.Name = Text(s, "name").value_or("");
    sheet.Id = NextId++;
    sheet.Hidden = Text(s, "state").value_or("visible") != "visible";
    const auto id = DOCX::Attr(s, DOCX::Ns::R, "id");
    const DOCX::Relationships &rels = Package.RelationshipsOf(Package.MainPart());
    const auto rel = id ? rels.find(*id) : rels.end();
    if (rel != rels.end() && !rel->second.External) {
      sheet.Part = rel->second.Target;
      sheet.Chart = rel->second.Type == "chartsheet";
    }
    Sheets.push_back(std::move(sheet));
  }
  if (Sheets.empty()) {
    error = OpenError::InvalidFormat;
    message = "This workbook has no sheets in it.";
    return false;
  }
  for (Sheet &sheet : Sheets)
    ReadSheet(sheet, measured);
  m_Heights = {};
  ReadNames(Sub(root, "definedNames"));
  Active = static_cast<uint32_t>(std::clamp<long>(
      Whole(Sub(Sub(root, "bookViews"), "workbookView"), "activeTab").value_or(0), 0, long(Sheets.size()) - 1));
  // The first that shows, if that one doesn't.
  for (uint32_t i = 0; i < Sheets.size() && Sheets[Active].Hidden; ++i)
    if (!Sheets[i].Hidden)
      Active = i;
  return true;
}

// "Sheet1!$A$1:$C$9,'My Sheet'!$1:$2": the ranges, whichever sheet's.
static std::vector<CellRange> ReadRanges(const std::string &text) {
  std::vector<CellRange> out;
  size_t start = 0;
  bool quoted = false;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i < text.size() && text[i] == '\'')
      quoted = !quoted;
    if (i < text.size() && (text[i] != ',' || quoted))
      continue;
    std::string one = text.substr(start, i - start);
    start = i + 1;
    if (const size_t mark = one.rfind('!'); mark != std::string::npos)
      one = one.substr(mark + 1);
    std::erase(one, '$');
    const size_t colon = one.find(':');
    if (auto r = DocumentCore::ReadCellName(one)) {
      out.push_back(*r);
    } else if (colon != std::string::npos) {
      // Whole rows or columns.
      const std::string a = one.substr(0, colon), b = one.substr(colon + 1);
      if (!a.empty() && std::isdigit(static_cast<unsigned char>(a[0]))) {
        const long r0 = std::atol(a.c_str()), r1 = std::atol(b.c_str());
        if (r0 > 0 && r1 >= r0 && r1 <= 1048576)
          out.push_back({static_cast<uint32_t>(r0 - 1), 0, static_cast<uint32_t>(r1 - 1), 16383});
      } else {
        const auto c0 = DocumentCore::ReadCellName(a + "1"), c1 = DocumentCore::ReadCellName(b + "1");
        if (c0 && c1 && c0->Column0 <= c1->Column0)
          out.push_back({0, c0->Column0, 1048575, c1->Column0});
      }
    }
  }
  return out;
}

void Workbook::ReadNames(const xmlNode *names) {
  for (const xmlNode *n = Sub(names, "definedName"); n; n = After(n, "definedName")) {
    const std::string name = Text(n, "name").value_or(""), value = DOCX::TextOf(n);
    const auto local = Whole(n, "localSheetId");
    if (!local) {
      Names[name] = value;
      FoldedNames[Folded(name)] = value;
      continue;
    }
    if (*local < 0 || static_cast<size_t>(*local) >= Sheets.size())
      continue;
    PageSetup &page = Sheets[static_cast<size_t>(*local)].Page;
    Sheets[static_cast<size_t>(*local)].Names[Folded(name)] = value;
    if (name == "_xlnm.Print_Area") {
      page.Areas = ReadRanges(value);
    } else if (name == "_xlnm.Print_Titles") {
      for (const CellRange &r : ReadRanges(value)) {
        if (r.Column0 == 0 && r.Column1 == 16383)
          page.TitleRows = {r.Row0, r.Row1};
        else if (r.Row0 == 0 && r.Row1 == 1048575)
          page.TitleColumns = {r.Column0, r.Column1};
      }
    }
  }
}

// _x000D_ and the like: characters XML can't have.
std::string Unmarked(std::string text) {
  for (size_t at = 0; (at = text.find("_x", at)) != std::string::npos; ++at) {
    if (at + 7 > text.size() || text[at + 6] != '_')
      continue;
    char *end = nullptr;
    const std::string hex = text.substr(at + 2, 4);
    const long code = std::strtol(hex.c_str(), &end, 16);
    if (*end || code >= 0x80)
      continue;
    text.replace(at, 7, code == '\r' || !code ? "" : std::string(1, static_cast<char>(code)));
  }
  return text;
}

CellText Workbook::RichText(const xmlNode *node) const {
  CellText out;
  for (const xmlNode *c = node ? node->children : nullptr; c; c = c->next) {
    if (Named(c, "t")) {
      out.Text += DOCX::TextOf(c);
    } else if (Named(c, "r")) {
      const std::string text = DOCX::TextOf(Sub(c, "t"));
      const xmlNode *look = Sub(c, "rPr");
      if (text.empty())
        continue;
      // A run with no look of its own has the cell's: marked by no family.
      Font font;
      if (look)
        font = FontOf(look);
      else
        font.Family.clear();
      out.Runs.push_back({static_cast<uint32_t>(text.size()), font});
      out.Text += text;
    }
  }
  if (out.Runs.size() == 1 && out.Runs[0].Style.Family.empty())
    out.Runs.clear();
  if (out.Runs.empty())
    out.Text = Unmarked(std::move(out.Text));
  return out;
}

void Workbook::ReadTexts() {
  const std::string part = Package.Related(Package.MainPart(), "sharedStrings");
  const DOCX::ParsedPart parsed(Package, part);
  if (!parsed)
    return;
  const xmlNode *root = xmlDocGetRootElement(parsed.Doc());
  for (const xmlNode *si = Sub(root, "si"); si; si = After(si, "si"))
    Texts.push_back(RichText(si));
  SharedTexts = static_cast<uint32_t>(Texts.size());
}

} // namespace XLSX
