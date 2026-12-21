#include "DocumentViewer/Document/RecentDocuments.h"

#include <nlohmann/json.hpp>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <system_error>

namespace DocumentViewer {

namespace fs = std::filesystem;

// A small PNG: RGBA rows, deflated. Written next to the target, then moved
// over it.
static bool WritePng(const fs::path &path, const DocumentCore::PageBitmap &b) {
  if (b.Width == 0 || b.Height == 0)
    return false;
  std::string raw;
  raw.reserve((size_t(b.Width) * 4 + 1) * b.Height);
  for (uint32_t y = 0; y < b.Height; ++y) {
    raw += '\0'; // No filter
    raw.append(reinterpret_cast<const char *>(&b.Pixels[size_t(y) * b.Width * 4]),
               size_t(b.Width) * 4);
  }
  uLongf size = compressBound(static_cast<uLong>(raw.size()));
  std::string deflated(size, '\0');
  if (compress2(reinterpret_cast<Bytef *>(deflated.data()), &size,
                reinterpret_cast<const Bytef *>(raw.data()),
                static_cast<uLong>(raw.size()), 6) != Z_OK)
    return false;
  deflated.resize(size);

  std::string png = "\x89PNG\r\n\x1a\n";
  auto be32 = [](std::string &out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8)
      out += static_cast<char>((v >> shift) & 0xFF);
  };
  auto chunk = [&](const char *type, const std::string &data) {
    be32(png, static_cast<uint32_t>(data.size()));
    std::string body = std::string(type, 4) + data;
    png += body;
    be32(png, static_cast<uint32_t>(crc32(
                  0, reinterpret_cast<const Bytef *>(body.data()),
                  static_cast<uInt>(body.size()))));
  };
  std::string header;
  be32(header, b.Width);
  be32(header, b.Height);
  header += std::string("\x08\x06\x00\x00\x00", 5); // 8 bit RGBA
  chunk("IHDR", header);
  chunk("IDAT", deflated);
  chunk("IEND", "");

  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  fs::path temp = path;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out.write(png.data(), static_cast<std::streamsize>(png.size())))
      return false;
  }
  fs::rename(temp, path, ec);
  return !ec;
}

static int64_t Now() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void RecentDocuments::Load(const fs::path &folder) {
  m_Folder = folder;
  m_Entries.clear();
  if (folder.empty())
    return;
  std::ifstream in(folder / "recent.json");
  if (!in)
    return;
  nlohmann::json root = nlohmann::json::parse(in, nullptr, false);
  if (!root.is_object() || !root["documents"].is_array())
    return;
  for (const nlohmann::json &item : root["documents"]) {
    if (!item.is_object() || !item["path"].is_string())
      continue;
    Entry entry;
    entry.Path = fs::path(item["path"].get<std::string>());
    entry.Opened = item.value("opened", int64_t(0));
    entry.Pages = item.value("pages", 0u);
    entry.Page = item.value("page", 0u);
    entry.Y = item.value("y", 0.0f);
    entry.Zoom = item.value("zoom", 0.0f);
    m_Entries.push_back(std::move(entry));
    if (m_Entries.size() >= MaxEntries)
      break;
  }
}

void RecentDocuments::Save() const {
  if (m_Folder.empty())
    return;
  nlohmann::json documents = nlohmann::json::array();
  for (const Entry &e : m_Entries)
    documents.push_back({{"path", e.Path.string()},
                         {"opened", e.Opened},
                         {"pages", e.Pages},
                         {"page", e.Page},
                         {"y", e.Y},
                         {"zoom", e.Zoom}});
  std::error_code ec;
  fs::create_directories(m_Folder, ec);
  fs::path target = m_Folder / "recent.json", temp = target;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::trunc);
    out << nlohmann::json{{"documents", documents}}.dump(2) << "\n";
    if (!out)
      return;
  }
  fs::rename(temp, target, ec);
}

fs::path RecentDocuments::ThumbnailPath(const fs::path &path) const {
  if (m_Folder.empty())
    return {};
  char name[32];
  std::snprintf(name, sizeof(name), "%016zx.png",
                std::hash<std::string>{}(fs::absolute(path).string()));
  return m_Folder / "thumbnails" / name;
}

void RecentDocuments::Add(const fs::path &path, uint32_t pages,
                          const DocumentCore::PageBitmap &thumbnail) {
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec).lexically_normal();
  // Where it was left is kept.
  Entry entry{absolute, Now(), pages};
  if (const Entry *old = Find(absolute)) {
    entry.Page = old->Page;
    entry.Y = old->Y;
    entry.Zoom = old->Zoom;
  }
  m_Entries.erase(std::remove_if(m_Entries.begin(), m_Entries.end(),
                                 [&](const Entry &e) { return e.Path == absolute; }),
                  m_Entries.end());
  m_Entries.insert(m_Entries.begin(), entry);
  while (m_Entries.size() > MaxEntries) {
    fs::remove(ThumbnailPath(m_Entries.back().Path), ec);
    m_Entries.pop_back();
  }
  if (!thumbnail.Pixels.empty() && WritePng(ThumbnailPath(absolute), thumbnail))
    ++m_ThumbnailVersion;
  Save();
}

void RecentDocuments::SetThumbnail(const fs::path &path,
                                   const DocumentCore::PageBitmap &thumbnail) {
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec).lexically_normal();
  bool listed = std::any_of(m_Entries.begin(), m_Entries.end(),
                            [&](const Entry &e) { return e.Path == absolute; });
  if (listed && WritePng(ThumbnailPath(absolute), thumbnail))
    ++m_ThumbnailVersion;
}

const RecentDocuments::Entry *RecentDocuments::Find(const fs::path &path) const {
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec).lexically_normal();
  for (const Entry &e : m_Entries)
    if (e.Path == absolute)
      return &e;
  return nullptr;
}

void RecentDocuments::SetPosition(const fs::path &path, uint32_t page, float y,
                                  float zoom) {
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec).lexically_normal();
  for (Entry &e : m_Entries)
    if (e.Path == absolute) {
      e.Page = page;
      e.Y = y;
      e.Zoom = zoom;
      Save();
      return;
    }
}

void RecentDocuments::Remove(const fs::path &path) {
  std::error_code ec;
  fs::path absolute = fs::absolute(path, ec).lexically_normal();
  auto it = std::remove_if(m_Entries.begin(), m_Entries.end(),
                           [&](const Entry &e) { return e.Path == absolute; });
  if (it == m_Entries.end())
    return;
  m_Entries.erase(it, m_Entries.end());
  fs::remove(ThumbnailPath(absolute), ec);
  Save();
}

void RecentDocuments::Clear() {
  std::error_code ec;
  for (const Entry &e : m_Entries)
    fs::remove(ThumbnailPath(e.Path), ec);
  m_Entries.clear();
  Save();
}

} // namespace DocumentViewer
