#pragma once

#include "DocumentCore/Document.h"
#include "DocumentCore/Module.h"
#include "Image/Picture.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Image {

// A picture file as a document: one page, or one for each page of a TIFF.
// A pixel is shown at 96 to the inch, so at 100% zoom it's one pixel on a
// normal screen; SVGs are drawn afresh at every size.
class ImageDocument : public DocumentCore::IDocument {
public:
  static std::unique_ptr<ImageDocument> Open(const std::filesystem::path &path,
                                             DocumentCore::OpenError &error,
                                             std::string &message);
  ~ImageDocument() override;

  uint32_t GetPageCount() const override {
    return static_cast<uint32_t>(m_Pages.size());
  }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale,
                  DocumentCore::PageBitmap &out) override;

private:
  ImageDocument() = default;
  // A page's pixels, decoded now or kept from before.
  const Pixels *Decode(uint32_t index);
  bool DecodeInto(uint32_t index, Pixels &out);
  bool RenderSvg(uint32_t width, uint32_t height, std::vector<uint8_t> &out);

  struct Page {
    uint32_t Width = 0, Height = 0; // Pixels, as shown (turned already)
  };
  Kind m_Kind = Kind::Unknown;
  std::string m_Bytes; // The whole file: decoders read from it
  std::vector<Page> m_Pages;
  int m_Orientation = 1; // JPEG's EXIF turn

  // The last pages decoded, newest first.
  struct Kept {
    uint32_t Index = 0;
    Pixels Picture;
  };
  std::vector<Kept> m_Kept;

  // Decoders that keep state: libheif's context, librsvg's handle.
  void *m_Heif = nullptr;
  void *m_Svg = nullptr;
};

class ImageModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "Pictures"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
};

} // namespace Image
