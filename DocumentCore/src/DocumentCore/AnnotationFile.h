#pragma once

#include "DocumentCore/Annotation.h"

#include <filesystem>
#include <string>
#include <vector>

// Annotations kept in a JSON file beside a document ("paper.pdf" has
// "paper.pdf.annotations.json"), for formats that can't hold them, or until
// a module can write them into the file itself. Shared by modules; the app
// never calls it.
namespace DocumentCore::AnnotationFile {

std::filesystem::path For(const std::filesystem::path &document);

// A file that doesn't exist is no annotations. Returns false, with error
// set, if it exists and can't be read, or was written by a newer version.
bool Load(const std::filesystem::path &file, std::vector<Annotation> &out,
          std::string &error);

// Writes a new file and renames it over the old one, so a crash never leaves
// half a file. No annotations removes the file.
bool Save(const std::filesystem::path &file,
          const std::vector<Annotation> &annotations, std::string &error);

} // namespace DocumentCore::AnnotationFile
