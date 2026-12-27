#include "Sepia/View/DocumentView.h"
#include "Sepia/Core/Frames.h"
#include "Sepia/UI/FileDialog.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"
#include "Sepia/View/TextSelection.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <span>
#include <cstdio>

namespace Sepia {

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
static constexpr float ZoomSliderWidth = 140.0f;
// A button drawn pressed while on.

void DocumentView::SetDocument(DocumentCore::IDocument *document,
                               size_t cacheBudgetBytes,
                               size_t thumbnailBudgetBytes) {
  // An e-book's marks are saved before it goes.
  SaveKeptAnnotations();
  StopRendering();
  m_Suspended = false;
  m_Layout.Clear();
  m_ViewLayout.Clear();
  m_Document = nullptr;
  m_CurrentPage = 0;
  m_PendingScroll = ImVec2(0.0f, 0.0f);

  m_Annotations.Clear();
  m_Keeps = false;
  m_ShowKept = true;
  m_MarkBar = false;
  m_Editable = nullptr;
  m_Flow = nullptr;
  m_FlowCursor.reset();
  m_FlowSelecting = false;
  m_FlowCaretValid = false;
  m_FlowPrompts.clear();
  m_BookInfoOpen = m_BookInfoRequested = false;
  m_Recovered = false;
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
  m_Shapes.clear();
  m_ShapeChoice.reset();
  m_ShapeDrag.reset();
  m_NewShape.clear();
  m_HoveredShape = -1;
  m_ItemDrag.reset();
  m_TextEdit.reset();
  m_Back.clear();
  m_Grid.reset();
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
  m_Keeps = document->KeepsAnnotations();
  // Annotations are edited only where they're kept: a document edited
  // with no tool that makes them (a Word document) has none to add.
  constexpr uint32_t annotating =
      DocumentCore::EditFeature_Highlights | DocumentCore::EditFeature_Notes |
      DocumentCore::EditFeature_Markup | DocumentCore::EditFeature_Shapes;
  const bool annotates = m_Keeps || (m_EditFeatures & annotating) != 0;
  m_Annotations.Reset(annotations, annotates && loaded, error);
  m_KeptSaved = m_Annotations.GetRevision();
  m_Flow = m_Editable ? m_Editable->AsFlowText() : nullptr;
  if (m_Flow)
    m_Flow->SetShowBreaks(m_ShowBreaks); // Before any page is drawn
  // Text that flows is mostly there to be typed in.
  if (m_Flow)
    m_Tool = EditTool::Write;
  if (IsEditing() && !HasTool(m_Tool))
    m_Tool = EditTool::Select;
  // An edit module may start with changes to save (annotations to move into
  // the file, say).
  if (m_Editable)
    ReadDocumentState();
  ReadNavigation();
  if (DocumentCore::IGrid *grid = document->AsGrid())
    m_Grid = std::make_unique<GridView>(*grid);
  m_GridPagesOld = false;
  if (DocumentCore::IGridEdit *cells = m_Grid && m_Editable ? m_Editable->AsGridEdit() : nullptr)
    m_Grid->SetEditor(cells, [this, cells](const GridView::Change &change, std::string &error) {
      return EditGrid([&](DocumentCore::IEditableDocument &, std::string &why) { return change(*cells, why); }, error);
    });

  StartRendering();
}

void DocumentView::StopRendering() {
  // An export reads from the document through the worker's pause; it can't
  // go on without either. Nor can recognising text.
  if (m_Export)
    FinishExport(true);
  StopOcr();
  // Everything that renders goes before the worker, which may be rendering
  // from the document.
  m_Sidebar.SetDocument(nullptr, nullptr, 0);
  if (m_Grid)
    m_Grid->Detach();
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
  if (m_Grid)
    m_Grid->Attach(*m_Worker, m_CacheBudget);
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
  if (m_Grid)
    m_Grid->SetBudget(bytes);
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
  if (!CommitGrid())
    m_Grid->CancelTyping();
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
  m_ShowNotes = from.m_ShowNotes;
  m_NotesHeight = from.m_NotesHeight;
  m_ShowAnnotations = from.m_ShowAnnotations;
  m_Section = from.m_Section;
  SetTwoPages(from.m_TwoPages);
  SetNight(from.m_Night);
  m_SignatureFolder = from.m_SignatureFolder;
  if (m_Signature.empty())
    m_Signature = from.m_Signature;
}

std::pair<uint32_t, float> DocumentView::GetPosition() const {
  if (m_Grid)
    return {m_Grid->GetSheet(), static_cast<float>(m_Grid->GetTopRow())};
  if (m_ViewLayout.IsEmpty())
    return {0, 0.0f};
  const float y = m_Suspended        ? m_SuspendedScroll.y
                  : m_PendingScroll ? m_PendingScroll->y
                                    : m_Scroll.y;
  const uint32_t page = GetPageAtY(y);
  return {page, std::max(0.0f, (y - GetPageTop(page)) / GetScale())};
}

void DocumentView::SetPosition(uint32_t page, float y) {
  if (m_Grid) {
    m_Grid->SetPosition(page, static_cast<uint32_t>(std::max(0.0f, y)));
    return;
  }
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
  if (m_Grid)
    m_Grid->ColoursChanged();
}

void DocumentView::StartPresenting() {
  if (!HasDocument() || !CommitGrid())
    return;
  UpdateGridPages();
  m_Presenting = true;
  m_PresentFocus = true;
  m_PresentPage = m_CurrentPage;
  m_PresentLabel = 2.0f;
  m_PresentIdle = 0.0f;
  m_PresentStarted = ImGui::GetTime();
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
  if (m_PresentIdle > PresentHideAfter && hovered)
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);

  ImGui::End();
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
      // (Not the press that started it.)
      (ImGui::GetTime() - m_PresentStarted > 0.2 && ImGui::IsKeyPressed(ImGuiKey_F5, false)))
    StopPresenting();
}

void DocumentView::FitPage() {
  if (m_Grid) {
    if (const float zoom = m_Grid->FitZoom(true, UnitsPerPoint); zoom > 0.0f)
      SetZoom(zoom);
    return;
  }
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
  if (m_Grid) {
    if (const float zoom = m_Grid->FitZoom(false, UnitsPerPoint); zoom > 0.0f)
      SetZoom(zoom);
    return;
  }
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
    // Nothing to show: the start page takes the whole window, with its own
    // New and Open buttons.
    m_Presenting = false;
    return;
  }
  if (m_Presenting) {
    DrawPresentation();
    return;
  }

  if (m_Grid) {
    DrawGrid();
    return;
  }
  UpdateSlideChart();
  HandleSlideKeys();
  HandleShapeKeys();
  HandleFlowKeys();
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
  m_ListHovered = 0; // Set again while the comments list draws
  if (m_ShowSidebar) {
    // Tabs for the page thumbnails and, when there's something in them, the
    // table of contents and the comments list (always while they can be
    // added).
    ImGui::BeginGroup();
    const bool contents = !m_Outline.empty();
    const bool comments = (m_Flow && HasReview())
                              ? !m_FlowComments.empty() || IsWriting()
                              : !m_Annotations.GetAll().empty() || m_Annotations.CanEdit();
    if ((m_SidebarTab == SidebarTab::Contents && !contents) ||
        (m_SidebarTab == SidebarTab::Comments && !comments))
      m_SidebarTab = SidebarTab::Pages;
    if (contents || comments) {
      struct TabInfo {
        SidebarTab Value;
        const char *Label;
        bool Shown;
      };
      const TabInfo tabs[] = {{SidebarTab::Pages, HasSlides() ? "Slides" : "Pages", true},
                              {SidebarTab::Contents, "Contents", contents},
                              {SidebarTab::Comments, "Comments", comments}};
      // Narrower padding when all three must fit in the sidebar.
      float labels = 0.0f;
      int count = 0;
      for (const TabInfo &tab : tabs)
        if (tab.Shown)
          labels += ImGui::CalcTextSize(tab.Label).x, ++count;
      const float padding = std::clamp(
          (SidebarWidth - labels - 2.0f * (count - 1)) / (count * 2.0f), 4.0f,
          ImGui::GetFontSize() * 0.9f);
      bool first = true;
      for (const TabInfo &tab : tabs) {
        if (!tab.Shown)
          continue;
        if (!std::exchange(first, false))
          ImGui::SameLine(0.0f, 2.0f);
        if (Widgets::Tab(tab.Label, m_SidebarTab == tab.Value, padding))
          m_SidebarTab = tab.Value;
      }
    }
    SidebarAction action;
    if (m_SidebarTab == SidebarTab::Contents)
      DrawContents(SidebarWidth);
    else if (m_SidebarTab == SidebarTab::Comments)
      DrawCommentsList(SidebarWidth);
    else
      action = m_Sidebar.Draw(SidebarWidth, m_CurrentPage, CanEditPages(),
                              HasSlides());
    // Slides are what keys act on after choosing them, not the text.
    if (HasSlides() && m_SidebarTab == SidebarTab::Pages &&
        m_Sidebar.WasClicked()) {
      m_ShapeChoice.reset();
      if (m_FlowCursor) {
        m_FlowCursor.reset();
        FlowCaretChanged();
      }
    }
    if (HasSlides() && (m_FlowCursor || m_ShapeChoice) && action.Type == SidebarAction::Delete)
      action = {}; // The key, while typing
    ImGui::EndGroup();
    ImGui::SameLine(0.0f, 0.0f);
    // Page edits restart the sidebar, so they wait until it has drawn.
    HandleSidebarAction(action);
  }
  ImGui::BeginGroup();
  const float notes = NotesHeight();
  DrawPages(notes);
  if (notes > 0.0f)
    DrawNotes(notes);
  ImGui::EndGroup();
  ImGui::EndChild();

  DrawStatusBar();
  DrawMarkBar();
  DrawBookInfo();
  DrawEditor();
  SaveKeptAnnotations();
  DrawInsertDialog();
  DrawPictureDialog();
  DrawLinkEditor();
  DrawChartEditor();
  DrawFlowCommentEditor();
  DrawPageStyleDialog();
  DrawExtractDialog();
  DrawSplitDialog();
  DrawExportDialog();
  DrawExportProgress();
  DrawRedactDialog();
  DrawSignatureDialog();
  DrawOcrDialog();
  DrawOcrProgress();
}


void DocumentView::DrawGrid() {
  HandleNavigationKeys();
  UpdateFind();
  DrawToolbar();
  DrawFindBar();
  // Printing starts at the sheet that's shown.
  for (const DocumentCore::OutlineItem &item : m_Outline)
    if (item.Title == m_Grid->GetSheetName() && item.Target.Page >= 0)
      m_CurrentPage = static_cast<uint32_t>(item.Target.Page);

  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  const float statusHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
  ImGui::PopStyleVar();
  ImGui::BeginChild("##body", ImVec2(0.0f, -statusHeight), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  m_ViewPos = ImGui::GetWindowPos();
  m_ViewSize = ImGui::GetWindowSize();
  m_Grid->Draw(m_Zoom, UnitsPerPoint);
  ImGui::EndChild();
  DrawGridStatusBar();
  DrawExtractDialog();
  DrawExportDialog();
  DrawExportProgress();
}

void DocumentView::DrawGridStatusBar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  const ImGuiStyle &style = ImGui::GetStyle();
  if (CanGoBack()) {
    if (Widgets::IconLabelButton(Icons::ArrowLeft, "Back", "Back to where you were before following a link (Alt+Left)"))
      GoBack();
    ImGui::SameLine();
  }
  m_Grid->DrawTotals();
  Widgets::SameLineRightAligned(ImGui::GetFrameHeight() + ImGui::CalcTextSize("Fit Width").x + ImGui::CalcTextSize("100%").x +
                                style.FramePadding.x * 4.0f + ZoomSliderWidth + ImGui::CalcTextSize("500%").x +
                                style.ItemSpacing.x * 4.0f);
  if (Widgets::IconButton(Icons::Moon, "Night colours: dark cells, light text", m_Night))
    SetNight(!m_Night);
  ImGui::SameLine();
  if (ImGui::Button("Fit Width"))
    FitWidth();
  ImGui::SetItemTooltip("Zoom so every column in use fits");
  ImGui::SameLine();
  DrawZoom();
  ImGui::PopStyleVar();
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

// "100%", the slider and the percentage.
void DocumentView::DrawZoom() {
  if (ImGui::Button("100%"))
    SetZoom(1.0f);
  ImGui::SetItemTooltip("Actual size (Ctrl+0)");
  ImGui::SameLine();
  float zoom = m_Zoom;
  if (ZoomSlider("##zoom", zoom, MinZoom, MaxZoom, ZoomSliderWidth))
    SetZoom(zoom);
  ImGui::SetItemTooltip("Zoom (Ctrl + wheel, Ctrl+= and Ctrl+-)");
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::Text("%.0f%%", m_Zoom * 100.0f);
  // Room for the widest percentage, so nothing shifts as it changes.
  const float percentWidth = ImGui::CalcTextSize("500%").x;
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::Dummy(ImVec2(std::max(0.0f, percentWidth - ImGui::GetItemRectSize().x),
                      0.0f));
}

void DocumentView::DrawStatusBar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  const ImGuiStyle &style = ImGui::GetStyle();
  auto buttonWidth = [&](const char *label) {
    return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f;
  };
  constexpr float sliderWidth = ZoomSliderWidth, pageGap = 16.0f;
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
                      ImGui::CalcTextSize(HasSlides() ? "Slide" : "Page").x + pageWidth +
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
            AnnotationsShown()
                ? "Hide highlights and notes, and what they say "
                  "(Ctrl+Shift+A)"
                : "Show highlights and notes, and what they say "
                  "(Ctrl+Shift+A)",
            AnnotationsShown()))
      ToggleAnnotations();
  }
  if (HasSpeakerNotes()) {
    if (left)
      ImGui::SameLine();
    left = true;
    if (Widgets::IconLabelButton(Icons::StickyNote, "Notes",
                                 m_ShowNotes ? "Hide the speaker notes" : "Show what to say with each slide", m_ShowNotes))
      m_ShowNotes = !m_ShowNotes;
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
  DrawZoom();

  ImGui::SameLine(0.0f, pageGap);
  ImGui::TextUnformatted(HasSlides() ? "Slide" : "Page");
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

void DocumentView::DrawPages(float below) {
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
  if (!IsEditing() && AnnotationsShown())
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
  // Typing: Home, End and the page keys move the caret, not the view (ImGui's
  // keyboard navigation would scroll it as well).
  if (WantsTextKeys())
    flags |= ImGuiWindowFlags_NoNav;
  ImGui::BeginChild("##pages", ImVec2(0.0f, -below), ImGuiChildFlags_None, flags);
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
  DrawShapeFrames(drawList, scale);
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
  DrawFlow(drawList, scale);

  ImGui::EndChild();
}

// ---------------------------------------------------------------------------
// Edit mode

bool DocumentView::HasTool(EditTool tool) const {
  switch (tool) {
  case EditTool::Select:
    // A word processor's document is only typed in: clicking a picture or
    // chart there chooses it, and highlighting colours the text itself. So
    // are slides.
    return m_EditFeatures != 0 && !(m_Flow && (HasRichText() || HasSlides()));
  case EditTool::Highlight:
    return (m_EditFeatures & DocumentCore::EditFeature_Highlights) != 0;
  case EditTool::Note:
    return (m_EditFeatures & DocumentCore::EditFeature_Notes) != 0;
  case EditTool::Text:
  case EditTool::Image:
    return (m_EditFeatures & DocumentCore::EditFeature_PageItems) != 0;
  case EditTool::Underline:
  case EditTool::StrikeOut:
  case EditTool::Squiggly:
    return (m_EditFeatures & DocumentCore::EditFeature_Markup) != 0;
  case EditTool::Rectangle:
  case EditTool::Ellipse:
  case EditTool::Line:
  case EditTool::Arrow:
  case EditTool::Pen:
    return (m_EditFeatures & DocumentCore::EditFeature_Shapes) != 0;
  case EditTool::RedactText:
  case EditTool::RedactArea:
    return (m_EditFeatures & DocumentCore::EditFeature_Redaction) != 0;
  case EditTool::Signature:
    return (m_EditFeatures & DocumentCore::EditFeature_PageItems) != 0;
  case EditTool::Write:
    return (m_EditFeatures & DocumentCore::EditFeature_FlowText) != 0 && m_Flow;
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
  if ((!IsEditing() && !CanMarkWhileViewing()) || !m_Annotations.CanUndo())
    return false;
  return m_Annotations.UndoKind() == AnnotationStore::StepKind::Annotations ||
         m_DocumentCanUndo;
}

bool DocumentView::CanRedo() const {
  if ((!IsEditing() && !CanMarkWhileViewing()) || !m_Annotations.CanRedo())
    return false;
  return m_Annotations.RedoKind() == AnnotationStore::StepKind::Annotations ||
         m_DocumentCanRedo;
}

void DocumentView::Undo() {
  if (m_Grid && !CommitGrid())
    m_Grid->CancelTyping();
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
          kind == AnnotationStore::StepKind::Content || HasSlides())) {
    // The two histories no longer line up; neither can be trusted.
    m_Annotations.ClearHistory();
    return;
  }
  m_Annotations.Undo();
  ForgetMissingSelection();
  if (m_Grid && m_Editable->AsGridEdit())
    m_Grid->ShowChange(m_Editable->AsGridEdit()->GetLastChange());
  if (HasSlides() && kind == AnnotationStore::StepKind::Pages) {
    m_FlowCursor.reset();
    m_ShapeChoice.reset();
  }
  if (m_Flow && kind != AnnotationStore::StepKind::Annotations) {
    RelocateKept();
    FlowCaretChanged();
  }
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
          kind == AnnotationStore::StepKind::Content || HasSlides())) {
    m_Annotations.ClearHistory();
    return;
  }
  m_Annotations.Redo();
  ForgetMissingSelection();
  if (m_Grid && m_Editable->AsGridEdit())
    m_Grid->ShowChange(m_Editable->AsGridEdit()->GetLastChange());
  if (HasSlides() && kind == AnnotationStore::StepKind::Pages) {
    m_FlowCursor.reset();
    m_ShapeChoice.reset();
  }
  if (m_Flow && kind != AnnotationStore::StepKind::Annotations) {
    RelocateKept();
    FlowCaretChanged();
  }
}

void DocumentView::ForgetMissingSelection() {
  if (m_Selected && !m_Annotations.Find(m_Selected))
    m_Selected = 0;
}

bool DocumentView::IsModified() const {
  return IsEditing() &&
         (m_Recovered || m_DocumentModified || (m_Grid && m_Grid->HasTyped()) ||
          (m_Annotations.CanEdit() && m_Annotations.IsModified()));
}

uint64_t DocumentView::GetChangeVersion() const {
  // Both only go up, so their sum does too.
  return m_Annotations.GetRevision() + m_ContentVersion;
}

bool DocumentView::WriteRecovery(const std::filesystem::path &path,
                                 std::string &error) {
  if (!m_Editable) {
    error = "Not editing";
    return false;
  }
  // Text still being typed isn't in it: it's written once committed.
  const std::vector<DocumentCore::Annotation> annotations =
      m_Annotations.GetForSaving();
  if (m_Worker) {
    std::unique_lock pause = m_Worker->Pause();
    return m_Editable->SaveCopy(path, annotations, error);
  }
  return m_Editable->SaveCopy(path, annotations, error);
}

bool DocumentView::Save(const std::filesystem::path &path) {
  // What's being typed is part of what's saved.
  CommitField();
  CommitText();
  if (!CommitGrid()) {
    m_EditError = "Not saved: what's typed in the cell can't be put there yet";
    return false;
  }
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
  m_Recovered = false;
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
  if (m_Grid) {
    // (Undo and redo: their steps are counted already.)
    {
      std::unique_lock pause = m_Worker->Pause();
      ok = edit(*m_Editable, error);
      ReadDocumentState();
    }
    m_GridPagesOld = true;
    m_Grid->Refresh();
  } else if (pagesKept) {
    // Same pages, same sizes: rendering pauses, and the pages already shown
    // stay until their new versions arrive.
    std::unique_lock pause = m_Worker->Pause();
    ok = edit(*m_Editable, error);
    ReadDocumentState();
    ReadNavigation();
    const uint32_t count = m_Document->GetPageCount();
    // Text that flows was edited: there can be more or fewer pages, and
    // (a word processor's page setup) pages of other sizes.
    std::vector<DocumentCore::PageSize> sizes;
    bool resized = count != m_Layout.GetCount();
    sizes.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
      sizes.push_back(m_Document->GetPageSize(i));
      if (!resized) {
        const DocumentCore::PageSize was = m_Layout.GetSize(i);
        resized = std::fabs(was.Width - sizes.back().Width) > 0.01f ||
                  std::fabs(was.Height - sizes.back().Height) > 0.01f;
      }
    }
    if (resized && count > 0) {
      m_ViewLayout.Build(sizes, m_TwoPages);
      m_Layout.Build(std::move(sizes));
      m_CurrentPage = std::min(m_CurrentPage, count - 1);
      m_Cache->Invalidate(count);
      m_Sidebar.InvalidatePages(count);
    } else {
      m_Cache->Invalidate();
      m_Sidebar.InvalidatePages();
    }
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
  if (ok)
    ++m_ContentVersion;
  return ok;
}

bool DocumentView::EditGrid(const EditFunction &edit, std::string &error) {
  DocumentCore::IGridEdit *cells = m_Editable ? m_Editable->AsGridEdit() : nullptr;
  if (!cells || !m_Worker || m_Export)
    return false;
  bool ok = false, changed = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    const size_t before = cells->GetStepCount();
    ok = edit(*m_Editable, error);
    changed = cells->GetStepCount() != before;
    ReadDocumentState();
  }
  if (changed)
    m_Annotations.ContentEdited();
  if (ok || changed) { // (One that joined the last isn't another step)
    ++m_ContentVersion;
    m_GridPagesOld = true;
    m_Grid->Refresh();
  }
  if (ok)
    m_EditError.clear();
  return ok;
}

void DocumentView::UpdateGridPages() {
  if (!m_Grid || !m_Worker || !std::exchange(m_GridPagesOld, false))
    return;
  std::unique_lock pause = m_Worker->Pause();
  ReadNavigation();
  std::vector<DocumentCore::PageSize> sizes;
  const uint32_t count = m_Document->GetPageCount();
  sizes.reserve(count);
  for (uint32_t i = 0; i < count; ++i)
    sizes.push_back(m_Document->GetPageSize(i));
  if (sizes.empty())
    return;
  m_ViewLayout.Build(sizes, m_TwoPages);
  m_Layout.Build(std::move(sizes));
  m_CurrentPage = std::min(m_CurrentPage, count - 1);
  m_Cache->Invalidate(count);
  m_Sidebar.InvalidatePages(count);
  std::vector<RenderWorker::TextResult> stale;
  m_Worker->TakeText(stale);
  m_Text.assign(count, PageText{});
  m_SearchText.assign(count, SearchText{});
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
  // The slide being typed on; choosing slides in the list ends typing.
  if (HasSlides() && m_FlowCursor && m_FlowCaretValid)
    return {m_FlowCaretPage};
  if (HasSlides() && m_ShapeChoice)
    return {m_ShapeChoice->Page};
  std::vector<uint32_t> pages = m_Sidebar.GetSelection();
  if (pages.empty() && HasDocument())
    pages.push_back(m_CurrentPage);
  return pages;
}

void DocumentView::RotatePages(int degrees) {
  if (!CanEditPages() || HasSlides())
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
      }, HasSlides())) {
    m_Annotations.PagesMoved(map);
    ForgetMissingSelection();
    if (HasSlides()) {
      SlidesMoved();
      // What's now where the first one was, chosen: Delete again goes on.
      const uint32_t next = std::min(pages.front(), GetPageCount() - 1);
      m_Sidebar.SetSelection({next});
      GoToPage(next);
    }
  }
}

void DocumentView::SlidesMoved() {
  m_ShapeChoice.reset();
  m_FlowCursor.reset();
  FlowCaretChanged();
}

void DocumentView::DuplicatePages() {
  if (!CanEditPages() || !HasDocument())
    return;
  std::vector<uint32_t> pages = GetTargetPages();
  DocumentCore::PageMap map;
  if (EditDocument([&](DocumentCore::IEditableDocument &document,
                       std::string &error) {
        return document.DuplicatePages(pages, map, error);
      }, HasSlides())) {
    m_Annotations.PagesMoved(map);
    if (HasSlides())
      SlidesMoved();
    // The copies, after the last of them.
    std::vector<uint32_t> copies;
    for (size_t i = 0; i < pages.size(); ++i)
      copies.push_back(pages.back() + 1 + static_cast<uint32_t>(i));
    m_Sidebar.SetSelection(copies);
    GoToPage(copies.front());
  }
}

void DocumentView::InsertSlide(uint32_t before, int layout) {
  if (!CanEditPages() || !HasSlides() || !HasDocument())
    return;
  before = std::min(before, GetPageCount());
  DocumentCore::PageMap map;
  if (!EditDocument([&](DocumentCore::IEditableDocument &document,
                        std::string &error) {
        return document.InsertSlide(before, layout, map, error);
      }, true))
    return;
  m_Annotations.PagesMoved(map);
  SlidesMoved();
  m_Sidebar.SetSelection({before});
  GoToPage(before);
  // Ready to type its title: the caret in its first empty box.
  if (!IsWriting())
    return;
  DocumentCore::TextPosition at;
  bool found = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    std::vector<DocumentCore::FlowPrompt> prompts;
    m_Flow->GetPrompts(before, prompts);
    found = !prompts.empty() &&
            m_Flow->PositionAt(before,
                               {(prompts[0].Box.X0 + prompts[0].Box.X1) * 0.5f,
                                (prompts[0].Box.Y0 + prompts[0].Box.Y1) * 0.5f},
                               at);
  }
  if (found) {
    m_FlowCursor = FlowCursor{at, at};
    FlowCaretChanged();
  }
}

void DocumentView::NewSlide(int layout) {
  if (std::vector<uint32_t> pages = GetTargetPages(); !pages.empty())
    InsertSlide(pages.back() + 1, layout);
}

void DocumentView::DrawLayoutMenu() {
  if (!HasSlides() || !m_Worker)
    return;
  if (ImGui::IsWindowAppearing()) {
    std::vector<uint32_t> pages = GetTargetPages();
    std::unique_lock pause = m_Worker->Pause();
    m_SlideLayouts = m_Editable->GetSlideLayouts(pages.empty() ? 0 : pages.back() + 1);
  }
  int chosen = -1;
  for (size_t i = 0; i < m_SlideLayouts.size(); ++i) {
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::MenuItem(m_SlideLayouts[i].c_str()))
      chosen = static_cast<int>(i);
    ImGui::PopID();
  }
  if (chosen >= 0)
    NewSlide(chosen);
}

// While typing on a slide or not; the layer's shortcuts are the rest.
void DocumentView::HandleSlideKeys() {
  if (!HasSlides() || !CanEditPages() || m_EditorOpen ||
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    return;
  if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_M, ImGuiInputFlags_RouteGlobal)) {
    NewSlide();
  } else if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, ImGuiInputFlags_RouteGlobal)) {
    if (m_ShapeChoice)
      DuplicateChosenShapes();
    else
      DuplicatePages();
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
      }, HasSlides())) {
    m_Annotations.PagesMoved(map);
    if (HasSlides())
      SlidesMoved();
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
  case SidebarAction::InsertSlide:
    InsertSlide(action.Page);
    break;
  case SidebarAction::Duplicate:
    DuplicatePages();
    break;
  case SidebarAction::Extract:
    ExtractPages();
    break;
  case SidebarAction::Split:
    OpenSplit();
    break;
  case SidebarAction::Move:
    MovePages(m_Sidebar.GetSelection(), action.Page);
    break;
  }
}

// Highlights and notes take the highlighting colour; everything drawn in
// lines takes the line colour. Either changes the selected one of its kind.
void DocumentView::SetColor(uint32_t color) {
  m_Color = color;
  if (!m_Annotations.CanEdit() || !m_Selected)
    return;
  if (const Annotation *selected = m_Annotations.Find(m_Selected);
      selected && selected->Color != color &&
      (selected->Type == AnnotationType::Highlight ||
       selected->Type == AnnotationType::Note)) {
    Annotation changed = *selected;
    changed.Color = color;
    m_Annotations.Update(changed);
  }
}

void DocumentView::SetInkColor(uint32_t color) {
  m_InkColor = color;
  if (!m_Annotations.CanEdit() || !m_Selected)
    return;
  if (const Annotation *selected = m_Annotations.Find(m_Selected);
      selected && selected->Color != color &&
      selected->Type != AnnotationType::Highlight &&
      selected->Type != AnnotationType::Note) {
    Annotation changed = *selected;
    changed.Color = color;
    m_Annotations.Update(changed);
  }
}

void DocumentView::SetLineWidth(float width) {
  m_LineWidth = width;
  if (!m_Annotations.CanEdit() || !m_Selected)
    return;
  if (const Annotation *selected = m_Annotations.Find(m_Selected);
      selected && IsShape(selected->Type) && selected->Width != width) {
    Annotation changed = *selected;
    changed.Width = width;
    m_Annotations.Update(changed);
  }
}

void DocumentView::HandleShortcuts() {
  // Ctrl shortcuts (edit mode, undo) are the layer's; these are single keys,
  // so they are left alone while typing or while a dialog is up.
  ImGuiIO &io = ImGui::GetIO();
  if (!IsEditing() || io.WantTextInput || io.KeyCtrl || io.KeyAlt || IsWriting() ||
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
  if (ImGui::IsKeyPressed(ImGuiKey_U, false))
    SetTool(EditTool::Underline);
  if (ImGui::IsKeyPressed(ImGuiKey_R, false))
    SetTool(EditTool::Rectangle);
  if (ImGui::IsKeyPressed(ImGuiKey_E, false))
    SetTool(EditTool::Ellipse);
  if (ImGui::IsKeyPressed(ImGuiKey_L, false))
    SetTool(EditTool::Line);
  if (ImGui::IsKeyPressed(ImGuiKey_A, false))
    SetTool(EditTool::Arrow);
  if (ImGui::IsKeyPressed(ImGuiKey_P, false))
    SetTool(EditTool::Pen);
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
// The pages' text, and finding pages under the mouse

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

} // namespace Sepia

namespace Sepia {

void DocumentView::RequestFrames() {
  if (!m_Document)
    return;
  // Work done a little each frame, and what changes the frame after.
  const uint32_t pages = GetPageCount();
  if (m_Grid && m_Grid->NeedsFrame())
    Frames::Request();
  const bool finding = !m_Grid && !m_Find.Searched.empty() && m_Find.Scanned < pages;
  if (m_Ocr || m_Export || finding || m_PendingScroll || m_FlowFollow) {
    Frames::Request();
    return;
  }
  const double now = ImGui::GetTime();
  // Fading out.
  if (now < m_FlashUntil || m_PresentLabel > 0.0f) {
    Frames::Request();
    return;
  }
  // Hiding the pointer once it's been still a while, while presenting.
  if (m_Presenting && m_PresentIdle <= PresentHideAfter)
    Frames::Request(PresentHideAfter - m_PresentIdle + 0.05f);
  // A cleanup's message, until it goes.
  if (!m_FlowNotice.empty())
    Frames::Request(static_cast<float>(m_FlowNoticeTime + FlowNoticeSeconds - now));
  // The caret blinking: steady for half a second, then on and off.
  if (IsWriting() && m_FlowCursor && m_FlowCaretValid) {
    const double since = now - m_FlowMoved;
    const double next = since < 0.5 ? 0.5 - since
                                    : 0.53 - std::fmod(since - 0.5, 0.53);
    Frames::Request(static_cast<float>(next) + 0.005f);
  }
}

} // namespace Sepia
