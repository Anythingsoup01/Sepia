#include "Sepia/View/PageCache.h"

#include <algorithm>
#include <cstdint>

namespace Sepia {

// Uploading a big page to the GPU takes a moment. Spreading uploads over
// frames keeps a burst of finished renders from causing a hitch.
static constexpr size_t MaxUploadsPerFrame = 2;

PageCache::PageCache(RenderWorker &worker, uint32_t pageCount,
                     size_t budgetBytes)
    : m_Worker(worker), m_Client(worker.AddClient()), m_Entries(pageCount),
      m_RequestedFrame(pageCount, 0), m_Budget(budgetBytes) {}

void PageCache::BeginFrame() {
  ++m_Frame;

  m_Finished.clear();
  m_Worker.TakeResults(m_Client, MaxUploadsPerFrame, m_Finished);

  m_Stats.UploadsLastFrame = 0;
  for (RenderWorker::Result &result : m_Finished) {
    ++m_Stats.RendersDone;
    m_Stats.LastRenderMs = result.Milliseconds;
    // A moving average, so one slow page doesn't hide the trend.
    m_Stats.AverageRenderMs = m_Stats.RendersDone == 1
                                  ? result.Milliseconds
                                  : m_Stats.AverageRenderMs * 0.9f +
                                        result.Milliseconds * 0.1f;

    uint32_t page = result.Request.Page;
    if (!result.Ok || !result.Bitmap.IsValid())
      continue;
    // Night colours switched while it rendered: it's asked for again.
    if (result.Night != m_Worker.IsNight())
      continue;
    // Scrolled away while it rendered: not worth the upload or the memory.
    if (m_RequestedFrame[page] + 1 < m_Frame)
      continue;

    const DocumentCore::PageBitmap &bitmap = result.Bitmap;
    Entry &entry = m_Entries[page];
    if (entry.Texture)
      entry.Texture->SetData(bitmap.Pixels.data(), bitmap.Width, bitmap.Height);
    else
      entry.Texture = Ferret::Texture2D::Create(bitmap.Pixels.data(),
                                                bitmap.Width, bitmap.Height);
    if (!entry.Texture)
      continue; // Larger than the GPU allows

    m_Bytes -= entry.Bytes;
    entry.Bytes = bitmap.Pixels.size();
    m_Bytes += entry.Bytes;
    entry.Scale = result.Request.Scale;
    entry.Stale = false;
    entry.LastUsedFrame = m_Frame;
    ++m_Stats.UploadsLastFrame;
  }
  // Their buffers for pages rendered next, the rest freed now.
  for (RenderWorker::Result &result : m_Finished)
    m_Worker.Recycle(std::move(result.Bitmap));
  m_Finished.clear();
}

Ferret::Ref<Ferret::Texture2D> PageCache::Request(uint32_t page, float scale) {
  if (page >= m_Entries.size())
    return nullptr;

  m_RequestedFrame[page] = m_Frame;
  Entry &entry = m_Entries[page];
  if (entry.Texture)
    entry.LastUsedFrame = m_Frame;

  RenderWorker::Job job{page, scale};
  if (!entry.Texture || entry.Stale ||
      !RenderWorker::SameJob({page, entry.Scale}, job))
    m_Wanted.push_back(job);
  return entry.Texture;
}

void PageCache::Invalidate(uint32_t pageCount) {
  for (uint32_t i = pageCount; i < m_Entries.size(); ++i)
    m_Bytes -= m_Entries[i].Bytes;
  m_Entries.resize(pageCount);
  m_RequestedFrame.resize(pageCount, 0);
  Invalidate();
}

void PageCache::Invalidate() {
  for (Entry &entry : m_Entries)
    entry.Stale = true;
  // Finished, but rendered before the change.
  std::vector<RenderWorker::Result> old;
  m_Worker.TakeResults(m_Client, SIZE_MAX, old);
}

void PageCache::RenderNow(uint32_t page) {
  if (page >= m_Entries.size())
    return;
  Entry &entry = m_Entries[page];
  if (!entry.Texture || !entry.Stale || entry.Scale <= 0.0f)
    return;
  DocumentCore::PageBitmap bitmap;
  if (!m_Worker.RenderWhilePaused(page, entry.Scale, bitmap) || !bitmap.IsValid())
    return;
  entry.Texture->SetData(bitmap.Pixels.data(), bitmap.Width, bitmap.Height);
  m_Bytes -= entry.Bytes;
  entry.Bytes = bitmap.Pixels.size();
  m_Bytes += entry.Bytes;
  entry.Stale = false;
  m_Worker.Recycle(std::move(bitmap));
}

void PageCache::EndFrame() {
  // The queue is rebuilt every frame from what is on screen now, so pages
  // scrolled past are never rendered and the order follows the view.
  m_Stats.Queued = m_Worker.SetQueue(m_Client, m_Wanted);
  m_Stats.Rendering = m_Worker.IsRendering(m_Client);
  m_Wanted.clear();

  Evict();

  m_Stats.TextureBytes = m_Bytes;
  m_Stats.BudgetBytes = m_Budget;
  m_Stats.Textures = static_cast<uint32_t>(
      std::count_if(m_Entries.begin(), m_Entries.end(),
                    [](const Entry &e) { return e.Texture != nullptr; }));
}

void PageCache::Evict() {
  if (m_Bytes <= m_Budget)
    return;

  // Oldest first. Pages shown this frame are never dropped, so the budget
  // can be exceeded when the view itself needs more.
  std::vector<uint32_t> candidates;
  for (uint32_t i = 0; i < m_Entries.size(); ++i)
    if (m_Entries[i].Texture && m_Entries[i].LastUsedFrame < m_Frame)
      candidates.push_back(i);

  std::sort(candidates.begin(), candidates.end(), [&](uint32_t a, uint32_t b) {
    return m_Entries[a].LastUsedFrame < m_Entries[b].LastUsedFrame;
  });

  for (uint32_t index : candidates) {
    if (m_Bytes <= m_Budget)
      break;
    Entry &entry = m_Entries[index];
    m_Bytes -= entry.Bytes;
    entry = {};
  }
}

} // namespace Sepia
