#include "DocumentViewer/View/PageRanges.h"

#include <algorithm>
#include <set>

namespace DocumentViewer {

// "3", "3-5" or "3, 5, 9": page numbers as people count them.
std::string DescribePages(const std::vector<uint32_t> &pages) {
  if (pages.empty())
    return "";
  bool run = pages.back() - pages.front() + 1 == pages.size();
  if (pages.size() == 1)
    return std::to_string(pages.front() + 1);
  if (run)
    return std::to_string(pages.front() + 1) + "\u2013" +
           std::to_string(pages.back() + 1);
  std::string text;
  for (size_t i = 0; i < pages.size() && i < 6; ++i)
    text += (i ? ", " : "") + std::to_string(pages[i] + 1);
  return pages.size() > 6 ? text + "..." : text;
}

// Pages typed as "1-3, 5, 8-" (8 to the end), 0 based and in order, each
// once. False, with error set, if it can't be read.
bool ParsePages(const char *text, uint32_t count,
                       std::vector<uint32_t> &pages, std::string &error) {
  std::set<uint32_t> chosen;
  const char *p = text;
  auto skipSpace = [&] {
    while (*p == ' ' || *p == '\t')
      ++p;
  };
  auto number = [&](uint32_t &out) {
    skipSpace();
    if (*p < '0' || *p > '9')
      return false;
    unsigned long value = 0;
    while (*p >= '0' && *p <= '9' && value < 1000000)
      value = value * 10 + static_cast<unsigned long>(*p++ - '0');
    out = static_cast<uint32_t>(value);
    return true;
  };
  while (true) {
    skipSpace();
    if (*p == '\0')
      break;
    uint32_t first = 0, last = 0;
    if (!number(first)) {
      error = "Type page numbers, like 1-3, 5";
      return false;
    }
    last = first;
    skipSpace();
    if (*p == '-') {
      ++p;
      skipSpace();
      if (*p == ',' || *p == '\0')
        last = count; // "8-": to the end
      else if (!number(last)) {
        error = "Type page numbers, like 1-3, 5";
        return false;
      }
    }
    if (first == 0 || first > count || last < first) {
      error = "There are pages 1 to " + std::to_string(count);
      return false;
    }
    for (uint32_t page = first; page <= std::min(last, count); ++page)
      chosen.insert(page - 1);
    skipSpace();
    if (*p == ',')
      ++p;
    else if (*p != '\0') {
      error = "Type page numbers, like 1-3, 5";
      return false;
    }
  }
  if (chosen.empty()) {
    error = "Type the pages";
    return false;
  }
  pages.assign(chosen.begin(), chosen.end());
  return true;
}

} // namespace DocumentViewer
