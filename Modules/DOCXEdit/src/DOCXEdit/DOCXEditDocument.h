#pragma once

#include "DocumentCore/Edit.h"
#include "DocumentCore/FlowText.h"
#include "DocumentCore/Module.h"
#include "DOCXEdit/EditDocument.h"

#include <memory>

namespace DOCXEdit {

// The edit module's document: an EditDocument behind the app's interfaces.
// Word documents are edited as text that flows (IFlowText); what's for
// fixed pages (moving pages, forms, text boxes...) and for books
// (chapters, clean-ups) isn't offered.
class DOCXEditDocument : public DocumentCore::IEditableDocument,
                         public DocumentCore::IFlowText {
public:
  explicit DOCXEditDocument(std::unique_ptr<EditDocument> doc) : m_Book(std::move(doc)) {}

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
  // IEditableDocument
  DocumentCore::IFlowText *AsFlowText() override { return this; }
  uint32_t GetEditFeatures() const override {
    return DocumentCore::EditFeature_FlowText;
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
    (void)annotations;
    return m_Book->Save(path, false, error);
  }
  bool SaveCopy(const std::filesystem::path &path,
                const std::vector<DocumentCore::Annotation> &annotations,
                std::string &error) override {
    (void)annotations;
    return m_Book->Save(path, true, error);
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
  bool StartChapter(DocumentCore::TextPosition, std::string &error) override {
    return Unsupported(error);
  }
  bool Clean(DocumentCore::Cleanup, size_t &changed, std::string &error) override {
    changed = 0;
    return Unsupported(error);
  }
  DocumentCore::BookInfo GetInfo() override { return {}; }
  bool SetInfo(const DocumentCore::BookInfo &, std::string &error) override {
    return Unsupported(error);
  }
  uint64_t GetStepCount() const override { return m_Book->GetStepCount(); }

private:
  static bool Unsupported(std::string &error) {
    error = "Word documents are edited as text: this can't be done to one";
    return false;
  }
  std::unique_ptr<EditDocument> m_Book;
};

class DOCXEditModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "Word"; }
  bool CanOpen(const std::filesystem::path &path) const override {
    return DOCX::DOCXModule().CanOpen(path);
  }
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
  std::vector<DocumentCore::DocumentTemplate> GetTemplates() const override;
  DocumentCore::OpenResult Create(const DocumentCore::NewDocument &spec) override;
};

} // namespace DOCXEdit
