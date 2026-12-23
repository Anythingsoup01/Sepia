#pragma once

#include "Sepia/View/RenderWorker.h"

#include "Ferret/Core/Core.h"
#include "Ferret/Renderer/Texture.h"

#include <vector>

namespace Sepia {

struct PageCacheStats {
  uint32_t Textures = 0;   // Pages on the GPU
  size_t TextureBytes = 0; // Their combined size
  size_t BudgetBytes = 0;
  uint32_t Queued = 0;    // Renders waiting for the worker
  bool Rendering = false; // The worker is rendering one of ours right now
  uint64_t RendersDone = 0;
  float LastRenderMs = 0.0f;
  float AverageRenderMs = 0.0f; // Over recent renders
  uint32_t UploadsLastFrame = 0;
};

// Turns pages into GPU textures for one view, rendering them on a shared
// RenderWorker and keeping as many as fit in a memory budget. The least
// recently shown are dropped first.
//
// Each frame, on the main thread:
//   BeginFrame();
//   Request(page, scale) for every page to show, most important first
//   EndFrame();
class PageCache {
public:
  // Registers with the worker; caches made first get rendered first.
  PageCache(RenderWorker &worker, uint32_t pageCount, size_t budgetBytes);
  PageCache(const PageCache &) = delete;
  PageCache &operator=(const PageCache &) = delete;

  // Uploads pages the worker has finished. Call before any Request.
  void BeginFrame();

  // Returns the page's texture if there is one, even at another scale, so a
  // zoom shows the old pixels stretched until the new ones are ready. If it
  // is missing or at the wrong scale, a render is queued.
  Ferret::Ref<Ferret::Texture2D> Request(uint32_t page, float scale);

  // Hands this frame's requests to the worker and frees memory over budget.
  void EndFrame();

  // The document's pages changed under the same layout: every page renders
  // again, showing the old pixels until then, so nothing flashes. Call while
  // the worker is paused, so no render from before the change arrives after.
  void Invalidate();
  // The same, when the number of pages changed too (text that flows was
  // edited): pages that are still there show their old pixels until they
  // render again.
  void Invalidate(uint32_t pageCount);

  // A page shown from before an Invalidate rendered again at once, at the
  // scale it's shown at, rather than in turn on the worker: text just typed
  // shows in the same frame as the caret, however long the next frame takes
  // to come (a GPU waking from idle). Call while the worker is paused.
  void RenderNow(uint32_t page);

  void SetBudget(size_t bytes) { m_Budget = bytes; }
  const PageCacheStats &GetStats() const { return m_Stats; }

private:
  struct Entry {
    Ferret::Ref<Ferret::Texture2D> Texture;
    float Scale = 0.0f;
    size_t Bytes = 0;
    uint64_t LastUsedFrame = 0;
    bool Stale = false; // From before an Invalidate
  };

  void Evict();

private:
  RenderWorker &m_Worker;
  uint32_t m_Client;

  std::vector<Entry> m_Entries;           // One per page
  std::vector<uint64_t> m_RequestedFrame; // Last frame each page was asked for
  std::vector<RenderWorker::Job> m_Wanted; // This frame's requests, in order
  std::vector<RenderWorker::Result> m_Finished; // Reused between frames
  uint64_t m_Frame = 0;
  size_t m_Budget = 0;
  size_t m_Bytes = 0;
  PageCacheStats m_Stats;
};

} // namespace Sepia
