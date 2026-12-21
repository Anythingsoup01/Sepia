#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Decoded pictures, and drawing them at any size.
namespace Image {

// RGBA, 8 bits a channel, rows top down, not premultiplied.
struct Pixels {
  uint32_t Width = 0, Height = 0;
  std::vector<uint8_t> Data;
  bool IsValid() const { return Width > 0 && Height > 0 && !Data.empty(); }
};

// The kinds of file read, from their first bytes (not their names).
enum class Kind { Unknown, Stb, Tiff, WebP, Heif, Svg };
Kind Sniff(const std::string &bytes);

// Scales source to width x height into out (RGBA, opaque): averaging every
// pixel covered when shrinking, so it stays smooth; smoothly between them
// when enlarging. What's see-through shows a light checkerboard, cell
// pixels to a square.
void Draw(const Pixels &source, uint32_t width, uint32_t height,
          std::vector<uint8_t> &out, uint32_t cell);

// Puts a checkerboard behind see-through pixels, in place.
void Flatten(uint32_t width, uint32_t height, std::vector<uint8_t> &rgba,
             uint32_t cell);

// The turn a JPEG's EXIF data says to show it with (1 to 8, as EXIF
// numbers them; 1 is as stored), and turning pixels by it.
int JpegOrientation(const std::string &bytes);
void Orient(Pixels &pixels, int orientation);

} // namespace Image
