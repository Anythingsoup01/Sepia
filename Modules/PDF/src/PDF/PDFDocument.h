#pragma once

#include "DocumentCore/Document.h"

#include <memory>
#include <vector>

namespace poppler {
class document;
class page;
} // namespace poppler

namespace PDF {

// A PDF opened with poppler-cpp. Poppler reads the file on demand, so opening
// costs the cross reference table and page tree, not the page contents.
class PDFDocument : public DocumentCore::IDocument {
public:
  // Takes ownership of doc, which must be unlocked and have at least one page.
  explicit PDFDocument(poppler::document *doc);
  ~PDFDocument() override;

  uint32_t GetPageCount() const override;
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale,
                  DocumentCore::PageBitmap &out) override;

private:
  std::unique_ptr<poppler::document> m_Document;
  // Read once in the constructor: the viewer asks for every page's size to
  // lay out the document, often every frame.
  std::vector<DocumentCore::PageSize> m_PageSizes;
};

} // namespace PDF
