// Pages leaving the document as new files: extracted or split into new
// documents of its format (by its edit module), or exported as pictures or
// text (from any document, by rendering it).
#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/UI/FileDialog.h"
#include "DocumentViewer/UI/ImageFile.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>

namespace DocumentViewer {

namespace fs = std::filesystem;

// Rendering stops being worth it, and memory runs short, past this many
// pixels a page (a Letter page at 1200 DPI).
static constexpr float MaxExportPixels = 140.0e6f;
static constexpr int Resolutions[] = {72, 96, 150, 200, 300, 600};

void DocumentView::SetDocumentInfo(std::string name, fs::path folder,
                                   FileDialog::Filter format) {
  m_Name = name.empty() ? "document" : std::move(name);
  m_Folder = std::move(folder);
  m_Format = std::move(format);
}

// "3" or "03": numbers in file names padded to the same width, so they sort.
static std::string Padded(uint32_t number, int digits) {
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%0*u", digits, number);
  return buffer;
}

static int DigitsOf(uint32_t number) {
  return static_cast<int>(std::to_string(std::max(number, 1u)).size());
}

// "3", "3-5" or "3, 5, 9": page numbers as people count them.
static std::string DescribePages(const std::vector<uint32_t> &pages) {
  if (pages.empty())
    return "";
  bool run = pages.back() - pages.front() + 1 == pages.size();
  if (pages.size() == 1)
    return std::to_string(pages.front() + 1);
  if (run)
    return std::to_string(pages.front() + 1) + "\u2013" +
           std::to_string(pages.back() + 1);
  std::string text;
  for (size_t i = 0; i < pages.size() && i < 6; ++i)
    text += (i ? ", " : "") + std::to_string(pages[i] + 1);
  return pages.size() > 6 ? text + "..." : text;
}

// Pages typed as "1-3, 5, 8-" (8 to the end), 0 based and in order, each
// once. False, with error set, if it can't be read.
static bool ParsePages(const char *text, uint32_t count,
                       std::vector<uint32_t> &pages, std::string &error) {
  std::set<uint32_t> chosen;
  const char *p = text;
  auto skipSpace = [&] {
    while (*p == ' ' || *p == '\t')
      ++p;
  };
  auto number = [&](uint32_t &out) {
    skipSpace();
    if (*p < '0' || *p > '9')
      return false;
    unsigned long value = 0;
    while (*p >= '0' && *p <= '9' && value < 1000000)
      value = value * 10 + static_cast<unsigned long>(*p++ - '0');
    out = static_cast<uint32_t>(value);
    return true;
  };
  while (true) {
    skipSpace();
    if (*p == '\0')
      break;
    uint32_t first = 0, last = 0;
    if (!number(first)) {
      error = "Type page numbers, like 1-3, 5";
      return false;
    }
    last = first;
    skipSpace();
    if (*p == '-') {
      ++p;
      skipSpace();
      if (*p == ',' || *p == '\0')
        last = count; // "8-": to the end
      else if (!number(last)) {
        error = "Type page numbers, like 1-3, 5";
        return false;
      }
    }
    if (first == 0 || first > count || last < first) {
      error = "There are pages 1 to " + std::to_string(count);
      return false;
    }
    for (uint32_t page = first; page <= std::min(last, count); ++page)
      chosen.insert(page - 1);
    skipSpace();
    if (*p == ',')
      ++p;
    else if (*p != '\0') {
      error = "Type page numbers, like 1-3, 5";
      return false;
    }
  }
  if (chosen.empty()) {
    error = "Type the pages to export";
    return false;
  }
  pages.assign(chosen.begin(), chosen.end());
  return true;
}

// The format's extension added to a name the dialog left without one.
static fs::path WithExtension(fs::path path, const std::string &extensions) {
  std::string extension = extensions.substr(0, extensions.find(','));
  if (!path.has_extension() && !extension.empty())
    path += "." + extension;
  return path;
}

// A page's words as lines of text, in reading order.
static void AppendText(const std::vector<DocumentCore::TextWord> &words,
                       std::string &out) {
  for (size_t i = 0; i < words.size(); ++i) {
    out += words[i].Text;
    if (i + 1 == words.size())
      break;
    if (words[i].SpaceAfter) {
      out += ' ';
      continue;
    }
    // No space: the next word goes on the same line only if it's level
    // with this one, joined to it (punctuation set apart, say), or after a
    // space if there's a gap (the next column of a table).
    const DocumentCore::Rect &a = words[i].Box, &b = words[i + 1].Box;
    float overlap = std::min(a.Y1, b.Y1) - std::max(a.Y0, b.Y0);
    float height = std::min(a.Height(), b.Height());
    bool sameLine = overlap > 0.5f * height && b.X0 >= a.X0;
    if (!sameLine)
      out += '\n';
    else if (b.X0 - a.X1 > 0.2f * height)
      out += ' ';
  }
  out += '\n';
}

// ---------------------------------------------------------------------------
// Extracting

void DocumentView::ExtractPages() {
  if (CanEditPages() && HasDocument())
    m_ExtractRequested = true;
}

void DocumentView::DrawExtractDialog() {
  if (!std::exchange(m_ExtractRequested, false) || !m_Editable || !m_Worker)
    return;
  CommitField();
  CommitText();
  std::vector<uint32_t> pages = GetTargetPages();
  std::sort(pages.begin(), pages.end());
  const bool run = pages.back() - pages.front() + 1 == pages.size();
  std::string name = m_Name;
  if (pages.size() == 1)
    name += "-page-" + std::to_string(pages.front() + 1);
  else if (run)
    name += "-pages-" + std::to_string(pages.front() + 1) + "-" +
            std::to_string(pages.back() + 1);
  else
    name += "-pages";
  std::string extension = m_Format.Extensions.substr(0, m_Format.Extensions.find(','));
  std::string error;
  std::optional<fs::path> chosen = FileDialog::Save(
      {m_Format}, m_Folder / (name + "." + extension), error);
  if (!error.empty())
    m_EditError = error;
  if (!chosen)
    return;
  fs::path path = WithExtension(*chosen, m_Format.Extensions);
  std::error_code ec;
  if (!m_Editable->GetPath().empty() &&
      fs::equivalent(path, m_Editable->GetPath(), ec)) {
    m_EditError = "Choose another name: that's this document's own file.";
    return;
  }
  std::unique_lock pause = m_Worker->Pause();
  if (!m_Editable->ExtractPages({{pages, path}}, m_Annotations.GetForSaving(),
                                error)) {
    m_EditError = error;
    return;
  }
  m_EditError.clear();
  m_Status = (pages.size() == 1 ? "Saved page " + DescribePages(pages)
                                : "Saved " + std::to_string(pages.size()) +
                                      " pages") +
             " as " + path.filename().string();
}

// ---------------------------------------------------------------------------
// Splitting

void DocumentView::OpenSplit() {
  if (CanEditPages() && HasDocument())
    m_SplitRequested = true;
}

void DocumentView::DrawSplitDialog() {
  static const char *popup = "Split Document";
  const uint32_t count = GetPageCount();
  std::vector<uint32_t> selection = m_Sidebar.GetSelection();
  // Selected pages past the first start new files.
  std::vector<uint32_t> starts;
  for (uint32_t page : selection)
    if (page > 0)
      starts.push_back(page);

  if (std::exchange(m_SplitRequested, false)) {
    std::snprintf(m_Split.Base, sizeof(m_Split.Base), "%s", m_Name.c_str());
    m_Split.Folder = m_Folder;
    m_Split.Type = !starts.empty() ? SplitSettings::AtSelection
                   : m_Split.Type == SplitSettings::AtSelection
                       ? SplitSettings::EveryN
                       : m_Split.Type;
    ImGui::OpenPopup(popup);
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  const float font = ImGui::GetFontSize();

  ImGui::Text("Split %s (%u pages) into several files.", m_Name.c_str(), count);
  ImGui::TextDisabled("The document itself isn't changed.");
  ImGui::Spacing();

  int type = static_cast<int>(m_Split.Type);
  ImGui::RadioButton("Every", &type, SplitSettings::EveryN);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(font * 6.0f);
  if (ImGui::InputInt("##every", &m_Split.Every))
    type = SplitSettings::EveryN;
  m_Split.Every = std::clamp(m_Split.Every, 1, static_cast<int>(std::max(count, 1u)));
  ImGui::SameLine();
  ImGui::TextUnformatted(m_Split.Every == 1 ? "page" : "pages");
  ImGui::BeginDisabled(starts.empty());
  ImGui::RadioButton("Before each selected page", &type,
                     SplitSettings::AtSelection);
  ImGui::EndDisabled();
  if (starts.empty())
    ImGui::SetItemTooltip("Select pages in the page list first: each starts a "
                          "new file");
  ImGui::RadioButton("Into single pages", &type, SplitSettings::SinglePages);
  m_Split.Type = static_cast<SplitSettings::Kind>(type);
  if (m_Split.Type == SplitSettings::AtSelection && starts.empty())
    m_Split.Type = SplitSettings::EveryN;

  // The files it makes.
  std::vector<std::vector<uint32_t>> groups;
  auto chunks = [&](uint32_t size) {
    for (uint32_t first = 0; first < count; first += size) {
      std::vector<uint32_t> group;
      for (uint32_t page = first; page < std::min(first + size, count); ++page)
        group.push_back(page);
      groups.push_back(std::move(group));
    }
  };
  if (m_Split.Type == SplitSettings::SinglePages)
    chunks(1);
  else if (m_Split.Type == SplitSettings::EveryN)
    chunks(static_cast<uint32_t>(m_Split.Every));
  else {
    starts.insert(starts.begin(), 0);
    starts.push_back(count);
    for (size_t i = 0; i + 1 < starts.size(); ++i) {
      std::vector<uint32_t> group;
      for (uint32_t page = starts[i]; page < starts[i + 1]; ++page)
        group.push_back(page);
      groups.push_back(std::move(group));
    }
  }

  ImGui::Spacing();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Save in");
  ImGui::SameLine(font * 5.0f);
  std::string folder = m_Split.Folder.empty() ? "(choose a folder)"
                                              : m_Split.Folder.string();
  ImGui::SetNextItemWidth(font * 20.0f);
  ImGui::BeginDisabled();
  ImGui::InputText("##folder", folder.data(), folder.size() + 1,
                   ImGuiInputTextFlags_ReadOnly);
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Choose...")) {
    std::string error;
    if (std::optional<fs::path> chosen =
            FileDialog::PickFolder(m_Split.Folder, error))
      m_Split.Folder = *chosen;
    if (!error.empty())
      m_EditError = error;
  }
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Name");
  ImGui::SameLine(font * 5.0f);
  ImGui::SetNextItemWidth(font * 20.0f);
  ImGui::InputText("##base", m_Split.Base, sizeof(m_Split.Base));

  const std::string extension =
      m_Format.Extensions.substr(0, m_Format.Extensions.find(','));
  const int digits = DigitsOf(static_cast<uint32_t>(groups.size()));
  std::string base = m_Split.Base;
  if (base.empty())
    base = m_Name;
  std::vector<DocumentCore::PageGroup> files;
  int existing = 0;
  bool overSelf = false;
  for (size_t i = 0; i < groups.size(); ++i) {
    fs::path path = m_Split.Folder /
                    (base + "-" + Padded(static_cast<uint32_t>(i + 1), digits) +
                     "." + extension);
    std::error_code ec;
    if (fs::exists(path, ec)) {
      ++existing;
      if (!m_Editable->GetPath().empty() &&
          fs::equivalent(path, m_Editable->GetPath(), ec))
        overSelf = true;
    }
    files.push_back({groups[i], path});
  }

  ImGui::Spacing();
  ImGui::TextDisabled("Makes %zu files:", files.size());
  for (size_t i = 0; i < files.size() && i < 5; ++i)
    ImGui::BulletText("%s   pages %s", files[i].Path.filename().string().c_str(),
                      DescribePages(files[i].Pages).c_str());
  if (files.size() > 5)
    ImGui::BulletText("... and %zu more", files.size() - 5);
  const char *problem = nullptr;
  if (files.size() < 2)
    problem = "That would make only one file.";
  else if (m_Split.Folder.empty())
    problem = "Choose a folder to save them in.";
  else if (overSelf)
    problem = "One of them would replace this document's own file: choose "
              "another name.";
  if (problem)
    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", problem);
  else if (existing > 0)
    ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f},
                       "%d of these files are already there, and will be "
                       "replaced.",
                       existing);
  ImGui::Spacing();

  bool split = false;
  ImGui::BeginDisabled(problem != nullptr);
  split = ImGui::Button(existing > 0 ? "Split and Replace" : "Split");
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  if (split) {
    ImGui::CloseCurrentPopup();
    CommitField();
    CommitText();
    std::string error;
    std::unique_lock pause = m_Worker->Pause();
    if (m_Editable->ExtractPages(files, m_Annotations.GetForSaving(), error)) {
      m_EditError.clear();
      m_Status = "Split into " + std::to_string(files.size()) + " files in " +
                 m_Split.Folder.string();
    } else {
      m_EditError = error;
    }
  }
  ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// Exporting

void DocumentView::OpenExport() {
  if (HasDocument() && !m_Export)
    m_ExportRequested = true;
}

void DocumentView::DrawExportDialog() {
  static const char *popup = "Export Pages";
  ExportSettings &settings = m_ExportSettings;
  const uint32_t count = GetPageCount();
  std::vector<uint32_t> selection = IsEditing() ? m_Sidebar.GetSelection()
                                                : std::vector<uint32_t>();
  if (std::exchange(m_ExportRequested, false)) {
    if (settings.Which == ExportSettings::Selected && selection.empty())
      settings.Which = ExportSettings::All;
    ImGui::OpenPopup(popup);
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  const float font = ImGui::GetFontSize();

  ImGui::SeparatorText("Save as");
  int type = static_cast<int>(settings.Type);
  ImGui::RadioButton("PNG pictures", &type, ExportSettings::PNG);
  ImGui::SameLine();
  ImGui::RadioButton("JPEG pictures", &type, ExportSettings::JPEG);
  ImGui::SameLine();
  ImGui::RadioButton("Plain text", &type, ExportSettings::Text);
  settings.Type = static_cast<ExportSettings::Kind>(type);
  const bool pictures = settings.Type != ExportSettings::Text;

  ImGui::SeparatorText("Pages");
  int which = static_cast<int>(settings.Which);
  ImGui::RadioButton(("All " + std::to_string(count)).c_str(), &which,
                     ExportSettings::All);
  ImGui::SameLine();
  ImGui::RadioButton(("This page (" + std::to_string(m_CurrentPage + 1) + ")")
                         .c_str(),
                     &which, ExportSettings::Current);
  if (!selection.empty()) {
    ImGui::SameLine();
    ImGui::RadioButton(("Selected (" + DescribePages(selection) + ")").c_str(),
                       &which, ExportSettings::Selected);
  }
  ImGui::RadioButton("Pages", &which, ExportSettings::Typed);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(font * 12.0f);
  if (ImGui::InputTextWithHint("##pages", "1-3, 5", settings.Pages,
                               sizeof(settings.Pages)))
    which = ExportSettings::Typed;
  settings.Which = static_cast<ExportSettings::Range>(which);

  std::vector<uint32_t> pages;
  std::string problem;
  switch (settings.Which) {
  case ExportSettings::All:
    for (uint32_t i = 0; i < count; ++i)
      pages.push_back(i);
    break;
  case ExportSettings::Current:
    pages.push_back(m_CurrentPage);
    break;
  case ExportSettings::Selected:
    pages = selection;
    break;
  case ExportSettings::Typed:
    ParsePages(settings.Pages, count, pages, problem);
    break;
  }

  if (pictures) {
    ImGui::SeparatorText("Pictures");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Resolution");
    ImGui::SameLine(font * 6.0f);
    ImGui::SetNextItemWidth(font * 8.0f);
    std::string current = std::to_string(settings.Dpi) + " DPI";
    if (ImGui::BeginCombo("##dpi", current.c_str())) {
      for (int dpi : Resolutions)
        if (ImGui::Selectable((std::to_string(dpi) + " DPI").c_str(),
                              dpi == settings.Dpi))
          settings.Dpi = dpi;
      ImGui::EndCombo();
    }
    if (!pages.empty()) {
      DocumentCore::PageSize size = m_Layout.GetSize(pages.front());
      ImGui::SameLine();
      ImGui::TextDisabled("%d x %d pixels", int(std::round(size.Width * settings.Dpi / 72.0f)),
                          int(std::round(size.Height * settings.Dpi / 72.0f)));
    }
    if (settings.Type == ExportSettings::JPEG) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Quality");
      ImGui::SameLine(font * 6.0f);
      ImGui::SetNextItemWidth(font * 8.0f);
      ImGui::SliderInt("##quality", &settings.Quality, 10, 100, "%d%%");
    }
    if (!m_Annotations.GetAll().empty())
      ImGui::TextDisabled("Highlights, notes and shapes aren't in the "
                          "pictures, only the pages.");
    if (pages.size() > 1)
      ImGui::TextDisabled("You'll choose a folder. Each page is named %s-<page "
                          "number>; files of the same name there are replaced.",
                          m_Name.c_str());
  }

  ImGui::Spacing();
  if (!problem.empty())
    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", problem.c_str());
  ImGui::BeginDisabled(pages.empty());
  const bool go = ImGui::Button("Export...");
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();

  if (go) {
    ImGui::CloseCurrentPopup();
    ExportJob job;
    job.Type = settings.Type;
    job.Pages = pages;
    job.Scale = settings.Dpi / 72.0f;
    job.Quality = settings.Quality;
    job.Base = m_Name;
    job.Digits = DigitsOf(count);
    std::string error;
    std::optional<fs::path> destination;
    if (!pictures) {
      destination = FileDialog::Save({{"Text files", "txt"}},
                                     m_Folder / (m_Name + ".txt"), error);
      if (destination)
        job.File = WithExtension(*destination, "txt");
    } else if (pages.size() == 1) {
      const char *extension = settings.Type == ExportSettings::JPEG ? "jpg" : "png";
      destination = FileDialog::Save(
          {settings.Type == ExportSettings::JPEG
               ? FileDialog::Filter{"JPEG pictures", "jpg,jpeg"}
               : FileDialog::Filter{"PNG pictures", "png"}},
          m_Folder / (m_Name + "-page-" + std::to_string(pages.front() + 1) +
                      "." + extension),
          error);
      if (destination)
        job.File = WithExtension(*destination, extension);
    } else {
      destination = FileDialog::PickFolder(m_Folder, error);
      if (destination)
        job.Folder = *destination;
    }
    if (!error.empty())
      m_EditError = error;
    if (destination) {
      CommitField();
      CommitText();
      m_Export = std::move(job);
    }
  }
  ImGui::EndPopup();
}

void DocumentView::StepExport() {
  if (!m_Export || !m_Worker || !m_Document)
    return;
  ExportJob &job = *m_Export;
  // A few pages a frame, so the window keeps drawing (and Cancel works).
  const auto start = std::chrono::steady_clock::now();
  do {
    if (job.Next >= job.Pages.size()) {
      FinishExport(false);
      return;
    }
    const uint32_t page = job.Pages[job.Next];
    std::string error;
    if (job.Type == ExportSettings::Text) {
      std::vector<DocumentCore::TextWord> words;
      {
        std::unique_lock pause = m_Worker->Pause();
        m_Document->GetPageText(page, words);
      }
      if (job.Next > 0)
        job.Text += '\n';
      AppendText(words, job.Text);
    } else {
      DocumentCore::PageSize size = m_Layout.GetSize(page);
      float scale = job.Scale;
      float pixels = size.Width * size.Height * scale * scale;
      if (pixels > MaxExportPixels)
        scale *= std::sqrt(MaxExportPixels / pixels);
      DocumentCore::PageBitmap bitmap;
      bool drawn = false;
      {
        std::unique_lock pause = m_Worker->Pause();
        drawn = m_Document->RenderPage(page, scale, bitmap);
      }
      fs::path path = job.File;
      if (path.empty())
        path = job.Folder /
               (job.Base + "-" + Padded(page + 1, job.Digits) +
                (job.Type == ExportSettings::JPEG ? ".jpg" : ".png"));
      if (!drawn || !ImageFile::Write(path, bitmap,
                                      job.Type == ExportSettings::JPEG
                                          ? ImageFile::Type::JPEG
                                          : ImageFile::Type::PNG,
                                      job.Quality, error)) {
        m_EditError = drawn ? error
                            : "Page " + std::to_string(page + 1) +
                                  " couldn't be drawn";
        FinishExport(true);
        return;
      }
    }
    ++job.Next;
  } while (std::chrono::steady_clock::now() - start <
           std::chrono::milliseconds(25));
}

void DocumentView::FinishExport(bool cancelled) {
  if (!m_Export)
    return;
  ExportJob job = std::move(*m_Export);
  m_Export.reset();
  if (cancelled) {
    if (job.Next > 0 && job.Type != ExportSettings::Text)
      m_Status = "Export stopped after " + std::to_string(job.Next) +
                 (job.Next == 1 ? " page" : " pages");
    return;
  }
  if (job.Type == ExportSettings::Text) {
    std::ofstream file(job.File, std::ios::binary | std::ios::trunc);
    file.write(job.Text.data(), static_cast<std::streamsize>(job.Text.size()));
    file.close();
    if (!file) {
      m_EditError = "Couldn't write " + job.File.string();
      return;
    }
  }
  m_EditError.clear();
  const std::string what = job.Pages.size() == 1
                               ? "page " + std::to_string(job.Pages.front() + 1)
                               : std::to_string(job.Pages.size()) + " pages";
  m_Status = "Exported " + what + " to " +
             (job.File.empty() ? job.Folder.string()
                               : job.File.filename().string());
}

void DocumentView::DrawExportProgress() {
  static const char *popup = "Exporting";
  if (m_Export && !std::exchange(m_Export->ProgressShown, true))
    ImGui::OpenPopup(popup);
  StepExport();
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  if (!m_Export) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  const ExportJob &job = *m_Export;
  const size_t total = job.Pages.size();
  ImGui::Text("Exporting page %zu of %zu...", std::min(job.Next + 1, total),
              total);
  ImGui::ProgressBar(total ? float(job.Next) / float(total) : 0.0f,
                     ImVec2(ImGui::GetFontSize() * 18.0f, 0.0f));
  if (ImGui::Button("Cancel")) {
    FinishExport(true);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

} // namespace DocumentViewer
