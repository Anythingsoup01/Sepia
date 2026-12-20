#pragma once

#include "DocumentCore/Document.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace DocumentViewer {

// The one thread that renders pages from a document, shared by every view of
// it (the main view, the thumbnails). Being the only thread that touches the
// document is how the IDocument rule of one thread at a time is kept, so
// nothing else may call the document while a RenderWorker for it exists.
//
// Each view is a client with its own queue. Clients added first go first: the
// worker only picks from a client's queue when every earlier one is empty.
class RenderWorker {
public:
  struct Job {
    uint32_t Page = 0;
    float Scale = 0.0f;
  };
  struct Result {
    Job Request;
    DocumentCore::PageBitmap Bitmap;
    float Milliseconds = 0.0f;
    bool Ok = false;
  };

  explicit RenderWorker(DocumentCore::IDocument &document);
  ~RenderWorker();
  RenderWorker(const RenderWorker &) = delete;
  RenderWorker &operator=(const RenderWorker &) = delete;

  // Returns the new client's id. Earlier clients have priority.
  uint32_t AddClient();

  // Replaces the client's queue, in order. Jobs already rendering or finished
  // and not yet taken are left out. Returns how many were queued.
  uint32_t SetQueue(uint32_t client, const std::vector<Job> &jobs);

  // Moves up to max finished renders of the client into out.
  void TakeResults(uint32_t client, size_t max, std::vector<Result> &out);

  bool IsRendering(uint32_t client);

  static bool SameJob(const Job &a, const Job &b);

private:
  struct Client {
    std::deque<Job> Queue;
    std::optional<Job> InFlight;
    std::deque<Result> Done;
  };

  void WorkerLoop();

private:
  DocumentCore::IDocument &m_Document;

  std::mutex m_Mutex;
  std::condition_variable m_WorkAvailable;
  std::vector<Client> m_Clients; // Guarded by m_Mutex
  bool m_Stop = false;

  std::thread m_Thread; // Last, so it starts after everything above exists
};

} // namespace DocumentViewer
