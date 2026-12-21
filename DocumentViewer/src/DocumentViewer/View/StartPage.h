#pragma once

#include "DocumentViewer/Document/RecentDocuments.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace Ferret {
class Texture2D;
}

namespace DocumentViewer {

// What shows with no document open: the documents opened before, as cards
// with a picture of the first page and the format, newest first, to open
// again with a click.
class StartPage {
public:
  struct Action {
    enum Kind { None, Open, OpenForEditing, OpenDialog, New } Type = None;
    std::filesystem::path Path;
  };

  // Draws in the space left in the current window. canEdit says whether a
  // file's format has an edit module.
  Action Draw(RecentDocuments &recent,
              const std::function<bool(const std::filesystem::path &)> &canEdit);

private:
  Ferret::Texture2D *Thumbnail(const RecentDocuments &recent,
                               const std::filesystem::path &path);

  std::map<std::string, std::shared_ptr<Ferret::Texture2D>> m_Thumbnails;
  uint64_t m_ThumbnailVersion = ~0ull; // Of what's loaded
  char m_Search[128] = {};
  std::string m_Format; // Badge shown, or empty for all
  std::filesystem::path m_Missing; // Clicked, but no longer there
};

} // namespace DocumentViewer
