#include "DocumentViewer/UI/Formats.h"

#include <algorithm>
#include <cctype>

namespace DocumentViewer::Formats {

Format Of(const std::filesystem::path &path) {
  std::string extension = path.extension().string();
  if (!extension.empty())
    extension.erase(0, 1);
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  Format format;
  for (char c : extension)
    format.Badge += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  if (format.Badge.empty())
    format.Badge = "FILE";

  struct Known {
    const char *Extensions; // Space separated
    const char *Name;
    uint32_t Color;
  };
  static const Known known[] = {
      {"pdf", "PDF document", 0xE03131},
      {"doc docx docm dot dotx", "Word document", 0x1971C2},
      {"odt ott fodt", "OpenDocument text", 0x1971C2},
      {"rtf", "Rich text document", 0x1971C2},
      {"xls xlsx xlsm", "Excel spreadsheet", 0x2F9E44},
      {"ods ots fods csv", "Spreadsheet", 0x2F9E44},
      {"ppt pptx pptm", "PowerPoint presentation", 0xE8590C},
      {"odp otp fodp", "OpenDocument presentation", 0xE8590C},
      {"epub mobi azw3 fb2", "E-book", 0x7048E8},
      {"djvu djv", "DjVu document", 0x0C8599},
      {"xps oxps", "XPS document", 0x0C8599},
      {"cbz cbr", "Comic book", 0xD6336C},
      {"txt md markdown", "Text document", 0x868E96},
      {"png jpg jpeg tif tiff", "Picture", 0xF59F00},
  };
  for (const Known &k : known) {
    std::string list = std::string(" ") + k.Extensions + " ";
    if (!extension.empty() && list.find(" " + extension + " ") != std::string::npos) {
      format.Name = k.Name;
      format.Color = k.Color;
      return format;
    }
  }
  format.Name = format.Badge + " file";
  return format;
}

} // namespace DocumentViewer::Formats
