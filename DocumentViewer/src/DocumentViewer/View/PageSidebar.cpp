#include "DocumentViewer/View/PageSidebar.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace DocumentViewer {

// Space around each thumbnail, in view units.
static constexpr float ThumbnailGap = 12.0f;
static constexpr float SidePadding = 12.0f;
// Thumbnails render at a width rounded up to this many pixels, so dragging
// the sidebar wider doesn't re-render every thumbnail on every frame.
static constexpr float RenderWidthStep = 32.0f;

void PageSidebar::SetDocument(const PageLayout *layout, RenderWorker *worker,
                              size_t cacheBudgetBytes) {
  m_Cache.reset();
  m_Layout = layout;
  m_FollowedPage = UINT32_MAX;
  if (layout && worker)
    m_Cache = std::make_unique<PageCache>(*worker, layout->GetCount(),
                                          cacheBudgetBytes);
}

const PageCacheStats *PageSidebar::GetCacheStats() const {
  return m_Cache ? &m_Cache->GetStats() : nullptr;
}

std::optional<uint32_t> PageSidebar::Draw(float defaultWidth,
                                          uint32_t currentPage) {
  if (!m_Cache || !m_Layout || m_Layout->IsEmpty())
    return std::nullopt;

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
  std::optional<uint32_t> clicked;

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
    if (ImGui::InvisibleButton("##thumb", thumbSize))
      clicked = page;
    bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();

    drawList->AddRectFilled(ImVec2(min.x + 2.0f, min.y + 2.0f),
                            ImVec2(max.x + 2.0f, max.y + 2.0f),
                            IM_COL32(0, 0, 0, 90)); // Shadow

    Ferret::Ref<Ferret::Texture2D> texture = m_Cache->Request(page, renderScale);
    if (texture)
      drawList->AddImage(texture->GetImGuiTextureID(), min, max);
    else
      drawList->AddRectFilled(min, max, IM_COL32(255, 255, 255, 255));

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

  ImGui::EndChild();
  return clicked;
}

} // namespace DocumentViewer
