#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// What kind of document a file is, by its extension, for showing it: a short
// badge ("PDF", "DOCX"), a name ("Word document") and a colour per family.
namespace DocumentViewer::Formats {

struct Format {
  std::string Badge; // The extension, in capitals
  std::string Name;
  uint32_t Color = 0x868E96; // 0xRRGGBB
};

Format Of(const std::filesystem::path &path);

} // namespace DocumentViewer::Formats
