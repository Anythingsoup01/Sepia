#pragma once

#include "DocumentViewer/UI/FileDialog.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace DocumentViewer {

// Choosing files to combine into a new document, and their order: added
// with the file dialog, dragged (or moved with buttons) into order, and
// removed. The files themselves aren't changed.
class CombineDialog {
public:
  // Shows the dialog on the next frame, starting with these files.
  void Open(std::vector<std::filesystem::path> files);

  // Draws it while it's open. Returns the files, in order, once Combine is
  // pressed. Problems with the file dialog go in error.
  std::optional<std::vector<std::filesystem::path>>
  Draw(const std::vector<FileDialog::Filter> &filters, std::string &error);

private:
  bool m_Requested = false;
  std::vector<std::filesystem::path> m_Files;
  int m_Selected = -1;
  std::filesystem::path m_Folder; // Where files were last added from
};

} // namespace DocumentViewer
