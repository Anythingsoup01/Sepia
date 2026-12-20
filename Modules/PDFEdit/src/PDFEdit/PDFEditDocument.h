#pragma once

#include "DocumentCore/Edit.h"
#include "PDF/PDFDocument.h"

#include <memory>

namespace PDFEdit {

// A PDF opened for editing. Viewing (pages, text) is the view module's
// PDFDocument, compiled into this library too; editing is added here, and
// is where PDF specific editing code goes.
class PDFEditDocument : public DocumentCore::IEditableDocument {
public:
  explicit PDFEditDocument(std::unique_ptr<PDF::PDFDocument> document);

  // IDocument, from the view side
  uint32_t GetPageCount() const override;
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale,
                  DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index,
                   std::vector<DocumentCore::TextWord> &out) override;
  bool LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                       std::string &error) override;

  // IEditableDocument
  uint32_t GetEditFeatures() const override;
  bool SaveAnnotations(const std::vector<DocumentCore::Annotation> &annotations,
                       std::string &error) override;

private:
  std::unique_ptr<PDF::PDFDocument> m_Document;
};

} // namespace PDFEdit
