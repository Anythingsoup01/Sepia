#pragma once

#include "DocumentCore/Document.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace DocumentViewer {

// The documents opened before, newest first, kept in the app's config folder
// (recent.json) with a picture of each one's first page (thumbnails/).
class RecentDocuments {
public:
  struct Entry {
    std::filesystem::path Path;
    int64_t Opened = 0; // Seconds since 1970
    uint32_t Pages = 0;
    // Where it was left: a page, how far down it in points, and the zoom.
    // Zoom 0 means it was never left anywhere.
    uint32_t Page = 0;
    float Y = 0.0f;
    float Zoom = 0.0f;
  };

  static constexpr size_t MaxEntries = 40;

  // Reads the list from folder; an empty folder keeps it in memory only.
  void Load(const std::filesystem::path &folder);

  const std::vector<Entry> &GetEntries() const { return m_Entries; }

  // Puts a document first, opened now. thumbnail, if not empty, becomes its
  // picture.
  void Add(const std::filesystem::path &path, uint32_t pages,
           const DocumentCore::PageBitmap &thumbnail);
  // Replaces a document's picture, if it's on the list.
  void SetThumbnail(const std::filesystem::path &path,
                    const DocumentCore::PageBitmap &thumbnail);
  // Remembers where a listed document was left, to go back there.
  void SetPosition(const std::filesystem::path &path, uint32_t page, float y,
                   float zoom);
  const Entry *Find(const std::filesystem::path &path) const;
  void Remove(const std::filesystem::path &path);
  void Clear();

  // Where a document's picture is; it may not exist.
  std::filesystem::path ThumbnailPath(const std::filesystem::path &path) const;
  // Bumped whenever a picture is written, so it's loaded again.
  uint64_t GetThumbnailVersion() const { return m_ThumbnailVersion; }

private:
  void Save() const;

  std::filesystem::path m_Folder;
  std::vector<Entry> m_Entries;
  uint64_t m_ThumbnailVersion = 0;
};

} // namespace DocumentViewer
