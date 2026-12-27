#pragma once

#include "DocumentCore/Edit.h"
#include "DocumentCore/Module.h"
#include "DocumentCore/Zip.h"
#include "PPTX/PPTXDocument.h"

#include <filesystem>
#include <memory>
#include <string>

namespace PPTXEdit {

// A presentation opened for editing. It is drawn by the view module's
// PPTXDocument, compiled in. Nothing in it can be changed yet (the slides
// come with stage 6), but it can be made from a template and saved: every
// part is copied as it is stored.
class PPTXEditDocument : public DocumentCore::IEditableDocument {
public:
  static std::unique_ptr<PPTXEditDocument> Open(const std::filesystem::path &path,
                                                DocumentCore::OpenError &error,
                                                std::string &message);
  // A new presentation from a template (see Templates::Build), not saved
  // anywhere yet.
  static std::unique_ptr<PPTXEditDocument> Create(const DocumentCore::NewDocument &spec,
                                                  DocumentCore::OpenError &error,
                                                  std::string &message);

  uint32_t GetPageCount() const override { return m_Slides->GetPageCount(); }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override {
    return m_Slides->GetPageSize(index);
  }
  bool RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) override {
    return m_Slides->RenderPage(index, scale, out);
  }
  bool GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) override {
    return m_Slides->GetPageText(index, out);
  }
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override {
    return m_Slides->GetLinks(out);
  }
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override {
    return m_Slides->GetOutline(out);
  }

  uint32_t GetEditFeatures() const override { return 0; }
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
  bool InsertBlankPages(uint32_t, uint32_t, DocumentCore::PageSize, DocumentCore::PageMap &,
                        std::string &error) override {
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
  bool CanUndo() const override { return false; }
  bool CanRedo() const override { return false; }
  bool Undo(std::string &error) override { return Unsupported(error); }
  bool Redo(std::string &error) override { return Unsupported(error); }
  bool IsModified() const override { return false; }
  const std::filesystem::path &GetPath() const override { return m_Path; }
  bool Save(const std::filesystem::path &path,
            const std::vector<DocumentCore::Annotation> &annotations,
            std::string &error) override {
    (void)annotations;
    if (!Write(path, error))
      return false;
    m_Path = path;
    return true;
  }
  bool SaveCopy(const std::filesystem::path &path,
                const std::vector<DocumentCore::Annotation> &annotations,
                std::string &error) override {
    (void)annotations;
    return Write(path, error);
  }

private:
  PPTXEditDocument() = default;
  static bool Unsupported(std::string &error) {
    error = "Presentations can't be changed here yet";
    return false;
  }
  // Every part of the package, as it's stored, to path (by way of a file
  // beside it, renamed over it at the end).
  bool Write(const std::filesystem::path &path, std::string &error) const;

  std::unique_ptr<PPTX::PPTXDocument> m_Slides;
  // The file it came from, kept open: a new presentation's file is gone
  // from the disk straight away, and saving over the file it came from
  // still reads the one that was opened.
  DocumentCore::Zip m_Zip;
  std::filesystem::path m_Path;
};

class PPTXEditModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "PowerPoint"; }
  bool CanOpen(const std::filesystem::path &path) const override {
    return PPTX::PPTXModule().CanOpen(path);
  }
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
  std::vector<DocumentCore::DocumentTemplate> GetTemplates() const override;
  DocumentCore::OpenResult Create(const DocumentCore::NewDocument &spec) override;
};

} // namespace PPTXEdit
