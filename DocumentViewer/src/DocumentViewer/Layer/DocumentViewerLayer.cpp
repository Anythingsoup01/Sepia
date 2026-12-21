#include "DocumentViewerLayer.h"
#include "DocumentViewer/UI/FileDialog.h"
#include "DocumentViewer/UI/IconFont.h"
#include "Ferret.h"
#include "imgui.h"
#include "imgui_internal.h" // ImGuiDockNodeFlags_NoTabBar

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <unistd.h>

namespace Ferret {

static constexpr size_t BytesPerMB = 1024 * 1024;
// Thumbnails are small; this holds a few hundred of them.
static constexpr size_t ThumbnailBudgetBytes = 48 * BytesPerMB;

DocumentViewerLayer::DocumentViewerLayer(std::filesystem::path startupPath)
    : m_StartupPath(std::move(startupPath)) {}

void DocumentViewerLayer::OnAttach() {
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
    static const ImWchar range[] = {DocumentViewer::Icons::First,
                                    DocumentViewer::Icons::Last, 0};
    icons.GlyphRanges = range;
    io.Fonts->AddFontFromMemoryTTF(
        const_cast<unsigned char *>(DocumentViewer::Icons::FontData),
        sizeof(DocumentViewer::Icons::FontData),
        13.0f /* As the text, which merging needs */,
        &icons);
  }

  std::string dialogError;
  if (!DocumentViewer::FileDialog::Init(dialogError))
    FE_CLI_ERROR("File dialogs unavailable: {}", dialogError);

  Settings &settings = Application::Get().GetSettings();
  m_Recent.Load(settings.GetDirectory());
  m_ShowPerformance = settings.Get("show-performance", false);
  m_CacheBudgetMB = settings.Get("page-cache-mb", 256);
  m_View.SetZoom(settings.Get("zoom", 1.0f));
  m_View.ShowSidebar() = settings.Get("show-sidebar", true);
  m_View.ShowAnnotations() = settings.Get("show-annotations", false);
  m_View.Section() = static_cast<DocumentViewer::ToolbarSection>(
      std::clamp(settings.Get("toolbar-section", 0), 0, 2));
  Application::Get().GetWindow()->SetVSync(settings.Get("vsync", true));

  if (!m_StartupPath.empty())
    OpenDocument(m_StartupPath);
}

void DocumentViewerLayer::OnDetach() {
  Settings &settings = Application::Get().GetSettings();
  settings.Set("show-performance", m_ShowPerformance);
  settings.Set("page-cache-mb", m_CacheBudgetMB);
  settings.Set("zoom", m_View.GetZoom());
  settings.Set("show-sidebar", m_View.ShowSidebar());
  settings.Set("show-annotations", m_View.ShowAnnotations());
  settings.Set("toolbar-section", static_cast<int>(m_View.Section()));
  settings.Set("vsync", Application::Get().GetWindow()->IsVSync());
  CloseDocument();
  DocumentViewer::FileDialog::Quit();
}

void DocumentViewerLayer::OnUpdate(float deltaTime) {
  m_FrameTimes[m_FrameIndex] = deltaTime * 1000.0f;
  m_FrameIndex = (m_FrameIndex + 1) % m_FrameTimes.size();

  m_MemoryTimer -= deltaTime;
  if (m_MemoryTimer <= 0.0f) {
    UpdateMemoryUsage();
    m_MemoryTimer = 0.25f;
  }
}

void DocumentViewerLayer::UpdateMemoryUsage() {
  // /proc/self/statm: total and resident sizes, in pages.
  std::ifstream statm("/proc/self/statm");
  size_t total = 0, resident = 0;
  if (statm >> total >> resident)
    m_ResidentBytes = resident * static_cast<size_t>(sysconf(_SC_PAGESIZE));
}

void DocumentViewerLayer::OpenDocument(const std::filesystem::path &path,
                                       DocumentViewer::OpenMode mode) {
  // Close the current document first, so opening a file of the same type
  // reuses the loaded module while one of another type lets it unload.
  CloseDocument();

  auto start = std::chrono::steady_clock::now();
  DocumentViewer::OpenDocumentResult result = m_Loader.Open(path, mode);
  auto end = std::chrono::steady_clock::now();
  m_OpenTimeMs = std::chrono::duration<float, std::milli>(end - start).count();

  if (!result.Doc) {
    m_LastError = path.string() + ": " + result.Error;
    FE_CLI_ERROR("{}", m_LastError);
    return;
  }

  m_LastError.clear();
  m_Document = std::move(result.Doc);
  // Before the render thread takes the document.
  m_Recent.Add(path, m_Document->Get().GetPageCount(), RenderThumbnail());
  m_View.SetDocument(&m_Document->Get(), m_CacheBudgetMB * BytesPerMB,
                     ThumbnailBudgetBytes);
  m_View.SetEditAvailable(m_Loader.CanEdit(path));
  Application::Get().GetSettings().Set("last-open-path", path.string());
  FE_CLI_INFO("Opened {} ({} pages{}) in {:.2f} ms", path.string(),
              m_View.GetPageCount(), IsEditMode() ? ", for editing" : "",
              m_OpenTimeMs);
}

void DocumentViewerLayer::CloseDocument() {
  m_View.SetDocument(nullptr, 0, 0); // Stops the render thread first
  // The picture as the document was left, edits and all.
  if (m_Document)
    m_Recent.SetThumbnail(m_Document->GetPath(), RenderThumbnail());
  m_Document.reset();
}

DocumentCore::PageBitmap DocumentViewerLayer::RenderThumbnail() {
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

void DocumentViewerLayer::RequestOpen(const std::filesystem::path &path) {
  ConfirmThen(PendingAction::Open, path);
}

void DocumentViewerLayer::RequestClose() {
  if (m_Document)
    ConfirmThen(PendingAction::Close);
}

void DocumentViewerLayer::RequestEditMode(bool edit) {
  // Only leaving edit mode can lose anything.
  if (edit)
    SetEditMode(true);
  else if (IsEditMode())
    ConfirmThen(PendingAction::LeaveEdit);
}

void DocumentViewerLayer::RequestExit() { ConfirmThen(PendingAction::Exit); }

void DocumentViewerLayer::ConfirmThen(PendingAction action,
                                      std::filesystem::path path) {
  if (!IsModified()) {
    Perform(action, path);
    return;
  }
  m_Pending = action;
  m_PendingPath = std::move(path);
  m_UnsavedDialogRequested = true;
}

void DocumentViewerLayer::Perform(PendingAction action,
                                  const std::filesystem::path &path) {
  switch (action) {
  case PendingAction::None:
    break;
  case PendingAction::Open:
    OpenDocument(path);
    break;
  case PendingAction::Close:
    CloseDocument();
    break;
  case PendingAction::LeaveEdit:
    SetEditMode(false);
    break;
  case PendingAction::Exit:
    Application::Get().OnApplicationExit();
    break;
  }
}

bool DocumentViewerLayer::Save() {
  if (!IsEditMode())
    return false;
  bool saved = m_View.Save(m_Document->GetPath());
  if (saved)
    FE_CLI_INFO("Saved {}", m_Document->GetPath().string());
  return saved;
}

void DocumentViewerLayer::RequestSaveAs() {
  if (IsEditMode())
    m_SaveAsRequested = true;
}

bool DocumentViewerLayer::SaveAs(const std::filesystem::path &path) {
  if (!IsEditMode() || path.empty())
    return false;
  if (!m_View.Save(path))
    return false;
  // The open document is the copy now, as in other editors.
  m_Document->SetPath(path);
  Application::Get().GetSettings().Set("last-open-path", path.string());
  m_Recent.Add(path, m_View.GetPageCount(), {});
  FE_CLI_INFO("Saved as {}", path.string());
  return true;
}

void DocumentViewerLayer::DrawUnsavedDialog() {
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
  std::string name =
      m_Document ? m_Document->GetPath().filename().string() : "the document";
  ImGui::Text("Save changes to %s before %s?", name.c_str(), doing);
  ImGui::TextDisabled("Changes that aren't saved will be lost.");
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

void DocumentViewerLayer::DrawSaveAsDialog() {
  if (!m_SaveAsRequested)
    return;
  m_SaveAsRequested = false;
  if (!IsEditMode())
    return;
  // The desktop's dialog asks before replacing a file.
  std::string error;
  std::optional<std::filesystem::path> path = DocumentViewer::FileDialog::Save(
      DocumentFilters(false), m_Document->GetPath(), error);
  if (!error.empty())
    m_LastError = error;
  if (path)
    SaveAs(*path);
}

std::vector<DocumentViewer::FileDialog::Filter>
DocumentViewerLayer::DocumentFilters(bool all) const {
  // One per format ("PDF documents"), and with all, one for every format.
  std::vector<DocumentViewer::FileDialog::Filter> filters;
  std::string every;
  for (const auto &module : m_Loader.GetModules()) {
    std::string extensions, name;
    for (const std::string &extension : module.Extensions) {
      std::string bare = extension.substr(1);
      extensions += (extensions.empty() ? "" : ",") + bare;
      every += (every.empty() ? "" : ",") + bare;
      if (name.empty())
        for (char c : bare)
          name += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    filters.push_back({name + " documents", extensions});
  }
  if (all && filters.size() > 1)
    filters.insert(filters.begin(), {"All supported documents", every});
  return filters;
}

bool DocumentViewerLayer::CanEditDocument() const {
  return m_Document && m_Loader.CanEdit(m_Document->GetPath());
}

void DocumentViewerLayer::SetEditMode(bool edit) {
  if (!m_Document || edit == IsEditMode() || (edit && !CanEditDocument()))
    return;

  std::filesystem::path path = m_Document->GetPath();
  ImVec2 scroll = m_View.GetScroll();
  auto mode = edit ? DocumentViewer::OpenMode::Edit
                   : DocumentViewer::OpenMode::View;

  // Close before reopening: the worker finishes pending saves, so the other
  // module reads the latest annotations, and the old module can unload.
  OpenDocument(path, mode);
  if (!m_Document) {
    // The other module couldn't open it: go back to how it was.
    std::string error = m_LastError;
    OpenDocument(path, edit ? DocumentViewer::OpenMode::View
                            : DocumentViewer::OpenMode::Edit);
    m_LastError = error;
  }
  // Zoom is the view's own, so the same scroll is the same place.
  if (m_Document)
    m_View.SetScroll(scroll);
}

void DocumentViewerLayer::OnUIRender() {
  DrawOpenDialog();
  DrawUnsavedDialog();
  DrawSaveAsDialog();

  // Always fill Ferret's dockspace. OnUIRender runs inside its "MyDockSpace"
  // window, so this gives the same ID. Docking into a split dockspace puts
  // the window in the central node, so this still works once there are side
  // panels.
  ImGui::SetNextWindowDockID(ImGui::GetID("MyDockSpace"), ImGuiCond_Always);

  // No tab bar on the node hosting this window, and so no way to drag it out.
  ImGuiWindowClass windowClass;
  windowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
  ImGui::SetNextWindowClass(&windowClass);

  ImGui::Begin("Document", nullptr,
               ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavInputs);
  if (!m_LastError.empty())
    ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "%s", m_LastError.c_str());
  m_View.Draw();
  // With nothing open, the documents opened before.
  DocumentViewer::StartPage::Action start;
  if (!m_Document)
    start = m_StartPage.Draw(m_Recent, [this](const std::filesystem::path &p) {
      return m_Loader.CanEdit(p);
    });
  ImGui::End();

  switch (start.Type) {
  case DocumentViewer::StartPage::Action::Open:
    RequestOpen(start.Path);
    break;
  case DocumentViewer::StartPage::Action::OpenForEditing:
    OpenDocument(start.Path, DocumentViewer::OpenMode::Edit);
    break;
  case DocumentViewer::StartPage::Action::OpenDialog:
    RequestOpenDialog();
    break;
  default:
    break;
  }

  // After drawing, not during: reopening replaces what the view drew from.
  if (std::optional<bool> edit = m_View.TakeEditRequest())
    RequestEditMode(*edit);
  if (m_View.TakeOpenRequest())
    RequestOpenDialog();

  if (m_ShowPerformance)
    DrawPerformance();
}

void DocumentViewerLayer::DrawOpenDialog() {
  if (!m_OpenDialogRequested)
    return;
  m_OpenDialogRequested = false;
  std::string last =
      Application::Get().GetSettings().Get("last-open-path", "");
  std::string error;
  std::optional<std::filesystem::path> path =
      DocumentViewer::FileDialog::Open(DocumentFilters(true), last, error);
  if (!error.empty())
    m_LastError = error;
  if (path)
    RequestOpen(*path);
}

void DocumentViewerLayer::DrawPerformance() {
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
  if (const DocumentViewer::PageCacheStats *stats = m_View.GetCacheStats()) {
    ImGui::Text("Opened in %.2f ms, %u pages", m_OpenTimeMs,
                m_View.GetPageCount());
    ImGui::Text("Page textures: %u, %.1f / %.0f MB", stats->Textures,
                static_cast<double>(stats->TextureBytes) / BytesPerMB,
                static_cast<double>(stats->BudgetBytes) / BytesPerMB);
    ImGui::Text("Renders: %llu done, %u queued%s",
                static_cast<unsigned long long>(stats->RendersDone),
                stats->Queued, stats->Rendering ? ", rendering" : "");
    ImGui::Text("Render time: last %.1f ms, avg %.1f ms", stats->LastRenderMs,
                stats->AverageRenderMs);
    if (const DocumentViewer::PageCacheStats *thumbs =
            m_View.GetThumbnailStats())
      ImGui::Text("Thumbnails: %u, %.1f / %.0f MB, %u queued", thumbs->Textures,
                  static_cast<double>(thumbs->TextureBytes) / BytesPerMB,
                  static_cast<double>(thumbs->BudgetBytes) / BytesPerMB,
                  thumbs->Queued);
  } else {
    ImGui::TextDisabled("No document open");
  }

  ImGui::SetNextItemWidth(160.0f);
  if (ImGui::SliderInt("Cache budget (MB)", &m_CacheBudgetMB, 32, 2048))
    m_View.SetCacheBudget(static_cast<size_t>(m_CacheBudgetMB) * BytesPerMB);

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

void DocumentViewerLayer::OnEvent(Event &e) {
  EventDispatcher dispatcher(e);

  dispatcher.Dispatch<KeyPressedEvent>(
      BIND_EVENT_FN(DocumentViewerLayer::OnKeyPressedEvent));
  // The app leaves closing to us (ClientControlsExitEvent), so unsaved
  // changes can be saved first.
  dispatcher.Dispatch<WindowCloseEvent>([this](WindowCloseEvent &) {
    RequestExit();
    return true;
  });
}

bool DocumentViewerLayer::OnKeyPressedEvent(KeyPressedEvent &e) {
  // Keys typed into a text box (a note, the page number) are its own.
  if (ImGui::GetIO().WantTextInput)
    return false;

  bool ctrl = Input::IsKeyPressed(KeyCode::RightControl) ||
              Input::IsKeyPressed(KeyCode::LeftControl);
  bool shift = Input::IsKeyPressed(KeyCode::RightShift) ||
               Input::IsKeyPressed(KeyCode::LeftShift);

  if (ctrl) {
    switch (e.GetKeyCode()) {
    case KeyCode::E:
      RequestEditMode(!IsEditMode());
      return true;
    case KeyCode::S:
      if (shift)
        RequestSaveAs();
      else
        Save();
      return true;
    case KeyCode::Z:
      if (shift)
        m_View.Redo();
      else
        m_View.Undo();
      return true;
    case KeyCode::Y:
      m_View.Redo();
      return true;
    case KeyCode::O:
      RequestOpenDialog();
      return true;
    case KeyCode::A:
      if (!shift) {
        m_View.SelectAllText();
        return !m_View.IsEditing();
      }
      if (m_View.IsEditing())
        return false;
      m_View.ShowAnnotations() = !m_View.ShowAnnotations();
      return true;
    case KeyCode::C:
      if (!m_View.HasTextSelection())
        return false;
      m_View.CopySelection();
      return true;
    case KeyCode::F:
      m_View.OpenFind();
      return true;
    case KeyCode::G: // Next match, or with Shift the one before
      m_View.FindNext(shift);
      return true;
    case KeyCode::W:
      RequestClose();
      return true;
    case KeyCode::Equal: // Ctrl+= and Ctrl++ (same key)
    case KeyCode::KPAdd:
      m_View.ZoomIn();
      return true;
    case KeyCode::Minus:
    case KeyCode::KPSubtract:
      m_View.ZoomOut();
      return true;
    case KeyCode::D0:
    case KeyCode::KP0:
      m_View.SetZoom(1.0f);
      return true;
    default:
      return false;
    }
  }

  switch (e.GetKeyCode()) {
  case KeyCode::F3:
    m_ShowPerformance = !m_ShowPerformance;
    return true;
  case KeyCode::F4:
    m_View.ShowSidebar() = !m_View.ShowSidebar();
    return true;
  case KeyCode::PageDown:
    m_View.ScrollByPage(1);
    return true;
  case KeyCode::PageUp:
    m_View.ScrollByPage(-1);
    return true;
  case KeyCode::Home:
    m_View.GoToPage(0);
    return true;
  case KeyCode::End:
    if (m_View.GetPageCount() > 0)
      m_View.GoToPage(m_View.GetPageCount() - 1);
    return true;
  default:
    return false;
  }
}

} // namespace Ferret
