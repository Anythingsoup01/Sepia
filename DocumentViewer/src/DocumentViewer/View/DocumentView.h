#pragma once

#include "DocumentViewer/View/PageCache.h"
#include "DocumentViewer/View/PageLayout.h"
#include "DocumentViewer/View/PageSidebar.h"
#include "DocumentViewer/View/RenderWorker.h"

#include <imgui.h>

#include <memory>
#include <optional>

namespace DocumentViewer {

// The document area: the page sidebar on the left, and every page in a
// vertical strip on the right, drawn only where it is on screen, with zoom
// and page navigation.
class DocumentView {
public:
  // Pass nullptr to clear. The view copies the page sizes up front; after
  // that only the render worker's thread uses the document.
  void SetDocument(DocumentCore::IDocument *document, size_t cacheBudgetBytes,
                   size_t thumbnailBudgetBytes);
  bool HasDocument() const { return m_Cache != nullptr; }

  // Draws the toolbar, sidebar and pages into the current ImGui window.
  void Draw();

  float GetZoom() const { return m_Zoom; }
  void SetZoom(float zoom); // Keeps the middle of the view in place
  void ZoomIn();
  void ZoomOut();
  void FitWidth();

  uint32_t GetPageCount() const { return m_Layout.GetCount(); }
  uint32_t GetCurrentPage() const { return m_CurrentPage; } // 0 based
  void GoToPage(uint32_t page);
  void ScrollByPage(int direction); // +1 down a screen, -1 up a screen

  bool &ShowSidebar() { return m_ShowSidebar; }

  const PageCacheStats *GetCacheStats() const;
  const PageCacheStats *GetThumbnailStats() const;
  void SetCacheBudget(size_t bytes);

  static constexpr float MinZoom = 0.1f;
  static constexpr float MaxZoom = 5.0f;

private:
  void DrawToolbar();
  void DrawPages();

  float GetScale() const; // View units per point at the current zoom
  float GetPageTop(uint32_t page) const;

  // Zooms so the document point under anchor (view coordinates) stays put.
  void ZoomAround(float zoom, ImVec2 anchor);

private:
  PageLayout m_Layout;
  // Destroyed in reverse: the sidebar and cache, which use the worker, go
  // first.
  std::unique_ptr<RenderWorker> m_Worker;
  std::unique_ptr<PageCache> m_Cache;
  PageSidebar m_Sidebar;
  bool m_ShowSidebar = true;

  float m_Zoom = 1.0f;
  uint32_t m_CurrentPage = 0;
  std::optional<ImVec2> m_PendingScroll; // Applied before the next frame

  // The page area as of the last frame
  ImVec2 m_ViewPos{0.0f, 0.0f};
  ImVec2 m_ViewSize{0.0f, 0.0f};
  ImVec2 m_Scroll{0.0f, 0.0f};
};

} // namespace DocumentViewer
