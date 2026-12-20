#pragma once

#include "DocumentViewer/View/PageCache.h"
#include "DocumentViewer/View/PageLayout.h"

#include <memory>
#include <optional>

namespace DocumentViewer {

// The page preview panel: a thumbnail of every page, the current one
// highlighted. Clicking a thumbnail asks the main view to go to it.
class PageSidebar {
public:
  // Pass nullptrs to clear. The layout and worker must outlive the sidebar's
  // use of them; DocumentView owns all three.
  void SetDocument(const PageLayout *layout, RenderWorker *worker,
                   size_t cacheBudgetBytes);

  // Draws the panel as a child window of the given starting width, which the
  // user can drag to resize. Returns the page clicked this frame, if any.
  std::optional<uint32_t> Draw(float defaultWidth, uint32_t currentPage);

  const PageCacheStats *GetCacheStats() const;

private:
  const PageLayout *m_Layout = nullptr;
  std::unique_ptr<PageCache> m_Cache;

  // Scrolls to follow the main view's current page when it changes.
  uint32_t m_FollowedPage = UINT32_MAX;
  // The panel as of last frame
  float m_InnerWidth = 0.0f;
  float m_ScrollY = 0.0f;
  float m_ViewHeight = 0.0f;
};

} // namespace DocumentViewer
