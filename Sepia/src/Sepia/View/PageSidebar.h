#pragma once

#include "Sepia/View/PageCache.h"
#include "Sepia/View/PageLayout.h"

#include <memory>
#include <vector>

namespace Sepia {

// What the user did in the sidebar this frame.
struct SidebarAction {
  enum Kind {
    None,
    GoTo,        // Page: the page clicked
    Delete,      // The selected pages
    RotateLeft,  // The selected pages
    RotateRight, // The selected pages
    InsertBlank, // Page: insert before this index
    InsertFile,  // Page: insert before this index
    InsertSlide, // Page: insert before this index
    Duplicate,   // The selected pages
    Move,        // The selected pages, to before index Page
    Extract,     // The selected pages, to a new file
    Split,       // The document, before each selected page
  } Type = None;
  uint32_t Page = 0;
};

// The page preview panel: a thumbnail of every page, the current one
// highlighted. Clicking a thumbnail asks the main view to go to it. In edit
// mode, pages can also be selected (Ctrl and Shift click), changed from a
// right click menu, dragged to move them, and deleted with Delete.
class PageSidebar {
public:
  // Pass nullptrs to clear. The layout and worker must outlive the sidebar's
  // use of them; DocumentView owns all three.
  // See PageCache::Invalidate.
  void InvalidatePages() {
    if (m_Cache)
      m_Cache->Invalidate();
  }
  // After the number of pages changed, with the layout already rebuilt.
  void InvalidatePages(uint32_t pageCount) {
    if (m_Cache)
      m_Cache->Invalidate(pageCount);
    m_Selected.assign(pageCount, false);
  }
  void SetDocument(const PageLayout *layout, RenderWorker *worker,
                   size_t cacheBudgetBytes);

  // Draws the panel as a child window of the given starting width, which the
  // user can drag to resize.
  // slides says the pages are a presentation's: called slides, made from
  // layouts and copied, but not rotated.
  SidebarAction Draw(float defaultWidth, uint32_t currentPage, bool editing,
                     bool slides = false);
  // Whether it was clicked in this frame.
  bool WasClicked() const { return m_Clicked; }

  // The selected pages, in order; empty outside edit mode.
  std::vector<uint32_t> GetSelection() const;
  void ClearSelection();
  void SetSelection(const std::vector<uint32_t> &pages);

  const PageCacheStats *GetCacheStats() const;

private:
  void Select(uint32_t page); // Click: only this page
  void DrawPageMenu(uint32_t page, bool slides, SidebarAction &action);

private:
  const PageLayout *m_Layout = nullptr;
  std::vector<bool> m_Selected; // One per page
  uint32_t m_Anchor = 0;        // Where a Shift click range starts
  std::unique_ptr<PageCache> m_Cache;

  // Scrolls to follow the main view's current page when it changes.
  uint32_t m_FollowedPage = UINT32_MAX;
  // The panel as of last frame
  float m_InnerWidth = 0.0f;
  float m_ScrollY = 0.0f;
  float m_ViewHeight = 0.0f;
  bool m_Clicked = false;
};

} // namespace Sepia
