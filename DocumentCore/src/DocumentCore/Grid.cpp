#include "DocumentCore/Grid.h"

#include <cctype>

namespace DocumentCore {

static constexpr uint32_t MostRows = 1048576, MostColumns = 16384; // Excel's

std::string ColumnName(uint32_t column) {
  std::string name;
  for (uint32_t c = column + 1; c > 0; c = (c - 1) / 26)
    name.insert(name.begin(), static_cast<char>('A' + (c - 1) % 26));
  return name;
}

std::string CellName(CellRef cell) { return ColumnName(cell.Column) + std::to_string(cell.Row + 1); }

static std::optional<CellRef> ReadOne(const char *&at) {
  uint32_t column = 0, row = 0;
  if (*at == '$')
    ++at;
  const char *start = at;
  for (; std::isalpha(static_cast<unsigned char>(*at)) && column <= MostColumns; ++at)
    column = column * 26 + static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(*at)) - 'A' + 1);
  if (at == start)
    return std::nullopt;
  if (*at == '$')
    ++at;
  start = at;
  for (; std::isdigit(static_cast<unsigned char>(*at)) && row <= MostRows; ++at)
    row = row * 10 + static_cast<uint32_t>(*at - '0');
  if (at == start || !row || row > MostRows || column > MostColumns)
    return std::nullopt;
  return CellRef{row - 1, column - 1};
}

std::optional<CellRange> ReadCellName(const std::string &name) {
  const char *at = name.c_str();
  const auto from = ReadOne(at);
  if (!from)
    return std::nullopt;
  auto to = from;
  if (*at == ':')
    to = ReadOne(++at);
  if (!to || *at)
    return std::nullopt;
  return CellRange{std::min(from->Row, to->Row), std::min(from->Column, to->Column),
                   std::max(from->Row, to->Row), std::max(from->Column, to->Column)};
}

} // namespace DocumentCore
