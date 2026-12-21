#pragma once

#include "DocumentCore/Document.h"

#include <filesystem>
#include <string>

// Rendered pages written out as pictures, for exporting them.
namespace DocumentViewer::ImageFile {

enum class Type { PNG, JPEG };

// Writes bitmap (opaque: its alpha is left out) to path. quality, 1 to
// 100, is for JPEG. False, with error set, if it can't be written.
bool Write(const std::filesystem::path &path,
           const DocumentCore::PageBitmap &bitmap, Type type, int quality,
           std::string &error);

} // namespace DocumentViewer::ImageFile
