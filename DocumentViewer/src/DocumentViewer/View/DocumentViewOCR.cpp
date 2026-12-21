#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/UI/OCR.h"
#include "DocumentViewer/View/PageRanges.h"
#include "DocumentViewer/View/SignatureDialog.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace DocumentViewer {

// Pages are recognised at this resolution: what Tesseract reads best.
static constexpr int OcrDpi = 300;
// Bigger pages (posters) are drawn smaller, to this many pixels.
static constexpr float MaxOcrPixels = 40.0e6f;
// Pages drawn ahead of the recogniser, waiting.
static constexpr size_t OcrQueue = 2;

struct DocumentView::OcrSettings {
  enum Range { All, Current, Selected, Typed };
  int Which = All;
  char Pages[128] = {};
  std::string Language;
  bool SkipText = true;
  std::vector<std::string> Languages;
  std::string Unavailable; // Why it can't, when it can't
};

struct DocumentView::OcrJob {
  std::vector<uint32_t> Pages;
  size_t Next = 0; // The next to draw (or skip), on the main thread
  bool SkipText = true;
  size_t Skipped = 0;

  struct Drawn {
    uint32_t Page = 0;
    std::vector<uint8_t> Grey;
    uint32_t Width = 0, Height = 0;
    float Scale = 1.0f; // Pixels per point
  };
  std::thread Thread;
  std::mutex Mutex;
  std::condition_variable Wake;
  // Under Mutex:
  std::deque<Drawn> Queue;
  bool InputDone = false;
  std::vector<DocumentCore::PageWords> Results;
  size_t Recognized = 0;
  bool Finished = false;
  bool Ready = false; // The recogniser has started
  std::string Error;
  std::atomic<bool> Cancel{false};
};

// The background thread: starts Tesseract, then reads each page drawn.
static void RunOcr(DocumentView::OcrJob *job, std::string language);

// Here, where every part the view holds by pointer is complete.
DocumentView::DocumentView() = default;

DocumentView::~DocumentView() { StopOcr(); }

bool DocumentView::CanRecognizeText() const {
  return IsEditing() &&
         (m_EditFeatures & DocumentCore::EditFeature_TextLayer) != 0;
}

void DocumentView::OpenRecognizeText() {
  if (!CanRecognizeText() || m_Ocr)
    return;
  if (!m_OcrSettings)
    m_OcrSettings = std::make_unique<OcrSettings>();
  OcrSettings &settings = *m_OcrSettings;
  OCR::IsAvailable(&settings.Unavailable);
  settings.Languages = OCR::ListLanguages();
  if (settings.Unavailable.empty() && settings.Languages.empty())
    settings.Unavailable = "Tesseract has no languages installed: install "
                           "one (on Arch, tesseract-data-eng for English).";
  if (std::find(settings.Languages.begin(), settings.Languages.end(),
                settings.Language) == settings.Languages.end()) {
    auto english = std::find(settings.Languages.begin(),
                             settings.Languages.end(), "eng");
    settings.Language = english != settings.Languages.end()
                            ? *english
                            : (settings.Languages.empty()
                                   ? std::string()
                                   : settings.Languages.front());
  }
  m_OcrRequested = true;
}

void DocumentView::DrawOcrDialog() {
  static const char *popup = "Recognize Text";
  if (std::exchange(m_OcrRequested, false))
    ImGui::OpenPopup(popup);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  OcrSettings &settings = *m_OcrSettings;
  const float font = ImGui::GetFontSize();
  const float button = font * 6.0f;
  ImGui::PushTextWrapPos(font * 26.0f);

  if (!settings.Unavailable.empty()) {
    ImGui::TextUnformatted(settings.Unavailable.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - button);
    if (ImGui::Button("Close", ImVec2(button, 0.0f)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }

  ImGui::TextUnformatted("Finds the words in scanned pages and adds them, "
                         "unseen, over the scan, so they can be searched, "
                         "chosen and copied. The pages look the same.");
  ImGui::PopTextWrapPos();

  const uint32_t count = GetPageCount();
  std::vector<uint32_t> selection = m_Sidebar.GetSelection();
  if (settings.Which == OcrSettings::Selected && selection.empty())
    settings.Which = OcrSettings::All;
  ImGui::SeparatorText("Pages");
  ImGui::RadioButton(("All " + std::to_string(count)).c_str(), &settings.Which,
                     OcrSettings::All);
  ImGui::SameLine();
  ImGui::RadioButton(
      ("This page (" + std::to_string(m_CurrentPage + 1) + ")").c_str(),
      &settings.Which, OcrSettings::Current);
  if (!selection.empty()) {
    ImGui::SameLine();
    ImGui::RadioButton(("Selected (" + DescribePages(selection) + ")").c_str(),
                       &settings.Which, OcrSettings::Selected);
  }
  ImGui::RadioButton("Pages", &settings.Which, OcrSettings::Typed);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(font * 12.0f);
  if (ImGui::InputTextWithHint("##ocr-pages", "1-3, 5", settings.Pages,
                               sizeof(settings.Pages)))
    settings.Which = OcrSettings::Typed;
  ImGui::Checkbox("Skip pages that already have text", &settings.SkipText);
  ImGui::SetItemTooltip("Pages made on a computer have their text already; "
                        "only scans need it found");

  ImGui::SeparatorText("Language");
  ImGui::SetNextItemWidth(font * 14.0f);
  if (ImGui::BeginCombo("##ocr-language",
                        OCR::LanguageName(settings.Language).c_str())) {
    for (const std::string &language : settings.Languages)
      if (ImGui::Selectable(OCR::LanguageName(language).c_str(),
                            language == settings.Language))
        settings.Language = language;
    ImGui::EndCombo();
  }

  std::vector<uint32_t> pages;
  std::string problem;
  switch (settings.Which) {
  case OcrSettings::All:
    for (uint32_t i = 0; i < count; ++i)
      pages.push_back(i);
    break;
  case OcrSettings::Current:
    pages.push_back(m_CurrentPage);
    break;
  case OcrSettings::Selected:
    pages = selection;
    break;
  default:
    ParsePages(settings.Pages, count, pages, problem);
    break;
  }
  if (!problem.empty())
    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", problem.c_str());

  ImGui::Spacing();
  ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - button * 2.0f -
                       ImGui::GetStyle().ItemSpacing.x);
  ImGui::BeginDisabled(pages.empty() || settings.Language.empty());
  if (ImGui::Button("Recognize", ImVec2(button, 0.0f))) {
    CommitField();
    CommitText();
    m_Ocr = std::make_unique<OcrJob>();
    m_Ocr->Pages = std::move(pages);
    m_Ocr->SkipText = settings.SkipText;
    m_Ocr->Thread = std::thread(RunOcr, m_Ocr.get(), settings.Language);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel", ImVec2(button, 0.0f)) ||
      ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

static void RunOcr(DocumentView::OcrJob *job, std::string language) {
  std::string error;
  std::unique_ptr<OCR::Engine> engine = OCR::Engine::Create(language, error);
  std::unique_lock lock(job->Mutex);
  if (!engine) {
    job->Error = error;
    job->Finished = true;
    return;
  }
  job->Ready = true;
  while (true) {
    job->Wake.wait(lock, [&] {
      return job->Cancel || !job->Queue.empty() || job->InputDone;
    });
    if (job->Cancel || (job->Queue.empty() && job->InputDone))
      break;
    DocumentView::OcrJob::Drawn page = std::move(job->Queue.front());
    job->Queue.pop_front();
    job->Wake.notify_all(); // Room for the next page
    lock.unlock();

    std::vector<DocumentCore::TextWord> words;
    std::string pageError;
    const int dpi = static_cast<int>(std::lround(page.Scale * 72.0f));
    const bool ok = engine->Recognize(page.Grey, page.Width, page.Height, dpi,
                                      words, pageError);
    // From pixels to points.
    for (DocumentCore::TextWord &word : words)
      word.Box = {word.Box.X0 / page.Scale, word.Box.Y0 / page.Scale,
                  word.Box.X1 / page.Scale, word.Box.Y1 / page.Scale};
    lock.lock();
    if (!ok) {
      job->Error = "Page " + std::to_string(page.Page + 1) + ": " + pageError;
      break;
    }
    if (!words.empty())
      job->Results.push_back({page.Page, std::move(words)});
    ++job->Recognized;
  }
  job->Finished = true;
}

void DocumentView::StopOcr() {
  if (!m_Ocr)
    return;
  {
    std::lock_guard lock(m_Ocr->Mutex);
    m_Ocr->Cancel = true;
  }
  m_Ocr->Wake.notify_all();
  // Tesseract finishes the page it's on (it can't be stopped mid page).
  if (m_Ocr->Thread.joinable())
    m_Ocr->Thread.join();
  m_Ocr.reset();
}

void DocumentView::StepOcr() {
  if (!m_Ocr || !m_Worker || !m_Document)
    return;
  OcrJob &job = *m_Ocr;

  // Pages drawn for the recogniser, a few at a time so the window keeps
  // drawing.
  const auto start = std::chrono::steady_clock::now();
  while (job.Next < job.Pages.size() &&
         std::chrono::steady_clock::now() - start <
             std::chrono::milliseconds(25)) {
    {
      std::lock_guard lock(job.Mutex);
      if (job.Queue.size() >= OcrQueue || job.Finished)
        break;
    }
    const uint32_t page = job.Pages[job.Next++];
    if (job.SkipText) {
      std::vector<DocumentCore::TextWord> words;
      {
        std::unique_lock pause = m_Worker->Pause();
        m_Document->GetPageText(page, words);
      }
      if (!words.empty()) {
        ++job.Skipped;
        continue;
      }
    }
    DocumentCore::PageSize size = m_Layout.GetSize(page);
    float scale = OcrDpi / 72.0f;
    const float pixels = size.Width * size.Height * scale * scale;
    if (pixels > MaxOcrPixels)
      scale *= std::sqrt(MaxOcrPixels / pixels);
    DocumentCore::PageBitmap bitmap;
    bool drawn = false;
    {
      std::unique_lock pause = m_Worker->Pause();
      drawn = m_Document->RenderPage(page, scale, bitmap);
    }
    if (!drawn || !bitmap.IsValid())
      continue;
    OcrJob::Drawn item;
    item.Page = page;
    item.Width = bitmap.Width;
    item.Height = bitmap.Height;
    item.Scale = scale;
    const size_t n = size_t(bitmap.Width) * bitmap.Height;
    item.Grey.resize(n);
    for (size_t i = 0; i < n; ++i) {
      const uint8_t *p = &bitmap.Pixels[i * 4];
      item.Grey[i] = static_cast<uint8_t>((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
    }
    {
      std::lock_guard lock(job.Mutex);
      job.Queue.push_back(std::move(item));
    }
    job.Wake.notify_all();
  }
  if (job.Next >= job.Pages.size()) {
    {
      std::lock_guard lock(job.Mutex);
      job.InputDone = true;
    }
    job.Wake.notify_all();
  }

  // Done: the words go into the document, as one edit.
  bool finished = false;
  {
    std::lock_guard lock(job.Mutex);
    finished = job.Finished;
  }
  if (!finished)
    return;
  job.Thread.join();
  std::unique_ptr<OcrJob> done = std::move(m_Ocr);
  if (!done->Error.empty()) {
    m_EditError = done->Error;
    return;
  }
  if (done->Results.empty()) {
    m_Status = done->Skipped == done->Pages.size()
                   ? std::string("Every page already has text")
                   : std::string("No text was found");
    return;
  }
  const bool ok = EditDocument(
      [&](DocumentCore::IEditableDocument &document, std::string &error) {
        return document.AddTextLayers(done->Results, error);
      },
      true);
  if (!ok)
    return;
  m_Annotations.ContentEdited();
  const size_t n = done->Results.size();
  m_Status = "Recognized text on " + std::to_string(n) +
             (n == 1 ? " page" : " pages");
}

void DocumentView::DrawOcrProgress() {
  static const char *popup = "Recognizing Text";
  StepOcr();
  if (m_Ocr && !ImGui::IsPopupOpen(popup))
    ImGui::OpenPopup(popup);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  if (!m_Ocr) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  size_t done = 0;
  bool ready = false;
  {
    std::lock_guard lock(m_Ocr->Mutex);
    done = m_Ocr->Recognized;
    ready = m_Ocr->Ready;
  }
  done += m_Ocr->Skipped;
  const size_t total = m_Ocr->Pages.size();
  if (!ready)
    ImGui::TextUnformatted("Starting Tesseract...");
  else
    ImGui::Text("Recognizing page %zu of %zu...", std::min(done + 1, total),
                total);
  ImGui::ProgressBar(total ? float(done) / float(total) : 0.0f,
                     ImVec2(ImGui::GetFontSize() * 18.0f, 0.0f));
  if (ImGui::Button("Cancel")) {
    StopOcr();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

} // namespace DocumentViewer
