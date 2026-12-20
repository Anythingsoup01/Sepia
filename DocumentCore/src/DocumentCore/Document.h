#pragma once

#include <cstdint>
#include <vector>

namespace DocumentCore {

// Page size in points (1/72 of an inch), the unit PDF uses. Multiply by a
// render scale to get pixels: scale 1.0 is 72 DPI, 2.0 is 144 DPI, and so on.
struct PageSize {
  float Width = 0.0f;
  float Height = 0.0f;
};

// The pixels of one rendered page: Width * Height RGBA values, 4 bytes each,
// row by row from the top. This matches Ferret::Texture2D::Create, so a
// bitmap can be uploaded to the GPU as is.
struct PageBitmap {
  uint32_t Width = 0;
  uint32_t Height = 0;
  std::vector<uint8_t> Pixels;

  // Resizes the buffer and fills it with opaque white.
  void Allocate(uint32_t width, uint32_t height);
  bool IsValid() const { return Width > 0 && Height > 0 && !Pixels.empty(); }
};

// An open document. Created by an IDocumentModule, and it must not outlive
// the module that made it: its code lives in that module's shared library.
//
// Not thread safe. The caller makes sure only one thread uses a document at
// a time; it does not have to be the main thread.
class IDocument {
public:
  virtual ~IDocument() = default;

  virtual uint32_t GetPageCount() const = 0;

  // index is 0 based. Cheap: it must not render anything, so the viewer can
  // lay out every page before any of them are drawn.
  virtual PageSize GetPageSize(uint32_t index) const = 0;

  // Renders one page at the given scale into out, replacing its contents.
  // Returns false if the page can't be rendered; out is then left invalid.
  virtual bool RenderPage(uint32_t index, float scale, PageBitmap &out) = 0;
};

} // namespace DocumentCore
