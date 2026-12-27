#pragma once

#include "DocumentCore/Edit.h"
#include "DocumentCore/Module.h"
#include "DocumentCore/Zip.h"
#include "PPTX/PPTXDocument.h"
#include "PPTXEdit/SlideDeck.h"
#include "PPTXEdit/SlideShapes.h"
#include "PPTXEdit/SlideText.h"

#include <filesystem>
#include <memory>
#include <string>

namespace PPTXEdit {

// A presentation opened for editing. It is drawn by the view module's
// PPTXDocument, compiled in. The text on its slides can be changed
// (SlideText), which slides there are (SlideDeck), and the shapes on them
// (SlideShapes). Saving writes the parts that were changed, and copies every
// other one as it is stored.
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

  bool HasPageNotes() const override { return true; }
  std::string GetPageNotes(uint32_t index) override { return m_Slides->GetPageNotes(index); }

  uint32_t GetEditFeatures() const override {
    return DocumentCore::EditFeature_FlowText | DocumentCore::EditFeature_RichText | DocumentCore::EditFeature_Slides |
           DocumentCore::EditFeature_Pages | DocumentCore::EditFeature_Tables;
  }
  DocumentCore::IFlowText *AsFlowText() override { return m_Text.get(); }
  DocumentCore::ISlideShapes *AsSlideShapes() override { return m_Shapes.get(); }
  bool DeletePages(const std::vector<uint32_t> &pages, DocumentCore::PageMap &map,
                   std::string &error) override {
    return m_Deck->Delete(pages, map, error);
  }
  bool DuplicatePages(const std::vector<uint32_t> &pages, DocumentCore::PageMap &map,
                      std::string &error) override {
    return m_Deck->Duplicate(pages, map, error);
  }
  std::vector<std::string> GetSlideLayouts(uint32_t at) override { return m_Deck->Layouts(at); }
  bool InsertSlide(uint32_t at, int layout, DocumentCore::PageMap &map,
                   std::string &error) override {
    return m_Deck->Insert(at, 1, layout, map, error);
  }
  bool RotatePages(const std::vector<uint32_t> &, int, std::string &error) override {
    return Unsupported(error);
  }
  bool MovePages(const std::vector<uint32_t> &pages, uint32_t before, DocumentCore::PageMap &map,
                 std::string &error) override {
    return m_Deck->Move(pages, before, map, error);
  }
  // Slides are all the presentation's size.
  bool InsertBlankPages(uint32_t at, uint32_t count, DocumentCore::PageSize,
                        DocumentCore::PageMap &map, std::string &error) override {
    return m_Deck->Insert(at, count, -1, map, error);
  }
  bool InsertPagesFrom(const std::filesystem::path &, uint32_t, DocumentCore::PageMap &,
                       std::string &error) override {
    return Unsupported(error);
  }
  bool ExtractPages(const std::vector<DocumentCore::PageGroup> &groups,
                    const std::vector<DocumentCore::Annotation> &annotations,
                    std::string &error) override;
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
  bool CanUndo() const override { return m_Text->CanUndo(); }
  bool CanRedo() const override { return m_Text->CanRedo(); }
  bool Undo(std::string &error) override { return m_Text->Undo(error); }
  bool Redo(std::string &error) override { return m_Text->Redo(error); }
  bool IsModified() const override { return m_Text->IsModified(); }
  const std::filesystem::path &GetPath() const override { return m_Path; }
  bool Save(const std::filesystem::path &path,
            const std::vector<DocumentCore::Annotation> &annotations,
            std::string &error) override {
    (void)annotations;
    if (!Write(path, error))
      return false;
    m_Path = path;
    m_Text->MarkSaved();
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
    error = "Presentations can't be changed that way yet";
    return false;
  }
  // Every part of the package to path, changed slides as they are now and
  // the rest as they're stored (by way of a file beside it, renamed over
  // it at the end).
  bool Write(const std::filesystem::path &path, std::string &error) const;

  std::unique_ptr<PPTX::PPTXDocument> m_Slides;
  std::unique_ptr<SlideText> m_Text;
  std::unique_ptr<SlideDeck> m_Deck;
  std::unique_ptr<SlideShapes> m_Shapes;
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
