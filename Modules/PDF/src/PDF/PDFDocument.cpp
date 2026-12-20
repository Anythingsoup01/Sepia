#include "PDF/PDFDocument.h"

#include <poppler/cpp/poppler-document.h>
#include <poppler/cpp/poppler-image.h>
#include <poppler/cpp/poppler-page-renderer.h>
#include <poppler/cpp/poppler-page.h>

namespace PDF {

// The size the page is shown at: its crop box, turned by its /Rotate entry.
// page_rect gives the box before rotation, while render_page applies it, so
// sideways pages swap width and height here to match the rendered image.
static DocumentCore::PageSize GetDisplaySize(const poppler::page &page) {
  poppler::rectf box = page.page_rect(poppler::crop_box);
  DocumentCore::PageSize size{static_cast<float>(box.width()),
                              static_cast<float>(box.height())};

  switch (page.orientation()) {
  case poppler::page::landscape: // 90 degrees
  case poppler::page::seascape:  // 270 degrees
    std::swap(size.Width, size.Height);
    break;
  default:
    break;
  }
  return size;
}

PDFDocument::PDFDocument(poppler::document *doc) : m_Document(doc) {
  int count = m_Document->pages();
  m_PageSizes.resize(count > 0 ? count : 0);

  for (int i = 0; i < count; ++i) {
    std::unique_ptr<poppler::page> page(m_Document->create_page(i));
    if (page)
      m_PageSizes[i] = GetDisplaySize(*page);
  }
}

PDFDocument::~PDFDocument() = default;

uint32_t PDFDocument::GetPageCount() const {
  return static_cast<uint32_t>(m_PageSizes.size());
}

DocumentCore::PageSize PDFDocument::GetPageSize(uint32_t index) const {
  if (index >= m_PageSizes.size())
    return {};
  return m_PageSizes[index];
}

bool PDFDocument::RenderPage(uint32_t index, float scale,
                             DocumentCore::PageBitmap &out) {
  out = {};
  if (index >= m_PageSizes.size() || scale <= 0.0f)
    return false;

  std::unique_ptr<poppler::page> page(
      m_Document->create_page(static_cast<int>(index)));
  if (!page)
    return false;

  poppler::page_renderer renderer;
  renderer.set_render_hint(poppler::page_renderer::antialiasing);
  renderer.set_render_hint(poppler::page_renderer::text_antialiasing);
  renderer.set_image_format(poppler::image::format_argb32);
  renderer.set_paper_color(0xFFFFFFFF); // Opaque white

  // Poppler measures resolution in DPI; scale 1.0 is 72 DPI (1 pixel/point).
  double dpi = 72.0 * scale;
  poppler::image image = renderer.render_page(page.get(), dpi, dpi);
  if (!image.is_valid() || image.width() <= 0 || image.height() <= 0)
    return false;

  // format_argb32 stores each pixel as a native endian 32 bit 0xAARRGGBB,
  // which is B, G, R, A in memory on little endian machines. Ferret wants
  // R, G, B, A. Rows can be padded, so step by bytes_per_row.
  uint32_t width = static_cast<uint32_t>(image.width());
  uint32_t height = static_cast<uint32_t>(image.height());
  out.Allocate(width, height);

  const auto *src = reinterpret_cast<const uint8_t *>(image.const_data());
  const size_t srcStride = static_cast<size_t>(image.bytes_per_row());
  uint8_t *dst = out.Pixels.data();

  for (uint32_t y = 0; y < height; ++y) {
    const uint32_t *row =
        reinterpret_cast<const uint32_t *>(src + y * srcStride);
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t argb = row[x];
      *dst++ = static_cast<uint8_t>(argb >> 16); // R
      *dst++ = static_cast<uint8_t>(argb >> 8);  // G
      *dst++ = static_cast<uint8_t>(argb);       // B
      *dst++ = static_cast<uint8_t>(argb >> 24); // A
    }
  }
  return true;
}

} // namespace PDF
