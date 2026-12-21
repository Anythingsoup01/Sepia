#include "DocumentViewer/Document/Recovery.h"

#include <nlohmann/json.hpp>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>
#include <system_error>

namespace DocumentViewer::Recovery {

namespace fs = std::filesystem;

static fs::path s_Folder;

void SetFolder(fs::path folder) { s_Folder = std::move(folder); }

static fs::path NoteFor(const std::string &id) { return s_Folder / (id + ".json"); }

// Ids are only letters and digits, so they're safe in file names.
static bool IsId(const std::string &id) {
  return !id.empty() && id.size() <= 64 &&
         std::all_of(id.begin(), id.end(),
                     [](unsigned char c) { return std::isalnum(c); });
}

static bool IsSafeExtension(const std::string &extension) {
  return extension.size() >= 2 && extension.size() <= 10 && extension[0] == '.' &&
         std::all_of(extension.begin() + 1, extension.end(),
                     [](unsigned char c) { return std::isalnum(c); });
}

std::string NewId() {
  static std::mt19937_64 random{std::random_device{}()};
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  char id[48];
  std::snprintf(id, sizeof(id), "%llx%08llx",
                static_cast<unsigned long long>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now)
                        .count()),
                static_cast<unsigned long long>(random() & 0xFFFFFFFF));
  return id;
}

// This program, as the system names it: copies by another program that
// happens to have a dead run's process number aren't ours.
static std::string ExeOf(const std::string &pid) {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/" + pid + "/exe", ec);
  return ec ? std::string() : exe.string();
}

bool Write(const std::string &id, const fs::path &original,
           const std::string &name, const std::string &extension,
           const std::function<bool(const fs::path &, std::string &)> &write,
           std::string &error) {
  if (s_Folder.empty() || !IsId(id) || !IsSafeExtension(extension)) {
    error = "There's nowhere to keep a recovery copy";
    return false;
  }
  std::error_code ec;
  fs::create_directories(s_Folder, ec);
  // Only this user can read what's being edited.
  fs::permissions(s_Folder, fs::perms::owner_all, fs::perm_options::replace, ec);
  const fs::path file = s_Folder / (id + extension);
  if (!write(file, error))
    return false;
  fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);

  const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  nlohmann::json note = {{"original", original.string()},
                         {"name", name},
                         {"extension", extension},
                         {"time", now},
                         {"pid", static_cast<int64_t>(getpid())},
                         {"exe", ExeOf("self")}};
  const fs::path target = NoteFor(id);
  fs::path temp = target;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::trunc);
    out << note.dump(2) << "\n";
    if (!out) {
      error = "Couldn't write the recovery note";
      return false;
    }
  }
  fs::rename(temp, target, ec);
  if (ec) {
    error = "Couldn't write the recovery note: " + ec.message();
    return false;
  }
  return true;
}

void Remove(const std::string &id) {
  if (s_Folder.empty() || !IsId(id))
    return;
  std::error_code ec;
  // The copy, whatever its kind.
  for (const fs::directory_entry &entry : fs::directory_iterator(s_Folder, ec))
    if (entry.path().stem() == id)
      fs::remove(entry.path(), ec);
}

std::vector<Entry> FindLeftovers() {
  std::vector<Entry> found;
  if (s_Folder.empty())
    return found;
  const std::string self = ExeOf("self");
  std::error_code ec;
  for (const fs::directory_entry &item : fs::directory_iterator(s_Folder, ec)) {
    const fs::path &path = item.path();
    if (path.extension() != ".json")
      continue;
    const std::string id = path.stem().string();
    if (!IsId(id))
      continue;
    std::ifstream in(path);
    nlohmann::json note = nlohmann::json::parse(in, nullptr, false);
    if (!note.is_object())
      continue;
    Entry entry;
    entry.Id = id;
    entry.Original = note.value("original", std::string());
    entry.Name = note.value("name", std::string());
    entry.Extension = note.value("extension", std::string());
    entry.Time = note.value("time", int64_t(0));
    if (!IsSafeExtension(entry.Extension))
      continue;
    entry.File = s_Folder / (id + entry.Extension);
    if (!fs::exists(entry.File, ec)) {
      fs::remove(path, ec); // A note without its copy
      continue;
    }
    // Still being edited by a running copy of the app: not left over.
    const std::string pid = std::to_string(note.value("pid", int64_t(0)));
    const std::string exe = ExeOf(pid);
    if (pid != "0" && !exe.empty() && exe == note.value("exe", std::string()) &&
        exe == self)
      continue;
    found.push_back(std::move(entry));
  }
  std::sort(found.begin(), found.end(),
            [](const Entry &a, const Entry &b) { return a.Time > b.Time; });
  return found;
}

} // namespace DocumentViewer::Recovery
