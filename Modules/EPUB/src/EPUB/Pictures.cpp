// stb_image, compiled once for the module, and pictures' sizes.
#include "EPUB/Content.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_LINEAR
#include "stb_image.h"

#include <librsvg/rsvg.h>

#include <cmath>

namespace EPUB {

// Bigger pictures are left out: drawing one would take gigabytes.
static constexpr uint64_t MaxPixels = 100'000'000ull;

bool IsSvg(const std::string &bytes) {
  return bytes.substr(0, 4096).find("<svg") != std::string::npos;
}

bool PictureSize(const std::string &bytes, uint32_t &width, uint32_t &height) {
  int w = 0, h = 0, n = 0;
  if (stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()),
                            static_cast<int>(bytes.size()), &w, &h, &n) &&
      w > 0 && h > 0 && uint64_t(w) * h <= MaxPixels) {
    width = static_cast<uint32_t>(w), height = static_cast<uint32_t>(h);
    return true;
  }
  if (!IsSvg(bytes))
    return false;
  GError *error = nullptr;
  RsvgHandle *svg = rsvg_handle_new_from_data(
      reinterpret_cast<const guint8 *>(bytes.data()), bytes.size(), &error);
  if (error)
    g_error_free(error);
  if (!svg)
    return false;
  double sw = 0, sh = 0;
  if (!rsvg_handle_get_intrinsic_size_in_pixels(svg, &sw, &sh) || sw <= 0 ||
      sh <= 0) {
    gboolean hw, hh, hb;
    RsvgLength lw, lh;
    RsvgRectangle box;
    rsvg_handle_get_intrinsic_dimensions(svg, &hw, &lw, &hh, &lh, &hb, &box);
    sw = hb ? box.width : 300, sh = hb ? box.height : 150;
  }
  g_object_unref(svg);
  if (sw <= 0 || sh <= 0)
    return false;
  width = static_cast<uint32_t>(std::ceil(sw));
  height = static_cast<uint32_t>(std::ceil(sh));
  return true;
}

} // namespace EPUB
