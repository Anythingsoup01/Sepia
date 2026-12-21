#pragma once

#include "DocumentViewer/Document/ModuleLoader.h"
#include "DocumentViewer/Document/RecentDocuments.h"
#include "DocumentViewer/UI/FileDialog.h"
#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/View/StartPage.h"

#include "Ferret/Core/Event/ApplicationEvent.h"
#include "Ferret/Core/Event/Event.h"
#include "Ferret/Core/Event/KeyEvent.h"
#include "Ferret/Layer/Layer.h"

#include <array>
#include <filesystem>
#include <memory>
#include <string>

namespace Ferret {
class DocumentViewerLayer : public Layer {
public:
  // startupPath is opened once the layer is attached; empty opens nothing.
  explicit DocumentViewerLayer(std::filesystem::path startupPath = {});

  virtual void OnAttach() override;
  virtual void OnDetach() override;
  virtual void OnUpdate(float deltaTime) override;
  virtual void OnUIRender() override;
  virtual void OnEvent(Event &event) override;

  bool OnKeyPressedEvent(KeyPressedEvent &e);

  // These do it straight away, losing unsaved changes; the Request versions
  // below ask first.
  void OpenDocument(const std::filesystem::path &path,
                    DocumentViewer::OpenMode mode = DocumentViewer::OpenMode::View);
  void CloseDocument();
  // Edit mode reopens the open document with its format's edit module, and
  // leaving it reopens it with the view module, keeping the place. If the
  // other module can't open it, the document stays open as it was.
  void SetEditMode(bool edit);

  // What the menus and keys call: with unsaved changes, these ask whether to
  // save them first.
  void RequestOpen(const std::filesystem::path &path);
  void RequestClose();
  void RequestEditMode(bool edit);
  void RequestExit();

  bool IsEditMode() const { return m_Document && m_Document->IsEditable(); }
  bool CanEditDocument() const;
  bool IsModified() const { return m_View.IsModified(); }
  // Saves over the document's file; Save As asks where to save a copy, which
  // then becomes the open document.
  bool Save();
  void RequestSaveAs();
  // Shows the Open dialog on the next frame. Safe to call from the menu bar.
  void RequestOpenDialog() { m_OpenDialogRequested = true; }
  bool HasDocument() const { return m_Document != nullptr; }

  DocumentViewer::DocumentView &GetView() { return m_View; }
  bool &ShowPerformance() { return m_ShowPerformance; }
  const DocumentViewer::RecentDocuments &GetRecent() const { return m_Recent; }

private:
  // Something waiting on the unsaved changes question.
  enum class PendingAction { None, Open, Close, LeaveEdit, Exit };
  void ConfirmThen(PendingAction action, std::filesystem::path path = {});
  void Perform(PendingAction action, const std::filesystem::path &path);
  bool SaveAs(const std::filesystem::path &path);
  void DrawUnsavedDialog();
  void DrawSaveAsDialog();
  // File dialog filters for the formats there are modules for.
  std::vector<DocumentViewer::FileDialog::Filter> DocumentFilters(bool all) const;

  void DrawOpenDialog();
  void DrawPerformance();
  // A small picture of the open document's first page, for the start page.
  // Only while the render thread isn't using the document.
  DocumentCore::PageBitmap RenderThumbnail();
  void UpdateMemoryUsage();

private:
  DocumentViewer::ModuleLoader m_Loader;
  // Declared after m_Loader and before m_View, so destruction goes view
  // (stops the render thread), then document, then modules.
  std::unique_ptr<DocumentViewer::Document> m_Document;
  DocumentViewer::DocumentView m_View;
  float m_OpenTimeMs = 0.0f;
  std::string m_LastError;

  std::filesystem::path m_StartupPath;
  DocumentViewer::RecentDocuments m_Recent;
  DocumentViewer::StartPage m_StartPage;
  bool m_OpenDialogRequested = false;

  PendingAction m_Pending = PendingAction::None;
  std::filesystem::path m_PendingPath;
  bool m_UnsavedDialogRequested = false;
  bool m_SaveAsRequested = false;

  // Performance window
  bool m_ShowPerformance = false;
  int m_CacheBudgetMB = 256;
  std::array<float, 240> m_FrameTimes{}; // Milliseconds, a ring buffer
  size_t m_FrameIndex = 0;
  float m_MemoryTimer = 0.0f;
  size_t m_ResidentBytes = 0; // The process's memory in RAM
};
} // namespace Ferret
