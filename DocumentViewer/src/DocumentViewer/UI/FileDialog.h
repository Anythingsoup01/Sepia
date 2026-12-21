#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// The desktop's own file dialogs (GTK on Linux), through
// nativefiledialog-extended. Each call blocks until the dialog closes.
namespace DocumentViewer::FileDialog {

struct Filter {
  std::string Name;       // "PDF documents"
  std::string Extensions; // Comma separated, no dots: "pdf" or "png,jpg"
};

// Once at start, on the main thread, and Quit at the end.
bool Init(std::string &error);
void Quit();

// The chosen file, or nothing if the dialog was cancelled. On failure error
// is set too. start is the folder, or a file in the folder, to start in.
std::optional<std::filesystem::path> Open(const std::vector<Filter> &filters,
                                          const std::filesystem::path &start,
                                          std::string &error);
// Several files at once; empty if the dialog was cancelled.
std::vector<std::filesystem::path> OpenMany(const std::vector<Filter> &filters,
                                            const std::filesystem::path &start,
                                            std::string &error);
// A folder.
std::optional<std::filesystem::path> PickFolder(const std::filesystem::path &start,
                                                std::string &error);
std::optional<std::filesystem::path> Save(const std::vector<Filter> &filters,
                                          const std::filesystem::path &start,
                                          std::string &error);

} // namespace DocumentViewer::FileDialog
