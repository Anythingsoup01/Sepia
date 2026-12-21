#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/View/TextSelection.h"

#include <imgui_internal.h>

#include <algorithm>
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
static constexpr ImVec2 ToolbarPadding(8.0f, 4.0f);
// Between the rightmost controls and the window edge.
static constexpr float EdgePadding = 8.0f;
// A note's icon, in view units: the same size on screen at any zoom.
static constexpr float NoteIconSize = 22.0f;
// How far, in view units, the mouse must move before a press is a drag.
static constexpr float DragThreshold = 3.0f;
// How opaque highlights are drawn over the page.
static constexpr uint8_t HighlightAlpha = 110;
static const ImU32 SelectionColor = IM_COL32(40, 120, 255, 255);
static const char *EditorPopup = "##annotation-editor";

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
static bool ToggleButton(const char *label, bool on) {
  if (on)
    ImGui::PushStyleColor(ImGuiCol_Button,
                          ImGui::GetColorU32(ImGuiCol_ButtonActive));
  bool pressed = ImGui::Button(label);
  if (on)
    ImGui::PopStyleColor();
  return pressed;
}

void DocumentView::SetDocument(DocumentCore::IDocument *document,
                               size_t cacheBudgetBytes,
                               size_t thumbnailBudgetBytes) {
  StopRendering();
  m_Layout.Clear();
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
  m_Layout.Build(std::move(sizes));
  m_Text.assign(m_Layout.GetCount(), PageText{});
  m_CurrentPage = std::min(m_CurrentPage, m_Layout.GetCount() - 1);

  m_Worker = std::make_unique<RenderWorker>(document);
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
  return m_Layout.GetTop(page, GetScale(), PageGap);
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
  uint32_t page = m_Layout.GetPageAt(y, GetScale(), PageGap);
  float oldHeight = m_Layout.GetSize(page).Height * GetScale();
  float fraction =
      oldHeight > 0.0f ? std::clamp((y - GetPageTop(page)) / oldHeight, 0.0f, 1.0f)
                       : 0.0f;
  float oldScale = GetScale();

  m_Zoom = zoom;

  // Put the same spot back under the anchor.
  float newY =
      GetPageTop(page) + fraction * m_Layout.GetSize(page).Height * GetScale();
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
  float available = m_ViewSize.x - PageGap * 2.0f;
  SetZoom(available / (m_Layout.GetMaxWidth() * UnitsPerPoint));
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
    ImGui::TextDisabled("No document open. Use File > Open (Ctrl+O).");
    return;
  }

  HandleShortcuts();
  DrawToolbar();

  // Sidebar and pages fill what the status bar leaves.
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ToolbarPadding);
  const float statusHeight =
      ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
  ImGui::PopStyleVar();
  ImGui::BeginChild("##body", ImVec2(0.0f, -statusHeight),
                    ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar |
                        ImGuiWindowFlags_NoScrollWithMouse);
  if (m_ShowSidebar) {
    // Page edits restart the sidebar, so they wait until it has drawn.
    SidebarAction action =
        m_Sidebar.Draw(SidebarWidth, m_CurrentPage, CanEditPages());
    ImGui::SameLine(0.0f, 0.0f);
    HandleSidebarAction(action);
  }
  DrawPages();
  ImGui::EndChild();

  DrawStatusBar();
  DrawEditor();
  DrawInsertDialog();
  DrawPictureDialog();
}

// Puts the next items, width wide, at the right of the line, EdgePadding from
// the edge, or just after the last item if there's no room.
static void SameLineRightAligned(float width) {
  ImGui::SameLine(0.0f, 0.0f);
  float gap = ImGui::GetContentRegionAvail().x - width - EdgePadding;
  ImGui::SameLine(0.0f, std::max(gap, 24.0f));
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
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ToolbarPadding);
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
  const float width = buttonWidth("Fit Width") + buttonWidth("100%") +
                      sliderWidth + percentWidth + pageGap +
                      ImGui::CalcTextSize("Page").x + pageWidth +
                      ImGui::CalcTextSize(pageCount).x +
                      style.ItemSpacing.x * 5.0f;

  // Nothing on the left yet; zoom and page number sit at the right.
  ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
  SameLineRightAligned(width);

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

void DocumentView::DrawToolbar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ToolbarPadding);

  // Holds the line's height when nothing else is on the left.
  ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));

  // An edit, save or load problem, at the left: shown until the next one
  // works.
  const std::string &error =
      !m_EditError.empty() ? m_EditError : m_Annotations.GetError();
  if (!error.empty()) {
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "Error");
    ImGui::SetItemTooltip("%s", error.c_str());
  }

  // The edit tools in the middle of the window, by last frame's width
  // (unknown until they've been drawn once), or after the error if the
  // window is too narrow.
  if (IsEditing()) {
    ImGui::SameLine(0.0f, 0.0f);
    float left = ImGui::GetCursorStartPos().x;
    float x = ImGui::GetCursorPosX();
    float right = x + ImGui::GetContentRegionAvail().x;
    float centered = left + (right - left - m_EditToolsWidth) * 0.5f;
    ImGui::SameLine(0.0f, std::max(centered - x, 16.0f));
    ImGui::BeginGroup();
    DrawEditTools();
    ImGui::EndGroup();
    m_EditToolsWidth = ImGui::GetItemRectSize().x;
  }

  // Switching mode reopens the document with the other module.
  SameLineRightAligned(ImGui::CalcTextSize("Edit").x +
                       ImGui::GetStyle().FramePadding.x * 2.0f);
  ImGui::BeginDisabled(!IsEditing() && !m_EditAvailable);
  if (ToggleButton("Edit", IsEditing()))
    m_EditRequest = !IsEditing();
  ImGui::EndDisabled();
  ImGui::SetItemTooltip(
      "%s", IsEditing() ? "Back to viewing: reopens the document read only "
                          "(Ctrl+E)"
            : m_EditAvailable ? "Reopen the document for editing (Ctrl+E)"
                              : "This kind of document can't be edited");

  ImGui::PopStyleVar();
}

void DocumentView::DrawEditTools() {
  struct ToolButton {
    const char *Label;
    EditTool Tool;
    const char *Tooltip;
  };
  static constexpr ToolButton tools[] = {
      {"Select", EditTool::Select,
       "Click an annotation to select it, drag a note to move it, double "
       "click to edit its text (V)"},
      {"Highlight", EditTool::Highlight, "Drag across text to highlight it (H)"},
      {"Note", EditTool::Note, "Click on a page to add a note (N)"},
      {"Text", EditTool::Text,
       "Click or drag on a page to add a text box, click one to edit it (T)"},
      {"Picture", EditTool::Image,
       "Click on a page to add a picture there (I)"},
  };
  bool first = true;
  for (const ToolButton &tool : tools) {
    if (!HasTool(tool.Tool))
      continue;
    if (!std::exchange(first, false))
      ImGui::SameLine();
    if (ToggleButton(tool.Label, m_Tool == tool.Tool))
      SetTool(tool.Tool);
    ImGui::SetItemTooltip("%s", tool.Tooltip);
  }

  // Text and pictures: style for text, and flattening the selected item.
  const DocumentCore::PageItem *item = SelectedItem();
  const bool textStyle =
      m_TextEdit || m_Tool == EditTool::Text ||
      (item && item->Type == DocumentCore::PageItemType::Text);
  if (textStyle) {
    if (!first)
      ImGui::SameLine(0.0f, 16.0f);
    DrawTextStyle();
  }
  if (item) {
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::Button("Flatten"))
      FlattenSelectedItem();
    ImGui::SetItemTooltip("Draw the selected item into the page for good: it "
                          "looks the same everywhere, but can't be moved or "
                          "edited again");
  }

  // Colours: for new annotations, and the selected one.
  if (!first)
    ImGui::SameLine(0.0f, 16.0f);
  const float size = ImGui::GetFrameHeight();
  for (uint32_t color : textStyle ? std::span<const uint32_t>()
                                  : std::span<const uint32_t>(AnnotationColors)) {
    ImGui::PushID(static_cast<int>(color));
    ImVec4 value = ImGui::ColorConvertU32ToFloat4(ToImColor(color));
    if (ImGui::ColorButton("##color", value,
                           ImGuiColorEditFlags_NoTooltip |
                               ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(size, size)))
      SetColor(color);
    if (color == m_Color)
      ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(),
                                          ImGui::GetItemRectMax(),
                                          IM_COL32(255, 255, 255, 255), 0.0f,
                                          0, 2.0f);
    ImGui::PopID();
    ImGui::SameLine(0.0f, 4.0f);
  }

  ImGui::SameLine(0.0f, 16.0f);
  ImGui::BeginDisabled(!CanUndo());
  if (ImGui::Button("Undo"))
    Undo();
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Ctrl+Z");
  ImGui::SameLine();
  ImGui::BeginDisabled(!CanRedo());
  if (ImGui::Button("Redo"))
    Redo();
  ImGui::EndDisabled();
  ImGui::SetItemTooltip("Ctrl+Y");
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

  const float scale = GetScale();
  const float contentWidth = m_Layout.GetMaxWidth() * scale + PageGap * 2.0f;
  const float contentHeight = m_Layout.GetTotalHeight(scale, PageGap);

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

  uint32_t first = m_Layout.GetPageAt(m_Scroll.y, scale, PageGap);
  uint32_t last = m_Layout.GetPageAt(m_Scroll.y + m_ViewSize.y, scale, PageGap);
  m_CurrentPage =
      m_Layout.GetPageAt(m_Scroll.y + m_ViewSize.y * 0.5f, scale, PageGap);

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
    float x = std::max(PageGap, (stripWidth - pageSize.x) * 0.5f);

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
      drawList->AddRectFilled(min, max, IM_COL32(255, 255, 255, 255));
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

  // Highlights need the words of the pages being worked on.
  if (HasTool(EditTool::Highlight)) {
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
  for (const VisiblePage &visible : m_Visible)
    DrawAnnotations(drawList, visible, scale);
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
    m_Cache->Invalidate();
    m_Sidebar.InvalidatePages();
  } else {
    StopRendering();
    ok = edit(*m_Editable, error);
    ReadDocumentState();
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
  m_InsertBefore = std::min(before, GetPageCount());
  if (m_InsertPath[0] == '\0' && m_Editable) {
    // Start in the document's folder.
    std::string folder = m_Editable->GetPath().parent_path().string() + "/";
    std::snprintf(m_InsertPath, sizeof(m_InsertPath), "%s", folder.c_str());
  }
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
  static const char *popup = "Insert Pages from File";
  if (m_InsertRequested) {
    ImGui::OpenPopup(popup);
    m_InsertRequested = false;
  }
  ImGui::SetNextWindowSize({600.0f, 0.0f}, ImGuiCond_Appearing);
  if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_NoSavedSettings))
    return;

  ImGui::Text("Every page of this PDF goes before page %u:",
              m_InsertBefore + 1);
  if (m_InsertBefore >= GetPageCount())
    ImGui::TextDisabled("(at the end)");
  if (ImGui::IsWindowAppearing())
    ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(-FLT_MIN);
  bool submit = ImGui::InputText("##path", m_InsertPath, sizeof(m_InsertPath),
                                 ImGuiInputTextFlags_EnterReturnsTrue);
  bool insert = ImGui::Button("Insert") || submit;
  ImGui::SameLine();
  bool cancel = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (insert || cancel)
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();

  // After EndPopup: inserting restarts rendering.
  if (insert)
    InsertPages(m_InsertBefore, m_InsertPath);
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
  const uint64_t hit = under ? HitTest(*under, scale) : 0;
  const Annotation *hitAnnotation = hit ? m_Annotations.Find(hit) : nullptr;

  // A note's text, or a highlight's comment, on hover in either mode.
  if (hitAnnotation && !m_Drag && !hitAnnotation->Text.empty()) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(hitAnnotation->Text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }

  m_HoveredWidget = -1;
  if (!IsEditing())
    return;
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
