#include "SepiaLayer.h"
#include "Sepia/Core/Frames.h"
#include "Sepia/UI/FileDialog.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Printing.h"
#include "Ferret.h"
#include "imgui.h"
#include "imgui_internal.h" // ImGuiDockNodeFlags_NoTabBar

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <unistd.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace Ferret {

static constexpr size_t BytesPerMB = 1024 * 1024;
// Thumbnails are small; this holds a few hundred of them.
static constexpr size_t ThumbnailBudgetBytes = 48 * BytesPerMB;

SepiaLayer::SepiaLayer(
    std::vector<std::string> startupRequests)
    : m_StartupRequests(std::move(startupRequests)) {}

void SepiaLayer::HandleRequest(const std::string &request) {
  if (request.rfind("open ", 0) == 0) {
    const std::filesystem::path path = request.substr(5);
    if (m_Loader.CanOpen(path))
      RequestOpen(path);
    else
      m_LastError = path.filename().string() +
                    " isn't a kind of document this app can open";
  } else if (request == "new") {
    ShowTemplates();
  } else if (request == "activate") {
    // Forward, as far as the desktop allows: Wayland may only flag it.
    GLFWwindow *window = Application::Get().GetWindow()->Get();
    if (glfwGetWindowAttrib(window, GLFW_ICONIFIED))
      glfwRestoreWindow(window);
    glfwFocusWindow(window);
    glfwRequestWindowAttention(window);
  }
}

// Files dropped on the window, from GLFW's callback (on the main thread,
// while events are polled); opened in the next frame.
static std::vector<std::filesystem::path> s_DroppedFiles;

static void OnFilesDropped(GLFWwindow *, int count, const char **paths) {
  for (int i = 0; i < count; ++i)
    s_DroppedFiles.emplace_back(paths[i]);
  Sepia::Frames::Request();
}

// Around what menus, dialogs, pop-ups and tooltips hold.
static const ImVec2 WindowPadding(16.0f, 12.0f);

void SepiaLayer::OnAttach() {
  // Load a font before the first frame. Left to itself, ImGui picks its
  // pixel or scalable default font from the display scale on the first
  // frame, and asserts on the second if that scale changed, which Wayland
  // can do as the window settles on a monitor. The scalable one stays sharp
  // at any scale, fractional included.
  ImGuiIO &io = ImGui::GetIO();
  if (io.Fonts->Fonts.empty()) {
    // An explicit size, which merging the icons needs.
    ImFontConfig text;
    text.SizePixels = 13.0f;
    io.Fonts->AddFontDefaultVector(&text);
    // The toolbar's icons, merged in: drawn with the same font, at any
    // size. The data is the program's own, so the atlas mustn't free it.
    ImFontConfig icons;
    icons.MergeMode = true;
    icons.FontDataOwnedByAtlas = false;
    icons.GlyphMinAdvanceX = 13.0f;
    static const ImWchar range[] = {Sepia::Icons::First,
                                    Sepia::Icons::Last, 0};
    icons.GlyphRanges = range;
    io.Fonts->AddFontFromMemoryTTF(
        const_cast<unsigned char *>(Sepia::Icons::FontData),
        sizeof(Sepia::Icons::FontData),
        13.0f /* As the text, which merging needs */,
        &icons);
  }

  // Room around what menus, dialogs and tooltips hold, to read them by:
  // ImGui's 8 pixels each side crowds the text against the edges.
  ImGuiStyle &style = ImGui::GetStyle();
  style.WindowPadding = WindowPadding;
  style.PopupRounding = 4.0f;
  style.WindowRounding = std::max(style.WindowRounding, 4.0f);

  std::string dialogError;
  if (!Sepia::FileDialog::Init(dialogError))
    FE_CLI_ERROR("File dialogs unavailable: {}", dialogError);

  // Ferret doesn't use GLFW's drop callback; ImGui's backend doesn't either.
  glfwSetDropCallback(Application::Get().GetWindow()->Get(), OnFilesDropped);

  Settings &settings = Application::Get().GetSettings();
  m_Recent.Load(settings.GetDirectory());
  m_ShowPerformance = settings.Get("show-performance", false);
  m_CacheBudgetMB = settings.Get("page-cache-mb", 256);
  m_View->SetZoom(settings.Get("zoom", 1.0f));
  m_View->ShowSidebar() = settings.Get("show-sidebar", true);
  m_View->ShowNotes() = settings.Get("show-notes", false);
  m_View->ShowAnnotations() = settings.Get("show-annotations", false);
  m_View->SetTwoPages(settings.Get("two-pages", false));
  m_View->SetNight(settings.Get("night-colours", false));
  m_View->Section() = static_cast<Sepia::ToolbarSection>(
      std::clamp(settings.Get("toolbar-section", 0), 0, 4));
  m_View->SetSignatureFolder(settings.GetDirectory() / "signatures");
  // Highlights and notes kept outside documents (e-books'), by format.
  m_Loader.SetDataFolder(settings.GetDirectory() / "annotations");
  m_AutosaveOn = settings.Get("autosave", true);
  // Copies left by a run that ended without saving: offered first.
  Sepia::Recovery::SetFolder(settings.GetDirectory() / "recovery");
  for (Sepia::Recovery::Entry &entry :
       Sepia::Recovery::FindLeftovers())
    m_Leftovers.push_back({std::move(entry), true});
  m_RecoveryRequested = !m_Leftovers.empty();
  m_Templates.GetPaper() = static_cast<Sepia::Paper>(std::clamp(
      settings.Get("paper",
                   static_cast<int>(Sepia::LocalePaper())),
      0, 1));
  Application::Get().GetWindow()->SetVSync(settings.Get("vsync", true));

  // Copies started from now on hand over to this one.
  m_Instance.Start([] { Sepia::Frames::Request(); });
  for (const std::string &request : std::exchange(m_StartupRequests, {}))
    HandleRequest(request);
}

void SepiaLayer::OnDetach() {
  glfwSetDropCallback(Application::Get().GetWindow()->Get(), nullptr);
  Settings &settings = Application::Get().GetSettings();
  settings.Set("show-performance", m_ShowPerformance);
  settings.Set("page-cache-mb", m_CacheBudgetMB);
  settings.Set("zoom", m_View->GetZoom());
  settings.Set("show-sidebar", m_View->ShowSidebar());
  settings.Set("show-notes", m_View->ShowNotes());
  settings.Set("show-annotations", m_View->ShowAnnotations());
  settings.Set("two-pages", m_View->GetTwoPages());
  settings.Set("night-colours", m_View->GetNight());
  settings.Set("toolbar-section", static_cast<int>(m_View->Section()));
  settings.Set("paper", static_cast<int>(m_Templates.GetPaper()));
  settings.Set("vsync", Application::Get().GetWindow()->IsVSync());
  settings.Set("autosave", m_AutosaveOn);
  // Every tab, remembering where each was left; none renders again.
  m_Exiting = true;
  while (!m_Tabs.empty())
    CloseTab();
  CloseDocument();
  m_Templates.Close();
  Sepia::FileDialog::Quit();
}

void SepiaLayer::OnUpdate(float deltaTime) {
  m_FrameTimes[m_FrameIndex] = deltaTime * 1000.0f;
  m_FrameIndex = (m_FrameIndex + 1) % m_FrameTimes.size();

  m_MemoryTimer -= deltaTime;
  if (m_MemoryTimer <= 0.0f) {
    UpdateMemoryUsage();
    m_MemoryTimer = 0.25f;
  }
}

void SepiaLayer::UpdateWindowTitle() {
  std::string title = "Sepia";
  if (m_Document)
    title = (IsModified() ? "\u2022 " : "") + m_Document->GetName() +
            " \u2014 " + title;
  if (title == m_WindowTitle)
    return;
  m_WindowTitle = title;
  glfwSetWindowTitle(Application::Get().GetWindow()->Get(), title.c_str());
}

void SepiaLayer::UpdateMemoryUsage() {
  // /proc/self/statm: total and resident sizes, in pages.
  std::ifstream statm("/proc/self/statm");
  size_t total = 0, resident = 0;
  if (statm >> total >> resident)
    m_ResidentBytes = resident * static_cast<size_t>(sysconf(_SC_PAGESIZE));
}

// Overwritten before it's let go, so it doesn't linger in freed memory.
static void Forget(std::string &secret) {
  std::fill(secret.begin(), secret.end(), '\0');
  secret.clear();
}

void SepiaLayer::OpenDocument(const std::filesystem::path &path,
                                       Sepia::OpenMode mode,
                                       const std::string &password,
                                       bool inPlace) {
  // Already open: its tab comes forward.
  if (!inPlace) {
    std::error_code ec;
    auto same = [&](const Sepia::Document *doc) {
      return doc && std::filesystem::equivalent(doc->GetPath(), path, ec);
    };
    if (same(m_Document.get()))
      return;
    for (int i = 0; i < static_cast<int>(m_Tabs.size()); ++i)
      if (i != m_Active && same(m_Tabs[i].Doc.get())) {
        ActivateTab(i);
        return;
      }
  }

  // A new tab, with a view making the same choices as the last; or, in
  // place, the active tab's document closed first.
  const int previous = m_Active;
  const bool newTab = !inPlace || m_Active < 0;
  if (newTab) {
    auto view = std::make_unique<Sepia::DocumentView>();
    view->CopyPreferences(*m_View);
    view->SetZoom(m_View->GetZoom());
    StashActive();
    m_Tabs.push_back(Tab{m_NextTabId++, nullptr, nullptr, {}});
    m_Active = static_cast<int>(m_Tabs.size()) - 1;
    m_View = std::move(view);
    m_SelectTab = true;
  } else {
    CloseDocument();
  }
  // It didn't open: the new tab goes, and the one before comes back.
  auto dropNewTab = [&] {
    if (!newTab)
      return;
    m_Tabs.erase(m_Tabs.begin() + m_Active);
    m_Active = -1;
    if (previous >= 0)
      LoadActive(previous, m_View.get());
  };

  auto start = std::chrono::steady_clock::now();
  Sepia::OpenDocumentResult result =
      m_Loader.Open(path, mode, password);
  auto end = std::chrono::steady_clock::now();
  m_OpenTimeMs = std::chrono::duration<float, std::milli>(end - start).count();

  if (!result.Doc && result.NeedsPassword) {
    // Ask for it, and open it again with what's typed.
    m_PasswordPrompt.Requested = true;
    m_PasswordPrompt.Path = path;
    m_PasswordPrompt.Mode = mode;
    m_PasswordPrompt.Wrong = !password.empty();
    m_PasswordPrompt.InPlace = inPlace;
    m_LastError.clear();
    dropNewTab();
    return;
  }
  if (!result.Doc) {
    m_LastError = path.string() + ": " + result.Error;
    FE_CLI_ERROR("{}", m_LastError);
    dropNewTab();
    return;
  }

  m_LastError.clear();
  m_Document = std::move(result.Doc);
  m_Password = password;
  m_PasswordPrompt.Done = true;
  // Before the render thread takes the document. A protected document's
  // first page isn't saved as a picture, where anyone could see it.
  m_Recent.Add(path, m_Document->Get().GetPageCount(),
               m_Password.empty() ? RenderThumbnail()
                                  : DocumentCore::PageBitmap{});
  m_View->SetDocument(&m_Document->Get(), m_CacheBudgetMB * BytesPerMB,
                     ThumbnailBudgetBytes);
  m_View->SetEditAvailable(m_Loader.CanEdit(path));
  UpdateDocumentInfo();
  m_Templates.Close();
  // Back where it was left last time.
  if (const Sepia::RecentDocuments::Entry *entry = m_Recent.Find(path))
    if (entry->Zoom > 0.0f) {
      m_View->SetZoom(entry->Zoom);
      m_View->SetPosition(entry->Page, entry->Y);
    }
  Application::Get().GetSettings().Set("last-open-path", path.string());
  FE_CLI_INFO("Opened {} ({} pages{}) in {:.2f} ms", path.string(),
              m_View->GetPageCount(), IsEditMode() ? ", for editing" : "",
              m_OpenTimeMs);
}

void SepiaLayer::CloseDocument() {
  // A new document that was never saved isn't in the recent list.
  const bool remembered = m_Document && !m_Document->IsUntitled();
  if (remembered) {
    auto [page, y] = m_View->GetPosition();
    m_Recent.SetPosition(m_Document->GetPath(), page, y, m_View->GetZoom());
  }
  m_View->SetDocument(nullptr, 0, 0); // Stops the render thread first
  // The picture as the document was left, edits and all.
  if (remembered && m_Password.empty())
    m_Recent.SetThumbnail(m_Document->GetPath(), RenderThumbnail());
  m_Document.reset();
  Forget(m_Password);
#ifdef __GLIBC__
  // What the document used, freed now, back to the system.
  malloc_trim(0);
#endif
}

void SepiaLayer::NewDocument(size_t format,
                                      const DocumentCore::NewDocument &spec) {
  Sepia::OpenDocumentResult result = m_Loader.Create(format, spec);
  if (!result.Doc) {
    m_LastError = result.Error;
    FE_CLI_ERROR("Couldn't make a new document: {}", result.Error);
    return;
  }
  // In a tab of its own, like a document opened.
  auto view = std::make_unique<Sepia::DocumentView>();
  view->CopyPreferences(*m_View);
  view->SetZoom(m_View->GetZoom());
  StashActive();
  m_Tabs.push_back(Tab{m_NextTabId++, nullptr, nullptr, {}});
  m_Active = static_cast<int>(m_Tabs.size()) - 1;
  m_View = std::move(view);
  m_SelectTab = true;

  m_LastError.clear();
  m_Document = std::move(result.Doc);
  m_Document->SetUntitledName(
      spec.Sources.empty() ? "Untitled " + std::to_string(++m_Untitled)
                           : "Combined " + std::to_string(++m_Combined));
  m_View->SetDocument(&m_Document->Get(), m_CacheBudgetMB * BytesPerMB,
                      ThumbnailBudgetBytes);
  // It can't be viewed read only until it's a file.
  m_View->SetEditAvailable(true);
  m_View->SetViewAvailable(false);
  UpdateDocumentInfo();
  m_Templates.Close();
  FE_CLI_INFO("New document ({} pages)", m_View->GetPageCount());
}

void SepiaLayer::RequestNew() {
  // Another of the open document's kind, blank, on paper the size of its
  // current page.
  if (m_Document) {
    int format = m_Loader.FormatOfExtension(m_Document->GetExtension());
    if (format >= 0 && !m_Loader.GetModules()[format].Edit.Name.empty()) {
      DocumentCore::NewDocument spec;
      spec.Paper = m_View->GetPageCount() > 0
                       ? m_View->GetPageSize(m_View->GetCurrentPage())
                       : Sepia::PaperSize(m_Templates.GetPaper());
      // Some kinds that can be edited can't be made (e-books): then the
      // gallery, as when nothing's open.
      if (m_Loader.CanCreate(static_cast<size_t>(format))) {
        NewDocument(static_cast<size_t>(format), spec);
        return;
      }
    }
  }
  ShowTemplates();
}

void SepiaLayer::ShowTemplates() { m_Templates.Open(m_Loader); }

void SepiaLayer::RequestCombine() {
  // Starting with the open document, if it's a file that can be combined.
  std::vector<std::filesystem::path> files;
  if (m_Document && !m_Document->IsUntitled() &&
      m_Loader.CanEdit(m_Document->GetPath()))
    files.push_back(m_Document->GetPath());
  m_Combine.Open(std::move(files));
}

void SepiaLayer::UpdateDocumentInfo() {
  if (!m_Document)
    return;
  const std::filesystem::path &path = m_Document->GetPath();
  int format = m_Loader.FormatOfExtension(m_Document->GetExtension());
  std::string name = path.empty() ? m_Document->GetName() : path.stem().string();
  m_View->SetDocumentInfo(name, path.empty() ? DefaultFolder() : path.parent_path(),
                          format >= 0 ? FormatFilter(static_cast<size_t>(format))
                                      : Sepia::FileDialog::Filter{});
}

std::filesystem::path SepiaLayer::DefaultFolder() const {
  const char *home = std::getenv("HOME");
  if (!home)
    return {};
  std::error_code ec;
  std::filesystem::path documents = std::filesystem::path(home) / "Documents";
  return std::filesystem::is_directory(documents, ec) ? documents
                                                      : std::filesystem::path(home);
}

DocumentCore::PageBitmap SepiaLayer::RenderThumbnail() {
  DocumentCore::PageBitmap bitmap;
  if (!m_Document || m_Document->Get().GetPageCount() == 0)
    return bitmap;
  DocumentCore::PageSize size = m_Document->Get().GetPageSize(0);
  // Twice what the card shows, for sharp high DPI screens.
  float scale = std::min(320.0f / std::max(size.Width, 1.0f),
                         440.0f / std::max(size.Height, 1.0f));
  if (!m_Document->Get().RenderPage(0, scale, bitmap))
    bitmap = {};
  return bitmap;
}

// ---------------------------------------------------------------------------
// Saving, and asking before unsaved changes are lost

void SepiaLayer::RequestOpen(const std::filesystem::path &path) {
  // In a tab of its own: nothing open is lost.
  OpenDocument(path);
}

void SepiaLayer::StashActive() {
  if (m_Active < 0)
    return;
  // A tab put away doesn't change, so its changes are written now.
  if (m_Document && m_AutosaveOn && m_Document->GetAutosave().Pending &&
      m_View->IsModified())
    WriteRecovery(*m_Document, *m_View);
  Tab &tab = m_Tabs[m_Active];
  m_View->Suspend();
  tab.View = std::move(m_View);
  tab.Doc = std::move(m_Document);
  tab.Password = std::move(m_Password);
  m_Active = -1;
}

void SepiaLayer::LoadActive(int index,
                                     const Sepia::DocumentView *from) {
  Tab &tab = m_Tabs[index];
  // Choices made in the last tab carry over.
  if (from && from != tab.View.get())
    tab.View->CopyPreferences(*from);
  m_View = std::move(tab.View);
  m_Document = std::move(tab.Doc);
  m_Password = std::move(tab.Password);
  m_Active = index;
  m_SelectTab = true;
  if (!m_Exiting)
    m_View->Resume();
}

void SepiaLayer::ActivateTab(int index) {
  if (index == m_Active || index < 0 ||
      index >= static_cast<int>(m_Tabs.size()))
    return;
  // The outgoing view waits in its tab, so it's still there to copy from.
  Sepia::DocumentView *from = m_View.get();
  StashActive();
  LoadActive(index, from);
}

void SepiaLayer::CloseTab() {
  if (m_Active < 0) {
    CloseDocument();
    return;
  }
  CloseDocument();
  m_Tabs.erase(m_Tabs.begin() + m_Active);
  const int next = std::min(m_Active, static_cast<int>(m_Tabs.size()) - 1);
  m_Active = -1;
  // The next tab, or the start page with this (now empty) view.
  if (next >= 0) {
    std::unique_ptr<Sepia::DocumentView> old = std::move(m_View);
    LoadActive(next, old.get());
  }
}

void SepiaLayer::DrawTabs() {
  if (m_Tabs.empty())
    return;
  const bool select = std::exchange(m_SelectTab, false);
  if (!ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_Reorderable |
                                        ImGuiTabBarFlags_FittingPolicyScroll |
                                        ImGuiTabBarFlags_TabListPopupButton))
    return;
  for (int i = 0; i < static_cast<int>(m_Tabs.size()); ++i) {
    const bool active = i == m_Active;
    const Sepia::Document *doc =
        active ? m_Document.get() : m_Tabs[i].Doc.get();
    const Sepia::DocumentView *view =
        active ? m_View.get() : m_Tabs[i].View.get();
    std::string label = doc ? doc->GetName() : "...";
    if (doc && doc->IsEditable())
      label = std::string(Sepia::Icons::SquarePen) + " " + label;
    label += "###tab" + std::to_string(m_Tabs[i].Id);

    ImGuiTabItemFlags flags = 0;
    if (view && view->IsModified())
      flags |= ImGuiTabItemFlags_UnsavedDocument;
    if (active && select)
      flags |= ImGuiTabItemFlags_SetSelected;
    bool open = true;
    if (ImGui::BeginTabItem(label.c_str(), &open, flags)) {
      // A click on another tab; not while telling it which is active.
      if (!active && !select)
        m_SwitchTo = i;
      ImGui::EndTabItem();
    }
    if (doc)
      ImGui::SetItemTooltip("%s%s",
                            doc->IsUntitled() ? "Not saved yet"
                                              : doc->GetPath().string().c_str(),
                            doc->IsEditable() ? "\n(editing)" : "");
    if (!open)
      m_CloseTab = i;
  }
  // Another document, in a new tab.
  if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing |
                                    ImGuiTabItemFlags_NoTooltip))
    RequestOpenDialog();
  ImGui::SetItemTooltip("Open a document in a new tab (Ctrl+O)");
  ImGui::EndTabBar();
}

bool SepiaLayer::IsFullScreen() const {
  return glfwGetWindowMonitor(Application::Get().GetWindow()->Get()) != nullptr;
}

// The monitor most of the window is on; the first one where that can't be
// known (Wayland doesn't tell windows where they are).
static GLFWmonitor *MonitorOf(GLFWwindow *window) {
  int count = 0;
  GLFWmonitor **monitors = glfwGetMonitors(&count);
  if (count == 0)
    return nullptr;
  int wx = 0, wy = 0, ww = 0, wh = 0;
  glfwGetWindowPos(window, &wx, &wy);
  glfwGetWindowSize(window, &ww, &wh);
  GLFWmonitor *best = monitors[0];
  long bestArea = 0;
  for (int i = 0; i < count; ++i) {
    int mx = 0, my = 0;
    glfwGetMonitorPos(monitors[i], &mx, &my);
    const GLFWvidmode *mode = glfwGetVideoMode(monitors[i]);
    if (!mode)
      continue;
    long w = std::min(wx + ww, mx + mode->width) - std::max(wx, mx);
    long h = std::min(wy + wh, my + mode->height) - std::max(wy, my);
    if (w > 0 && h > 0 && w * h > bestArea) {
      bestArea = w * h;
      best = monitors[i];
    }
  }
  return best;
}

void SepiaLayer::SetFullScreen(bool fullScreen) {
  GLFWwindow *window = Application::Get().GetWindow()->Get();
  if (fullScreen == IsFullScreen())
    return;
  if (fullScreen) {
    glfwGetWindowPos(window, &m_WindowedX, &m_WindowedY);
    glfwGetWindowSize(window, &m_WindowedW, &m_WindowedH);
    GLFWmonitor *monitor = MonitorOf(window);
    const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    if (mode)
      glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height,
                           mode->refreshRate);
  } else {
    glfwSetWindowMonitor(window, nullptr, m_WindowedX, m_WindowedY,
                         std::max(m_WindowedW, 640), std::max(m_WindowedH, 480),
                         GLFW_DONT_CARE);
  }
}

void SepiaLayer::RequestPrint() {
  if (m_Document)
    ConfirmThen(PendingAction::Print);
}

void SepiaLayer::Print() {
  if (!m_Document)
    return;
  // The printing system reads the file itself, so there has to be one.
  if (m_Document->IsUntitled()) {
    m_LastError = "Save the document first to print it";
    return;
  }
  // It can't open one that needs a password.
  if (!m_Password.empty()) {
    m_LastError = "Documents protected by a password can't be printed yet";
    return;
  }
  std::string error;
  Sepia::Printing::Result result = Sepia::Printing::Print(
      m_Document->GetPath(), m_Document->GetPath().filename().string(),
      m_View->GetCurrentPage(), error);
  if (result == Sepia::Printing::Result::Failed)
    m_LastError = error;
}

void SepiaLayer::RequestClose() {
  if (m_Document)
    ConfirmThen(PendingAction::Close);
}

void SepiaLayer::RequestEditMode(bool edit) {
  // A new document has no file to view until it's saved.
  if (!edit && IsUntitled())
    return;
  // Only leaving edit mode can lose anything.
  if (edit)
    SetEditMode(true);
  else if (IsEditMode())
    ConfirmThen(PendingAction::LeaveEdit);
}

void SepiaLayer::RequestExit() {
  // Each tab with unsaved changes comes forward in turn to ask.
  if (IsModified()) {
    ConfirmThen(PendingAction::Exit);
    return;
  }
  for (int i = 0; i < static_cast<int>(m_Tabs.size()); ++i)
    if (i != m_Active && m_Tabs[i].View && m_Tabs[i].View->IsModified()) {
      ActivateTab(i);
      ConfirmThen(PendingAction::Exit);
      return;
    }
  Application::Get().OnApplicationExit();
}

void SepiaLayer::ConfirmThen(PendingAction action,
                                      std::filesystem::path path) {
  if (!IsModified()) {
    Perform(action, path);
    return;
  }
  m_Pending = action;
  m_PendingPath = std::move(path);
  m_UnsavedDialogRequested = true;
}

void SepiaLayer::Perform(PendingAction action,
                                  const std::filesystem::path &path) {
  switch (action) {
  case PendingAction::None:
    break;
  case PendingAction::Open:
    OpenDocument(path);
    break;
  case PendingAction::Close:
    CloseTab();
    break;
  case PendingAction::LeaveEdit:
    SetEditMode(false);
    break;
  case PendingAction::Exit:
    // This tab is dealt with; on to the next with changes, or quit.
    CloseTab();
    RequestExit();
    break;
  case PendingAction::Print:
    Print();
    break;
  }
}

bool SepiaLayer::Save() {
  if (!IsEditMode())
    return false;
  // A new document asks where to go, the first time.
  if (IsUntitled()) {
    std::string error;
    std::optional<std::filesystem::path> path = Sepia::FileDialog::Save(
        DocumentFilters(false, true),
        DefaultFolder() / (m_Document->GetName() + m_Document->GetExtension()),
        error);
    if (!error.empty())
      m_LastError = error;
    return path && SaveAs(*path);
  }
  bool saved = m_View->Save(m_Document->GetPath());
  if (saved)
    FE_CLI_INFO("Saved {}", m_Document->GetPath().string());
  return saved;
}

void SepiaLayer::RequestSaveAs() {
  if (IsEditMode())
    m_SaveAsRequested = true;
}

bool SepiaLayer::SaveAs(const std::filesystem::path &path) {
  if (!IsEditMode() || path.empty())
    return false;
  // The dialog may leave the extension off.
  std::filesystem::path target = path;
  if (!target.has_extension())
    target += m_Document->GetExtension();
  if (!m_View->Save(target))
    return false;
  // The open document is the copy now, as in other editors.
  const bool wasUntitled = m_Document->IsUntitled();
  m_Document->SetPath(target);
  Application::Get().GetSettings().Set("last-open-path", target.string());
  m_Recent.Add(target, m_View->GetPageCount(), {});
  if (wasUntitled) {
    // A file now, which can be viewed read only.
    m_View->SetViewAvailable(true);
    m_View->SetEditAvailable(m_Loader.CanEdit(target));
  }
  UpdateDocumentInfo();
  FE_CLI_INFO("Saved as {}", target.string());
  return true;
}

void SepiaLayer::DrawUnsavedDialog() {
  static const char *popup = "Unsaved Changes";
  if (m_UnsavedDialogRequested) {
    ImGui::OpenPopup(popup);
    m_UnsavedDialogRequested = false;
  }
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;

  const char *doing = "closing it";
  if (m_Pending == PendingAction::LeaveEdit)
    doing = "leaving edit mode";
  else if (m_Pending == PendingAction::Exit)
    doing = "quitting";
  else if (m_Pending == PendingAction::Print)
    doing = "printing";
  std::string name = m_Document ? m_Document->GetName() : "the document";
  ImGui::Text("Save changes to %s before %s?", name.c_str(), doing);
  ImGui::TextDisabled(m_Pending == PendingAction::Print
                          ? "Changes that aren't saved won't be printed."
                          : "Changes that aren't saved will be lost.");
  ImGui::Spacing();

  PendingAction run = PendingAction::None;
  if (ImGui::Button("Save")) {
    // If saving fails, nothing is lost: stay, and the toolbar says why.
    if (Save())
      run = m_Pending;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Don't Save")) {
    run = m_Pending;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();

  if (!ImGui::IsPopupOpen(popup)) {
    std::filesystem::path path = std::move(m_PendingPath);
    m_Pending = PendingAction::None;
    Perform(run, path);
  }
}

void SepiaLayer::DrawPasswordDialog() {
  static const char *popup = "Password Required";
  PasswordPrompt &prompt = m_PasswordPrompt;
  if (prompt.Requested) {
    ImGui::OpenPopup(popup);
    prompt.Requested = false;
    prompt.Done = false;
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;

  if (std::exchange(prompt.Done, false)) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  ImGui::Text("%s is protected by a password.",
              prompt.Path.filename().string().c_str());
  ImGui::TextDisabled("Enter its password to open it.");
  ImGui::Spacing();
  if (ImGui::IsWindowAppearing())
    ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.0f);
  bool open = ImGui::InputText("##password", prompt.Buffer,
                               sizeof(prompt.Buffer),
                               ImGuiInputTextFlags_Password |
                                   ImGuiInputTextFlags_EnterReturnsTrue);
  if (prompt.Wrong)
    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f},
                       "That password didn't work. Try again.");
  ImGui::Spacing();

  open |= ImGui::Button("Open");
  ImGui::SameLine();
  bool cancel = ImGui::Button("Cancel") ||
                ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  std::string password;
  if (open) {
    password = prompt.Buffer;
    ImGui::CloseCurrentPopup();
  }
  if (open || cancel) {
    std::fill(std::begin(prompt.Buffer), std::end(prompt.Buffer), '\0');
    if (cancel)
      ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();

  // Opening may ask again, if it's wrong.
  if (open && !prompt.RecoverId.empty()) {
    auto it = std::find_if(m_Leftovers.begin(), m_Leftovers.end(),
                           [&](const Leftover &l) {
                             return l.Entry.Id == prompt.RecoverId;
                           });
    if (it != m_Leftovers.end()) {
      const Sepia::Recovery::Entry entry = it->Entry;
      RecoverDocument(entry, password);
    }
  } else if (open) {
    OpenDocument(prompt.Path, prompt.Mode, password, prompt.InPlace);
  }
  if (cancel)
    prompt.RecoverId.clear();
  Forget(password);
}

void SepiaLayer::DrawSaveAsDialog() {
  if (!m_SaveAsRequested)
    return;
  m_SaveAsRequested = false;
  if (!IsEditMode())
    return;
  // The desktop's dialog asks before replacing a file.
  std::string error;
  std::filesystem::path start =
      IsUntitled() ? DefaultFolder() /
                         (m_Document->GetName() + m_Document->GetExtension())
                   : m_Document->GetPath();
  std::optional<std::filesystem::path> path = Sepia::FileDialog::Save(
      DocumentFilters(false, true), start, error);
  if (!error.empty())
    m_LastError = error;
  if (path)
    SaveAs(*path);
}

std::vector<Sepia::FileDialog::Filter>
SepiaLayer::DocumentFilters(bool all, bool editable) const {
  // One per format ("PDF documents"), and with all, one for every format.
  // editable: only the formats that can be edited, for saving and combining.
  std::vector<Sepia::FileDialog::Filter> filters;
  std::string every;
  for (const auto &module : m_Loader.GetModules()) {
    if (editable && module.Edit.Name.empty())
      continue;
    std::string extensions;
    for (const std::string &extension : module.Extensions) {
      std::string bare = extension.substr(1);
      extensions += (extensions.empty() ? "" : ",") + bare;
      every += (every.empty() ? "" : ",") + bare;
    }
    filters.push_back({module.Label, extensions});
  }
  // The open document's own format first, which is the one the dialog
  // starts with.
  if (m_Document && !all) {
    const int own = m_Loader.FormatOfExtension(m_Document->GetExtension());
    if (own >= 0) {
      const std::string label = m_Loader.GetModules()[static_cast<size_t>(own)].Label;
      std::stable_partition(filters.begin(), filters.end(),
                            [&](const auto &f) { return f.Name == label; });
    }
  }
  if (all && filters.size() > 1)
    filters.insert(filters.begin(), {"All supported documents", every});
  return filters;
}

Sepia::FileDialog::Filter
SepiaLayer::FormatFilter(size_t format) const {
  const auto &module = m_Loader.GetModules()[format];
  std::string extensions;
  for (const std::string &extension : module.Extensions)
    extensions += (extensions.empty() ? "" : ",") + extension.substr(1);
  return {module.Label, extensions};
}

bool SepiaLayer::CanEditDocument() const {
  return m_Document && m_Loader.CanEdit(m_Document->GetPath());
}

void SepiaLayer::SetEditMode(bool edit) {
  if (!m_Document || edit == IsEditMode() || (edit && !CanEditDocument()) ||
      m_Document->IsUntitled())
    return;

  std::filesystem::path path = m_Document->GetPath();
  ImVec2 scroll = m_View->GetScroll();
  auto mode = edit ? Sepia::OpenMode::Edit
                   : Sepia::OpenMode::View;

  // Close before reopening: the worker finishes pending saves, so the other
  // module reads the latest annotations, and the old module can unload.
  // Closing forgets the password, so it's held on to here.
  std::string password = m_Password;
  OpenDocument(path, mode, password, true);
  if (!m_Document) {
    // The other module couldn't open it: go back to how it was.
    std::string error = m_LastError;
    OpenDocument(path,
                 edit ? Sepia::OpenMode::View
                      : Sepia::OpenMode::Edit,
                 password, true);
    m_LastError = error;
  }
  Forget(password);
  // Zoom is the view's own, so the same scroll is the same place.
  if (m_Document)
    m_View->SetScroll(scroll);
}

void SepiaLayer::OnUIRender() {
  // Ferret draws layers with no window padding; what this one opens
  // (dialogs, pop-ups, tooltips) has its room back, and the document's
  // window keeps none.
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, WindowPadding);
  // Presenting fills the screen, and leaves it as it found it.
  if (m_View->IsPresenting() != m_WasPresenting) {
    m_WasPresenting = m_View->IsPresenting();
    if (m_WasPresenting) {
      m_FullScreenForPresenting = !IsFullScreen();
      SetFullScreen(true);
    } else if (std::exchange(m_FullScreenForPresenting, false)) {
      SetFullScreen(false);
    }
  }
  // A print job finishing, and passing messages going.
  std::string printed;
  bool printFailed = false;
  if (Sepia::Printing::Poll(printed, printFailed)) {
    if (printFailed)
      m_LastError = printed;
    else {
      m_Status = printed;
      m_StatusTime = 4.0f;
    }
  }
  if (m_StatusTime > 0.0f && (m_StatusTime -= ImGui::GetIO().DeltaTime) <= 0.0f)
    m_Status.clear();
  // Files opened while running, from the file manager or a terminal.
  for (const std::string &request : m_Instance.Poll())
    HandleRequest(request);
  // A dropped file opens like one picked in the Open dialog; with several,
  // the first that some module can open.
  if (!s_DroppedFiles.empty()) {
    std::vector<std::filesystem::path> dropped;
    dropped.swap(s_DroppedFiles);
    for (const std::filesystem::path &path : dropped)
      if (m_Loader.CanOpen(path)) {
        RequestOpen(path);
        break;
      }
  }
  DrawOpenDialog();
  if (std::optional<std::vector<std::filesystem::path>> files =
          m_Combine.Draw(DocumentFilters(false, true), m_LastError)) {
    // All of one kind, which that kind's edit module puts together.
    int format = m_Loader.FormatOf(files->front());
    bool same = std::all_of(files->begin(), files->end(), [&](const auto &f) {
      return m_Loader.FormatOf(f) == format;
    });
    if (format < 0 || !same)
      m_LastError = "Files to combine must all be the same kind of document";
    else {
      DocumentCore::NewDocument spec;
      spec.Sources = std::move(*files);
      NewDocument(static_cast<size_t>(format), spec);
    }
  }
  DrawUnsavedDialog();
  DrawSaveAsDialog();
  DrawPasswordDialog();
  DrawRecoveryDialog();

  // Always fill Ferret's dockspace. OnUIRender runs inside its "MyDockSpace"
  // window, so this gives the same ID. Docking into a split dockspace puts
  // the window in the central node, so this still works once there are side
  // panels.
  ImGui::SetNextWindowDockID(ImGui::GetID("MyDockSpace"), ImGuiCond_Always);

  // No tab bar on the node hosting this window, and so no way to drag it out.
  ImGuiWindowClass windowClass;
  windowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
  ImGui::SetNextWindowClass(&windowClass);

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::Begin("Document", nullptr,
               ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavInputs);
  ImGui::PopStyleVar();
  if (!m_LastError.empty())
    ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "%s", m_LastError.c_str());
  else if (!m_Status.empty())
    ImGui::TextDisabled("%s", m_Status.c_str());
  DrawTabs();
  // Each tab's view keeps its own ImGui state (scroll, sidebar).
  ImGui::PushID(m_Active >= 0 ? static_cast<int>(m_Tabs[m_Active].Id) : 0);
  // The template gallery, while it's open, in place of everything else.
  Sepia::TemplateGallery::Action gallery;
  Sepia::StartPage::Action start;
  if (m_Templates.IsOpen()) {
    gallery = m_Templates.Draw(m_Loader);
  } else {
    m_View->Draw();
    // With nothing open, the documents opened before.
    if (!m_Document)
      start = m_StartPage.Draw(m_Recent, [this](const std::filesystem::path &p) {
        return m_Loader.CanEdit(p);
      });
  }
  ImGui::PopID();
  ImGui::End();

  if (gallery.Type == Sepia::TemplateGallery::Action::Back)
    m_Templates.Close();
  else if (gallery.Type == Sepia::TemplateGallery::Action::Create) {
    DocumentCore::NewDocument spec;
    spec.Template = gallery.Template;
    spec.Paper = Sepia::PaperSize(m_Templates.GetPaper());
    NewDocument(gallery.Format, spec);
  }

  switch (start.Type) {
  case Sepia::StartPage::Action::Open:
    RequestOpen(start.Path);
    break;
  case Sepia::StartPage::Action::OpenForEditing:
    OpenDocument(start.Path, Sepia::OpenMode::Edit);
    break;
  case Sepia::StartPage::Action::OpenDialog:
    RequestOpenDialog();
    break;
  case Sepia::StartPage::Action::New:
    ShowTemplates();
    break;
  default:
    break;
  }

  // Tabs chosen or closed in the tab bar; either leaves the gallery.
  if (m_SwitchTo >= 0 || m_CloseTab >= 0)
    m_Templates.Close();
  if (m_SwitchTo >= 0)
    ActivateTab(std::exchange(m_SwitchTo, -1));
  if (m_CloseTab >= 0) {
    ActivateTab(std::exchange(m_CloseTab, -1));
    RequestClose();
  }
  // After drawing, not during: reopening replaces what the view drew from.
  if (std::optional<bool> edit = m_View->TakeEditRequest())
    RequestEditMode(*edit);
  if (m_View->TakeOpenRequest())
    RequestOpenDialog();
  if (m_View->TakeSaveRequest())
    Save();
  if (m_View->TakePrintRequest())
    RequestPrint();
  if (m_View->TakeNewRequest())
    RequestNew();
  if (m_View->TakeCombineRequest())
    RequestCombine();
  if (std::string status = m_View->TakeStatus(); !status.empty()) {
    m_Status = std::move(status);
    m_StatusTime = 6.0f;
    m_LastError.clear();
  }

  Autosave();
  UpdateWindowTitle();

  if (m_ShowPerformance)
    DrawPerformance();
  RequestFrames();
  ImGui::PopStyleVar(); // The padding pushed at the start
}

static constexpr double AutosaveIdle = 5.0;
static constexpr double AutosaveEvery = 60.0;
// How long drawing goes on after input.
static constexpr auto InputTail = std::chrono::milliseconds(1000);

void SepiaLayer::RequestFrames() {
  using Sepia::Frames::Request;
  // Moving, or about to: after input, while a button is held (dragging,
  // scrolling while choosing text), and sending to the printer. The
  // performance window doesn't keep frames coming: it shows the ones the
  // app draws.
  if (std::chrono::steady_clock::now() < m_InputUntil || ImGui::IsAnyMouseDown() ||
      Sepia::Printing::IsSending()) {
    Request();
    return;
  }
  m_View->RequestFrames();
  // The status message going.
  if (m_StatusTime > 0.0f)
    Request(m_StatusTime + 0.01f);
  // The next autosave.
  if (m_Document && IsEditMode() && m_AutosaveOn) {
    const Sepia::Document::Autosave &state = m_Document->GetAutosave();
    if (state.Pending) {
      const double now = ImGui::GetTime();
      const double due = std::min(state.ChangedAt + AutosaveIdle,
                                  state.PendingSince + AutosaveEvery);
      Request(static_cast<float>(std::max(due - now, 0.0)) + 0.01f);
    }
  }
}

void SepiaLayer::DrawOpenDialog() {
  if (!m_OpenDialogRequested)
    return;
  m_OpenDialogRequested = false;
  std::string last =
      Application::Get().GetSettings().Get("last-open-path", "");
  std::string error;
  std::optional<std::filesystem::path> path =
      Sepia::FileDialog::Open(DocumentFilters(true), last, error);
  if (!error.empty())
    m_LastError = error;
  if (path)
    RequestOpen(*path);
}

void SepiaLayer::DrawPerformance() {
  ImGui::SetNextWindowSize({380.0f, 0.0f}, ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Performance", &m_ShowPerformance)) {
    ImGui::End();
    return;
  }

  // Frame times
  float average = 0.0f, worst = 0.0f;
  for (float ms : m_FrameTimes) {
    average += ms;
    worst = std::max(worst, ms);
  }
  average /= static_cast<float>(m_FrameTimes.size());
  float latest =
      m_FrameTimes[(m_FrameIndex + m_FrameTimes.size() - 1) % m_FrameTimes.size()];

  ImGui::Text("Frame: %.2f ms (%.0f FPS)", latest,
              latest > 0.0f ? 1000.0f / latest : 0.0f);
  ImGui::Text("Last %zu frames: avg %.2f ms, worst %.2f ms",
              m_FrameTimes.size(), average, worst);
  char overlay[32];
  std::snprintf(overlay, sizeof(overlay), "worst %.1f ms", worst);
  ImGui::PlotLines("##frames", m_FrameTimes.data(),
                   static_cast<int>(m_FrameTimes.size()),
                   static_cast<int>(m_FrameIndex), overlay, 0.0f,
                   std::max(worst, 33.3f), ImVec2(-FLT_MIN, 60.0f));
  bool vsync = Application::Get().GetWindow()->IsVSync();
  if (ImGui::Checkbox("VSync", &vsync))
    Application::Get().GetWindow()->SetVSync(vsync);
  ImGui::SameLine();
  ImGui::TextDisabled(vsync ? "(frames wait for the display)"
                            : "(lowest latency, uses more CPU and GPU)");

  ImGui::SeparatorText("Memory");
  ImGui::Text("Process (resident): %.1f MB",
              static_cast<double>(m_ResidentBytes) / BytesPerMB);

  ImGui::SeparatorText("Document");
  if (const Sepia::PageCacheStats *stats = m_View->GetCacheStats()) {
    ImGui::Text("Opened in %.2f ms, %u pages", m_OpenTimeMs,
                m_View->GetPageCount());
    ImGui::Text("Page textures: %u, %.1f / %.0f MB", stats->Textures,
                static_cast<double>(stats->TextureBytes) / BytesPerMB,
                static_cast<double>(stats->BudgetBytes) / BytesPerMB);
    ImGui::Text("Renders: %llu done, %u queued%s",
                static_cast<unsigned long long>(stats->RendersDone),
                stats->Queued, stats->Rendering ? ", rendering" : "");
    ImGui::Text("Render time: last %.1f ms, avg %.1f ms", stats->LastRenderMs,
                stats->AverageRenderMs);
    if (const Sepia::PageCacheStats *thumbs =
            m_View->GetThumbnailStats())
      ImGui::Text("Thumbnails: %u, %.1f / %.0f MB, %u queued", thumbs->Textures,
                  static_cast<double>(thumbs->TextureBytes) / BytesPerMB,
                  static_cast<double>(thumbs->BudgetBytes) / BytesPerMB,
                  thumbs->Queued);
  } else {
    ImGui::TextDisabled("No document open");
  }

  ImGui::SetNextItemWidth(160.0f);
  if (ImGui::SliderInt("Cache budget (MB)", &m_CacheBudgetMB, 32, 2048))
    m_View->SetCacheBudget(static_cast<size_t>(m_CacheBudgetMB) * BytesPerMB);

  ImGui::SeparatorText("Modules");
  for (const auto &info : m_Loader.GetModules()) {
    for (const auto *library : {&info.View, &info.Edit}) {
      if (library->Name.empty())
        continue;
      auto loaded = library->Loaded.lock();
      ImGui::Text("%s: %s", library->Name.c_str(),
                  loaded ? "loaded" : "not loaded");
      if (loaded && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", loaded->GetPath().c_str());
    }
  }

  ImGui::End();
}

void SepiaLayer::OnEvent(Event &e) {
  EventDispatcher dispatcher(e);
  // Anything from the window may change what's shown.
  m_InputUntil = std::chrono::steady_clock::now() + InputTail;
  Sepia::Frames::Request();

  dispatcher.Dispatch<KeyPressedEvent>(
      BIND_EVENT_FN(SepiaLayer::OnKeyPressedEvent));
  // The app leaves closing to us (ClientControlsExitEvent), so unsaved
  // changes can be saved first.
  dispatcher.Dispatch<WindowCloseEvent>([this](WindowCloseEvent &) {
    RequestExit();
    return true;
  });
}

bool SepiaLayer::OnKeyPressedEvent(KeyPressedEvent &e) {
  // Keys typed into a text box (a note, the page number) are its own.
  if (ImGui::GetIO().WantTextInput)
    return false;
  // While presenting, the presentation takes the keys (it ends with Esc);
  // while exporting, nothing may change the document.
  if (m_View->IsPresenting() || m_View->IsExporting() ||
      m_View->IsRecognizing())
    return true;

  bool ctrl = Input::IsKeyPressed(KeyCode::RightControl) ||
              Input::IsKeyPressed(KeyCode::LeftControl);
  bool shift = Input::IsKeyPressed(KeyCode::RightShift) ||
               Input::IsKeyPressed(KeyCode::LeftShift);

  if (ctrl) {
    switch (e.GetKeyCode()) {
    case KeyCode::E:
      if (shift)
        RequestExport();
      else
        RequestEditMode(!IsEditMode());
      return true;
    case KeyCode::N:
      if (shift)
        ShowTemplates();
      else
        RequestNew();
      return true;
    case KeyCode::S:
      if (shift)
        RequestSaveAs();
      else
        Save();
      return true;
    case KeyCode::Z:
      if (shift)
        m_View->Redo();
      else
        m_View->Undo();
      return true;
    case KeyCode::Y:
      m_View->Redo();
      return true;
    case KeyCode::P:
      RequestPrint();
      return true;
    case KeyCode::O:
      RequestOpenDialog();
      return true;
    case KeyCode::A:
      if (!shift) {
        m_View->SelectAllText();
        return !m_View->IsEditing() || m_View->WantsTextKeys() || m_View->HasGrid();
      }
      if (m_View->IsEditing())
        return false;
      m_View->ToggleAnnotations();
      return true;
    case KeyCode::C:
      if (!m_View->HasTextSelection())
        return false;
      m_View->CopySelection();
      return true;
    case KeyCode::F:
      m_View->OpenFind();
      return true;
    case KeyCode::G: // Next match, or with Shift the one before
      m_View->FindNext(shift);
      return true;
    case KeyCode::Tab: // Ctrl+Tab and Ctrl+Shift+Tab: the next or last tab
    case KeyCode::PageDown:
    case KeyCode::PageUp:
      // In a spreadsheet the page keys go from sheet to sheet.
      if (m_View->HasGrid() && e.GetKeyCode() != KeyCode::Tab) {
        m_View->NextSheet(e.GetKeyCode() == KeyCode::PageUp ? -1 : 1);
        return true;
      }
      if (m_Tabs.size() > 1 && m_Active >= 0) {
        const int count = static_cast<int>(m_Tabs.size());
        const bool back = e.GetKeyCode() == KeyCode::PageUp ||
                          (e.GetKeyCode() == KeyCode::Tab && shift);
        m_SwitchTo = (m_Active + (back ? count - 1 : 1)) % count;
      }
      return true;
    case KeyCode::W:
      RequestClose();
      return true;
    case KeyCode::Equal: // Ctrl+= and Ctrl++ (same key)
    case KeyCode::KPAdd:
      m_View->ZoomIn();
      return true;
    case KeyCode::Minus:
    case KeyCode::KPSubtract:
      m_View->ZoomOut();
      return true;
    case KeyCode::D0:
    case KeyCode::KP0:
      m_View->SetZoom(1.0f);
      return true;
    default:
      return false;
    }
  }

  // The grid moves by these itself.
  if (m_View->HasGrid() && (e.GetKeyCode() == KeyCode::PageDown || e.GetKeyCode() == KeyCode::PageUp ||
                            e.GetKeyCode() == KeyCode::Home || e.GetKeyCode() == KeyCode::End))
    return false;
  switch (e.GetKeyCode()) {
  case KeyCode::F5:
    m_View->StartPresenting();
    return true;
  case KeyCode::F11:
    SetFullScreen(!IsFullScreen());
    return true;
  case KeyCode::F3:
    m_ShowPerformance = !m_ShowPerformance;
    return true;
  case KeyCode::F4:
    m_View->ShowSidebar() = !m_View->ShowSidebar();
    return true;
  case KeyCode::PageDown:
    m_View->ScrollByPage(1);
    return true;
  case KeyCode::PageUp:
    m_View->ScrollByPage(-1);
    return true;
  case KeyCode::Home:
  case KeyCode::End:
    if (m_View->WantsTextKeys())
      return false;
    if (e.GetKeyCode() == KeyCode::End) {
      if (m_View->GetPageCount() > 0)
        m_View->GoToPage(m_View->GetPageCount() - 1);
      return true;
    }
    m_View->GoToPage(0);
    return true;
  default:
    return false;
  }
}

// ---------------------------------------------------------------------------
// Autosave and recovery

// A copy is written once the document has been left alone this long, or
// at least this often while it keeps changing.

void SepiaLayer::Autosave() {
  if (!m_Document || !IsEditMode())
    return;
  Sepia::Document::Autosave &state = m_Document->GetAutosave();
  // Saved, or undone back to how it was: no copy needed.
  if (!m_View->IsModified()) {
    if (!state.Id.empty() || state.Pending)
      m_Document->ForgetRecovery();
    return;
  }
  const double now = ImGui::GetTime();
  const uint64_t version = m_View->GetChangeVersion();
  if (version != state.SeenVersion) {
    if (!state.Pending)
      state.PendingSince = now;
    state.SeenVersion = version;
    state.ChangedAt = now;
    state.Pending = true;
  }
  if (!m_AutosaveOn || !state.Pending)
    return;
  if (now - state.ChangedAt >= AutosaveIdle ||
      now - state.PendingSince >= AutosaveEvery)
    WriteRecovery(*m_Document, *m_View);
}

void SepiaLayer::WriteRecovery(Sepia::Document &document,
                                        Sepia::DocumentView &view) {
  Sepia::Document::Autosave &state = document.GetAutosave();
  if (state.Id.empty())
    state.Id = Sepia::Recovery::NewId();
  // Not tried again until it changes again, if it fails.
  state.Pending = false;
  state.WrittenVersion = view.GetChangeVersion();
  std::string error;
  const auto start = std::chrono::steady_clock::now();
  const bool ok = Sepia::Recovery::Write(
      state.Id, document.GetPath(), document.GetName(), document.GetExtension(),
      [&](const std::filesystem::path &path, std::string &writeError) {
        return view.WriteRecovery(path, writeError);
      },
      error);
  if (!ok) {
    m_LastError = "Couldn't autosave " + document.GetName() + ": " + error;
    FE_CLI_ERROR("{}", m_LastError);
    return;
  }
  FE_CLI_TRACE("Autosaved {} in {:.1f} ms", document.GetName(),
               std::chrono::duration<float, std::milli>(
                   std::chrono::steady_clock::now() - start)
                   .count());
}

void SepiaLayer::RecoverDocument(
    const Sepia::Recovery::Entry &entry, const std::string &password) {
  const std::string name =
      !entry.Original.empty() ? entry.Original.filename().string()
      : !entry.Name.empty()   ? entry.Name
                              : std::string("a document");
  Sepia::OpenDocumentResult result =
      m_Loader.Open(entry.File, Sepia::OpenMode::Edit, password);
  if (!result.Doc && result.NeedsPassword) {
    m_PasswordPrompt.Requested = true;
    m_PasswordPrompt.Path = entry.Original.empty() ? std::filesystem::path(name)
                                                   : entry.Original;
    m_PasswordPrompt.Mode = Sepia::OpenMode::Edit;
    m_PasswordPrompt.Wrong = !password.empty();
    m_PasswordPrompt.InPlace = false;
    m_PasswordPrompt.RecoverId = entry.Id;
    return;
  }
  m_PasswordPrompt.RecoverId.clear();
  if (!result.Doc) {
    m_LastError = "Couldn't recover " + name + ": " + result.Error;
    FE_CLI_ERROR("{}", m_LastError);
    return;
  }

  // In a tab of its own, as the document it was.
  auto view = std::make_unique<Sepia::DocumentView>();
  view->CopyPreferences(*m_View);
  view->SetZoom(m_View->GetZoom());
  StashActive();
  m_Tabs.push_back(Tab{m_NextTabId++, nullptr, nullptr, {}});
  m_Active = static_cast<int>(m_Tabs.size()) - 1;
  m_View = std::move(view);
  m_SelectTab = true;

  m_LastError.clear();
  m_Document = std::move(result.Doc);
  m_Document->SetPath(entry.Original);
  if (entry.Original.empty())
    m_Document->SetUntitledName(entry.Name.empty() ? "Recovered" : entry.Name);
  m_Document->SetExtension(entry.Extension);
  m_Password = password;
  m_PasswordPrompt.Done = true;
  m_View->SetDocument(&m_Document->Get(), m_CacheBudgetMB * BytesPerMB,
                      ThumbnailBudgetBytes);
  // Unsaved until saved, though it was just opened.
  m_View->MarkRecovered();
  const bool untitled = entry.Original.empty();
  m_View->SetEditAvailable(untitled || m_Loader.CanEdit(entry.Original));
  m_View->SetViewAvailable(!untitled);
  UpdateDocumentInfo();
  m_Templates.Close();
  // The copy is this document's own now, written again (as this run's)
  // straight away; until then it's still there to recover.
  Sepia::Document::Autosave &state = m_Document->GetAutosave();
  state.Id = entry.Id;
  state.SeenVersion = m_View->GetChangeVersion();
  state.Pending = true;
  state.ChangedAt = state.PendingSince = ImGui::GetTime() - AutosaveIdle;
  std::erase_if(m_Leftovers,
                [&](const Leftover &l) { return l.Entry.Id == entry.Id; });
  m_Status = "Recovered " + name + ": save it to keep the changes";
  m_StatusTime = 8.0f;
  FE_CLI_INFO("Recovered {}", name);
}

// When a copy was written: the time today, else the date too.
static std::string DescribeTime(int64_t time) {
  const std::time_t then = static_cast<std::time_t>(time);
  const std::time_t now = std::time(nullptr);
  std::tm a{}, b{};
  localtime_r(&then, &a);
  localtime_r(&now, &b);
  char text[64];
  if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday)
    std::strftime(text, sizeof(text), "Today %H:%M", &a);
  else
    std::strftime(text, sizeof(text), "%d %b %Y %H:%M", &a);
  return text;
}

void SepiaLayer::DrawRecoveryDialog() {
  static const char *popup = "Recover Documents";
  if (std::exchange(m_RecoveryRequested, false) && !m_Leftovers.empty())
    ImGui::OpenPopup(popup);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  const float font = ImGui::GetFontSize();
  ImGui::PushTextWrapPos(font * 30.0f);
  ImGui::TextUnformatted(
      m_Leftovers.size() == 1
          ? "The app closed without saving the changes to this document. "
            "Recover it to carry on where you left off."
          : "The app closed without saving the changes to these documents. "
            "Recover them to carry on where you left off.");
  ImGui::PopTextWrapPos();
  ImGui::Spacing();

  size_t chosen = 0;
  if (ImGui::BeginTable("##leftovers", 3,
                        ImGuiTableFlags_BordersInnerH |
                            ImGuiTableFlags_SizingFixedFit,
                        ImVec2(font * 30.0f, 0.0f))) {
    ImGui::TableSetupColumn("##choose");
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##time");
    for (size_t i = 0; i < m_Leftovers.size(); ++i) {
      Leftover &l = m_Leftovers[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::Checkbox("##chosen", &l.Chosen);
      ImGui::TableNextColumn();
      const std::string name = !l.Entry.Original.empty()
                                   ? l.Entry.Original.filename().string()
                               : !l.Entry.Name.empty() ? l.Entry.Name
                                                       : std::string("Untitled");
      ImGui::TextUnformatted(name.c_str());
      if (l.Entry.Original.empty())
        ImGui::TextDisabled("Never saved");
      else
        ImGui::TextDisabled("%s", l.Entry.Original.parent_path().string().c_str());
      ImGui::TableNextColumn();
      ImGui::TextDisabled("%s", DescribeTime(l.Entry.Time).c_str());
      ImGui::PopID();
      chosen += l.Chosen;
    }
    ImGui::EndTable();
  }
  ImGui::Spacing();

  const float button = font * 6.5f;
  const ImGuiStyle &style = ImGui::GetStyle();
  ImGui::BeginDisabled(chosen == 0);
  if (ImGui::Button("Discard...", ImVec2(button, 0.0f)))
    m_ConfirmDiscard = true;
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Delete the chosen copies, losing their changes");
  ImGui::SameLine();
  ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - button * 2.0f -
                       style.ItemSpacing.x);
  bool recover = false;
  ImGui::BeginDisabled(chosen == 0);
  if (ImGui::Button("Recover", ImVec2(button, 0.0f)))
    recover = true;
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Not Now", ImVec2(button, 0.0f)) ||
      ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::SetItemTooltip("Keep them, and ask again next time");

  // Discarding asks first: what's lost can't come back.
  if (std::exchange(m_ConfirmDiscard, false))
    ImGui::OpenPopup("##confirm-discard");
  if (ImGui::BeginPopup("##confirm-discard")) {
    ImGui::Text("Delete %zu %s? Their unsaved changes are lost.", chosen,
                chosen == 1 ? "copy" : "copies");
    if (ImGui::Button("Delete")) {
      for (const Leftover &l : m_Leftovers)
        if (l.Chosen)
          Sepia::Recovery::Remove(l.Entry.Id);
      std::erase_if(m_Leftovers, [](const Leftover &l) { return l.Chosen; });
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Keep"))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  if (m_Leftovers.empty())
    ImGui::CloseCurrentPopup();

  std::vector<Sepia::Recovery::Entry> toRecover;
  if (recover) {
    for (const Leftover &l : m_Leftovers)
      if (l.Chosen)
        toRecover.push_back(l.Entry);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();

  // After the popup: each opens in its tab. One needing a password asks
  // for it; the rest wait until next time.
  for (const Sepia::Recovery::Entry &entry : toRecover) {
    RecoverDocument(entry, {});
    if (!m_PasswordPrompt.RecoverId.empty())
      break;
  }
}

} // namespace Ferret
