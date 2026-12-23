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
    return DocumentCore::EditFeature_FlowText | DocumentCore::EditFeature_RichText |
           DocumentCore::EditFeature_Tables | DocumentCore::EditFeature_Pictures |
           DocumentCore::EditFeature_Stories | DocumentCore::EditFeature_PageSetup |
           DocumentCore::EditFeature_Links | DocumentCore::EditFeature_Charts |
           DocumentCore::EditFeature_Review | DocumentCore::EditFeature_Contents;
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
  bool SetTextFormat(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                     const DocumentCore::TextFormat &format, std::string &error) override {
    return m_Book->SetTextFormat(from, to, format, error);
  }
  bool ClearFormatting(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                       std::string &error) override {
    return m_Book->ClearFormatting(from, to, error);
  }
  std::vector<std::string> GetParagraphStyles() override { return m_Book->ParagraphStyles(); }
  bool SetParagraphStyle(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                         const std::string &style, std::string &error) override {
    return m_Book->SetParagraphStyle(from, to, style, error);
  }
  bool SetParagraphFormat(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                          const DocumentCore::ParagraphFormat &format,
                          std::string &error) override {
    return m_Book->SetParagraphFormat(from, to, format, error);
  }
  bool ChangeIndent(DocumentCore::TextPosition from, DocumentCore::TextPosition to, int steps,
                    std::string &error) override {
    return m_Book->ChangeIndent(from, to, steps, error);
  }
  bool InsertBreak(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                   DocumentCore::FlowBreak what, DocumentCore::TextPosition &caret,
                   std::string &error) override {
    return m_Book->InsertBreak(from, to, what, caret, error);
  }
  bool TableAt(DocumentCore::TextPosition at, DocumentCore::TableCell &out) override {
    return m_Book->TableAt(at, out);
  }
  bool CellText(DocumentCore::TextPosition at, int step, DocumentCore::TextPosition &start,
                DocumentCore::TextPosition &end) override {
    return m_Book->CellText(at, step, start, end);
  }
  bool InsertTable(DocumentCore::TextPosition at, uint32_t rows, uint32_t columns,
                   DocumentCore::TextPosition &caret, std::string &error) override {
    return m_Book->InsertTable(at, rows, columns, caret, error);
  }
  bool EditTable(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                 DocumentCore::TableEdit what, DocumentCore::TextPosition &caret,
                 std::string &error) override {
    return m_Book->EditTable(from, to, what, caret, error);
  }
  bool SetCellShading(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                      std::optional<uint32_t> color, std::string &error) override {
    return m_Book->SetCellShading(from, to, color, error);
  }
  bool InsertPicture(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                     const std::string &path, DocumentCore::TextPosition &caret,
                     std::string &error) override {
    return m_Book->InsertPicture(from, to, path, caret, error);
  }
  bool PictureAt(DocumentCore::TextPosition at, float &width, float &height) override {
    return m_Book->PictureAt(at, width, height);
  }
  bool SetPictureSize(DocumentCore::TextPosition at, float width, float height,
                      std::string &error) override {
    return m_Book->SetPictureSize(at, width, height, error);
  }
  bool InsertNote(DocumentCore::TextPosition at, bool endnote, DocumentCore::TextPosition &caret,
                  std::string &error) override {
    return m_Book->InsertNote(at, endnote, caret, error);
  }
  void SetShowBreaks(bool on) override { m_Book->ShowBreaks(on); }
  bool DeleteNote(DocumentCore::TextPosition at, bool onlyEmpty, DocumentCore::TextPosition &caret,
                  std::string &error) override {
    return m_Book->DeleteNote(at, onlyEmpty, caret, error);
  }
  bool GoToHeader(DocumentCore::TextPosition at, bool footer, DocumentCore::TextPosition &caret,
                  std::string &error) override {
    return m_Book->GoToHeader(at, footer, caret, error);
  }
  bool InsertField(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                   DocumentCore::FlowField what, DocumentCore::TextPosition &caret,
                   std::string &error) override {
    return m_Book->InsertField(from, to, what, caret, error);
  }
  bool InsertChart(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                   DocumentCore::ChartType type, DocumentCore::TextPosition &caret,
                   std::string &error) override {
    return m_Book->InsertChart(from, to, type, caret, error);
  }
  bool ChartAt(DocumentCore::TextPosition at, DocumentCore::ChartData &out) override {
    return m_Book->ChartAt(at, out);
  }
  bool SetChartData(DocumentCore::TextPosition at, const DocumentCore::ChartData &data,
                    std::string &error) override {
    return m_Book->SetChartData(at, data, error);
  }
  bool LinkAt(DocumentCore::TextPosition at, std::string &target, DocumentCore::TextPosition &start,
              DocumentCore::TextPosition &end) override {
    return m_Book->LinkAt(at, target, start, end);
  }
  bool SetLink(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
               const std::string &target, std::string &error) override {
    return m_Book->SetLink(from, to, target, error);
  }
  bool ReplaceAll(const std::string &find, const std::string &with, bool matchCase,
                  uint32_t &count, std::string &error) override {
    return m_Book->ReplaceAll(find, with, matchCase, count, error);
  }
  bool GetPageSetup(DocumentCore::TextPosition at, DocumentCore::PageSetup &out) override {
    return m_Book->GetPageSetup(at, out);
  }
  bool SetPageSetup(DocumentCore::TextPosition from, DocumentCore::TextPosition to, bool everywhere,
                    const DocumentCore::PageSetup &setup, std::string &error) override {
    return m_Book->SetPageSetup(from, to, everywhere, setup, error);
  }
  bool GetChanges(std::vector<DocumentCore::FlowChange> &out) override {
    return m_Book->GetChanges(out);
  }
  bool IsTrackingChanges() override { return m_Book->IsTrackingChanges(); }
  bool SetTrackChanges(bool on, const std::string &author, std::string &error) override {
    return m_Book->SetTrackChanges(on, author, error);
  }
  bool ResolveChanges(DocumentCore::TextPosition from, DocumentCore::TextPosition to, bool accept,
                      bool all, uint32_t &count, std::string &error) override {
    return m_Book->ResolveChanges(from, to, accept, all, count, error);
  }
  bool GetComments(std::vector<DocumentCore::FlowComment> &out) override {
    return m_Book->GetComments(out);
  }
  bool AddComment(DocumentCore::TextPosition from, DocumentCore::TextPosition to,
                  const std::string &text, const std::string &author,
                  std::string &error) override {
    return m_Book->AddComment(from, to, text, author, error);
  }
  bool SetCommentText(uint32_t index, const std::string &text, std::string &error) override {
    return m_Book->SetCommentText(index, text, error);
  }
  bool DeleteComment(uint32_t index, std::string &error) override {
    return m_Book->DeleteComment(index, error);
  }
  bool InsertContents(DocumentCore::TextPosition at, DocumentCore::TextPosition &caret,
                      std::string &error) override {
    return m_Book->InsertContents(at, caret, error);
  }
  bool UpdateContents(uint32_t &count, std::string &error) override {
    return m_Book->UpdateContents(count, error);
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
