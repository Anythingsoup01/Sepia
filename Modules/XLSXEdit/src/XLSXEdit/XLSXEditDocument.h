#pragma once

#include "DocumentCore/Edit.h"
#include "DocumentCore/Module.h"
#include "XLSX/XLSXDocument.h"
#include "XLSXEdit/CellEdit.h"

#include <filesystem>
#include <memory>
#include <string>

namespace XLSXEdit {

// A workbook opened for editing. It is read, worked out and drawn by the
// view module's XLSXDocument, compiled in; its cells can be changed
// (CellEdit). Saving writes the parts that were changed (ChangesOf), and
// copies every other one as it is stored.
class XLSXEditDocument : public DocumentCore::IEditableDocument {
public:
  static std::unique_ptr<XLSXEditDocument> Open(const std::filesystem::path &path, DocumentCore::OpenError &error,
                                                std::string &message);
  // A new workbook from a template (see Templates::Build), not saved
  // anywhere yet.
  static std::unique_ptr<XLSXEditDocument> Create(const DocumentCore::NewDocument &spec, DocumentCore::OpenError &error,
                                                  std::string &message);

  uint32_t GetPageCount() const override { return m_Book->GetPageCount(); }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override { return m_Book->GetPageSize(index); }
  bool RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) override {
    return m_Book->RenderPage(index, scale, out);
  }
  bool GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) override {
    return m_Book->GetPageText(index, out);
  }
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override { return m_Book->GetOutline(out); }
  DocumentCore::IGrid *AsGrid() override { return m_Book.get(); }

  uint32_t GetEditFeatures() const override { return DocumentCore::EditFeature_Cells; }
  DocumentCore::IGridEdit *AsGridEdit() override { return m_Cells.get(); }
  bool DeletePages(const std::vector<uint32_t> &, DocumentCore::PageMap &, std::string &error) override {
    return Unsupported(error);
  }
  bool MovePages(const std::vector<uint32_t> &, uint32_t, DocumentCore::PageMap &, std::string &error) override {
    return Unsupported(error);
  }
  bool InsertBlankPages(uint32_t, uint32_t, DocumentCore::PageSize, DocumentCore::PageMap &,
                        std::string &error) override {
    return Unsupported(error);
  }
  bool ExtractPages(const std::vector<DocumentCore::PageGroup> &, const std::vector<DocumentCore::Annotation> &,
                    std::string &error) override {
    return Unsupported(error);
  }
  bool RotatePages(const std::vector<uint32_t> &, int, std::string &error) override {
    return Unsupported(error);
  }
  bool InsertPagesFrom(const std::filesystem::path &, uint32_t, DocumentCore::PageMap &,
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
  bool UpdatePageItem(uint32_t, const DocumentCore::PageItem &, std::string &error) override {
    return Unsupported(error);
  }
  bool RemovePageItem(uint32_t, std::string &error) override { return Unsupported(error); }
  bool ConvertPageText(uint32_t, const std::vector<DocumentCore::Rect> &, const std::string &,
                       DocumentCore::TextAlign, uint32_t &, std::string &error) override {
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
  bool CanUndo() const override { return m_Cells->CanUndo(); }
  bool CanRedo() const override { return m_Cells->CanRedo(); }
  bool Undo(std::string &error) override {
    error = "There's nothing to undo";
    return m_Cells->Undo();
  }
  bool Redo(std::string &error) override {
    error = "There's nothing to redo";
    return m_Cells->Redo();
  }
  bool IsModified() const override { return m_Cells->IsModified(); }
  const std::filesystem::path &GetPath() const override { return m_Path; }
  bool Save(const std::filesystem::path &path, const std::vector<DocumentCore::Annotation> &annotations,
            std::string &error) override {
    (void)annotations;
    if (!Write(path, error))
      return false;
    m_Path = path;
    m_Cells->MarkSaved();
    return true;
  }
  bool SaveCopy(const std::filesystem::path &path, const std::vector<DocumentCore::Annotation> &annotations,
                std::string &error) override {
    (void)annotations;
    return Write(path, error);
  }

private:
  XLSXEditDocument() = default;
  static bool Unsupported(std::string &error) {
    error = "Workbooks can't be changed that way yet";
    return false;
  }
  // Every part of the package to path, changed ones as they are now and the
  // rest as they're stored (by way of a file beside it, renamed over it at
  // the end).
  bool Write(const std::filesystem::path &path, std::string &error) const;

  std::unique_ptr<XLSX::XLSXDocument> m_Book;
  std::unique_ptr<CellEdit> m_Cells;
  std::filesystem::path m_Path;
};

class XLSXEditModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "Excel"; }
  bool CanOpen(const std::filesystem::path &path) const override { return XLSX::XLSXModule().CanOpen(path); }
  DocumentCore::OpenResult Open(const std::filesystem::path &path, const std::string &password) override;
  std::vector<DocumentCore::DocumentTemplate> GetTemplates() const override;
  DocumentCore::OpenResult Create(const DocumentCore::NewDocument &spec) override;
};

} // namespace XLSXEdit
