#pragma once

#include <chrono>

#include "DocumentViewer/Core/SingleInstance.h"
#include "DocumentViewer/Document/ModuleLoader.h"
#include "DocumentViewer/Document/RecentDocuments.h"
#include "DocumentViewer/Document/Recovery.h"
#include "DocumentViewer/UI/FileDialog.h"
#include "DocumentViewer/View/CombineDialog.h"
#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/View/StartPage.h"
#include "DocumentViewer/View/TemplateGallery.h"

#include "Ferret/Core/Event/ApplicationEvent.h"
#include "Ferret/Core/Event/Event.h"
#include "Ferret/Core/Event/KeyEvent.h"
#include "Ferret/Layer/Layer.h"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Ferret {
class DocumentViewerLayer : public Layer {
public:
  // What to do once the layer is attached: requests as a running copy is
  // sent them (see SingleInstance), such as "open <path>".
  explicit DocumentViewerLayer(std::vector<std::string> startupRequests = {});
  // A request from the command line or another copy of the app.
  void HandleRequest(const std::string &request);

  virtual void OnAttach() override;
  virtual void OnDetach() override;
  virtual void OnUpdate(float deltaTime) override;
  virtual void OnUIRender() override;
  virtual void OnEvent(Event &event) override;

  bool OnKeyPressedEvent(KeyPressedEvent &e);
  // The frames wanted after this one (the window is drawn only on request).
  void RequestFrames();

  // These do it straight away, losing unsaved changes; the Request versions
  // below ask first.
  // An encrypted document without its password asks for it.
  // In a new tab, or the tab it's already open in; inPlace replaces the
  // active tab's document instead (switching between viewing and editing).
  void OpenDocument(const std::filesystem::path &path,
                    DocumentViewer::OpenMode mode = DocumentViewer::OpenMode::View,
                    const std::string &password = {}, bool inPlace = false);
  void CloseDocument();
  // A new document of a format (an index into the loader's modules), in a
  // new tab, open for editing and not saved anywhere yet.
  void NewDocument(size_t format, const DocumentCore::NewDocument &spec);

  // New: with a document open, a blank one of its kind; otherwise the
  // template gallery, which ShowTemplates opens anyway.
  void RequestNew();
  void ShowTemplates();
  // The dialog for choosing files to combine into a new document.
  void RequestCombine();
  void RequestExport() { m_View->OpenExport(); }
  // Edit mode reopens the open document with its format's edit module, and
  // leaving it reopens it with the view module, keeping the place. If the
  // other module can't open it, the document stays open as it was.
  void SetEditMode(bool edit);

  // What the menus and keys call: with unsaved changes, these ask whether to
  // save them first.
  void RequestOpen(const std::filesystem::path &path);
  void RequestClose();
  // With unsaved changes, asks whether to save them first: the saved file is
  // what's printed.
  void RequestPrint();
  // The window filling the screen (F11); presentation turns it on too.
  bool IsFullScreen() const;
  void SetFullScreen(bool fullScreen);
  void RequestEditMode(bool edit);
  void RequestExit();

  bool IsEditMode() const { return m_Document && m_Document->IsEditable(); }
  // A new document that hasn't been saved yet.
  bool IsUntitled() const { return m_Document && m_Document->IsUntitled(); }
  bool CanEditDocument() const;
  bool IsModified() const { return m_View->IsModified(); }
  // Saves over the document's file; Save As asks where to save a copy, which
  // then becomes the open document.
  bool Save();
  void RequestSaveAs();
  // Shows the Open dialog on the next frame. Safe to call from the menu bar.
  void RequestOpenDialog() { m_OpenDialogRequested = true; }
  bool HasDocument() const { return m_Document != nullptr; }

  // Autosave: recovery copies of documents being edited, written as they
  // change, for when the app ends without saving them.
  bool &AutosaveEnabled() { return m_AutosaveOn; }

  DocumentViewer::DocumentView &GetView() { return *m_View; }
  bool &ShowPerformance() { return m_ShowPerformance; }
  const DocumentViewer::RecentDocuments &GetRecent() const { return m_Recent; }

private:
  // Something waiting on the unsaved changes question.
  enum class PendingAction { None, Open, Close, LeaveEdit, Exit, Print };
  void ConfirmThen(PendingAction action, std::filesystem::path path = {});
  void Perform(PendingAction action, const std::filesystem::path &path);
  bool SaveAs(const std::filesystem::path &path);
  void DrawUnsavedDialog();
  void DrawSaveAsDialog();
  // File dialog filters for the formats there are modules for.
  std::vector<DocumentViewer::FileDialog::Filter>
  DocumentFilters(bool all, bool editable = false) const;
  // The filter for one format ("PDF documents", "pdf").
  DocumentViewer::FileDialog::Filter FormatFilter(size_t format) const;
  // Tells the view the document's name, folder and format.
  void UpdateDocumentInfo();
  // Where new documents are saved first: ~/Documents, or home.
  std::filesystem::path DefaultFolder() const;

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
  // Open documents, one to a tab, in order. The active tab's document, view
  // and password are moved out into the members below while it's active;
  // the others wait here with their rendering suspended.
  struct Tab {
    uint32_t Id = 0; // For ImGui, which keeps each tab's state by it
    std::unique_ptr<DocumentViewer::Document> Doc;
    std::unique_ptr<DocumentViewer::DocumentView> View;
    std::string Password;
  };
  std::vector<Tab> m_Tabs;
  int m_Active = -1; // -1: no document, the start page
  uint32_t m_NextTabId = 1;
  int m_SwitchTo = -1, m_CloseTab = -1; // Asked for by the tab bar
  bool m_SelectTab = false; // Tell the tab bar which tab is active
  bool m_Exiting = false;
  void DrawTabs();
  void ActivateTab(int index);
  void StashActive();
  void LoadActive(int index, const DocumentViewer::DocumentView *from);
  void CloseTab(); // The active one, discarding changes

  std::unique_ptr<DocumentViewer::Document> m_Document;
  std::unique_ptr<DocumentViewer::DocumentView> m_View =
      std::make_unique<DocumentViewer::DocumentView>();
  float m_OpenTimeMs = 0.0f;
  std::string m_LastError;
  // The open document's password, if it needed one: switching between
  // viewing and editing reopens it. Kept only while it's open.
  std::string m_Password;
  void Print();
  // A passing message (printing sent), shown for a few seconds.
  // The window's place before going full screen.
  int m_WindowedX = 0, m_WindowedY = 0, m_WindowedW = 0, m_WindowedH = 0;
  bool m_WasPresenting = false;
  bool m_FullScreenForPresenting = false; // Undone when presenting ends
  std::string m_Status;
  float m_StatusTime = 0.0f;
  // Drawing goes on until then after input, for what ImGui does in the
  // frames after (hovering, tooltips, popups opening).
  std::chrono::steady_clock::time_point m_InputUntil;
  struct PasswordPrompt {
    bool Requested = false;
    std::filesystem::path Path;
    DocumentViewer::OpenMode Mode = DocumentViewer::OpenMode::View;
    bool Wrong = false; // A password was tried and didn't work
    bool Done = false;  // A document opened: close the prompt if it's up
    bool InPlace = false;
    std::string RecoverId; // Recovering a copy, not opening Path
    char Buffer[256] = {};
  } m_PasswordPrompt;
  void DrawPasswordDialog();

  // Autosave and recovery
  bool m_AutosaveOn = true;
  void Autosave(); // Each frame
  void WriteRecovery(DocumentViewer::Document &document,
                     DocumentViewer::DocumentView &view);
  // Copies left by a run that ended without saving, offered at start.
  struct Leftover {
    DocumentViewer::Recovery::Entry Entry;
    bool Chosen = true;
  };
  std::vector<Leftover> m_Leftovers;
  bool m_RecoveryRequested = false;
  bool m_ConfirmDiscard = false;
  void DrawRecoveryDialog();
  // Opens a copy for editing, as the document it was, with its changes.
  void RecoverDocument(const DocumentViewer::Recovery::Entry &entry,
                       const std::string &password);

  std::vector<std::string> m_StartupRequests;
  // Takes requests from copies of the app started later.
  DocumentViewer::SingleInstance::Server m_Instance;
  // The window's title as last set: the document's name, for taskbars.
  std::string m_WindowTitle;
  void UpdateWindowTitle();
  DocumentViewer::RecentDocuments m_Recent;
  DocumentViewer::StartPage m_StartPage;
  DocumentViewer::TemplateGallery m_Templates;
  DocumentViewer::CombineDialog m_Combine;
  // New documents made so far, to number them: blank or from a template,
  // and combined from files.
  int m_Untitled = 0, m_Combined = 0;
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
