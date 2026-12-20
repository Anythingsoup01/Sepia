#include "DocumentViewer/View/DocumentView.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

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

void DocumentView::SetDocument(DocumentCore::IDocument *document,
                               size_t cacheBudgetBytes,
                               size_t thumbnailBudgetBytes) {
  // Everything that renders goes before the worker, and the worker (which
  // may be rendering from the old document) before the layout.
  m_Sidebar.SetDocument(nullptr, nullptr, 0);
  m_Cache.reset();
  m_Worker.reset();
  m_Layout.Clear();
  m_CurrentPage = 0;
  m_PendingScroll = ImVec2(0.0f, 0.0f);

  if (!document)
    return;

  std::vector<DocumentCore::PageSize> sizes;
  sizes.reserve(document->GetPageCount());
  for (uint32_t i = 0; i < document->GetPageCount(); ++i)
    sizes.push_back(document->GetPageSize(i));
  m_Layout.Build(std::move(sizes));

  m_Worker = std::make_unique<RenderWorker>(*document);
  // The main view's cache is made first, so its pages render first.
  m_Cache = std::make_unique<PageCache>(*m_Worker, m_Layout.GetCount(),
                                        cacheBudgetBytes);
  m_Sidebar.SetDocument(&m_Layout, m_Worker.get(), thumbnailBudgetBytes);
}

const PageCacheStats *DocumentView::GetCacheStats() const {
  return m_Cache ? &m_Cache->GetStats() : nullptr;
}

const PageCacheStats *DocumentView::GetThumbnailStats() const {
  return m_Sidebar.GetCacheStats();
}

void DocumentView::SetCacheBudget(size_t bytes) {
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

  DrawToolbar();

  if (m_ShowSidebar) {
    if (auto clicked = m_Sidebar.Draw(SidebarWidth, m_CurrentPage))
      GoToPage(*clicked);
    ImGui::SameLine(0.0f, 0.0f);
  }
  DrawPages();
}

void DocumentView::DrawToolbar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 4.0f));

  // A toggle: drawn pressed while the sidebar is shown.
  bool shown = m_ShowSidebar;
  if (shown)
    ImGui::PushStyleColor(ImGuiCol_Button,
                          ImGui::GetColorU32(ImGuiCol_ButtonActive));
  if (ImGui::Button("Pages"))
    m_ShowSidebar = !m_ShowSidebar;
  if (shown)
    ImGui::PopStyleColor();
  ImGui::SetItemTooltip("Show or hide the page sidebar (F4)");
  ImGui::SameLine(0.0f, 24.0f);

  if (ImGui::Button("-"))
    ZoomOut();
  ImGui::SameLine();
  ImGui::SetNextItemWidth(70.0f);
  float percent = m_Zoom * 100.0f;
  if (ImGui::DragFloat("##zoom", &percent, 1.0f, MinZoom * 100.0f,
                       MaxZoom * 100.0f, "%.0f%%",
                       ImGuiSliderFlags_AlwaysClamp))
    SetZoom(percent / 100.0f);
  ImGui::SameLine();
  if (ImGui::Button("+"))
    ZoomIn();
  ImGui::SameLine();
  if (ImGui::Button("100%"))
    SetZoom(1.0f);
  ImGui::SameLine();
  if (ImGui::Button("Fit width"))
    FitWidth();

  ImGui::SameLine(0.0f, 24.0f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Page");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(60.0f);
  int pageNumber = static_cast<int>(m_CurrentPage) + 1;
  if (ImGui::InputInt("##page", &pageNumber, 0, 0,
                      ImGuiInputTextFlags_EnterReturnsTrue))
    GoToPage(static_cast<uint32_t>(
        std::clamp(pageNumber, 1, static_cast<int>(GetPageCount())) - 1));
  ImGui::SameLine();
  ImGui::Text("of %u", GetPageCount());

  ImGui::PopStyleVar();
}

void DocumentView::DrawPages() {
  ImGuiIO &io = ImGui::GetIO();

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

  for (uint32_t page : order) {
    const DocumentCore::PageSize &size = m_Layout.GetSize(page);
    ImVec2 pageSize(size.Width * scale, size.Height * scale);
    float x = std::max(PageGap, (stripWidth - pageSize.x) * 0.5f);

    ImGui::SetCursorPos(ImVec2(x, GetPageTop(page)));
    ImVec2 min = ImGui::GetCursorScreenPos();
    ImVec2 max(min.x + pageSize.x, min.y + pageSize.y);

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

  ImGui::EndChild();
}

} // namespace DocumentViewer
