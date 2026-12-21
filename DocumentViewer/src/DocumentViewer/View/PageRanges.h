#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentViewer {

// "3", "3-5" or "3, 5, 9": page numbers (0 based) as people count them.
std::string DescribePages(const std::vector<uint32_t> &pages);

// Pages typed as "1-3, 5, 8-" (8 to the end), 0 based and in order, each
// once. False, with error set, if it can't be read.
bool ParsePages(const char *text, uint32_t count, std::vector<uint32_t> &pages,
                std::string &error);

} // namespace DocumentViewer
