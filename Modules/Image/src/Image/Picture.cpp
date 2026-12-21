#include "Image/Picture.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Image {

Kind Sniff(const std::string &b) {
  auto starts = [&](const char *magic, size_t at = 0) {
    const size_t n = std::strlen(magic);
    return b.size() >= at + n && b.compare(at, n, magic) == 0;
  };
  if (starts("\x89PNG") || starts("\xFF\xD8\xFF") || starts("GIF8") ||
      starts("BM"))
    return Kind::Stb;
  // TIFF's magic numbers have zero bytes in them.
  if (b.size() >= 4 && (b.compare(0, 4, std::string("II*\0", 4)) == 0 ||
                        b.compare(0, 4, std::string("MM\0*", 4)) == 0))
    return Kind::Tiff;
  if (starts("RIFF") && starts("WEBP", 8))
    return Kind::WebP;
  // ISO media files: HEIC, HEIF, AVIF.
  if (starts("ftyp", 4)) {
    for (const char *brand : {"heic", "heix", "hevc", "heim", "heis", "mif1",
                              "msf1", "avif", "avis"})
      if (b.find(brand, 8) != std::string::npos && b.find(brand, 8) < 64)
        return Kind::Heif;
  }
  // SVG: XML, or not, with an <svg> element near the start.
  const std::string head = b.substr(0, 4096);
  if (head.find("<svg") != std::string::npos)
    return Kind::Svg;
  // TGA has no magic number; stb tries it last, by its header.
  return Kind::Unknown;
}

void Flatten(uint32_t width, uint32_t height, std::vector<uint8_t> &rgba,
             uint32_t cell) {
  cell = std::max(cell, 1u);
  for (uint32_t y = 0; y < height; ++y)
    for (uint32_t x = 0; x < width; ++x) {
      uint8_t *p = &rgba[(size_t(y) * width + x) * 4];
      if (p[3] == 255)
        continue;
      const int back = ((x / cell + y / cell) & 1) ? 232 : 255;
      const int a = p[3];
      for (int c = 0; c < 3; ++c)
        p[c] = static_cast<uint8_t>((p[c] * a + back * (255 - a) + 127) / 255);
      p[3] = 255;
    }
}

// One output row or column's sources: which source pixels, and how much each
// counts.
struct Tap {
  uint32_t First = 0;
  std::vector<float> Weights;
};

static std::vector<Tap> Taps(uint32_t from, uint32_t to) {
  std::vector<Tap> taps(to);
  const double ratio = double(from) / to;
  for (uint32_t i = 0; i < to; ++i) {
    Tap &tap = taps[i];
    if (ratio > 1.0) {
      // Shrinking: the average of the source span this pixel covers.
      const double start = i * ratio, end = (i + 1) * ratio;
      const uint32_t first = static_cast<uint32_t>(std::floor(start));
      const uint32_t last =
          std::min(from - 1, static_cast<uint32_t>(std::ceil(end)) - 1);
      tap.First = first;
      for (uint32_t s = first; s <= last; ++s) {
        const double covered =
            std::min(end, double(s + 1)) - std::max(start, double(s));
        tap.Weights.push_back(static_cast<float>(covered / ratio));
      }
    } else {
      // Enlarging: between the two nearest source pixels.
      const double centre = (i + 0.5) * ratio - 0.5;
      const double clamped = std::clamp(centre, 0.0, double(from - 1));
      const uint32_t first = static_cast<uint32_t>(std::floor(clamped));
      const float t = static_cast<float>(clamped - first);
      tap.First = first;
      tap.Weights.push_back(1.0f - t);
      if (first + 1 < from)
        tap.Weights.push_back(t);
    }
  }
  return taps;
}

void Draw(const Pixels &source, uint32_t width, uint32_t height,
          std::vector<uint8_t> &out, uint32_t cell) {
  out.assign(size_t(width) * height * 4, 255);
  if (!source.IsValid() || width == 0 || height == 0)
    return;
  // In two passes, across then down, with premultiplied alpha so edges
  // against see-through pixels don't darken.
  const std::vector<Tap> across = Taps(source.Width, width);
  const std::vector<Tap> down = Taps(source.Height, height);
  std::vector<float> row(size_t(width) * source.Height * 4);
  for (uint32_t y = 0; y < source.Height; ++y) {
    const uint8_t *src = &source.Data[size_t(y) * source.Width * 4];
    float *dst = &row[size_t(y) * width * 4];
    for (uint32_t x = 0; x < width; ++x) {
      const Tap &tap = across[x];
      float r = 0, g = 0, b = 0, a = 0;
      for (size_t k = 0; k < tap.Weights.size(); ++k) {
        const uint8_t *p = src + size_t(tap.First + k) * 4;
        const float w = tap.Weights[k] * p[3];
        r += p[0] * w, g += p[1] * w, b += p[2] * w, a += w;
      }
      dst[x * 4 + 0] = r, dst[x * 4 + 1] = g, dst[x * 4 + 2] = b,
                  dst[x * 4 + 3] = a;
    }
  }
  for (uint32_t y = 0; y < height; ++y) {
    const Tap &tap = down[y];
    uint8_t *dst = &out[size_t(y) * width * 4];
    for (uint32_t x = 0; x < width; ++x) {
      float r = 0, g = 0, b = 0, a = 0;
      for (size_t k = 0; k < tap.Weights.size(); ++k) {
        const float *p = &row[(size_t(tap.First + k) * width + x) * 4];
        const float w = tap.Weights[k];
        r += p[0] * w, g += p[1] * w, b += p[2] * w, a += p[3] * w;
      }
      // a is alpha times 255 (the weights add up to 1).
      if (a > 0.5f) {
        dst[x * 4 + 0] = static_cast<uint8_t>(std::clamp(r / a, 0.0f, 255.0f));
        dst[x * 4 + 1] = static_cast<uint8_t>(std::clamp(g / a, 0.0f, 255.0f));
        dst[x * 4 + 2] = static_cast<uint8_t>(std::clamp(b / a, 0.0f, 255.0f));
      }
      dst[x * 4 + 3] = static_cast<uint8_t>(std::clamp(a + 0.5f, 0.0f, 255.0f));
    }
  }
  Flatten(width, height, out, cell);
}

// EXIF, inside a JPEG's APP1 segment: a TIFF header and its first folder of
// tags, where 0x0112 is the orientation.
int JpegOrientation(const std::string &b) {
  size_t at = 2;
  while (at + 4 <= b.size() && static_cast<uint8_t>(b[at]) == 0xFF) {
    const uint8_t marker = static_cast<uint8_t>(b[at + 1]);
    const size_t length = (static_cast<uint8_t>(b[at + 2]) << 8) |
                          static_cast<uint8_t>(b[at + 3]);
    if (marker == 0xDA || length < 2)
      break; // The picture itself: no more headers
    const size_t body = at + 4;
    if (marker == 0xE1 && body + 14 <= b.size() &&
        b.compare(body, 6, std::string("Exif\0\0", 6)) == 0) {
      const size_t tiff = body + 6;
      const bool little = b[tiff] == 'I';
      auto u16 = [&](size_t p) -> uint32_t {
        if (p + 2 > b.size())
          return 0;
        const uint8_t a = b[p], c = b[p + 1];
        return little ? (a | (c << 8)) : ((a << 8) | c);
      };
      auto u32 = [&](size_t p) -> uint32_t {
        return little ? (u16(p) | (u16(p + 2) << 16))
                      : ((u16(p) << 16) | u16(p + 2));
      };
      const size_t folder = tiff + u32(tiff + 4);
      const uint32_t count = u16(folder);
      for (uint32_t i = 0; i < count && i < 512; ++i) {
        const size_t entry = folder + 2 + i * 12;
        if (entry + 12 > b.size())
          break;
        if (u16(entry) == 0x0112) {
          const int value = static_cast<int>(u16(entry + 8));
          return value >= 1 && value <= 8 ? value : 1;
        }
      }
      return 1;
    }
    at += 2 + length;
  }
  return 1;
}

void Orient(Pixels &p, int orientation) {
  if (orientation <= 1 || orientation > 8 || !p.IsValid())
    return;
  // 5 to 8 swap width and height.
  const bool swap = orientation >= 5;
  Pixels out;
  out.Width = swap ? p.Height : p.Width;
  out.Height = swap ? p.Width : p.Height;
  out.Data.resize(p.Data.size());
  const uint32_t W = p.Width, H = p.Height;
  for (uint32_t y = 0; y < H; ++y)
    for (uint32_t x = 0; x < W; ++x) {
      uint32_t nx = x, ny = y;
      switch (orientation) {
      case 2: nx = W - 1 - x; break;                  // Mirrored
      case 3: nx = W - 1 - x, ny = H - 1 - y; break;  // Upside down
      case 4: ny = H - 1 - y; break;                  // Mirrored, upside down
      case 5: nx = y, ny = x; break;                  // Mirrored, turned
      case 6: nx = H - 1 - y, ny = x; break;          // Turned right
      case 7: nx = H - 1 - y, ny = W - 1 - x; break;  // Mirrored, turned
      case 8: nx = y, ny = W - 1 - x; break;          // Turned left
      }
      std::memcpy(&out.Data[(size_t(ny) * out.Width + nx) * 4],
                  &p.Data[(size_t(y) * W + x) * 4], 4);
    }
  p = std::move(out);
}

} // namespace Image
