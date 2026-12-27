#include "Sepia/View/PageSidebar.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Sepia {

// Space around each thumbnail, in view units.
static constexpr float ThumbnailGap = 12.0f;
static constexpr float SidePadding = 12.0f;
// Thumbnails render at a width rounded up to this many pixels, so dragging
// the sidebar wider doesn't re-render every thumbnail on every frame.
static constexpr float RenderWidthStep = 32.0f;

// What dragging thumbnails carries; the pages are the selection.
static const char *PagesPayload = "DV_PAGES";

void PageSidebar::SetDocument(const PageLayout *layout, RenderWorker *worker,
                              size_t cacheBudgetBytes) {
  m_Cache.reset();
  m_Layout = layout;
  m_FollowedPage = UINT32_MAX;
  m_Selected.assign(layout ? layout->GetCount() : 0, false);
  m_Anchor = 0;
  if (layout && worker)
    m_Cache = std::make_unique<PageCache>(*worker, layout->GetCount(),
                                          cacheBudgetBytes);
}

std::vector<uint32_t> PageSidebar::GetSelection() const {
  std::vector<uint32_t> pages;
  for (uint32_t i = 0; i < m_Selected.size(); ++i)
    if (m_Selected[i])
      pages.push_back(i);
  return pages;
}

void PageSidebar::ClearSelection() {
  std::fill(m_Selected.begin(), m_Selected.end(), false);
}

void PageSidebar::SetSelection(const std::vector<uint32_t> &pages) {
  ClearSelection();
  for (uint32_t page : pages)
    if (page < m_Selected.size())
      m_Selected[page] = true;
  if (!pages.empty())
    m_Anchor = pages.front();
}

void PageSidebar::Select(uint32_t page) {
  ClearSelection();
  m_Selected[page] = true;
  m_Anchor = page;
}

void PageSidebar::DrawPageMenu(uint32_t page, bool slides,
                               SidebarAction &action) {
  if (!ImGui::BeginPopupContextItem("##page-menu"))
    return;
  // The menu acts on the selection; right clicking outside it selects the
  // page clicked.
  if (ImGui::IsWindowAppearing() && !m_Selected[page])
    Select(page);
  size_t count = GetSelection().size();
  const char *pages = slides ? (count == 1 ? "Slide" : "Slides")
                             : (count == 1 ? "Page" : "Pages");

  if (slides) {
    char label[48];
    if (ImGui::MenuItem("New Slide", "Ctrl+M"))
      action = {SidebarAction::InsertSlide, GetSelection().back() + 1};
    std::snprintf(label, sizeof(label), "Duplicate %zu %s", count, pages);
    if (ImGui::MenuItem(label, "Ctrl+D"))
      action = {SidebarAction::Duplicate, page};
    std::snprintf(label, sizeof(label), "Delete %zu %s", count, pages);
    if (ImGui::MenuItem(label, "Delete", false, count < m_Selected.size()))
      action = {SidebarAction::Delete, page};
    ImGui::Separator();
    std::snprintf(label, sizeof(label), "Extract %zu %s...", count, pages);
    if (ImGui::MenuItem(label))
      action = {SidebarAction::Extract, page};
    if (ImGui::MenuItem("Split Before Selected Slides...", nullptr, false,
                        GetSelection().back() > 0))
      action = {SidebarAction::Split, page};
    ImGui::EndPopup();
    return;
  }
  if (ImGui::MenuItem("Rotate Left"))
    action = {SidebarAction::RotateLeft, page};
  if (ImGui::MenuItem("Rotate Right"))
    action = {SidebarAction::RotateRight, page};
  char label[48];
  std::snprintf(label, sizeof(label), "Delete %zu %s", count, pages);
  if (ImGui::MenuItem(label, "Delete", false, count < m_Selected.size()))
    action = {SidebarAction::Delete, page};
  std::snprintf(label, sizeof(label), "Extract %zu %s...", count, pages);
  if (ImGui::MenuItem(label))
    action = {SidebarAction::Extract, page};
  if (ImGui::MenuItem("Split Before Selected Pages...", nullptr, false,
                      GetSelection().back() > 0))
    action = {SidebarAction::Split, page};
  ImGui::Separator();
  if (ImGui::MenuItem("Insert Blank Page Before"))
    action = {SidebarAction::InsertBlank, page};
  if (ImGui::MenuItem("Insert Blank Page After"))
    action = {SidebarAction::InsertBlank, page + 1};
  if (ImGui::MenuItem("Insert Pages from File Before..."))
    action = {SidebarAction::InsertFile, page};
  if (ImGui::MenuItem("Insert Pages from File After..."))
    action = {SidebarAction::InsertFile, page + 1};
  ImGui::EndPopup();
}

const PageCacheStats *PageSidebar::GetCacheStats() const {
  return m_Cache ? &m_Cache->GetStats() : nullptr;
}

SidebarAction PageSidebar::Draw(float defaultWidth, uint32_t currentPage,
                                bool editing, bool slides) {
  SidebarAction action;
  m_Clicked = false;
  if (!m_Cache || !m_Layout || m_Layout->IsEmpty())
    return action;
  if (!editing)
    ClearSelection();

  const PageLayout &layout = *m_Layout;
  const float labelHeight = ImGui::GetTextLineHeight() + 6.0f;

  // The thumbnail width follows the panel's width as of last frame; the first
  // frame uses the starting width. Every page uses the same scale, so a
  // landscape page looks wider than a portrait one, as it should.
  float innerWidth = m_InnerWidth > 0.0f ? m_InnerWidth : defaultWidth;
  float thumbnailWidth = std::max(innerWidth - SidePadding * 2.0f, 32.0f);
  float scale = thumbnailWidth / layout.GetMaxWidth();

  ImGui::SetNextWindowContentSize(
      ImVec2(0.0f, layout.GetTotalHeight(scale, ThumbnailGap, labelHeight)));

  // Keep the main view's page in sight: when it changes and its thumbnail is
  // off screen, center it.
  if (currentPage != m_FollowedPage && currentPage < layout.GetCount()) {
    m_FollowedPage = currentPage;
    float top = layout.GetTop(currentPage, scale, ThumbnailGap, labelHeight);
    float height = layout.GetSize(currentPage).Height * scale + labelHeight;
    if (top < m_ScrollY || top + height > m_ScrollY + m_ViewHeight)
      ImGui::SetNextWindowScroll(ImVec2(
          -1.0f, std::max(0.0f, top - (m_ViewHeight - height) * 0.5f)));
  }

  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(40, 40, 44, 255));
  // No scrollbar: it scrolls with the wheel and follows the main view.
  ImGui::BeginChild("##sidebar", ImVec2(defaultWidth, 0.0f),
                    ImGuiChildFlags_ResizeX, ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleColor();

  m_Clicked = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
              (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
               ImGui::IsMouseClicked(ImGuiMouseButton_Right));
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  m_InnerWidth = window->InnerRect.GetWidth();
  m_ViewHeight = window->InnerRect.GetHeight();
  m_ScrollY = ImGui::GetScrollY();

  uint32_t first = layout.GetPageAt(m_ScrollY, scale, ThumbnailGap, labelHeight);
  uint32_t last = layout.GetPageAt(m_ScrollY + m_ViewHeight, scale,
                                   ThumbnailGap, labelHeight);

  float pixels = thumbnailWidth * ImGui::GetIO().DisplayFramebufferScale.x;
  pixels = std::ceil(pixels / RenderWidthStep) * RenderWidthStep;
  const float renderScale = pixels / layout.GetMaxWidth();

  ImDrawList *drawList = ImGui::GetWindowDrawList();
  const ImU32 accent = ImGui::GetColorU32(ImGuiCol_ButtonActive);
  const ImU32 selectedFill = IM_COL32(70, 130, 230, 70);
  ImGuiIO &io = ImGui::GetIO();

  m_Cache->BeginFrame();

  for (uint32_t page = first; page <= last; ++page) {
    const DocumentCore::PageSize &size = layout.GetSize(page);
    ImVec2 thumbSize(size.Width * scale, size.Height * scale);
    float x = (m_InnerWidth - thumbSize.x) * 0.5f;
    float y = layout.GetTop(page, scale, ThumbnailGap, labelHeight);

    ImGui::SetCursorPos(ImVec2(x, y));
    ImVec2 min = ImGui::GetCursorScreenPos();
    ImVec2 max(min.x + thumbSize.x, min.y + thumbSize.y);

    ImGui::PushID(static_cast<int>(page));
    if (ImGui::InvisibleButton("##thumb", thumbSize)) {
      if (editing && io.KeyCtrl) {
        m_Selected[page] = !m_Selected[page];
        m_Anchor = page;
      } else if (editing && io.KeyShift) {
        ClearSelection();
        for (uint32_t i = std::min(m_Anchor, page);
             i <= std::max(m_Anchor, page); ++i)
          m_Selected[i] = true;
      } else {
        if (editing)
          Select(page);
        action = {SidebarAction::GoTo, page};
      }
    }
    bool hovered = ImGui::IsItemHovered();

    if (editing) {
      DrawPageMenu(page, slides, action);

      // Dragging moves the selection, or this page if it isn't selected.
      if (ImGui::BeginDragDropSource()) {
        if (!m_Selected[page])
          Select(page);
        ImGui::SetDragDropPayload(PagesPayload, nullptr, 0);
        size_t count = GetSelection().size();
        ImGui::Text("Move %zu %s%s", count, slides ? "slide" : "page",
                    count == 1 ? "" : "s");
        ImGui::EndDragDropSource();
      }
      // Dropped on the top half goes before this page, the bottom half after.
      if (ImGui::BeginDragDropTarget()) {
        bool before = io.MousePos.y < (min.y + max.y) * 0.5f;
        float lineY = before ? min.y - ThumbnailGap * 0.5f
                             : max.y + labelHeight + ThumbnailGap * 0.5f - 4.0f;
        if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(
                PagesPayload, ImGuiDragDropFlags_AcceptBeforeDelivery |
                                  ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
          drawList->AddLine(ImVec2(min.x - 8.0f, lineY),
                            ImVec2(max.x + 8.0f, lineY), accent, 3.0f);
          if (payload->IsDelivery())
            action = {SidebarAction::Move, before ? page : page + 1};
        }
        ImGui::EndDragDropTarget();
      }
    }
    ImGui::PopID();

    drawList->AddRectFilled(ImVec2(min.x + 2.0f, min.y + 2.0f),
                            ImVec2(max.x + 2.0f, max.y + 2.0f),
                            IM_COL32(0, 0, 0, 90)); // Shadow

    Ferret::Ref<Ferret::Texture2D> texture = m_Cache->Request(page, renderScale);
    if (texture)
      drawList->AddImage(texture->GetImGuiTextureID(), min, max);
    else
      drawList->AddRectFilled(min, max, IM_COL32(255, 255, 255, 255));

    if (editing && m_Selected[page])
      drawList->AddRectFilled(ImVec2(min.x - 6.0f, min.y - 6.0f),
                              ImVec2(max.x + 6.0f, max.y + labelHeight),
                              selectedFill, 4.0f);

    if (page == currentPage)
      drawList->AddRect(ImVec2(min.x - 3.0f, min.y - 3.0f),
                        ImVec2(max.x + 3.0f, max.y + 3.0f), accent, 2.0f, 0,
                        3.0f);
    else if (hovered)
      drawList->AddRect(ImVec2(min.x - 2.0f, min.y - 2.0f),
                        ImVec2(max.x + 2.0f, max.y + 2.0f),
                        IM_COL32(255, 255, 255, 120), 2.0f, 0, 1.5f);

    char label[16];
    std::snprintf(label, sizeof(label), "%u", page + 1);
    ImVec2 labelSize = ImGui::CalcTextSize(label);
    drawList->AddText(
        ImVec2(min.x + (thumbSize.x - labelSize.x) * 0.5f, max.y + 4.0f),
        page == currentPage ? IM_COL32(255, 255, 255, 255)
                            : IM_COL32(180, 180, 180, 255),
        label);
  }

  // Render one past each end ahead of time, as the main view does.
  if (first > 0)
    m_Cache->Request(first - 1, renderScale);
  if (last + 1 < layout.GetCount())
    m_Cache->Request(last + 1, renderScale);

  m_Cache->EndFrame();

  if (editing && ImGui::IsWindowFocused() &&
      !ImGui::GetIO().WantTextInput &&
      ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !GetSelection().empty())
    action = {SidebarAction::Delete, 0};

  ImGui::EndChild();
  return action;
}

} // namespace Sepia
