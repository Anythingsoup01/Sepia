#pragma once

#include "DocumentCore/Edit.h"
#include "DocumentCore/Module.h"
#include "PDF/PDFDocument.h"
#include "PDF/PDFAnnotations.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class QPDF;

namespace PDFEdit {

// A PDF opened for editing. Its state is the PDF's bytes in memory: qpdf
// parses them to edit, and the view module's PDFDocument (Poppler) renders
// from them. An edit changes the qpdf copy, writes new bytes and reloads
// both, so what is drawn is always exactly what would be saved. Undo keeps
// earlier versions' bytes.
//
// Neither reads the file on disk after opening, so saving over it is safe.
//
// Highlights and notes are taken out of the working copy when it opens, for
// the viewer to edit and draw, and written back into the file on saving.
// Annotations from an older sidecar file are moved into the PDF the same way.
class PDFEditDocument : public DocumentCore::IEditableDocument {
public:
  static std::unique_ptr<PDFEditDocument>
  Open(const std::filesystem::path &path, DocumentCore::OpenError &error,
       const std::string &password = {});
  // A new document, from a template or by combining files; not yet saved
  // anywhere. Error, and message where there's more to say, on failure.
  static std::unique_ptr<PDFEditDocument>
  Create(const DocumentCore::NewDocument &spec, DocumentCore::OpenError &error,
         std::string &message);
  ~PDFEditDocument() override;

  // IDocument, from the view side
  uint32_t GetPageCount() const override;
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale,
                  DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index,
                   std::vector<DocumentCore::TextWord> &out) override;
  bool LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                       std::string &error) override;
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override;
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override;

  // IEditableDocument
  uint32_t GetEditFeatures() const override;

  bool DeletePages(const std::vector<uint32_t> &pages,
                   DocumentCore::PageMap &map, std::string &error) override;
  bool RotatePages(const std::vector<uint32_t> &pages, int degrees,
                   std::string &error) override;
  bool MovePages(const std::vector<uint32_t> &pages, uint32_t before,
                 DocumentCore::PageMap &map, std::string &error) override;
  bool InsertBlankPages(uint32_t at, uint32_t count,
                        DocumentCore::PageSize size,
                        DocumentCore::PageMap &map,
                        std::string &error) override;
  bool InsertPagesFrom(const std::filesystem::path &source, uint32_t at,
                       DocumentCore::PageMap &map,
                       std::string &error) override;

  bool ExtractPages(const std::vector<DocumentCore::PageGroup> &groups,
                    const std::vector<DocumentCore::Annotation> &annotations,
                    std::string &error) override;

  void GetForm(std::vector<DocumentCore::FormField> &fields,
               std::vector<DocumentCore::FormWidget> &widgets) override;
  bool SetFieldValue(uint32_t field, const std::string &value,
                     std::string &error) override;

  void GetPageItems(std::vector<DocumentCore::PageItem> &items) override;
  bool AddText(const DocumentCore::PageItem &item, std::string &error) override;
  bool AddImage(uint32_t page, float x, float y,
                const std::filesystem::path &file, float width,
                std::string &error) override;
  bool UpdatePageItem(uint32_t index, const DocumentCore::PageItem &item,
                      std::string &error) override;
  bool RemovePageItem(uint32_t index, std::string &error) override;
  bool ConvertPageText(uint32_t page,
                       const std::vector<DocumentCore::Rect> &words,
                       const std::string &text, DocumentCore::TextAlign align,
                       uint32_t &index, std::string &error) override;

  bool ApplyRedactions(const std::vector<DocumentCore::Redaction> &redactions,
                       uint32_t color, std::string &error) override;
  bool AddTextLayers(const std::vector<DocumentCore::PageWords> &pages,
                     std::string &error) override;

  bool CanUndo() const override { return !m_Undo.empty(); }
  bool CanRedo() const override { return !m_Redo.empty(); }
  bool Undo(std::string &error) override;
  bool Redo(std::string &error) override;

  // Sidecar annotations count as a change until saved into the PDF.
  bool IsModified() const override {
    return m_Bytes != m_Saved || m_SidecarPending;
  }
  const std::filesystem::path &GetPath() const override { return m_Path; }
  bool Save(const std::filesystem::path &path,
            const std::vector<DocumentCore::Annotation> &annotations,
            std::string &error) override;
  bool SaveCopy(const std::filesystem::path &path,
                const std::vector<DocumentCore::Annotation> &annotations,
                std::string &error) override;

private:
  using Bytes = std::shared_ptr<const std::string>;

  PDFEditDocument() = default;

  // Makes bytes the current state: parses them with qpdf and Poppler.
  bool Load(Bytes bytes, std::string &error);
  // Runs edit on the qpdf copy as one undo step. If map is given, it is
  // filled with where each page went. On failure nothing changes.
  bool Edit(const std::function<void(QPDF &)> &edit,
            DocumentCore::PageMap *map, std::string &error);
  void TrimUndo();
  // Takes the annotations out of the working copy, and reads the sidecar
  // (a new document has none).
  void LoadAnnotationsOnOpen(bool sidecar = true);
  // The working copy with these annotations written into it, for saving.
  Bytes WithAnnotations(const std::vector<DocumentCore::Annotation> &annotations);
  // The words under each highlight read from the PDF, for the viewer.
  void FillQuotes();
  static Bytes Write(QPDF &pdf);

private:
  std::filesystem::path m_Path;
  // What it was opened with, if encrypted: every copy written keeps the
  // encryption, so each one read needs it.
  std::string m_Password;

  // Members that read from bytes come after them, so they go first.
  Bytes m_Bytes; // The current state
  Bytes m_Saved; // What is on disk, to tell if there are changes
  std::unique_ptr<QPDF> m_Pdf;              // Reads from m_Bytes
  std::unique_ptr<PDF::PDFDocument> m_View; // Reads from m_Bytes

  std::vector<Bytes> m_Undo; // Oldest first
  std::vector<Bytes> m_Redo;

  // Annotations as opened, and what saving keeps of those from the PDF.
  std::vector<DocumentCore::Annotation> m_Annotations;
  std::vector<PDF::Annotations::Source> m_Sources;
  bool m_SidecarPending = false; // Sidecar annotations not in the PDF yet
  std::string m_SidecarError;    // Set if the sidecar couldn't be read
};

} // namespace PDFEdit
