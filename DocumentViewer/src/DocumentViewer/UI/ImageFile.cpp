#include "DocumentViewer/UI/ImageFile.h"

#include <zlib.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>

// PNGs are compressed with the system's zlib, which makes smaller files,
// faster, than stb's own.
static unsigned char *Compress(unsigned char *data, int length, int *outLength,
                               int quality) {
  uLongf size = compressBound(static_cast<uLong>(length));
  auto *out = static_cast<unsigned char *>(std::malloc(size));
  if (!out)
    return nullptr;
  if (compress2(out, &size, data, static_cast<uLong>(length),
                std::clamp(quality, 1, 9)) != Z_OK) {
    std::free(out);
    return nullptr;
  }
  *outLength = static_cast<int>(size);
  return out;
}

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STBIW_ZLIB_COMPRESS Compress
#include "stb/stb_image_write.h"

namespace DocumentViewer::ImageFile {

static void Append(void *context, void *data, int size) {
  static_cast<std::string *>(context)->append(static_cast<const char *>(data),
                                              static_cast<size_t>(size));
}

bool Write(const std::filesystem::path &path,
           const DocumentCore::PageBitmap &bitmap, Type type, int quality,
           std::string &error) {
  if (!bitmap.IsValid()) {
    error = "The page couldn't be drawn";
    return false;
  }
  // RGB: pages are opaque, and a quarter smaller without alpha.
  const size_t pixels = static_cast<size_t>(bitmap.Width) * bitmap.Height;
  std::string rgb(pixels * 3, '\0');
  for (size_t i = 0; i < pixels; ++i) {
    rgb[i * 3 + 0] = static_cast<char>(bitmap.Pixels[i * 4 + 0]);
    rgb[i * 3 + 1] = static_cast<char>(bitmap.Pixels[i * 4 + 1]);
    rgb[i * 3 + 2] = static_cast<char>(bitmap.Pixels[i * 4 + 2]);
  }
  std::string encoded;
  const int w = static_cast<int>(bitmap.Width);
  const int h = static_cast<int>(bitmap.Height);
  int ok = 0;
  if (type == Type::JPEG) {
    ok = stbi_write_jpg_to_func(Append, &encoded, w, h, 3, rgb.data(),
                                std::clamp(quality, 1, 100));
  } else {
    stbi_write_png_compression_level = 6;
    ok = stbi_write_png_to_func(Append, &encoded, w, h, 3, rgb.data(), w * 3);
  }
  if (!ok) {
    error = "Couldn't encode " + path.filename().string();
    return false;
  }
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
  file.close();
  if (!file) {
    error = "Couldn't write " + path.string();
    return false;
  }
  return true;
}

} // namespace DocumentViewer::ImageFile
