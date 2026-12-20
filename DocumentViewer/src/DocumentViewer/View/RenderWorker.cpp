#include "DocumentViewer/View/RenderWorker.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace DocumentViewer {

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
  return a.Page == b.Page && std::abs(a.Scale - b.Scale) < 1e-4f;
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
}

bool RenderWorker::IsRendering(uint32_t client) {
  std::lock_guard lock(m_Mutex);
  return m_Clients[client].InFlight.has_value();
}

void RenderWorker::WorkerLoop() {
  auto hasWork = [this] {
    return std::any_of(m_Clients.begin(), m_Clients.end(),
                       [](const Client &c) { return !c.Queue.empty(); });
  };

  for (;;) {
    Job job;
    uint32_t client = 0;
    {
      std::unique_lock lock(m_Mutex);
      m_WorkAvailable.wait(lock, [&] { return m_Stop || hasWork(); });
      if (m_Stop)
        return;
      // The first client with work, so the main view beats the thumbnails.
      while (m_Clients[client].Queue.empty())
        ++client;
      Client &c = m_Clients[client];
      job = c.Queue.front();
      c.Queue.pop_front();
      c.InFlight = job;
    }

    Result result;
    result.Request = job;
    auto start = std::chrono::steady_clock::now();
    result.Ok = m_Document.RenderPage(job.Page, job.Scale, result.Bitmap);
    auto end = std::chrono::steady_clock::now();
    result.Milliseconds =
        std::chrono::duration<float, std::milli>(end - start).count();

    std::lock_guard lock(m_Mutex);
    Client &c = m_Clients[client];
    c.Done.push_back(std::move(result));
    c.InFlight.reset();
  }
}

} // namespace DocumentViewer
