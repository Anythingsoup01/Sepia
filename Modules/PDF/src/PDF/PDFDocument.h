#pragma once

#include "DocumentCore/Module.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace poppler {
class document;
class page;
} // namespace poppler

namespace PDF {

// A PDF opened with poppler-cpp, for viewing. Poppler reads the file on
// demand, so opening costs the cross reference table and page tree, not the
// page contents. The edit module builds on it (PDFEditDocument).
class PDFDocument : public DocumentCore::IDocument {
public:
  // True if the file has a PDF header. Doesn't parse it.
  static bool HasPDFHeader(const std::filesystem::path &path);
  // Opens path; null with error set if it can't be.
  // password is for an encrypted file; empty for none.
  static std::unique_ptr<PDFDocument> Open(const std::filesystem::path &path,
                                           DocumentCore::OpenError &error,
                                           const std::string &password = {});
  // Opens a PDF held in memory, which the document keeps alive. path is
  // where it came from, for its annotations.
  static std::unique_ptr<PDFDocument>
  OpenMemory(std::shared_ptr<const std::string> data,
             const std::filesystem::path &path, DocumentCore::OpenError &error,
             const std::string &password = {});

  // Takes ownership of doc, which must be unlocked and have at least one page.
  // keepAlive holds whatever doc reads from, if it reads from memory.
  PDFDocument(poppler::document *doc, std::filesystem::path path,
              std::shared_ptr<const void> keepAlive = nullptr);
  ~PDFDocument() override;

  const std::filesystem::path &GetPath() const { return m_Path; }

  uint32_t GetPageCount() const override;
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale,
                  DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index,
                   std::vector<DocumentCore::TextWord> &out) override;
  // The file's highlights and notes (read on Open), and any kept beside it
  // (DocumentCore::AnnotationFile) from before they were saved in the PDF.
  bool LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                       std::string &error) override;
  // Read with qpdf the first time either is asked for.
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override;
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override;

private:
  // Reads the highlights and notes in the file at path into out, and returns
  // the file without them; null if it has none, or qpdf can't read it.
  static std::shared_ptr<const std::string>
  TakeAnnotations(const std::filesystem::path &path,
                  const std::string &password,
                  std::vector<DocumentCore::Annotation> &out);

  void ReadNavigation();

  // Declared first, so it outlives m_Document, which reads from it.
  std::shared_ptr<const void> m_KeepAlive;
  std::unique_ptr<poppler::document> m_Document;
  std::filesystem::path m_Path;
  // Read once in the constructor: the viewer asks for every page's size to
  // lay out the document, often every frame.
  std::vector<DocumentCore::PageSize> m_PageSizes;
  // Taken out of the file on Open; drawn by the viewer.
  std::vector<DocumentCore::Annotation> m_FileAnnotations;
  // What it was opened from, when that was memory rather than m_Path.
  std::shared_ptr<const std::string> m_Bytes;
  std::string m_Password; // To read it again with qpdf
  bool m_NavigationRead = false;
  std::vector<DocumentCore::PageLink> m_Links;
  std::vector<DocumentCore::OutlineItem> m_Outline;
};

} // namespace PDF
