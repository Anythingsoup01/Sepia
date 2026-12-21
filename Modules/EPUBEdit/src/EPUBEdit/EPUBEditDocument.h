#pragma once

#include "DocumentCore/Edit.h"
#include "DocumentCore/FlowText.h"
#include "DocumentCore/Module.h"
#include "EPUBEdit/EditBook.h"

#include <memory>

namespace EPUBEdit {

// The edit module's document: an EditBook behind the app's interfaces.
// E-books are edited as text that flows (IFlowText), with highlights and
// notes kept by the app as when viewing; what's for fixed pages (moving
// pages, forms, text boxes...) isn't offered.
class EPUBEditDocument : public DocumentCore::IEditableDocument,
                         public DocumentCore::IFlowText {
public:
  explicit EPUBEditDocument(std::unique_ptr<EditBook> book) : m_Book(std::move(book)) {}

  // IDocument
  uint32_t GetPageCount() const override { return m_Book->GetPageCount(); }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override {
    return m_Book->GetPageSize(index);
  }
  bool RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) override {
    return m_Book->RenderPage(index, scale, out);
  }
  bool GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) override {
    return m_Book->GetPageText(index, out);
  }
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override {
    return m_Book->GetLinks(out);
  }
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override {
    return m_Book->GetOutline(out);
  }
  bool LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                       std::string &error) override {
    return m_Book->LoadAnnotations(out, error);
  }
  bool KeepsAnnotations() const override { return m_Book->KeepsAnnotations(); }
  bool SaveAnnotations(const std::vector<DocumentCore::Annotation> &annotations,
                       std::string &error) override {
    return m_Book->SaveAnnotations(annotations, error);
  }
  void PlaceAnnotations(std::vector<DocumentCore::Annotation> &annotations) override {
    m_Book->PlaceAnnotations(annotations);
  }

  // IEditableDocument
  DocumentCore::IFlowText *AsFlowText() override { return this; }
  uint32_t GetEditFeatures() const override {
    return DocumentCore::EditFeature_Highlights | DocumentCore::EditFeature_Notes |
           DocumentCore::EditFeature_Markup | DocumentCore::EditFeature_FlowText |
           DocumentCore::EditFeature_Book;
  }
  bool DeletePages(const std::vector<uint32_t> &, DocumentCore::PageMap &,
                   std::string &error) override {
    return Unsupported(error);
  }
  bool RotatePages(const std::vector<uint32_t> &, int, std::string &error) override {
    return Unsupported(error);
  }
  bool MovePages(const std::vector<uint32_t> &, uint32_t, DocumentCore::PageMap &,
                 std::string &error) override {
    return Unsupported(error);
  }
  bool InsertBlankPages(uint32_t, uint32_t, DocumentCore::PageSize,
                        DocumentCore::PageMap &, std::string &error) override {
    return Unsupported(error);
  }
  bool InsertPagesFrom(const std::filesystem::path &, uint32_t, DocumentCore::PageMap &,
                       std::string &error) override {
    return Unsupported(error);
  }
  bool ExtractPages(const std::vector<DocumentCore::PageGroup> &,
                    const std::vector<DocumentCore::Annotation> &,
                    std::string &error) override {
    return Unsupported(error);
  }
  void GetForm(std::vector<DocumentCore::FormField> &fields,
               std::vector<DocumentCore::FormWidget> &widgets) override {
    fields.clear();
    widgets.clear();
  }
  bool SetFieldValue(uint32_t, const std::string &, std::string &error) override {
    return Unsupported(error);
  }
  void GetPageItems(std::vector<DocumentCore::PageItem> &items) override { items.clear(); }
  bool AddText(const DocumentCore::PageItem &, std::string &error) override {
    return Unsupported(error);
  }
  bool AddImage(uint32_t, float, float, const std::filesystem::path &, float,
                std::string &error) override {
    return Unsupported(error);
  }
  bool UpdatePageItem(uint32_t, const DocumentCore::PageItem &,
                      std::string &error) override {
    return Unsupported(error);
  }
  bool RemovePageItem(uint32_t, std::string &error) override { return Unsupported(error); }
  bool ConvertPageText(uint32_t, const std::vector<DocumentCore::Rect> &,
                       const std::string &, DocumentCore::TextAlign, uint32_t &,
                       std::string &error) override {
    return Unsupported(error);
  }
  bool ApplyRedactions(const std::vector<DocumentCore::Redaction> &, uint32_t,
                       std::string &error) override {
    return Unsupported(error);
  }
  bool AddTextLayers(const std::vector<DocumentCore::PageWords> &,
                     std::string &error) override {
    return Unsupported(error);
  }
  bool CanUndo() const override { return m_Book->CanUndo(); }
  bool CanRedo() const override { return m_Book->CanRedo(); }
  bool Undo(std::string &error) override { return m_Book->Undo(error); }
  bool Redo(std::string &error) override { return m_Book->Redo(error); }
  bool IsModified() const override { return m_Book->IsModified(); }
  const std::filesystem::path &GetPath() const override { return m_Book->GetPath(); }
  bool Save(const std::filesystem::path &path,
            const std::vector<DocumentCore::Annotation> &annotations,
            std::string &error) override {
    return m_Book->Save(path, annotations, false, error);
  }
  bool SaveCopy(const std::filesystem::path &path,
                const std::vector<DocumentCore::Annotation> &annotations,
                std::string &error) override {
    return m_Book->Save(path, annotations, true, error);
  }

  // IFlowText
  bool PositionAt(uint32_t page, DocumentCore::Point point,
                  DocumentCore::TextPosition &out) override {
    return m_Book->PositionAt(page, point, out);
  }
  bool CaretAt(DocumentCore::TextPosition at, uint32_t &page,
               DocumentCore::Rect &caret) override {
    return m_Book->CaretAt(at, page, caret);
  }
  DocumentCore::TextPosition Move(DocumentCore::TextPosition from,
                                  DocumentCore::CaretMove move, float x) override {
    return m_Book->Move(from, move, x);
  }
  void RangeRects(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                  std::vector<DocumentCore::PageRect> &out) override {
    m_Book->Rects(from, to, out);
  }
  std::string GetText(DocumentCore::TextPosition from,
                      DocumentCore::TextPosition to) override {
    return m_Book->GetText(from, to);
  }
  DocumentCore::FlowStyle StyleAt(DocumentCore::TextPosition at) override {
    return m_Book->StyleAt(at);
  }
  bool Replace(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
               const std::string &text, bool typing, DocumentCore::TextPosition &caret,
               bool &newStep, std::string &error) override {
    return m_Book->Replace(from, to, text, typing, caret, newStep, error);
  }
  bool SetParagraphKind(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                        DocumentCore::ParagraphKind kind, std::string &error) override {
    return m_Book->SetParagraphKind(from, to, kind, error);
  }
  bool SetAlignment(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                    DocumentCore::TextAlign align, std::string &error) override {
    return m_Book->SetAlignment(from, to, align, error);
  }
  bool SetBold(DocumentCore::TextPosition from, DocumentCore::TextPosition to, bool bold,
               std::string &error) override {
    return m_Book->SetBold(from, to, bold, error);
  }
  bool SetItalic(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                 bool italic, std::string &error) override {
    return m_Book->SetItalic(from, to, italic, error);
  }
  bool StartChapter(DocumentCore::TextPosition at, std::string &error) override {
    return m_Book->StartChapter(at, error);
  }
  bool Clean(DocumentCore::Cleanup what, size_t &changed, std::string &error) override {
    return m_Book->Clean(what, changed, error);
  }
  DocumentCore::BookInfo GetInfo() override { return m_Book->GetInfo(); }
  bool SetInfo(const DocumentCore::BookInfo &info, std::string &error) override {
    return m_Book->SetInfo(info, error);
  }
  uint64_t GetStepCount() const override { return m_Book->GetStepCount(); }

private:
  static bool Unsupported(std::string &error) {
    error = "E-books are edited as text: this can't be done to one";
    return false;
  }
  std::unique_ptr<EditBook> m_Book;
};

class EPUBEditModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "EPUB"; }
  bool CanOpen(const std::filesystem::path &path) const override {
    return EPUB::EPUBModule::LooksLikeEpub(path);
  }
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
  void SetDataFolder(const std::filesystem::path &folder) override {
    m_DataFolder = folder;
  }

private:
  std::filesystem::path m_DataFolder;
};

} // namespace EPUBEdit
