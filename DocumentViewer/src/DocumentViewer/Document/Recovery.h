#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// Autosaved copies of documents being edited, for when the app ends without
// saving them (a crash, a power cut, the session logging out). Each copy is
// a file of the document's own kind, with a note beside it saying what it
// is, both in the recovery folder. Copies made by this run of the app are
// removed when their document is saved or closed; any found at start, made
// by a run that's no longer going, can be recovered.
namespace DocumentViewer::Recovery {

// Once, at start: the folder, in the settings folder.
void SetFolder(std::filesystem::path folder);

struct Entry {
  std::string Id;
  std::filesystem::path File;     // The copy
  std::filesystem::path Original; // Its file; empty for a new document
  std::string Name;               // What it was called ("Untitled 2")
  std::string Extension;          // With the dot
  int64_t Time = 0;               // When it was written, seconds since 1970
};

// A new id, for a document's copies from now on.
std::string NewId();

// Writes a copy: write makes the file at the path it's given. False, with
// error set, if it can't.
bool Write(const std::string &id, const std::filesystem::path &original,
           const std::string &name, const std::string &extension,
           const std::function<bool(const std::filesystem::path &,
                                    std::string &)> &write,
           std::string &error);

// Removes a copy and its note.
void Remove(const std::string &id);

// Copies left by runs of the app that have ended, newest first.
std::vector<Entry> FindLeftovers();

} // namespace DocumentViewer::Recovery
