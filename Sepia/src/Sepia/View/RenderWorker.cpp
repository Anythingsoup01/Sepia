#include "Sepia/View/RenderWorker.h"
#include "Sepia/Core/Frames.h"

#include "DocumentCore/Grid.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Sepia {

// Night colours: each pixel's brightness turned around, its colour kept, so
// white paper goes dark grey, black text light grey, and a red heading stays
// red. Softer than black and white, which glare in the dark.
static void ToNight(DocumentCore::PageBitmap &bitmap) {
  constexpr int Darkest = 28, Lightest = 215;
  uint8_t *p = bitmap.Pixels.data();
  const size_t count = size_t(bitmap.Width) * bitmap.Height;
  for (size_t i = 0; i < count; ++i, p += 4) {
    const int r = p[0], g = p[1], b = p[2];
    const int luma = (r * 77 + g * 150 + b * 29) >> 8;
    const int target = Darkest + (255 - luma) * (Lightest - Darkest) / 255;
    // Moved by the same amount, so the colour stays; scaled down a little
    // so strong colours don't glare either.
    const int shift = target - luma;
    auto channel = [&](int c) {
      int v = target + (c + shift - target) * 3 / 4;
      return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
    };
    p[0] = channel(r);
    p[1] = channel(g);
    p[2] = channel(b);
  }
}

RenderWorker::RenderWorker(DocumentCore::IDocument &document)
    : m_Document(document), m_Thread(&RenderWorker::WorkerLoop, this) {}

RenderWorker::~RenderWorker() {
  {
    std::lock_guard lock(m_Mutex);
    m_Stop = true;
  }
  m_WorkAvailable.notify_one();
  // Waits for a render in progress to finish; pages render in well under a
  // second, so closing a document never hangs for long.
  m_Thread.join();
}

bool RenderWorker::SameJob(const Job &a, const Job &b) {
  return a.Page == b.Page && std::abs(a.Scale - b.Scale) < 1e-4f && a.Tile == b.Tile && a.X == b.X &&
         a.Y == b.Y;
}

uint32_t RenderWorker::AddClient() {
  std::lock_guard lock(m_Mutex);
  m_Clients.emplace_back();
  return static_cast<uint32_t>(m_Clients.size() - 1);
}

uint32_t RenderWorker::SetQueue(uint32_t client, const std::vector<Job> &jobs) {
  uint32_t queued = 0;
  {
    std::lock_guard lock(m_Mutex);
    Client &c = m_Clients[client];
    c.Queue.clear();
    for (const Job &job : jobs) {
      if (c.InFlight && SameJob(*c.InFlight, job))
        continue;
      bool alreadyDone =
          std::any_of(c.Done.begin(), c.Done.end(),
                      [&](const Result &r) { return SameJob(r.Request, job); });
      if (!alreadyDone)
        c.Queue.push_back(job);
    }
    queued = static_cast<uint32_t>(c.Queue.size());
  }
  if (queued > 0)
    m_WorkAvailable.notify_one();
  return queued;
}

void RenderWorker::TakeResults(uint32_t client, size_t max,
                               std::vector<Result> &out) {
  std::lock_guard lock(m_Mutex);
  std::deque<Result> &done = m_Clients[client].Done;
  while (!done.empty() && max-- > 0) {
    out.push_back(std::move(done.front()));
    done.pop_front();
  }
  // The rest on the frames after.
  if (!done.empty())
    Frames::Request();
}

bool RenderWorker::IsRendering(uint32_t client) {
  std::lock_guard lock(m_Mutex);
  return m_Clients[client].InFlight.has_value();
}

void RenderWorker::RequestText(uint32_t page) {
  {
    std::lock_guard lock(m_Mutex);
    m_TextQueue.push_back(page);
  }
  m_WorkAvailable.notify_one();
}

// Spare bitmaps kept for the next pages, and how long they're kept with
// nothing to render (then given back, so an idle window holds none).
static constexpr size_t MaxSpare = 2;
static constexpr auto SpareFor = std::chrono::seconds(2);

void RenderWorker::Recycle(DocumentCore::PageBitmap &&bitmap) {
  if (bitmap.Pixels.capacity() == 0)
    return;
  {
    std::lock_guard lock(m_Mutex);
    if (m_Spare.size() >= MaxSpare)
      return; // Freed here, as it goes
    bitmap.Reset();
    m_Spare.push_back(std::move(bitmap));
  }
  // An idle worker starts the clock on it.
  m_WorkAvailable.notify_one();
}

void RenderWorker::SetTask(std::function<bool()> task) {
  {
    std::lock_guard lock(m_Mutex);
    m_Task = std::move(task);
    ++m_TaskCount;
  }
  m_WorkAvailable.notify_one();
}

void RenderWorker::TakeText(std::vector<TextResult> &out) {
  std::lock_guard lock(m_Mutex);
  for (TextResult &result : m_TextDone)
    out.push_back(std::move(result));
  m_TextDone.clear();
}

void RenderWorker::WorkerLoop() {
  auto hasWork = [this] {
    return !m_TextQueue.empty() || m_Task ||
           std::any_of(m_Clients.begin(), m_Clients.end(),
                       [](const Client &c) { return !c.Queue.empty(); });
  };

  bool taskTurn = true; // Turn about with renders
  for (;;) {
    std::optional<uint32_t> textPage;
    std::function<bool()> task;
    uint64_t taskCount = 0;
    Job job;
    DocumentCore::PageBitmap spare;
    uint32_t client = 0;
    {
      std::unique_lock lock(m_Mutex);
      while (!m_Stop && !hasWork()) {
        if (m_Spare.empty()) {
          m_WorkAvailable.wait(
              lock, [&] { return m_Stop || hasWork() || !m_Spare.empty(); });
          continue;
        }
        if (m_WorkAvailable.wait_for(lock, SpareFor, [&] { return m_Stop || hasWork(); }))
          break;
        // Nothing to render for a while: the spares go.
        std::vector<DocumentCore::PageBitmap> spare;
        spare.swap(m_Spare);
        lock.unlock();
        spare.clear();
        lock.lock();
      }

      if (m_Stop)
        return;

      if (!m_TextQueue.empty()) {
        // Text first: the user is waiting on it to select.
        textPage = m_TextQueue.front();
        m_TextQueue.pop_front();
      } else if (m_Task && (taskTurn || std::all_of(m_Clients.begin(), m_Clients.end(),
                                                    [](const Client &c) { return c.Queue.empty(); }))) {
        task = m_Task;
        taskCount = m_TaskCount;
        taskTurn = false;
      } else {
        taskTurn = true;
        // The first client with work, so the main view beats the thumbnails.
        while (m_Clients[client].Queue.empty())
          ++client;
        Client &c = m_Clients[client];
        job = c.Queue.front();
        c.Queue.pop_front();
        c.InFlight = job;
        if (!m_Spare.empty()) {
          spare = std::move(m_Spare.back());
          m_Spare.pop_back();
        }
      }
    }

    if (textPage) {
      TextResult result;
      result.Page = *textPage;
      // Handed over before the document is let go, so words read before
      // an edit are never taken after it.
      std::lock_guard document(m_DocumentMutex);
      result.Ok = m_Document.GetPageText(*textPage, result.Words);
      {
        std::lock_guard lock(m_Mutex);
        m_TextDone.push_back(std::move(result));
      }
      Frames::Request();
      continue;
    }

    if (task) {
      {
        std::unique_lock document(m_DocumentMutex);
        if (task()) {
          // A moment for whoever's waiting in Pause: taken again at once,
          // the lock would hardly ever be theirs.
          document.unlock();
          std::this_thread::sleep_for(std::chrono::microseconds(100));
          continue;
        }
      }
      {
        std::lock_guard lock(m_Mutex);
        if (taskCount == m_TaskCount)
          m_Task = nullptr;
      }
      Frames::Request();
      continue;
    }

    Result result;
    result.Request = job;
    result.Bitmap = std::move(spare); // Drawn into, if there was one
    auto start = std::chrono::steady_clock::now();
    result.Night = m_Night;
    {
      std::lock_guard document(m_DocumentMutex);
      DocumentCore::IGrid *grid = job.Tile ? m_Document.AsGrid() : nullptr;
      result.Ok = grid ? grid->RenderArea(job.Page, job.X * TileSize, job.Y * TileSize, TileSize, TileSize,
                                          job.Scale, result.Bitmap)
                       : m_Document.RenderPage(job.Page, job.Scale, result.Bitmap);
    }
    if (result.Ok && result.Night)
      ToNight(result.Bitmap);
    auto end = std::chrono::steady_clock::now();
    result.Milliseconds =
        std::chrono::duration<float, std::milli>(end - start).count();

    {
      std::lock_guard lock(m_Mutex);
      Client &c = m_Clients[client];
      c.Done.push_back(std::move(result));
      c.InFlight.reset();
    }
    // Shown on the next frame.
    Frames::Request();
  }
}

bool RenderWorker::RenderWhilePaused(uint32_t page, float scale,
                                     DocumentCore::PageBitmap &out) {
  if (!m_Document.RenderPage(page, scale, out))
    return false;
  if (m_Night)
    ToNight(out);
  return true;
}

} // namespace Sepia
