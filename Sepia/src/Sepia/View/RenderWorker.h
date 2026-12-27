#pragma once

#include "DocumentCore/Document.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace Sepia {

// The one thread that renders pages from a document, shared by every view of
// it (the main view, the thumbnails). Being the only thread that touches the
// document is how the IDocument rule of one thread at a time is kept, so
// nothing else may call the document while a RenderWorker for it exists,
// except while holding the lock Pause returns.
//
// Each view is a client with its own queue. Clients added first go first: the
// worker only picks from a client's queue when every earlier one is empty.
//
// Page text, for selecting and highlighting, has a queue of its own that goes
// before every render: it is asked for by the user and is quick to read.
//
// Pause lets another thread use the document for a moment (to save it),
// without stopping the worker.
class RenderWorker {
public:
  struct Job {
    uint32_t Page = 0;
    float Scale = 0.0f;
    // Or a tile of a spreadsheet: Page is the sheet, and X and Y how many
    // tiles across and down it is.
    bool Tile = false;
    int64_t X = 0, Y = 0;
  };
  static constexpr uint32_t TileSize = 512; // Pixels each way
  struct Result {
    Job Request;
    DocumentCore::PageBitmap Bitmap;
    float Milliseconds = 0.0f;
    bool Ok = false;
    bool Night = false; // Rendered with night colours
  };
  struct TextResult {
    uint32_t Page = 0;
    std::vector<DocumentCore::TextWord> Words;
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

  // A bitmap done with (uploaded), for a page rendered later to reuse: a
  // fresh page-sized buffer costs more than drawing into one used before.
  void Recycle(DocumentCore::PageBitmap &&bitmap);

  // Moves up to max finished renders of the client into out.
  void TakeResults(uint32_t client, size_t max, std::vector<Result> &out);

  bool IsRendering(uint32_t client);

  // Waits for the document call in progress, then keeps the worker off the
  // document until the returned lock is released. While it is held, the
  // caller may use the document.
  std::unique_lock<std::mutex> Pause() {
    return std::unique_lock<std::mutex>(m_DocumentMutex);
  }

  // Renders a page here and now, as the worker would (night colours
  // included). Only while paused (Pause held), so the document is free.
  bool RenderWhilePaused(uint32_t page, float scale, DocumentCore::PageBitmap &out);

  // Queues a page's text. The caller asks once per page.
  void RequestText(uint32_t page);
  // Moves every finished text request into out.
  void TakeText(std::vector<TextResult> &out);

  // Something else to do with the document, a little at a time between
  // renders: called again and again, holding the document, until it returns
  // false. It takes the place of the last one. Empty for nothing.
  void SetTask(std::function<bool()> task);

  static bool SameJob(const Job &a, const Job &b);

  // Night colours: pages come out dark, with light text, for reading in the
  // dark. Pages rendered before a change come back marked as such.
  void SetNight(bool night) { m_Night = night; }
  bool IsNight() const { return m_Night; }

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
  std::mutex m_DocumentMutex; // Held by whoever is using m_Document
  std::condition_variable m_WorkAvailable;
  std::vector<Client> m_Clients; // Guarded by m_Mutex
  std::deque<uint32_t> m_TextQueue;   // Guarded by m_Mutex
  std::vector<DocumentCore::PageBitmap> m_Spare; // Guarded by m_Mutex
  std::vector<TextResult> m_TextDone; // Guarded by m_Mutex
  std::function<bool()> m_Task;       // Guarded by m_Mutex
  uint64_t m_TaskCount = 0;           // Guarded by m_Mutex: tells one from the next
  bool m_Stop = false;
  std::atomic<bool> m_Night = false;

  std::thread m_Thread; // Last, so it starts after everything above exists
};

} // namespace Sepia
