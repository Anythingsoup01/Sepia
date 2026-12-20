#include "PDFEdit/PDFEditDocument.h"

#include "DocumentCore/AnnotationFile.h"

namespace PDFEdit {

PDFEditDocument::PDFEditDocument(std::unique_ptr<PDF::PDFDocument> document)
    : m_Document(std::move(document)) {}

uint32_t PDFEditDocument::GetPageCount() const {
  return m_Document->GetPageCount();
}

DocumentCore::PageSize PDFEditDocument::GetPageSize(uint32_t index) const {
  return m_Document->GetPageSize(index);
}

bool PDFEditDocument::RenderPage(uint32_t index, float scale,
                                 DocumentCore::PageBitmap &out) {
  return m_Document->RenderPage(index, scale, out);
}

bool PDFEditDocument::GetPageText(uint32_t index,
                                  std::vector<DocumentCore::TextWord> &out) {
  return m_Document->GetPageText(index, out);
}

bool PDFEditDocument::LoadAnnotations(
    std::vector<DocumentCore::Annotation> &out, std::string &error) {
  return m_Document->LoadAnnotations(out, error);
}

uint32_t PDFEditDocument::GetEditFeatures() const {
  return DocumentCore::EditFeature_Highlights | DocumentCore::EditFeature_Notes;
}

bool PDFEditDocument::SaveAnnotations(
    const std::vector<DocumentCore::Annotation> &annotations,
    std::string &error) {
  // Beside the file until this module can write PDF annotations itself.
  return DocumentCore::AnnotationFile::Save(
      DocumentCore::AnnotationFile::For(m_Document->GetPath()), annotations,
      error);
}

} // namespace PDFEdit
