#pragma once

#include "DocumentViewer/Document/ModuleLoader.h"
#include "DocumentViewer/View/DocumentView.h"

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

  void OpenDocument(const std::filesystem::path &path,
                    DocumentViewer::OpenMode mode = DocumentViewer::OpenMode::View);
  void CloseDocument();

  // Edit mode reopens the open document with its format's edit module, and
  // leaving it reopens it with the view module, keeping the place. If the
  // other module can't open it, the document stays open as it was.
  bool IsEditMode() const { return m_Document && m_Document->IsEditable(); }
  bool CanEditDocument() const;
  void SetEditMode(bool edit);
  // Shows the Open dialog on the next frame. Safe to call from the menu bar.
  void RequestOpenDialog() { m_OpenDialogRequested = true; }
  bool HasDocument() const { return m_Document != nullptr; }

  DocumentViewer::DocumentView &GetView() { return m_View; }
  bool &ShowPerformance() { return m_ShowPerformance; }

private:
  void DrawOpenDialog();
  void DrawPerformance();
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
  bool m_OpenDialogRequested = false;
  char m_PathBuffer[1024] = {};

  // Performance window
  bool m_ShowPerformance = false;
  int m_CacheBudgetMB = 256;
  std::array<float, 240> m_FrameTimes{}; // Milliseconds, a ring buffer
  size_t m_FrameIndex = 0;
  float m_MemoryTimer = 0.0f;
  size_t m_ResidentBytes = 0; // The process's memory in RAM
};
} // namespace Ferret
