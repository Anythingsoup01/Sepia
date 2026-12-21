#pragma once

#include "DocumentCore/Document.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Rendered pages written out as pictures, for exporting them.
namespace DocumentViewer::ImageFile {

enum class Type { PNG, JPEG };

// Writes bitmap (opaque: its alpha is left out) to path. quality, 1 to
// 100, is for JPEG. False, with error set, if it can't be written.
bool Write(const std::filesystem::path &path,
           const DocumentCore::PageBitmap &bitmap, Type type, int quality,
           std::string &error);

// Writes pixels (RGBA, 4 bytes each, rows top down) to path as a PNG that
// keeps their transparency, for signatures.
bool WriteRGBA(const std::filesystem::path &path, uint32_t width,
               uint32_t height, const std::vector<uint8_t> &pixels,
               std::string &error);

// Reads a PNG or JPEG as RGBA pixels. False, with error set, if it can't.
bool ReadRGBA(const std::filesystem::path &path, uint32_t &width,
              uint32_t &height, std::vector<uint8_t> &pixels,
              std::string &error);

} // namespace DocumentViewer::ImageFile
