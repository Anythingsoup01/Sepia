#include "DocumentViewer/UI/FileDialog.h"

#include <imgui.h>
#include <nfd.h>

namespace DocumentViewer::FileDialog {

static bool s_Ready = false;

bool Init(std::string &error) {
  s_Ready = NFD_Init() == NFD_OKAY;
  if (!s_Ready)
    error = NFD_GetError() ? NFD_GetError() : "Couldn't start file dialogs";
  return s_Ready;
}

void Quit() {
  if (s_Ready)
    NFD_Quit();
  s_Ready = false;
}

namespace {
// The filters as nfd takes them, pointing into the given vector.
std::vector<nfdu8filteritem_t> ToNfd(const std::vector<Filter> &filters) {
  std::vector<nfdu8filteritem_t> items;
  for (const Filter &filter : filters)
    items.push_back({filter.Name.c_str(), filter.Extensions.c_str()});
  return items;
}

std::string Folder(const std::filesystem::path &start) {
  std::error_code ec;
  if (start.empty())
    return {};
  if (std::filesystem::is_directory(start, ec))
    return start.string();
  return start.parent_path().string();
}

std::optional<std::filesystem::path> Finish(nfdresult_t result,
                                            nfdu8char_t *path,
                                            std::string &error) {
  // The dialog had the mouse and keyboard: a button released or key let go
  // while it was open never reached the window, so ImGui would think it's
  // still held.
  ImGuiIO &io = ImGui::GetIO();
  io.ClearInputMouse();
  io.ClearInputKeys();

  if (result == NFD_OKAY) {
    std::filesystem::path chosen = reinterpret_cast<const char8_t *>(path);
    NFD_FreePathU8(path);
    return chosen;
  }
  if (result == NFD_ERROR)
    error = NFD_GetError() ? NFD_GetError() : "The file dialog failed";
  return std::nullopt;
}
} // namespace

std::optional<std::filesystem::path> Open(const std::vector<Filter> &filters,
                                          const std::filesystem::path &start,
                                          std::string &error) {
  if (!s_Ready) {
    error = "File dialogs aren't available";
    return std::nullopt;
  }
  std::vector<nfdu8filteritem_t> items = ToNfd(filters);
  std::string folder = Folder(start);
  nfdu8char_t *path = nullptr;
  nfdresult_t result =
      NFD_OpenDialogU8(&path, items.data(),
                       static_cast<nfdfiltersize_t>(items.size()),
                       folder.empty() ? nullptr : folder.c_str());
  return Finish(result, path, error);
}

std::optional<std::filesystem::path> Save(const std::vector<Filter> &filters,
                                          const std::filesystem::path &start,
                                          std::string &error) {
  if (!s_Ready) {
    error = "File dialogs aren't available";
    return std::nullopt;
  }
  std::vector<nfdu8filteritem_t> items = ToNfd(filters);
  std::string folder = Folder(start);
  std::string name = start.has_extension() ? start.filename().string() : "";
  nfdu8char_t *path = nullptr;
  nfdresult_t result = NFD_SaveDialogU8(
      &path, items.data(), static_cast<nfdfiltersize_t>(items.size()),
      folder.empty() ? nullptr : folder.c_str(),
      name.empty() ? nullptr : name.c_str());
  return Finish(result, path, error);
}

} // namespace DocumentViewer::FileDialog
