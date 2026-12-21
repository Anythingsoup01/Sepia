#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/UI/FileDialog.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/Widgets.h"
#include "DocumentViewer/View/TextSelection.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <span>
#include <cstdio>

namespace DocumentViewer {

// 100% zoom shows a page at its printed size on a 96 DPI screen, as most
// viewers do: 96 view units per inch, 72 points per inch.
static constexpr float UnitsPerPoint = 96.0f / 72.0f;
// Space between pages and around the strip, in view units.
static constexpr float PageGap = 16.0f;
// Each zoom step multiplies or divides the zoom by this.
static constexpr float ZoomStep = 1.1f;
// The most pixels one page texture may have (4 bytes each, so 64 MB). Past
// this, high zoom shows a stretched texture; drawing only the visible part of
// a page (tiling) would lift the limit later.
static constexpr float MaxPagePixels = 16.0f * 1024.0f * 1024.0f;
// The page sidebar's starting width; the user can drag it wider.
static constexpr float SidebarWidth = 200.0f;
// A note's icon, in view units: the same size on screen at any zoom.
static constexpr float NoteIconSize = 22.0f;
// How far, in view units, the mouse must move before a press is a drag.
static constexpr float DragThreshold = 3.0f;
// How opaque highlights are drawn over the page.
static constexpr uint8_t HighlightAlpha = 110;
static const ImU32 SelectionColor = IM_COL32(40, 120, 255, 255);
static const char *EditorPopup = "##annotation-editor";
// The cards beside the pages with what notes say, in font sizes: their
// width, and the gap between them and the page.
static constexpr float MarginCardEms = 14.0f;
static constexpr float MarginGapEms = 1.5f;
// The most lines of a note a card shows; the rest is in its tooltip.
static constexpr float MarginCardLines = 8.0f;

// 0xRRGGBB to an ImGui colour.
static ImU32 ToImColor(uint32_t rgb, uint8_t alpha = 255) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha);
}

static ImU32 Darker(uint32_t rgb, float amount) {
  auto channel = [&](int shift) {
    return static_cast<uint32_t>(((rgb >> shift) & 0xFF) * (1.0f - amount));
  };
  return ToImColor((channel(16) << 16) | (channel(8) << 8) | channel(0));
}

// A button drawn pressed while on.

void DocumentView::SetDocument(DocumentCore::IDocument *document,
                               size_t cacheBudgetBytes,
                               size_t thumbnailBudgetBytes) {
  StopRendering();
  m_Suspended = false;
  m_Layout.Clear();
  m_ViewLayout.Clear();
  m_Document = nullptr;
  m_CurrentPage = 0;
  m_PendingScroll = ImVec2(0.0f, 0.0f);

  m_Annotations.Clear();
  m_Editable = nullptr;
  m_EditFeatures = 0;
  m_EditRequest.reset();
  m_DocumentModified = m_DocumentCanUndo = m_DocumentCanRedo = false;
  m_EditError.clear();
  m_InsertRequested = false;
  m_Selected = 0;
  m_Drag.reset();
  m_PendingNote.reset();
  m_EditorOpen = m_EditorRequested = false;
  m_FormFields.clear();
  m_FormWidgets.clear();
  m_Field.reset();
  m_ChoiceField.reset();
  m_PageItems.clear();
  m_SelectedItem = m_HoveredItem = -1;
  m_ItemDrag.reset();
  m_TextEdit.reset();
  m_Back.clear();
  m_Find.Matches.clear();
  m_Find.Searched.clear();
  m_TextSelection.reset();
  m_Links.clear();
  m_Outline.clear();
  m_PressLink = nullptr;

  if (!document)
    return;

  m_Document = document;
  m_CacheBudget = cacheBudgetBytes;
  m_ThumbnailBudget = thumbnailBudgetBytes;

  // Read now, while no other thread uses the document.
  m_Editable = document->AsEditable();
  m_EditFeatures = m_Editable ? m_Editable->GetEditFeatures() : 0;
  std::vector<DocumentCore::Annotation> annotations;
  std::string error;
  bool loaded = document->LoadAnnotations(annotations, error);
  if (!loaded && m_Editable)
    error += ". Editing them is off, so they aren't overwritten.";
  m_Annotations.Reset(annotations, m_Editable && loaded, error);
  if (IsEditing() && !HasTool(m_Tool))
    m_Tool = EditTool::Select;
  // An edit module may start with changes to save (annotations to move into
  // the file, say).
  if (m_Editable)
    ReadDocumentState();
  ReadNavigation();

  StartRendering();
}

void DocumentView::StopRendering() {
  // Everything that renders goes before the worker, which may be rendering
  // from the document.
  m_Sidebar.SetDocument(nullptr, nullptr, 0);
  m_Cache.reset();
  m_Worker.reset();
  m_Text.clear();
  m_Visible.clear();
}

void DocumentView::StartRendering() {
  DocumentCore::IDocument &document = *m_Document;
  std::vector<DocumentCore::PageSize> sizes;
  sizes.reserve(document.GetPageCount());
  for (uint32_t i = 0; i < document.GetPageCount(); ++i)
    sizes.push_back(document.GetPageSize(i));
  m_ViewLayout.Build(sizes, m_TwoPages);
  m_Layout.Build(std::move(sizes));
  ResetTextAndFind();
  m_CurrentPage = std::min(m_CurrentPage, m_Layout.GetCount() - 1);

  m_Worker = std::make_unique<RenderWorker>(document);
  m_Worker->SetNight(m_Night);
  // The main view's cache is made first, so its pages render first.
  m_Cache = std::make_unique<PageCache>(*m_Worker, m_Layout.GetCount(),
                                        m_CacheBudget);
  m_Sidebar.SetDocument(&m_Layout, m_Worker.get(), m_ThumbnailBudget);
}

const PageCacheStats *DocumentView::GetCacheStats() const {
  return m_Cache ? &m_Cache->GetStats() : nullptr;
}

const PageCacheStats *DocumentView::GetThumbnailStats() const {
  return m_Sidebar.GetCacheStats();
}

void DocumentView::SetCacheBudget(size_t bytes) {
  m_CacheBudget = bytes;
  if (m_Cache)
    m_Cache->SetBudget(bytes);
}

// ---------------------------------------------------------------------------
// Layout

float DocumentView::GetScale() const { return m_Zoom * UnitsPerPoint; }

float DocumentView::GetPageTop(uint32_t page) const {
  return m_ViewLayout.GetTop(page, GetScale(), PageGap);
}

void DocumentView::Suspend() {
  if (!HasDocument())
    return;
  // What's being typed is kept, as when saving.
  CommitField();
  CommitText();
  m_SuspendedScroll = m_PendingScroll.value_or(m_Scroll);
  m_Find.Open = false;
  StopRendering();
  m_Suspended = true;
}

void DocumentView::Resume() {
  if (!m_Suspended || !m_Document)
    return;
  m_Suspended = false;
  StartRendering();
  m_PendingScroll = m_SuspendedScroll;
}

void DocumentView::CopyPreferences(const DocumentView &from) {
  m_ShowSidebar = from.m_ShowSidebar;
  m_ShowAnnotations = from.m_ShowAnnotations;
  m_Section = from.m_Section;
  SetTwoPages(from.m_TwoPages);
  SetNight(from.m_Night);
}

std::pair<uint32_t, float> DocumentView::GetPosition() const {
  if (m_ViewLayout.IsEmpty())
    return {0, 0.0f};
  const float y = m_Suspended        ? m_SuspendedScroll.y
                  : m_PendingScroll ? m_PendingScroll->y
                                    : m_Scroll.y;
  const uint32_t page = GetPageAtY(y);
  return {page, std::max(0.0f, (y - GetPageTop(page)) / GetScale())};
}

void DocumentView::SetPosition(uint32_t page, float y) {
  if (!HasDocument() || page >= GetPageCount())
    return;
  m_PendingScroll = ImVec2(0.0f, GetPageTop(page) + y * GetScale());
}

uint32_t DocumentView::GetPageAtY(float y) const {
  return m_ViewLayout.GetPageAt(y, GetScale(), PageGap);
}

void DocumentView::SetTwoPages(bool twoPages) {
  if (twoPages == m_TwoPages)
    return;
  // The same page stays at the top.
  auto [page, y] = GetPosition();
  m_TwoPages = twoPages;
  if (m_ViewLayout.IsEmpty())
    return;
  std::vector<DocumentCore::PageSize> sizes;
  for (uint32_t i = 0; i < m_Layout.GetCount(); ++i)
    sizes.push_back(m_Layout.GetSize(i));
  m_ViewLayout.Build(std::move(sizes), m_TwoPages);
  if (m_Suspended)
    m_SuspendedScroll = ImVec2(0.0f, GetPageTop(page) + y * GetScale());
  else
    SetPosition(page, y);
}

void DocumentView::SetNight(bool night) {
  if (night == m_Night)
    return;
  m_Night = night;
  if (!m_Worker)
    return;
  // Every page renders again; those shown stay until their new ones come.
  m_Worker->SetNight(night);
  m_Cache->Invalidate();
  m_Sidebar.InvalidatePages();
}

void DocumentView::StartPresenting() {
  if (!HasDocument())
    return;
  m_Presenting = true;
  m_PresentFocus = true;
  m_PresentPage = m_CurrentPage;
  m_PresentLabel = 2.0f;
  m_PresentIdle = 0.0f;
}

void DocumentView::StopPresenting() {
  if (!m_Presenting)
    return;
  m_Presenting = false;
  // Back in the view at the page it got to.
  GoToPage(m_PresentPage);
}

void DocumentView::DrawPresentation() {
  ImGuiIO &io = ImGui::GetIO();
  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->Pos);
  ImGui::SetNextWindowSize(viewport->Size);
  if (std::exchange(m_PresentFocus, false))
    ImGui::SetNextWindowFocus();
  ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::Begin("##presentation", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav |
                   ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar(3);
  ImGui::PopStyleColor();

  // Next: Right, Down, Page Down, Space, Enter, a click or the wheel down.
  // Back: Left, Up, Page Up, Backspace, a right click or the wheel up.
  const uint32_t count = GetPageCount();
  const bool hovered = ImGui::IsWindowHovered();
  auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };
  uint32_t page = m_PresentPage;
  if (pressed(ImGuiKey_RightArrow) || pressed(ImGuiKey_DownArrow) ||
      pressed(ImGuiKey_PageDown) || pressed(ImGuiKey_Space) ||
      pressed(ImGuiKey_Enter) ||
      (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                   io.MouseWheel < 0.0f)))
    page = std::min(page + 1, count - 1);
  if (pressed(ImGuiKey_LeftArrow) || pressed(ImGuiKey_UpArrow) ||
      pressed(ImGuiKey_PageUp) || pressed(ImGuiKey_Backspace) ||
      (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
                   io.MouseWheel > 0.0f)))
    page = page > 0 ? page - 1 : 0;
  if (pressed(ImGuiKey_Home))
    page = 0;
  if (pressed(ImGuiKey_End))
    page = count - 1;
  if (page != m_PresentPage) {
    m_PresentPage = page;
    m_PresentLabel = 1.5f;
  }
  m_CurrentPage = m_PresentPage;

  // The page, as large as fits, in the middle.
  const DocumentCore::PageSize &size = m_Layout.GetSize(m_PresentPage);
  const float scale = std::min(viewport->Size.x / size.Width,
                               viewport->Size.y / size.Height);
  const ImVec2 pageSize(size.Width * scale, size.Height * scale);
  const ImVec2 min(viewport->Pos.x + (viewport->Size.x - pageSize.x) * 0.5f,
                   viewport->Pos.y + (viewport->Size.y - pageSize.y) * 0.5f);
  const ImVec2 max(min.x + pageSize.x, min.y + pageSize.y);
  const float density = io.DisplayFramebufferScale.y;
  auto renderScale = [&](uint32_t p) {
    const DocumentCore::PageSize &s = m_Layout.GetSize(p);
    float points = std::min(viewport->Size.x / s.Width,
                            viewport->Size.y / s.Height) * density;
    float pixels = s.Width * s.Height * points * points;
    if (pixels > MaxPagePixels)
      points *= std::sqrt(MaxPagePixels / pixels);
    return points;
  };
  m_Cache->BeginFrame();
  Ferret::Ref<Ferret::Texture2D> texture =
      m_Cache->Request(m_PresentPage, renderScale(m_PresentPage));
  // The next page ready before it's asked for.
  if (m_PresentPage + 1 < count)
    m_Cache->Request(m_PresentPage + 1, renderScale(m_PresentPage + 1));
  m_Cache->EndFrame();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  if (texture)
    draw->AddImage(texture->GetImGuiTextureID(), min, max);
  else
    draw->AddRectFilled(min, max, m_Night ? IM_COL32(28, 28, 28, 255)
                                          : IM_COL32(255, 255, 255, 255));

  // The page number, for a moment after it changes.
  m_PresentLabel -= io.DeltaTime;
  if (m_PresentLabel > 0.0f) {
    char label[32];
    std::snprintf(label, sizeof(label), "%u / %u", m_PresentPage + 1, count);
    const ImVec2 text = ImGui::CalcTextSize(label);
    const ImVec2 at(viewport->Pos.x + (viewport->Size.x - text.x) * 0.5f,
                    viewport->Pos.y + viewport->Size.y - text.y * 3.0f);
    const float alpha = std::min(1.0f, m_PresentLabel * 2.0f);
    draw->AddRectFilled(ImVec2(at.x - 12.0f, at.y - 6.0f),
                        ImVec2(at.x + text.x + 12.0f, at.y + text.y + 6.0f),
                        IM_COL32(0, 0, 0, int(170 * alpha)), 6.0f);
    draw->AddText(at, IM_COL32(255, 255, 255, int(255 * alpha)), label);
  }

  // The pointer hides when it's still.
  if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)
    m_PresentIdle = 0.0f;
  else
    m_PresentIdle += io.DeltaTime;
  if (m_PresentIdle > 2.0f && hovered)
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);

  ImGui::End();
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
      ImGui::IsKeyPressed(ImGuiKey_F5, false))
    StopPresenting();
}

void DocumentView::FitPage() {
  if (!HasDocument() || m_ViewSize.x <= 0.0f)
    return;
  const uint32_t page = m_ViewLayout.GetRowStart(m_CurrentPage);
  const uint32_t columns = m_ViewLayout.GetRowEnd(page) - page;
  const float width = m_ViewSize.x - PageGap * float(columns + 1) -
                      GetMarginWidth() * 2.0f;
  const float height = m_ViewSize.y - PageGap * 2.0f;
  const float zoom =
      std::min(std::max(width, m_ViewSize.x * 0.35f) /
                   m_ViewLayout.GetRowWidth(page),
               height / m_ViewLayout.GetRowHeight(page)) /
      UnitsPerPoint;
  SetZoom(zoom);
  GoToPage(page);
}

// ---------------------------------------------------------------------------
// Zoom and navigation

void DocumentView::ZoomAround(float zoom, ImVec2 anchor) {
  zoom = std::clamp(zoom, MinZoom, MaxZoom);
  if (!HasDocument() || zoom == m_Zoom) {
    m_Zoom = zoom;
    return;
  }

  // Where the anchor is: a page and how far down it.
  float y = m_Scroll.y + anchor.y;
  uint32_t page = GetPageAtY(y);
  float oldHeight = m_ViewLayout.GetRowHeight(page) * GetScale();
  float fraction =
      oldHeight > 0.0f ? std::clamp((y - GetPageTop(page)) / oldHeight, 0.0f, 1.0f)
                       : 0.0f;
  float oldScale = GetScale();

  m_Zoom = zoom;

  // Put the same spot back under the anchor.
  float newY =
      GetPageTop(page) + fraction * m_ViewLayout.GetRowHeight(page) * GetScale();
  float newX = (m_Scroll.x + anchor.x) * (GetScale() / oldScale);
  m_PendingScroll = ImVec2(std::max(0.0f, newX - anchor.x),
                           std::max(0.0f, newY - anchor.y));
}

void DocumentView::SetZoom(float zoom) {
  ZoomAround(zoom, ImVec2(m_ViewSize.x * 0.5f, m_ViewSize.y * 0.5f));
}

void DocumentView::ZoomIn() { SetZoom(m_Zoom * ZoomStep); }
void DocumentView::ZoomOut() { SetZoom(m_Zoom / ZoomStep); }

void DocumentView::FitWidth() {
  if (!HasDocument() || m_ViewSize.x <= 0.0f)
    return;
  float available =
      m_ViewSize.x - PageGap * float(m_ViewLayout.GetMaxColumns() + 1) -
      GetMarginWidth() * 2.0f;
  available = std::max(available, m_ViewSize.x * 0.35f);
  SetZoom(available / (m_ViewLayout.GetMaxWidth() * UnitsPerPoint));
}

void DocumentView::GoToPage(uint32_t page) {
  if (!HasDocument())
    return;
  page = std::min(page, GetPageCount() - 1);
  m_PendingScroll = ImVec2(m_Scroll.x, GetPageTop(page) - PageGap);
  m_CurrentPage = page;
}

void DocumentView::ScrollByPage(int direction) {
  if (!HasDocument())
    return;
  float step = std::max(m_ViewSize.y - PageGap * 2.0f, 1.0f);
  m_PendingScroll =
      ImVec2(m_Scroll.x, std::max(0.0f, m_Scroll.y + step * direction));
}

// ---------------------------------------------------------------------------
// Drawing

void DocumentView::Draw() {
  if (!HasDocument()) {
    // The toolbar still offers Open; the start page goes under it.
    m_Presenting = false;
    DrawToolbar();
    return;
  }
  if (m_Presenting) {
    DrawPresentation();
    return;
  }

  HandleShortcuts();
  HandleTextShortcuts();
  HandleNavigationKeys();
  DrawToolbar();
  DrawFindBar();

  // Sidebar and pages fill what the status bar leaves.
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  const float statusHeight =
      ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
  ImGui::PopStyleVar();
  ImGui::BeginChild("##body", ImVec2(0.0f, -statusHeight),
                    ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar |
                        ImGuiWindowFlags_NoScrollWithMouse);
  if (m_ShowSidebar) {
    // Tabs for the page thumbnails and, if the document has one, the table
    // of contents.
    ImGui::BeginGroup();
    if (m_Outline.empty())
      m_ShowContents = false;
    else {
      if (Widgets::Tab("Pages", !m_ShowContents))
        m_ShowContents = false;
      ImGui::SameLine(0.0f, 2.0f);
      if (Widgets::Tab("Contents", m_ShowContents))
        m_ShowContents = true;
    }
    SidebarAction action;
    if (m_ShowContents)
      DrawContents(SidebarWidth);
    else
      action = m_Sidebar.Draw(SidebarWidth, m_CurrentPage, CanEditPages());
    ImGui::EndGroup();
    ImGui::SameLine(0.0f, 0.0f);
    // Page edits restart the sidebar, so they wait until it has drawn.
    HandleSidebarAction(action);
  }
  DrawPages();
  ImGui::EndChild();

  DrawStatusBar();
  DrawEditor();
  DrawInsertDialog();
  DrawPictureDialog();
}


// A thin track with a round knob, logarithmic so each part of it changes
// the size by the same proportion. Returns true while it changes zoom.
static bool ZoomSlider(const char *id, float &zoom, float min, float max,
                       float width) {
  const float height = ImGui::GetFrameHeight();
  const float radius = 6.0f;
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton(id, ImVec2(width, height));
  const bool active = ImGui::IsItemActive();
  const bool hovered = ImGui::IsItemHovered();

  const float left = pos.x + radius, right = pos.x + width - radius;
  const float range = std::log(max / min);
  bool changed = false;
  if (active) {
    float t = std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left),
                         0.0f, 1.0f);
    float value = min * std::exp(t * range);
    changed = value != zoom;
    zoom = value;
  }

  float t = std::clamp(std::log(zoom / min) / range, 0.0f, 1.0f);
  float y = pos.y + height * 0.5f;
  float knob = left + (right - left) * t;
  ImDrawList *draw = ImGui::GetWindowDrawList();
  draw->AddLine(ImVec2(left, y), ImVec2(right, y),
                ImGui::GetColorU32(ImGuiCol_FrameBgActive), 2.0f);
  draw->AddLine(ImVec2(left, y), ImVec2(knob, y),
                ImGui::GetColorU32(ImGuiCol_SliderGrab), 2.0f);
  draw->AddCircleFilled(ImVec2(knob, y), active || hovered ? radius + 1.0f
                                                           : radius,
                        ImGui::GetColorU32(active ? ImGuiCol_SliderGrabActive
                                                  : ImGuiCol_SliderGrab));
  return changed;
}

void DocumentView::DrawStatusBar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  const ImGuiStyle &style = ImGui::GetStyle();
  auto buttonWidth = [&](const char *label) {
    return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f;
  };
  constexpr float sliderWidth = 140.0f, pageGap = 16.0f;
  // The percentage gets room for the widest, so nothing shifts as it changes.
  const float percentWidth = ImGui::CalcTextSize("500%").x;
  // The page box fits the last page's number, digit for digit.
  char pageCount[32];
  std::snprintf(pageCount, sizeof(pageCount), "of %u", GetPageCount());
  const std::string digits(std::to_string(GetPageCount()).size(), '0');
  const float pageWidth =
      ImGui::CalcTextSize(digits.c_str()).x + style.FramePadding.x * 2.0f;
  const float width = ImGui::GetFrameHeight() * 2.0f + buttonWidth("Fit Page") +
                      style.ItemSpacing.x * 3.0f + buttonWidth("Fit Width") +
                      buttonWidth("100%") +
                      sliderWidth + percentWidth + pageGap +
                      ImGui::CalcTextSize("Page").x + pageWidth +
                      ImGui::CalcTextSize(pageCount).x +
                      style.ItemSpacing.x * 5.0f;

  // At the left, while viewing a document with highlights or notes, the
  // switch to show or hide them; zoom and page number sit at the right.
  bool left = false;
  if (CanGoBack()) {
    if (Widgets::IconLabelButton(Icons::ArrowLeft, "Back",
                                 "Back to where you were before following a "
                                 "link or contents entry (Alt+Left)"))
      GoBack();
    left = true;
  }
  if (!IsEditing() && !m_Annotations.GetAll().empty()) {
    if (left)
      ImGui::SameLine();
    left = true;
    if (Widgets::IconLabelButton(
            Icons::StickyNote, "Annotations",
            m_ShowAnnotations
                ? "Hide highlights and notes, and what they say "
                  "(Ctrl+Shift+A)"
                : "Show highlights and notes, and what they say "
                  "(Ctrl+Shift+A)",
            m_ShowAnnotations))
      m_ShowAnnotations = !m_ShowAnnotations;
  }
  if (!left)
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
  Widgets::SameLineRightAligned(width);

  if (Widgets::IconButton(Icons::Moon, "Night colours: dark pages, light text",
                          m_Night))
    SetNight(!m_Night);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::BookOpen,
                          "Two pages side by side, as in a book", m_TwoPages))
    SetTwoPages(!m_TwoPages);
  ImGui::SameLine();
  if (ImGui::Button("Fit Page"))
    FitPage();
  ImGui::SetItemTooltip("Zoom so the whole page fits in the view");
  ImGui::SameLine();
  if (ImGui::Button("Fit Width"))
    FitWidth();
  ImGui::SetItemTooltip("Zoom so the widest page fills the view");
  ImGui::SameLine();
  if (ImGui::Button("100%"))
    SetZoom(1.0f);
  ImGui::SetItemTooltip("Actual size (Ctrl+0)");
  ImGui::SameLine();
  float zoom = m_Zoom;
  if (ZoomSlider("##zoom", zoom, MinZoom, MaxZoom, sliderWidth))
    SetZoom(zoom);
  ImGui::SetItemTooltip("Zoom (Ctrl + wheel, Ctrl+= and Ctrl+-)");
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::Text("%.0f%%", m_Zoom * 100.0f);
  // Pad to the widest percentage.
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::Dummy(ImVec2(std::max(0.0f, percentWidth - ImGui::GetItemRectSize().x),
                      0.0f));

  ImGui::SameLine(0.0f, pageGap);
  ImGui::TextUnformatted("Page");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(pageWidth);
  int pageNumber = static_cast<int>(m_CurrentPage) + 1;
  if (ImGui::InputInt("##page", &pageNumber, 0, 0,
                      ImGuiInputTextFlags_EnterReturnsTrue))
    GoToPage(static_cast<uint32_t>(
        std::clamp(pageNumber, 1, static_cast<int>(GetPageCount())) - 1));
  ImGui::SameLine();
  ImGui::TextUnformatted(pageCount);

  ImGui::PopStyleVar();
}

void DocumentView::DrawPages() {
  ImGuiIO &io = ImGui::GetIO();
  UpdateText();

  // Ctrl + wheel zooms around the mouse. Checked against last frame's page
  // area, before the child window, so the new scroll can be set in time.
  bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
                 ImGui::IsMouseHoveringRect(
                     m_ViewPos, ImVec2(m_ViewPos.x + m_ViewSize.x,
                                       m_ViewPos.y + m_ViewSize.y));
  if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) {
    ImVec2 anchor(io.MousePos.x - m_ViewPos.x, io.MousePos.y - m_ViewPos.y);
    ZoomAround(m_Zoom * std::pow(ZoomStep, io.MouseWheel), anchor);
  }

  // Room beside the pages for what notes say, when there's any to show.
  m_HasMarginNotes = false;
  if (!IsEditing() && m_ShowAnnotations)
    for (const Annotation &a : m_Annotations.GetAll())
      if (!a.Text.empty()) {
        m_HasMarginNotes = true;
        break;
      }
  const float margin = GetMarginWidth();

  const float scale = GetScale();
  const float contentWidth =
      m_ViewLayout.GetMaxWidth() * scale +
      PageGap * float(m_ViewLayout.GetMaxColumns() - 1) +
      (PageGap + margin) * 2.0f;
  const float contentHeight = m_ViewLayout.GetTotalHeight(scale, PageGap);

  // Telling ImGui the size up front means it never sees the pages that
  // aren't drawn, and scrolling past them works.
  ImGui::SetNextWindowContentSize(ImVec2(contentWidth, contentHeight));
  if (m_PendingScroll) {
    ImGui::SetNextWindowScroll(*m_PendingScroll);
    m_PendingScroll.reset();
  }

  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(64, 64, 68, 255));
  // No scrollbars: the wheel scrolls (Shift + wheel, or a touchpad, goes
  // sideways when zoomed past the window's width), and so do the keys.
  ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar;
  if (io.KeyCtrl)
    flags |= ImGuiWindowFlags_NoScrollWithMouse; // The wheel zooms instead
  ImGui::BeginChild("##pages", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, flags);
  ImGui::PopStyleColor();

  ImGuiWindow *window = ImGui::GetCurrentWindow();
  m_ViewPos = window->InnerRect.Min;
  m_ViewSize = window->InnerRect.GetSize();
  m_Scroll = ImVec2(ImGui::GetScrollX(), ImGui::GetScrollY());

  uint32_t first = GetPageAtY(m_Scroll.y);
  // Every page of the last row in view.
  uint32_t last =
      m_ViewLayout.GetRowEnd(GetPageAtY(m_Scroll.y + m_ViewSize.y)) - 1;
  m_CurrentPage = GetPageAtY(m_Scroll.y + m_ViewSize.y * 0.5f);

  // Render at the screen's real pixel density, capped by MaxPagePixels.
  const float pixelDensity = io.DisplayFramebufferScale.y;
  auto renderScaleFor = [&](uint32_t page) {
    float pointsToPixels = scale * pixelDensity;
    const DocumentCore::PageSize &size = m_Layout.GetSize(page);
    float pixels = size.Width * size.Height * pointsToPixels * pointsToPixels;
    if (pixels > MaxPagePixels)
      pointsToPixels *= std::sqrt(MaxPagePixels / pixels);
    return pointsToPixels;
  };

  m_Cache->BeginFrame();

  // Ask for the page in the middle first, then outwards, so the page being
  // read appears first when many are missing.
  std::vector<uint32_t> order;
  for (uint32_t i = first; i <= last; ++i)
    order.push_back(i);
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
    auto distance = [&](uint32_t p) {
      return std::abs(static_cast<int>(p) - static_cast<int>(m_CurrentPage));
    };
    return distance(a) < distance(b);
  });

  ImDrawList *drawList = ImGui::GetWindowDrawList();
  const float stripWidth = std::max(contentWidth, m_ViewSize.x);
  m_Visible.clear();

  for (uint32_t page : order) {
    const DocumentCore::PageSize &size = m_Layout.GetSize(page);
    ImVec2 pageSize(size.Width * scale, size.Height * scale);
    // The row is centred; pages in it go left to right, a gap apart.
    const uint32_t rowStart = m_ViewLayout.GetRowStart(page);
    const float rowWidth =
        m_ViewLayout.GetRowWidth(page) * scale +
        PageGap * float(m_ViewLayout.GetRowEnd(page) - rowStart - 1);
    float x = std::max(PageGap + margin, (stripWidth - rowWidth) * 0.5f);
    for (uint32_t i = rowStart; i < page; ++i)
      x += m_Layout.GetSize(i).Width * scale + PageGap;

    ImGui::SetCursorPos(ImVec2(x, GetPageTop(page)));
    ImVec2 min = ImGui::GetCursorScreenPos();
    ImVec2 max(min.x + pageSize.x, min.y + pageSize.y);
    m_Visible.push_back({page, min, max});

    drawList->AddRectFilled(ImVec2(min.x + 3.0f, min.y + 3.0f),
                            ImVec2(max.x + 3.0f, max.y + 3.0f),
                            IM_COL32(0, 0, 0, 90)); // Shadow

    Ferret::Ref<Ferret::Texture2D> texture =
        m_Cache->Request(page, renderScaleFor(page));
    if (texture) {
      ImGui::Image(texture->GetImGuiTextureID(), pageSize);
    } else {
      // Not rendered yet: a blank page, so the layout never jumps.
      drawList->AddRectFilled(min, max, m_Night ? IM_COL32(28, 28, 28, 255)
                                                : IM_COL32(255, 255, 255, 255));
      ImGui::Dummy(pageSize);
    }
  }

  // Render the pages just outside the view too, so scrolling a little shows
  // them straight away. Requested last, so they never delay visible pages.
  if (first > 0)
    m_Cache->Request(first - 1, renderScaleFor(first - 1));
  if (last + 1 < GetPageCount())
    m_Cache->Request(last + 1, renderScaleFor(last + 1));

  m_Cache->EndFrame();

  // Highlights, and turning page text into text boxes, need the words of
  // the pages being worked on.
  UpdateFind();
  if (!IsEditing() || HasTool(EditTool::Highlight) || CanConvertText()) {
    for (const VisiblePage &visible : m_Visible) {
      PageText &text = m_Text[visible.Page];
      if (!text.Requested) {
        m_Worker->RequestText(visible.Page);
        text.Requested = true;
      }
    }
  }

  HandlePageInput(scale);
  DrawForm(drawList, scale);
  DrawPageItems(drawList, scale);
  if (AnnotationsShown())
    for (const VisiblePage &visible : m_Visible)
      DrawAnnotations(drawList, visible, scale);
  for (const VisiblePage &visible : m_Visible) {
    DrawTextSelection(drawList, visible, scale);
    DrawFindMatches(drawList, visible, scale);
  }
  if (m_HasMarginNotes)
    DrawMarginNotes(drawList, scale);
  DrawFieldEditor(scale);
  DrawTextEditor(scale);

  ImGui::EndChild();
}

// ---------------------------------------------------------------------------
// Edit mode

bool DocumentView::HasTool(EditTool tool) const {
  switch (tool) {
  case EditTool::Select:
    return m_EditFeatures != 0;
  case EditTool::Highlight:
    return (m_EditFeatures & DocumentCore::EditFeature_Highlights) != 0;
  case EditTool::Note:
    return (m_EditFeatures & DocumentCore::EditFeature_Notes) != 0;
  case EditTool::Text:
  case EditTool::Image:
    return (m_EditFeatures & DocumentCore::EditFeature_PageItems) != 0;
  }
  return false;
}

void DocumentView::SetTool(EditTool tool) {
  if (!HasTool(tool))
    return;
  m_Tool = tool;
  m_Drag.reset();
}

bool DocumentView::CanUndo() const {
  if (!IsEditing() || !m_Annotations.CanUndo())
    return false;
  return m_Annotations.UndoKind() == AnnotationStore::StepKind::Annotations ||
         m_DocumentCanUndo;
}

bool DocumentView::CanRedo() const {
  if (!IsEditing() || !m_Annotations.CanRedo())
    return false;
  return m_Annotations.RedoKind() == AnnotationStore::StepKind::Annotations ||
         m_DocumentCanRedo;
}

void DocumentView::Undo() {
  if (!CanUndo())
    return;
  m_Drag.reset();
  m_SelectedItem = -1; // Indices may change
  AnnotationStore::StepKind kind = m_Annotations.UndoKind();
  if (kind != AnnotationStore::StepKind::Annotations &&
      !EditDocument(
          [](DocumentCore::IEditableDocument &document, std::string &error) {
            return document.Undo(error);
          },
          kind == AnnotationStore::StepKind::Content)) {
    // The two histories no longer line up; neither can be trusted.
    m_Annotations.ClearHistory();
    return;
  }
  m_Annotations.Undo();
  ForgetMissingSelection();
}

void DocumentView::Redo() {
  if (!CanRedo())
    return;
  m_Drag.reset();
  m_SelectedItem = -1; // Indices may change
  AnnotationStore::StepKind kind = m_Annotations.RedoKind();
  if (kind != AnnotationStore::StepKind::Annotations &&
      !EditDocument(
          [](DocumentCore::IEditableDocument &document, std::string &error) {
            return document.Redo(error);
          },
          kind == AnnotationStore::StepKind::Content)) {
    m_Annotations.ClearHistory();
    return;
  }
  m_Annotations.Redo();
  ForgetMissingSelection();
}

void DocumentView::ForgetMissingSelection() {
  if (m_Selected && !m_Annotations.Find(m_Selected))
    m_Selected = 0;
}

bool DocumentView::IsModified() const {
  return IsEditing() && (m_DocumentModified || (m_Annotations.CanEdit() &&
                                                m_Annotations.IsModified()));
}

bool DocumentView::Save(const std::filesystem::path &path) {
  // What's being typed is part of what's saved.
  CommitField();
  CommitText();
  if (!m_Editable || !m_Worker)
    return false;
  // Saving doesn't change the pages, so rendering only pauses. The document
  // is written with every annotation: the module stores them in the file.
  std::unique_lock pause = m_Worker->Pause();
  std::string error;
  if (!m_Editable->Save(path, m_Annotations.GetForSaving(), error)) {
    m_EditError = error;
    return false;
  }
  m_DocumentModified = false;
  m_Annotations.MarkSaved();
  m_EditError.clear();
  return true;
}

// ---------------------------------------------------------------------------
// Page edits

bool DocumentView::EditDocument(const EditFunction &edit, bool pagesKept) {
  if (!m_Editable)
    return false;
  m_Drag.reset();
  CloseField();
  m_ItemDrag.reset();
  m_TextEdit.reset();

  std::string error;
  bool ok = false;
  if (pagesKept) {
    // Same pages, same sizes: rendering pauses, and the pages already shown
    // stay until their new versions arrive.
    std::unique_lock pause = m_Worker->Pause();
    ok = edit(*m_Editable, error);
    ReadDocumentState();
    ReadNavigation();
    m_Cache->Invalidate();
    m_Sidebar.InvalidatePages();
    // Page text can change too: words are read again when next needed.
    std::vector<RenderWorker::TextResult> stale;
    m_Worker->TakeText(stale);
    ResetTextAndFind();
  } else {
    StopRendering();
    ok = edit(*m_Editable, error);
    ReadDocumentState();
    ReadNavigation();
    StartRendering();
    m_PendingScroll = m_Scroll; // The same place, if it still exists
  }
  m_EditError = ok ? std::string() : error;
  return ok;
}

void DocumentView::ReadDocumentState() {
  m_DocumentModified = m_Editable->IsModified();
  m_DocumentCanUndo = m_Editable->CanUndo();
  m_DocumentCanRedo = m_Editable->CanRedo();
  m_FormFields.clear();
  m_FormWidgets.clear();
  if (CanFillForms())
    m_Editable->GetForm(m_FormFields, m_FormWidgets);
  m_PageItems.clear();
  if (CanAddItems())
    m_Editable->GetPageItems(m_PageItems);
  if (m_SelectedItem >= static_cast<int>(m_PageItems.size()))
    m_SelectedItem = -1;
}

bool DocumentView::CanEditPages() const {
  return (m_EditFeatures & DocumentCore::EditFeature_Pages) != 0;
}

std::vector<uint32_t> DocumentView::GetTargetPages() const {
  std::vector<uint32_t> pages = m_Sidebar.GetSelection();
  if (pages.empty() && HasDocument())
    pages.push_back(m_CurrentPage);
  return pages;
}

void DocumentView::RotatePages(int degrees) {
  if (!CanEditPages())
    return;
  std::vector<uint32_t> pages = GetTargetPages();
  // Annotations turn with their pages, from the sizes before turning.
  std::vector<AnnotationStore::TurnedPage> turned;
  for (uint32_t page : pages)
    turned.push_back({page, m_Layout.GetSize(page)});
  if (EditDocument([&](DocumentCore::IEditableDocument &document,
                       std::string &error) {
        return document.RotatePages(pages, degrees, error);
      })) {
    m_Annotations.PagesRotated(turned, degrees);
    m_Sidebar.SetSelection(pages);
  }
}

void DocumentView::DeletePages() {
  if (!CanEditPages())
    return;
  std::vector<uint32_t> pages = GetTargetPages();
  DocumentCore::PageMap map;
  if (EditDocument([&](DocumentCore::IEditableDocument &document,
                       std::string &error) {
        return document.DeletePages(pages, map, error);
      })) {
    m_Annotations.PagesMoved(map);
    ForgetMissingSelection();
  }
}

void DocumentView::MovePages(const std::vector<uint32_t> &pages,
                             uint32_t before) {
  if (!CanEditPages() || pages.empty())
    return;
  // Dropping a run of pages onto itself changes nothing: not an edit.
  bool run = pages.back() - pages.front() + 1 == pages.size();
  if (run && before >= pages.front() && before <= pages.back() + 1)
    return;

  DocumentCore::PageMap map;
  if (EditDocument([&](DocumentCore::IEditableDocument &document,
                       std::string &error) {
        return document.MovePages(pages, before, map, error);
      })) {
    m_Annotations.PagesMoved(map);
    // The moved pages stay selected, and in sight.
    std::vector<uint32_t> moved;
    for (uint32_t page : pages)
      moved.push_back(map[page]);
    m_Sidebar.SetSelection(moved);
    GoToPage(moved.front());
  }
}

void DocumentView::InsertBlankPage(uint32_t before) {
  if (!CanEditPages() || !HasDocument())
    return;
  before = std::min(before, GetPageCount());
  // The same size as the page it goes next to.
  DocumentCore::PageSize size =
      m_Layout.GetSize(before < GetPageCount() ? before : before - 1);
  DocumentCore::PageMap map;
  if (EditDocument([&](DocumentCore::IEditableDocument &document,
                       std::string &error) {
        return document.InsertBlankPages(before, 1, size, map, error);
      })) {
    m_Annotations.PagesMoved(map);
    m_Sidebar.SetSelection({before});
    GoToPage(before);
  }
}

void DocumentView::InsertPagesFromFile(uint32_t before) {
  if (!CanEditPages() || !HasDocument())
    return;
  // Asked for in Draw, where rendering can restart.
  m_InsertBefore = std::min(before, GetPageCount());
  m_InsertRequested = true;
}

void DocumentView::InsertPages(uint32_t before,
                               const std::filesystem::path &source) {
  DocumentCore::PageMap map;
  uint32_t countBefore = GetPageCount();
  if (EditDocument([&](DocumentCore::IEditableDocument &document,
                       std::string &error) {
        return document.InsertPagesFrom(source, before, map, error);
      })) {
    m_Annotations.PagesMoved(map);
    std::vector<uint32_t> inserted;
    for (uint32_t i = 0; i < GetPageCount() - countBefore; ++i)
      inserted.push_back(before + i);
    m_Sidebar.SetSelection(inserted);
    GoToPage(before);
  }
}

void DocumentView::DrawInsertDialog() {
  if (!m_InsertRequested)
    return;
  m_InsertRequested = false;
  std::string error;
  std::optional<std::filesystem::path> file = FileDialog::Open(
      {{"PDF documents", "pdf"}},
      m_InsertFolder.empty() ? m_Editable->GetPath() : m_InsertFolder, error);
  if (!error.empty())
    m_EditError = error;
  if (!file)
    return;
  m_InsertFolder = file->parent_path();
  InsertPages(m_InsertBefore, *file);
}

void DocumentView::HandleSidebarAction(const SidebarAction &action) {
  switch (action.Type) {
  case SidebarAction::None:
    break;
  case SidebarAction::GoTo:
    GoToPage(action.Page);
    m_Selected = 0;
    break;
  case SidebarAction::Delete:
    DeletePages();
    break;
  case SidebarAction::RotateLeft:
    RotatePages(-90);
    break;
  case SidebarAction::RotateRight:
    RotatePages(90);
    break;
  case SidebarAction::InsertBlank:
    InsertBlankPage(action.Page);
    break;
  case SidebarAction::InsertFile:
    InsertPagesFromFile(action.Page);
    break;
  case SidebarAction::Move:
    MovePages(m_Sidebar.GetSelection(), action.Page);
    break;
  }
}

void DocumentView::SetColor(uint32_t color) {
  m_Color = color;
  if (!m_Annotations.CanEdit() || !m_Selected)
    return;
  if (const Annotation *selected = m_Annotations.Find(m_Selected);
      selected && selected->Color != color) {
    Annotation changed = *selected;
    changed.Color = color;
    m_Annotations.Update(changed);
  }
}

void DocumentView::HandleShortcuts() {
  // Ctrl shortcuts (edit mode, undo) are the layer's; these are single keys,
  // so they are left alone while typing or while a dialog is up.
  ImGuiIO &io = ImGui::GetIO();
  if (!IsEditing() || io.WantTextInput || io.KeyCtrl || io.KeyAlt ||
      m_EditorOpen || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    return;

  // SetTool ignores tools the document doesn't have.
  if (ImGui::IsKeyPressed(ImGuiKey_V, false))
    SetTool(EditTool::Select);
  if (ImGui::IsKeyPressed(ImGuiKey_H, false))
    SetTool(EditTool::Highlight);
  if (ImGui::IsKeyPressed(ImGuiKey_N, false))
    SetTool(EditTool::Note);
  if (ImGui::IsKeyPressed(ImGuiKey_T, false))
    SetTool(EditTool::Text);
  if (ImGui::IsKeyPressed(ImGuiKey_I, false))
    SetTool(EditTool::Image);
  if (m_SelectedItem >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) ||
                              ImGui::IsKeyPressed(ImGuiKey_Backspace, false)))
    RemoveSelectedItem();

  if (m_Selected && (ImGui::IsKeyPressed(ImGuiKey_Delete, false) ||
                     ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
    m_Annotations.Remove(m_Selected);
    m_Selected = 0;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    if (m_Drag)
      m_Drag.reset();
    else if (m_ItemDrag)
      m_ItemDrag.reset();
    else
      m_Selected = 0, m_SelectedItem = -1;
  }
}

// ---------------------------------------------------------------------------
// Annotations: finding things under the mouse

void DocumentView::UpdateText() {
  if (!m_Worker)
    return;
  std::vector<RenderWorker::TextResult> results;
  m_Worker->TakeText(results);
  for (RenderWorker::TextResult &result : results) {
    if (result.Page >= m_Text.size())
      continue;
    PageText &text = m_Text[result.Page];
    text.Ready = true;
    text.Words = std::move(result.Words); // Empty when it has no text

    // Find's copy of it, as one string.
    SearchText &search = m_SearchText[result.Page];
    search = SearchText{};
    search.Ready = true;
    for (const DocumentCore::TextWord &word : text.Words) {
      search.Starts.push_back(static_cast<uint32_t>(search.Text.size()));
      search.Boxes.push_back(word.Box);
      search.Text += word.Text;
      search.Text += ' ';
    }
    search.Lower = search.Text;
    for (char &c : search.Lower)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    // Words read only for find aren't kept, unless the page is in view.
    const bool visible =
        std::any_of(m_Visible.begin(), m_Visible.end(),
                    [&](const VisiblePage &v) { return v.Page == result.Page; });
    if (text.ForSearch && !visible)
      text = PageText{};
  }
}

const DocumentView::VisiblePage *DocumentView::FindVisible(uint32_t page) const {
  for (const VisiblePage &visible : m_Visible)
    if (visible.Page == page)
      return &visible;
  return nullptr;
}

std::optional<DocumentView::PagePoint>
DocumentView::PageAt(ImVec2 screen, float scale) const {
  for (const VisiblePage &visible : m_Visible) {
    if (screen.x >= visible.Min.x && screen.x < visible.Max.x &&
        screen.y >= visible.Min.y && screen.y < visible.Max.y)
      return PagePoint{visible.Page,
                       ImVec2((screen.x - visible.Min.x) / scale,
                              (screen.y - visible.Min.y) / scale)};
  }
  return std::nullopt;
}

ImVec2 DocumentView::NotePosition(const Annotation &note) const {
  if (m_Drag && m_Drag->Type == Drag::MoveNote && m_Drag->Note == note.Id) {
    // Follows the mouse, kept on the page.
    const DocumentCore::PageSize &size = m_Layout.GetSize(note.Page);
    float icon = NoteIconSize / GetScale();
    float x = m_Drag->NoteStart.x + m_Drag->Current.x - m_Drag->Start.x;
    float y = m_Drag->NoteStart.y + m_Drag->Current.y - m_Drag->Start.y;
    return ImVec2(std::clamp(x, 0.0f, std::max(0.0f, size.Width - icon)),
                  std::clamp(y, 0.0f, std::max(0.0f, size.Height - icon)));
  }
  return ImVec2(note.X, note.Y);
}

uint64_t DocumentView::HitTest(const PagePoint &at, float scale) const {
  const std::vector<Annotation> &all = m_Annotations.GetAll();
  const float icon = NoteIconSize / scale;

  // Notes sit on top of highlights, and later ones on top of earlier ones.
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    if (it->Page != at.Page || it->Type != AnnotationType::Note)
      continue;
    ImVec2 pos = NotePosition(*it);
    if (at.Point.x >= pos.x && at.Point.x <= pos.x + icon &&
        at.Point.y >= pos.y && at.Point.y <= pos.y + icon)
      return it->Id;
  }
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    if (it->Page != at.Page || it->Type != AnnotationType::Highlight)
      continue;
    for (const DocumentCore::Rect &rect : it->Rects)
      if (rect.Contains(at.Point.x, at.Point.y))
        return it->Id;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// Annotations: the mouse

void DocumentView::HandlePageInput(float scale) {
  ImGuiIO &io = ImGui::GetIO();
  const bool hovered = ImGui::IsWindowHovered() && !m_EditorOpen;
  std::optional<PagePoint> under =
      hovered ? PageAt(io.MousePos, scale) : std::nullopt;
  const uint64_t hit =
      under && AnnotationsShown() ? HitTest(*under, scale) : 0;
  const Annotation *hitAnnotation = hit ? m_Annotations.Find(hit) : nullptr;
  m_HoveredAnnotation = IsEditing() ? 0 : hit;

  // A note's text, or a highlight's comment, on hover; while viewing, the
  // cards beside the page show it instead.
  if (hitAnnotation && !m_Drag && !hitAnnotation->Text.empty() &&
      !m_HasMarginNotes) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(hitAnnotation->Text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }

  m_HoveredWidget = -1;
  if (!IsEditing()) {
    HandleViewInput(under, scale);
    return;
  }
  // Text and pictures are under annotations, over form fields.
  if (HandleItemInput(under, hit != 0, scale))
    return;

  const bool onNote =
      hitAnnotation && hitAnnotation->Type == AnnotationType::Note;
  // Form fields can be filled in with the Select tool, unless an annotation
  // is over them.
  if (under && !hit && !m_Drag && m_Tool == EditTool::Select &&
      CanFillForms())
    m_HoveredWidget = FormWidgetAt(*under);
  const DocumentCore::FormField *hoveredField =
      m_HoveredWidget >= 0
          ? &m_FormFields[m_FormWidgets[m_HoveredWidget].Field]
          : nullptr;

  // The cursor says what a click will do.
  if (m_Drag && m_Drag->Type == Drag::MoveNote)
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  else if (hoveredField)
    ImGui::SetMouseCursor(hoveredField->Type ==
                                  DocumentCore::FormFieldType::Text
                              ? ImGuiMouseCursor_TextInput
                              : ImGuiMouseCursor_Hand);
  else if (under && (onNote || (m_Tool == EditTool::Select && hit)))
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  else if (under && m_Tool == EditTool::Highlight)
    ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);

  if (under && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    // Notes can be picked up with any tool; otherwise the tool decides.
    if (hoveredField) {
      m_Selected = 0;
      ClickFormWidget(static_cast<uint32_t>(m_HoveredWidget), io.MousePos);
    } else if (m_Tool == EditTool::Select || onNote) {
      m_Selected = hit;
      if (hitAnnotation && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        OpenEditor(hit, io.MousePos);
      } else if (onNote) {
        Drag drag;
        drag.Type = Drag::MoveNote;
        drag.Page = under->Page;
        drag.Start = drag.Current = under->Point;
        drag.Note = hit;
        drag.NoteStart = ImVec2(hitAnnotation->X, hitAnnotation->Y);
        m_Drag = drag;
      }
    } else if (m_Tool == EditTool::Highlight) {
      m_Selected = 0;
      Drag drag;
      drag.Type = Drag::Highlight;
      drag.Page = under->Page;
      drag.Start = drag.Current = under->Point;
      m_Drag = drag;
    } else if (m_Tool == EditTool::Note) {
      // Centred on the click and kept on the page; added once it has text.
      const DocumentCore::PageSize &size = m_Layout.GetSize(under->Page);
      float icon = NoteIconSize / scale;
      Annotation note;
      note.Type = AnnotationType::Note;
      note.Page = under->Page;
      note.Color = m_Color;
      note.X = std::clamp(under->Point.x - icon * 0.5f, 0.0f,
                          std::max(0.0f, size.Width - icon));
      note.Y = std::clamp(under->Point.y - icon * 0.5f, 0.0f,
                          std::max(0.0f, size.Height - icon));
      m_PendingNote = note;
      m_Selected = 0;
      OpenEditor(0, io.MousePos);
    }
  }

  if (m_Drag) {
    // The drag stays on the page it started on, even if the mouse leaves it.
    if (const VisiblePage *page = FindVisible(m_Drag->Page)) {
      ImVec2 clamped(std::clamp(io.MousePos.x, page->Min.x, page->Max.x),
                     std::clamp(io.MousePos.y, page->Min.y, page->Max.y));
      m_Drag->Current = ImVec2((clamped.x - page->Min.x) / scale,
                               (clamped.y - page->Min.y) / scale);
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      FinishDrag(scale);
      m_Drag.reset();
    }
  }
}

DocumentView::HighlightShape
DocumentView::GetHighlightShape(const Drag &drag, float scale) const {
  HighlightShape shape;
  float dx = (drag.Current.x - drag.Start.x) * scale;
  float dy = (drag.Current.y - drag.Start.y) * scale;
  if (std::abs(dx) < DragThreshold && std::abs(dy) < DragThreshold)
    return shape; // A click, not a drag

  const PageText &text = m_Text[drag.Page];
  if (text.Ready && !text.Words.empty()) {
    int first = TextSelection::FindWord(text.Words, drag.Start.x, drag.Start.y);
    int last =
        TextSelection::FindWord(text.Words, drag.Current.x, drag.Current.y);
    if (first > last)
      std::swap(first, last);
    shape.Rects = TextSelection::LineRects(text.Words, first, last);
    shape.Quote = TextSelection::JoinText(text.Words, first, last);
    return shape;
  }

  // No text (a scanned page), or not read yet: the dragged area.
  shape.Rects.push_back({std::min(drag.Start.x, drag.Current.x),
                         std::min(drag.Start.y, drag.Current.y),
                         std::max(drag.Start.x, drag.Current.x),
                         std::max(drag.Start.y, drag.Current.y)});
  return shape;
}

void DocumentView::FinishDrag(float scale) {
  const Drag &drag = *m_Drag;
  if (drag.Type == Drag::MoveNote) {
    const Annotation *note = m_Annotations.Find(drag.Note);
    if (!note)
      return;
    ImVec2 pos = NotePosition(*note);
    if (pos.x != note->X || pos.y != note->Y) {
      Annotation moved = *note;
      moved.X = pos.x;
      moved.Y = pos.y;
      m_Annotations.Update(moved);
    }
    return;
  }

  HighlightShape shape = GetHighlightShape(drag, scale);
  if (shape.Rects.empty())
    return;
  Annotation highlight;
  highlight.Type = AnnotationType::Highlight;
  highlight.Page = drag.Page;
  highlight.Color = m_Color;
  highlight.Rects = std::move(shape.Rects);
  highlight.Quote = std::move(shape.Quote);
  m_Annotations.Add(std::move(highlight));
}

// ---------------------------------------------------------------------------
// Annotations: drawing

void DocumentView::DrawNote(ImDrawList *drawList, ImVec2 min, uint32_t color,
                            bool selected) const {
  const float s = NoteIconSize;
  const float fold = s * 0.3f;
  ImVec2 max(min.x + s, min.y + s);
  ImU32 edge = Darker(color, 0.45f);

  drawList->AddRectFilled(ImVec2(min.x + 2.0f, min.y + 2.0f),
                          ImVec2(max.x + 2.0f, max.y + 2.0f),
                          IM_COL32(0, 0, 0, 70), 2.0f); // Shadow
  // A sheet with its top right corner folded down.
  ImVec2 sheet[] = {min, ImVec2(max.x - fold, min.y), ImVec2(max.x, min.y + fold),
                    max, ImVec2(min.x, max.y)};
  drawList->AddConvexPolyFilled(sheet, 5, ToImColor(color));
  drawList->AddPolyline(sheet, 5, edge, ImDrawFlags_Closed, 1.0f);
  drawList->AddTriangleFilled(ImVec2(max.x - fold, min.y),
                              ImVec2(max.x - fold, min.y + fold),
                              ImVec2(max.x, min.y + fold), edge);
  // Lines of "text"
  for (int i = 0; i < 3; ++i) {
    float y = min.y + s * (0.45f + 0.17f * i);
    drawList->AddLine(ImVec2(min.x + s * 0.2f, y), ImVec2(max.x - s * 0.2f, y),
                      edge, 1.0f);
  }

  if (selected)
    drawList->AddRect(ImVec2(min.x - 3.0f, min.y - 3.0f),
                      ImVec2(max.x + 3.0f, max.y + 3.0f), SelectionColor, 2.0f,
                      0, 2.0f);
}

void DocumentView::DrawAnnotations(ImDrawList *drawList,
                                   const VisiblePage &page, float scale) {
  auto toScreen = [&](float x, float y) {
    return ImVec2(page.Min.x + x * scale, page.Min.y + y * scale);
  };

  // Highlights under notes, so a note on highlighted text stays visible.
  for (const Annotation &a : m_Annotations.GetAll()) {
    if (a.Page != page.Page || a.Type != AnnotationType::Highlight)
      continue;
    for (const DocumentCore::Rect &r : a.Rects)
      drawList->AddRectFilled(toScreen(r.X0, r.Y0), toScreen(r.X1, r.Y1),
                              ToImColor(a.Color, HighlightAlpha));
    if (a.Id == m_Selected) {
      for (const DocumentCore::Rect &r : a.Rects)
        drawList->AddRect(toScreen(r.X0 - 1.0f / scale, r.Y0 - 1.0f / scale),
                          toScreen(r.X1 + 1.0f / scale, r.Y1 + 1.0f / scale),
                          SelectionColor, 0.0f, 0, 2.0f);
    }
  }

  // The highlight being dragged out
  if (m_Drag && m_Drag->Type == Drag::Highlight && m_Drag->Page == page.Page) {
    for (const DocumentCore::Rect &r : GetHighlightShape(*m_Drag, scale).Rects)
      drawList->AddRectFilled(toScreen(r.X0, r.Y0), toScreen(r.X1, r.Y1),
                              ToImColor(m_Color, HighlightAlpha));
  }

  for (const Annotation &a : m_Annotations.GetAll()) {
    if (a.Page != page.Page || a.Type != AnnotationType::Note)
      continue;
    ImVec2 pos = NotePosition(a);
    DrawNote(drawList, toScreen(pos.x, pos.y), a.Color, a.Id == m_Selected);
  }
  if (m_PendingNote && m_PendingNote->Page == page.Page)
    DrawNote(drawList, toScreen(m_PendingNote->X, m_PendingNote->Y),
             m_PendingNote->Color, true);
}

// ---------------------------------------------------------------------------
// Annotations: what they say, beside the pages

float DocumentView::GetMarginWidth() const {
  if (!m_HasMarginNotes)
    return 0.0f;
  return ImGui::GetFontSize() * (MarginCardEms + MarginGapEms);
}

// The start of text that fits in width, with "..." if it was cut short.
static std::string FitLine(const std::string &text, float width) {
  std::string line = text.substr(0, text.find('\n'));
  if (ImGui::CalcTextSize(line.c_str()).x <= width && line.size() == text.size())
    return line;
  const float dots = ImGui::CalcTextSize("...").x;
  while (!line.empty() &&
         ImGui::CalcTextSize(line.c_str()).x + dots > width) {
    line.pop_back();
    // Never in the middle of a character's bytes.
    while (!line.empty() && (static_cast<unsigned char>(line.back()) & 0xC0) == 0x80)
      line.pop_back();
  }
  return line + "...";
}

void DocumentView::DrawMarginNotes(ImDrawList *drawList, float scale) {
  const float font = ImGui::GetFontSize();
  const float line = ImGui::GetTextLineHeight();
  const float width = font * MarginCardEms;
  const float gap = font * MarginGapEms;
  const float padding = font * 0.45f;
  const float accent = 3.0f;
  // Where text starts inside a card, and how wide it wraps.
  const float textLeft = padding + accent + padding * 0.8f;
  const float wrap = width - textLeft - padding;
  const float maxText = line * MarginCardLines;

  struct Card {
    const Annotation *Note;
    const VisiblePage *Page;
    ImVec2 Anchor;       // Where it points on the page
    std::string Quote;   // A highlight's words, on one line
    float TextHeight = 0;
    bool Clipped = false;
    float Height = 0;
    float Top = 0;       // Where it went
  };
  std::vector<Card> sides[2]; // Left, right

  for (const VisiblePage &page : m_Visible) {
    const float pageWidth = m_Layout.GetSize(page.Page).Width;
    auto toScreen = [&](float x, float y) {
      return ImVec2(page.Min.x + x * scale, page.Min.y + y * scale);
    };
    for (const Annotation &a : m_Annotations.GetAll()) {
      if (a.Page != page.Page || a.Text.empty())
        continue;
      Card card{&a, &page};
      int side = 0;
      if (a.Type == AnnotationType::Note) {
        ImVec2 pos = NotePosition(a);
        float icon = NoteIconSize / scale;
        side = pos.x + icon * 0.5f < pageWidth * 0.5f ? 0 : 1;
        card.Anchor = toScreen(side == 0 ? pos.x : pos.x + icon,
                               pos.y + icon * 0.5f);
      } else {
        if (a.Rects.empty())
          continue;
        float x0 = FLT_MAX, x1 = -FLT_MAX;
        for (const DocumentCore::Rect &r : a.Rects) {
          x0 = std::min(x0, r.X0);
          x1 = std::max(x1, r.X1);
        }
        const DocumentCore::Rect &first = a.Rects.front();
        side = (x0 + x1) * 0.5f < pageWidth * 0.5f ? 0 : 1;
        card.Anchor = toScreen(side == 0 ? x0 : x1, (first.Y0 + first.Y1) * 0.5f);
        if (!a.Quote.empty())
          card.Quote = "\"" + FitLine(a.Quote, wrap - font) + "\"";
      }
      card.TextHeight =
          ImGui::CalcTextSize(a.Text.c_str(), nullptr, false, wrap).y;
      card.Clipped = card.TextHeight > maxText;
      card.TextHeight = std::min(card.TextHeight, maxText);
      card.Height = padding * 2.0f + card.TextHeight +
                    (card.Quote.empty() ? 0.0f : line);
      sides[side].push_back(std::move(card));
    }
  }

  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const bool windowHovered = ImGui::IsWindowHovered();
  const ImU32 background = IM_COL32(44, 44, 48, 250);
  const ImU32 hoveredBackground = IM_COL32(60, 60, 66, 255);
  const ImU32 border = IM_COL32(255, 255, 255, 36);
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);

  for (int side = 0; side < 2; ++side) {
    std::vector<Card> &cards = sides[side];
    std::sort(cards.begin(), cards.end(), [](const Card &a, const Card &b) {
      return a.Anchor.y < b.Anchor.y;
    });

    // Each card wants its first line level with what it points at. One that
    // would overlap the card above joins it, under it, in the same box.
    struct Group {
      size_t First, End;
      float Top, Bottom;
    };
    std::vector<Group> groups;
    for (size_t i = 0; i < cards.size(); ++i) {
      float top = cards[i].Anchor.y - padding - line * 0.5f -
                  (cards[i].Quote.empty() ? 0.0f : line);
      if (!groups.empty() && top < groups.back().Bottom + padding) {
        Group &group = groups.back();
        cards[i].Top = group.Bottom;
        group.Bottom += cards[i].Height;
        group.End = i + 1;
      } else {
        cards[i].Top = top;
        groups.push_back({i, i + 1, top, top + cards[i].Height});
      }
    }

    for (const Group &group : groups) {
      const VisiblePage &page = *cards[group.First].Page;
      const float x0 = side == 0 ? page.Min.x - gap - width : page.Max.x + gap;
      const float x1 = x0 + width;
      drawList->AddRectFilled(ImVec2(x0 + 2.0f, group.Top + 2.0f),
                              ImVec2(x1 + 2.0f, group.Bottom + 2.0f),
                              IM_COL32(0, 0, 0, 70), 5.0f); // Shadow
      drawList->AddRectFilled(ImVec2(x0, group.Top), ImVec2(x1, group.Bottom),
                              background, 5.0f);

      for (size_t i = group.First; i < group.End; ++i) {
        const Card &card = cards[i];
        const Annotation &a = *card.Note;
        const ImVec2 min(x0, card.Top), max(x1, card.Top + card.Height);
        const bool overCard = windowHovered && mouse.x >= min.x &&
                              mouse.x < max.x && mouse.y >= min.y &&
                              mouse.y < max.y;
        const bool hovered = overCard || m_HoveredAnnotation == a.Id;
        if (hovered)
          drawList->AddRectFilled(
              min, max, hoveredBackground, 5.0f,
              (i == group.First ? ImDrawFlags_RoundCornersTop : 0) |
                  (i + 1 == group.End ? ImDrawFlags_RoundCornersBottom : 0) |
                  (i != group.First && i + 1 != group.End
                       ? ImDrawFlags_RoundCornersNone
                       : 0));
        if (i != group.First)
          drawList->AddLine(ImVec2(x0 + padding, min.y),
                            ImVec2(x1 - padding, min.y), border);

        // The note's colour down its side.
        drawList->AddRectFilled(ImVec2(x0 + padding, min.y + padding),
                                ImVec2(x0 + padding + accent, max.y - padding),
                                ToImColor(a.Color), 1.5f);
        float y = min.y + padding;
        if (!card.Quote.empty()) {
          drawList->AddText(ImVec2(x0 + textLeft, y), dim, card.Quote.c_str());
          y += line;
        }
        const ImVec4 clip(x0, y, x1, y + card.TextHeight);
        drawList->AddText(ImGui::GetFont(), font, ImVec2(x0 + textLeft, y),
                          text, a.Text.c_str(), nullptr, wrap, &clip);

        // A line from the card to what it's about.
        const float cardY = min.y + padding + line * 0.5f +
                            (card.Quote.empty() ? 0.0f : line);
        const ImVec2 edge(side == 0 ? x1 : x0, cardY);
        drawList->AddLine(card.Anchor, edge,
                          ToImColor(a.Color, hovered ? 230 : 110),
                          hovered ? 2.0f : 1.0f);
        if (a.Type == AnnotationType::Highlight)
          drawList->AddCircleFilled(card.Anchor, hovered ? 3.5f : 2.5f,
                                    ToImColor(a.Color, 230));

        // What it's about, outlined, while the card is pointed at.
        if (overCard) {
          if (a.Type == AnnotationType::Note) {
            ImVec2 pos = NotePosition(a);
            ImVec2 at(page.Min.x + pos.x * scale, page.Min.y + pos.y * scale);
            drawList->AddRect(ImVec2(at.x - 2.0f, at.y - 2.0f),
                              ImVec2(at.x + NoteIconSize + 2.0f,
                                     at.y + NoteIconSize + 2.0f),
                              ToImColor(a.Color), 3.0f, 0, 2.0f);
          } else {
            for (const DocumentCore::Rect &r : a.Rects)
              drawList->AddRect(
                  ImVec2(page.Min.x + r.X0 * scale - 1.0f,
                         page.Min.y + r.Y0 * scale - 1.0f),
                  ImVec2(page.Min.x + r.X1 * scale + 1.0f,
                         page.Min.y + r.Y1 * scale + 1.0f),
                  ToImColor(a.Color), 0.0f, 0, 2.0f);
          }
          if (card.Clipped) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(font * 24.0f);
            ImGui::TextUnformatted(a.Text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
          }
        }
      }
      drawList->AddRect(ImVec2(x0, group.Top), ImVec2(x1, group.Bottom),
                        border, 5.0f);
    }
  }
}

// ---------------------------------------------------------------------------
// Annotations: the text editor

void DocumentView::OpenEditor(uint64_t id, ImVec2 screenPos) {
  const Annotation *target =
      id ? m_Annotations.Find(id)
         : (m_PendingNote ? &*m_PendingNote : nullptr);
  if (!target)
    return;
  std::snprintf(m_EditorBuffer, sizeof(m_EditorBuffer), "%s",
                target->Text.c_str());
  m_EditorId = id;
  m_EditorPos = ImVec2(screenPos.x + 12.0f, screenPos.y + 12.0f);
  m_EditorRequested = true;
  m_EditorDelete = false;
  m_Drag.reset();
}

void DocumentView::DrawEditor() {
  // OpenPopup and BeginPopup must share an ID stack, so the popup is opened
  // here, in the document window, rather than in the pages' child window.
  if (m_EditorRequested) {
    ImGui::OpenPopup(EditorPopup);
    ImGui::SetNextWindowPos(m_EditorPos);
    m_EditorRequested = false;
    m_EditorOpen = true;
  }
  if (!m_EditorOpen)
    return;

  const Annotation *target =
      m_EditorId ? m_Annotations.Find(m_EditorId)
                 : (m_PendingNote ? &*m_PendingNote : nullptr);

  if (target && ImGui::BeginPopup(EditorPopup)) {
    bool highlight = target->Type == AnnotationType::Highlight;
    ImGui::TextUnformatted(highlight ? "Comment on highlight" : "Note");
    if (highlight && !target->Quote.empty()) {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
      ImGui::TextDisabled("\"%s\"", target->Quote.c_str());
      ImGui::PopTextWrapPos();
    }

    if (ImGui::IsWindowAppearing())
      ImGui::SetKeyboardFocusHere();
    ImGui::InputTextMultiline("##text", m_EditorBuffer, sizeof(m_EditorBuffer),
                              ImVec2(ImGui::GetFontSize() * 22.0f,
                                     ImGui::GetTextLineHeight() * 6.0f));

    bool done = ImGui::Button("Done");
    ImGui::SetItemTooltip("Ctrl+Enter");
    ImGui::SameLine();
    if (ImGui::Button(m_EditorId ? "Delete" : "Cancel")) {
      m_EditorDelete = true;
      done = true;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape))
      done = true;
    if (done)
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  // Closed by a button, a key, or a click elsewhere: keep what was typed.
  if (!target || !ImGui::IsPopupOpen(EditorPopup))
    CloseEditor();
}

void DocumentView::CloseEditor() {
  m_EditorOpen = false;
  std::string text = m_EditorBuffer;
  // Trailing new lines and spaces aren't worth keeping.
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.pop_back();

  if (m_EditorId == 0) {
    // A new note is only kept once it has something in it.
    if (m_PendingNote && !m_EditorDelete && !text.empty()) {
      m_PendingNote->Text = std::move(text);
      m_Selected = m_Annotations.Add(std::move(*m_PendingNote));
    }
    m_PendingNote.reset();
    return;
  }

  const Annotation *target = m_Annotations.Find(m_EditorId);
  if (!target)
    return;
  if (m_EditorDelete) {
    m_Annotations.Remove(m_EditorId);
    if (m_Selected == m_EditorId)
      m_Selected = 0;
  } else if (target->Text != text) {
    Annotation changed = *target;
    changed.Text = std::move(text);
    m_Annotations.Update(changed);
  }
}

} // namespace DocumentViewer
