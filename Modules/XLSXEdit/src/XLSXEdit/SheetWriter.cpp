#include "XLSXEdit/SheetWriter.h"

#include "XLSX/Formula.h"
#include "XLSX/SheetScan.h"

#include <charconv>
#include <cmath>
#include <cstdlib>

namespace XLSXEdit {

using DocumentCore::CellName;
using DocumentCore::CellRange;
using DocumentCore::CellRef;
using XLSX::Cell;
using XLSX::CellKind;
using XLSX::Scanner;
using XLSX::Tag;

std::string Escaped(std::string_view s, bool marks) {
  std::string out;
  out.reserve(s.size());
  auto isHex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '&')
      out += "&amp;";
    else if (c == '<')
      out += "&lt;";
    else if (c == '>')
      out += "&gt;";
    else if (c == '"')
      out += "&quot;";
    else if (static_cast<unsigned char>(c) < 0x20 && c != '\n' && c != '\t') {
      char code[8];
      std::snprintf(code, sizeof code, "_x%04X_", static_cast<unsigned>(static_cast<unsigned char>(c)));
      out += code;
    } else if (marks && c == '_' && i + 6 < s.size() && s[i + 1] == 'x' && s[i + 6] == '_' && isHex(s[i + 2]) && isHex(s[i + 3]) &&
               isHex(s[i + 4]) && isHex(s[i + 5])) {
      out += "_x005F_"; // One that only looks like such a character
    } else {
      out += c;
    }
  }
  return out;
}

static std::string NumberText(double v) {
  char text[40];
  const auto end = std::to_chars(text, text + sizeof text, v).ptr;
  std::string out(text, end);
  for (char &c : out)
    if (c == 'e')
      c = 'E';
  return out;
}

std::string RangeName(const CellRange &r) {
  const std::string first = CellName({r.Row0, r.Column0}), last = CellName({r.Row1, r.Column1});
  return first == last ? first : first + ":" + last;
}

// A tag's attributes but for some, as they're written, with a space first.
static std::string Without(std::string_view attributes, std::initializer_list<std::string_view> names) {
  std::string out;
  size_t i = 0;
  while (i < attributes.size()) {
    const size_t start = attributes.find_first_not_of(" \n\r\t", i);
    if (start == std::string_view::npos)
      break;
    const size_t equals = attributes.find('=', start);
    const size_t open = equals == std::string_view::npos ? equals : attributes.find_first_of("\"'", equals);
    const size_t close = open == std::string_view::npos ? open : attributes.find(attributes[open], open + 1);
    if (close == std::string_view::npos)
      break;
    std::string_view name = attributes.substr(start, equals - start);
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())))
      name.remove_suffix(1);
    if (std::find(names.begin(), names.end(), name) == names.end())
      out += " " + std::string(attributes.substr(start, close - start + 1));
    i = close + 1;
  }
  return out;
}

namespace {

class Writer {
public:
  Writer(std::string_view xml, const SheetChanges &changes, const CellNaming &naming)
      : m_Xml(xml), m_Changes(changes), m_Naming(naming), m_Scan(xml) {}

  std::string Write() {
    m_Out.reserve(m_Xml.size() + 4096);
    Tag tag;
    bool columnsDone = m_Changes.Columns.empty();
    while (m_Scan.Next(tag)) {
      if (tag.Closes)
        continue;
      if (tag.Name == "dimension") {
        Dimension(tag);
      } else if (tag.Name == "cols" && !columnsDone && !tag.Empty) {
        Columns();
        columnsDone = true;
      } else if (tag.Name == "sheetData") {
        SetPrefix();
        CopyTo(m_Scan.Start);
        if (!columnsDone) {
          if (std::any_of(m_Changes.Columns.begin(), m_Changes.Columns.end(), [](const auto &c) { return !c.second.Usual; })) {
            m_Out += "<" + m_Prefix + "cols>";
            for (const auto &[column, said] : m_Changes.Columns)
              if (!said.Usual)
                AddColumn(column, column, Said(said));
            EndColumns();
            m_Out += "</" + m_Prefix + "cols>";
          }
        }
        columnsDone = true;
        if (tag.Empty) {
          m_Out += "<" + m_Prefix + "sheetData>";
          m_Row = m_Changes.Cells.begin();
          NewRows(UINT32_MAX);
          m_Out += "</" + m_Prefix + "sheetData>";
          m_Copied = m_Scan.At();
        } else {
          CopyTo(m_Scan.At());
          Rows();
        }
        break; // Nothing after them is of the cells
      }
    }
    CopyTo(m_Xml.size());
    return std::move(m_Out);
  }

private:
  void CopyTo(size_t at) {
    if (at > m_Copied)
      m_Out.append(m_Xml.substr(m_Copied, at - m_Copied));
    m_Copied = std::max(m_Copied, at);
  }
  // Elements' prefix ("x:"), as the last tag's.
  void SetPrefix() {
    const std::string_view from = m_Xml.substr(m_Scan.Start + 1, 64);
    const size_t end = from.find_first_of(" />\n\r\t"), colon = from.find(':');
    m_Prefix = colon < end ? std::string(from.substr(0, colon + 1)) : "";
  }

  void Dimension(const Tag &tag) {
    auto range = DocumentCore::ReadCellName(std::string(tag.Get("ref")));
    bool any = range.has_value();
    CellRange r = range.value_or(CellRange{});
    for (const auto &[row, cells] : m_Changes.Cells)
      for (const auto &[column, change] : cells) {
        if (!change.Now || change.Now->Kind == CellKind::Empty)
          continue;
        r = any ? CellRange{std::min(r.Row0, row), std::min(r.Column0, column), std::max(r.Row1, row), std::max(r.Column1, column)}
                : CellRange{row, column, row, column};
        any = true;
      }
    if (!any)
      return;
    SetPrefix();
    CopyTo(m_Scan.Start);
    m_Out += "<" + m_Prefix + "dimension" + Without(tag.Attributes, {"ref"}) + " ref=\"" + RangeName(r) + "\"" + (tag.Empty ? "/>" : ">");
    m_Copied = m_Scan.At();
  }

  // <col>s in order, those alike beside each other as one.
  void AddColumn(uint32_t first, uint32_t last, const std::string &said) {
    if (first > last)
      return;
    if (!m_ColumnSaid.empty() && m_ColumnSaid == said && m_ColumnLast + 1 == first) {
      m_ColumnLast = last;
      return;
    }
    EndColumns();
    m_ColumnFirst = first, m_ColumnLast = last, m_ColumnSaid = said;
  }
  void EndColumns() {
    if (!m_ColumnSaid.empty())
      m_Out += "<" + m_Prefix + "col min=\"" + std::to_string(m_ColumnFirst + 1) + "\" max=\"" + std::to_string(m_ColumnLast + 1) + "\"" + m_ColumnSaid + "/>";
    m_ColumnSaid.clear();
  }
  static std::string Said(const SheetChanges::Column &c) {
    return " width=\"" + NumberText(c.Width) + "\"" + (c.Look >= 0 ? " style=\"" + std::to_string(c.Look) + "\"" : "") +
           (c.Hidden ? " hidden=\"1\"" : "") + (c.Fixed ? "" : " bestFit=\"1\"") + " customWidth=\"1\"";
  }

  // <cols>, those that are otherwise now taken out of what they were in.
  void Columns() {
    SetPrefix();
    CopyTo(m_Scan.At());
    auto left = m_Changes.Columns.begin();
    const auto end = m_Changes.Columns.end();
    Tag tag;
    while (m_Scan.Next(tag) && !(tag.Closes && tag.Name == "cols")) {
      if (tag.Name != "col" || tag.Closes)
        continue;
      const uint32_t first = static_cast<uint32_t>(std::max(1l, std::atol(std::string(tag.Get("min")).c_str()))) - 1;
      const uint32_t last = static_cast<uint32_t>(std::max(1l, std::atol(std::string(tag.Get("max")).c_str()))) - 1;
      for (; left != end && left->first < first; ++left)
        if (!left->second.Usual)
          AddColumn(left->first, left->first, Said(left->second));
      const std::string rest = Without(tag.Attributes, {"min", "max"});
      const std::string plain = Without(tag.Attributes, {"min", "max", "width", "customWidth", "bestFit", "style", "hidden"});
      uint32_t from = first;
      for (; left != end && left->first <= last; ++left) {
        if (left->first > from)
          AddColumn(from, left->first - 1, rest);
        AddColumn(left->first, left->first, plain + Said(left->second));
        from = left->first + 1;
      }
      AddColumn(from, last, rest);
    }
    for (; left != end; ++left)
      if (!left->second.Usual)
        AddColumn(left->first, left->first, Said(left->second));
    EndColumns();
    m_Copied = m_Scan.Start;
  }

  void NewCell(uint32_t row, uint32_t column, const SheetChanges::Change &change, std::string_view formula = {}) {
    if (!change.Now)
      return;
    const Cell &cell = *change.Now;
    const XLSX::Sheet &sheet = m_Naming.Sheet;
    m_Out += "<" + m_Prefix + "c r=\"" + CellName({row, column}) + "\"";
    if (cell.Look)
      m_Out += " s=\"" + std::to_string(cell.Look) + "\"";
    const XLSX::Formula *f = cell.Formula ? &sheet.Formulas[cell.Formula] : nullptr;
    std::string value;
    const char *type = nullptr;
    switch (cell.Kind) {
    case CellKind::Number: value = NumberText(cell.Number); break;
    case CellKind::Bool: type = "b", value = cell.Number != 0 ? "1" : "0"; break;
    case CellKind::Error: type = "e", value = Escaped(m_Naming.Book.Texts[cell.Text].Text); break;
    case CellKind::Text:
      if (f) {
        type = "str", value = Escaped(m_Naming.Book.Texts[cell.Text].Text);
      } else {
        value = m_Naming.Shared(cell.Text);
        type = value.empty() ? "inlineStr" : "s";
      }
      break;
    case CellKind::Empty: break;
    }
    if (type)
      m_Out += std::string(" t=\"") + type + "\"";
    if (f && f->Array && f->Spills && m_Naming.Dynamic > 0)
      m_Out += " cm=\"" + std::to_string(m_Naming.Dynamic) + "\"";
    if (!f && cell.Kind == CellKind::Empty) {
      m_Out += "/>";
      return;
    }
    m_Out += ">";
    if (f && !formula.empty())
      m_Out += formula;
    else if (f)
      m_Out += "<" + m_Prefix + "f" + (f->Array ? " t=\"array\" ref=\"" + RangeName(f->Fills) + "\"" : "") + ">" +
               Escaped(m_Naming.Book.FormulaOf(sheet, cell), false) + "</" + m_Prefix + "f>";
    if (type && std::string_view(type) == "inlineStr")
      m_Out += "<" + m_Prefix + "is><" + m_Prefix + "t xml:space=\"preserve\">" + Escaped(m_Naming.Book.Texts[cell.Text].Text) +
               "</" + m_Prefix + "t></" + m_Prefix + "is>";
    else if (cell.Kind != CellKind::Empty)
      m_Out += "<" + m_Prefix + "v" + (type && std::string_view(type) == "str" && value.find_first_of(" \n\t") != std::string::npos ? " xml:space=\"preserve\"" : "") +
               ">" + value + "</" + m_Prefix + "v>";
    m_Out += "</" + m_Prefix + "c>";
  }

  static std::string Said(const SheetChanges::Row &row) {
    return (row.Look >= 0 ? " s=\"" + std::to_string(row.Look) + "\" customFormat=\"1\"" : "") +
           (row.Height >= 0 ? " ht=\"" + NumberText(std::round(row.Height * 100) / 100.0) + "\"" : "") + (row.Hidden ? " hidden=\"1\"" : "") +
           (row.Fixed ? " customHeight=\"1\"" : "");
  }

  // Rows there are none of yet, before one.
  void NewRows(uint32_t before) {
    for (; m_Row != m_Changes.Cells.end() && m_Row->first < before; ++m_Row) {
      const auto said = m_Changes.Rows.find(m_Row->first);
      if (said == m_Changes.Rows.end() && std::none_of(m_Row->second.begin(), m_Row->second.end(), [](const auto &c) { return c.second.Now != nullptr; }))
        continue;
      m_Out += "<" + m_Prefix + "row r=\"" + std::to_string(m_Row->first + 1) + "\"";
      if (said != m_Changes.Rows.end())
        m_Out += Said(said->second);
      m_Out += ">";
      for (const auto &[column, change] : m_Row->second)
        NewCell(m_Row->first, column, change);
      m_Out += "</" + m_Prefix + "row>";
    }
  }

  void Rows() {
    m_Row = m_Changes.Cells.begin();
    Tag tag;
    uint32_t next = 0;
    while (m_Scan.Next(tag)) {
      if (tag.Closes) {
        if (tag.Name == "sheetData")
          break;
        continue;
      }
      if (tag.Name != "row")
        continue;
      const std::string_view r = tag.Get("r");
      const long number = r.empty() ? long(next) + 1 : std::atol(std::string(r.substr(0, 20)).c_str());
      if (number < 1) {
        continue;
      }
      const uint32_t row = static_cast<uint32_t>(number - 1);
      next = row + 1;
      CopyTo(m_Scan.Start);
      NewRows(row);
      const auto said = m_Changes.Rows.find(row);
      const bool changed = m_Row != m_Changes.Cells.end() && m_Row->first == row;
      if (!changed && !r.empty())
        continue;
      m_Out += "<" + m_Prefix + "row r=\"" + std::to_string(row + 1) + "\"" +
               (said == m_Changes.Rows.end() ? Without(tag.Attributes, {"r", "spans"})
                                             : Without(tag.Attributes, {"r", "spans", "ht", "customHeight", "hidden", "s", "customFormat"}) + Said(said->second));
      static const std::map<uint32_t, SheetChanges::Change> none;
      const auto &cells = changed ? m_Row->second : none;
      if (changed)
        ++m_Row;
      if (tag.Empty) {
        m_Out += ">";
        for (const auto &[column, change] : cells)
          NewCell(row, column, change);
        m_Out += "</" + m_Prefix + "row>";
        m_Copied = m_Scan.At();
        continue;
      }
      m_Out += ">";
      m_Copied = m_Scan.At();
      Cells(row, cells);
    }
    CopyTo(m_Scan.Start);
    NewRows(UINT32_MAX);
  }

  void Cells(uint32_t row, const std::map<uint32_t, SheetChanges::Change> &cells) {
    auto change = cells.begin();
    Tag tag;
    uint32_t next = 0;
    while (m_Scan.Next(tag)) {
      if (tag.Closes) {
        if (tag.Name == "row")
          break;
        continue;
      }
      if (tag.Name != "c")
        continue;
      const size_t start = m_Scan.Start;
      const std::string_view r = tag.Get("r");
      if (!r.empty())
        if (const auto at = DocumentCore::ReadCellName(std::string(r)))
          next = at->Column0;
      const uint32_t column = next++;
      CopyTo(start);
      for (; change != cells.end() && change->first < column; ++change)
        NewCell(row, change->first, change->second);
      const std::string_view attributes = tag.Attributes;
      const size_t inside = m_Scan.At();
      // Its formula as it's written, and its end.
      std::string_view formula, formulaTag;
      if (!tag.Empty) {
        Tag in;
        while (m_Scan.Next(in) && !(in.Closes && in.Name == "c")) {
          if (in.Name != "f" || in.Closes || !formula.empty())
            continue;
          const size_t from = m_Scan.Start;
          formulaTag = in.Attributes;
          Tag end;
          const bool whole = in.Empty || (m_Scan.Next(end) && end.Closes);
          if (whole)
            formula = m_Xml.substr(from, m_Scan.At() - from);
        }
      }
      if (change == cells.end() || change->first != column) {
        if (r.empty()) {
          m_Out += "<" + m_Prefix + "c r=\"" + CellName({row, column}) + "\"" + std::string(attributes) + (tag.Empty ? "/>" : ">");
          m_Copied = inside;
        }
        CopyTo(m_Scan.At());
        continue;
      }
      std::string kept;
      if (change->second.KeepsFormula)
        kept = formula;
      if (change->second.Refilled && !kept.empty()) {
        // Only the cells it's over are others.
        const size_t open = kept.find('>');
        const std::string head = Without(formulaTag, {"ref"});
        const auto &f = m_Naming.Sheet.Formulas[change->second.Now->Formula];
        kept = "<" + m_Prefix + "f" + head + " ref=\"" + RangeName(f.Fills) + "\"" + kept.substr(kept[open - 1] == '/' ? open - 1 : open);
      }
      NewCell(row, column, change->second, kept);
      ++change;
      m_Copied = m_Scan.At();
    }
    CopyTo(m_Scan.Start);
    for (; change != cells.end(); ++change)
      NewCell(row, change->first, change->second);
  }

  std::string_view m_Xml;
  const SheetChanges &m_Changes;
  const CellNaming &m_Naming;
  Scanner m_Scan;
  std::string m_Prefix, m_Out, m_ColumnSaid;
  uint32_t m_ColumnFirst = 0, m_ColumnLast = 0;
  size_t m_Copied = 0;
  std::map<uint32_t, std::map<uint32_t, SheetChanges::Change>>::const_iterator m_Row;
};

} // namespace

std::string MovedCells(std::string_view cells, const std::function<std::optional<uint32_t>(uint32_t)> &rowNow,
                       const std::function<std::optional<uint32_t>(uint32_t)> &columnNow,
                       const std::function<std::optional<CellRange>(const CellRange &)> &rangeNow) {
  std::string out;
  out.reserve(cells.size() + cells.size() / 16);
  Scanner scan(cells);
  size_t copied = 0;
  auto copyTo = [&](size_t at) {
    if (at > copied)
      out.append(cells.substr(copied, at - copied));
    copied = std::max(copied, at);
  };
  auto name = [&] { // Of the last tag, with its prefix
    const std::string_view from = cells.substr(scan.Start + 1, 64);
    return std::string(from.substr(0, from.find_first_of(" />\n\r\t")));
  };
  // To the end of an element, everything in it left out.
  auto skip = [&](std::string_view what) {
    Tag in;
    while (scan.Next(in) && !(in.Closes && in.Name == what)) {
    }
    copied = scan.At();
  };
  std::vector<std::optional<uint32_t>> columns; // Where each is now
  uint32_t row = 0, nextRow = 0, nextColumn = 0;
  bool inRow = false;
  Tag tag;
  while (scan.Next(tag)) {
    if (tag.Closes) {
      if (tag.Name == "row")
        inRow = false;
      continue;
    }
    if (tag.Name == "row") {
      const std::string_view r = tag.Get("r");
      const long number = r.empty() ? long(nextRow) + 1 : std::atol(std::string(r.substr(0, 20)).c_str());
      if (number < 1 || number > 1048576) {
        inRow = false;
        continue;
      }
      nextRow = static_cast<uint32_t>(number);
      nextColumn = 0;
      const auto now = rowNow(nextRow - 1);
      copyTo(scan.Start);
      if (!now) {
        if (tag.Empty)
          copied = scan.At();
        else
          skip("row");
        continue;
      }
      row = *now;
      inRow = !tag.Empty;
      out += "<" + name() + " r=\"" + std::to_string(row + 1) + "\"" + Without(tag.Attributes, {"r", "spans"}) + (tag.Empty ? "/>" : ">");
      copied = scan.At();
    } else if (tag.Name == "c" && inRow) {
      if (const std::string_view r = tag.Get("r"); !r.empty())
        if (const auto at = DocumentCore::ReadCellName(std::string(r)))
          nextColumn = at->Column0;
        else
          nextColumn = 16384;
      const uint32_t was = nextColumn;
      if (was >= 16384)
        continue; // Past the edge: nothing sees it
      ++nextColumn;
      if (was >= columns.size())
        for (uint32_t c = static_cast<uint32_t>(columns.size()); c <= was + 16; ++c)
          columns.push_back(columnNow(c));
      copyTo(scan.Start);
      if (!columns[was]) {
        if (tag.Empty)
          copied = scan.At();
        else
          skip("c");
        continue;
      }
      out += "<" + name() + " r=\"" + CellName({row, *columns[was]}) + "\"" + Without(tag.Attributes, {"r"}) + (tag.Empty ? "/>" : ">");
      copied = scan.At();
    } else if (tag.Name == "f" && inRow && tag.Get("t") == "array") {
      const auto range = DocumentCore::ReadCellName(std::string(tag.Get("ref")));
      const auto now = range ? rangeNow(*range) : std::nullopt;
      if (!now)
        continue;
      copyTo(scan.Start);
      out += "<" + name() + Without(tag.Attributes, {"ref"}) + " ref=\"" + RangeName(*now) + "\"" + (tag.Empty ? "/>" : ">");
      copied = scan.At();
    }
  }
  copyTo(cells.size());
  return out;
}

std::string WriteSheet(std::string_view xml, const SheetChanges &changes, const CellNaming &naming) {
  return Writer(xml, changes, naming).Write();
}

} // namespace XLSXEdit
