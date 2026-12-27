// Sepia's stress test: opens documents with the same modules the app loads
// and times what the app does with them, one file at a time in a process of
// its own (so a crash or a runaway file can't take the others with it, and
// each file's peak memory is its own).
//
//   SepiaStress [options] FILE...
//
// For each file:
//   view    open, every page's size, render pages, read their text
//   edit    (formats with an edit module) open for editing, type at the
//           start, the middle and the end, delete, undo, save a copy
//
// Options:
//   --modules DIR   where the module libraries are (default: the build tree
//                   this was built in, as the app finds them)
//   --scale S       render scale (default 1.5, about a page on a laptop
//                   screen at 100%)
//   --pages N       render N pages spread through the document (default:
//                   every page)
//   --typing N      characters typed at each place (default 20)
//   --timeout S     seconds a file may take before it's stopped (default 900)
//   --no-edit       only the view tests
//   --csv FILE      also write the results as CSV
//
// Generate files to test with Tests/Stress/generate.py.
#include "DocumentCore/Grid.h"
#include "DocumentCore/Document.h"
#include "DocumentCore/Edit.h"
#include "DocumentCore/FlowText.h"
#include "DocumentCore/Module.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace DocumentCore;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

struct Options {
  fs::path Modules;
  float Scale = 1.5f;
  uint32_t Pages = 0; // 0: all
  int Typing = 20;
  int Timeout = 900;
  bool Edit = true;
  std::string Csv;
};

// As the app's ModuleLoader: which library opens which extension.
struct Format {
  const char *Name;
  std::vector<std::string> Extensions;
  const char *View;
  const char *Edit; // Null when there's no edit module
};

const Format Formats[] = {
    {"PDF", {".pdf"}, "PDFModule", "PDFEditModule"},
    {"Picture",
     {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".tga", ".tif", ".tiff", ".webp", ".heic", ".heif",
      ".avif", ".svg"},
     "ImageModule",
     nullptr},
    {"EPUB", {".epub"}, "EPUBModule", "EPUBEditModule"},
    {"Word", {".docx", ".docm", ".dotx", ".dotm"}, "DOCXModule", "DOCXEditModule"},
    {"PowerPoint", {".pptx", ".pptm", ".potx", ".potm", ".ppsx", ".ppsm"}, "PPTXModule", "PPTXEditModule"},
    {"Excel", {".xlsx", ".xlsm", ".xltx", ".xltm"}, "XLSXModule", "XLSXEditModule"},
};

double Ms(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

// Peak memory of this process so far, in MB.
double PeakMB() {
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  return usage.ru_maxrss / 1024.0;
}

// Memory in use now, in MB.
double NowMB() {
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line))
    if (line.rfind("VmRSS:", 0) == 0)
      return std::stod(line.substr(6)) / 1024.0;
  return 0.0;
}

// Results, as key = value lines on the pipe to the parent, in order.
struct Report {
  int Fd;
  void operator()(const std::string &key, const std::string &value) const {
    const std::string line = key + "=" + value + "\n";
    (void)!write(Fd, line.data(), line.size());
  }
  void operator()(const std::string &key, double value) const {
    char text[64];
    std::snprintf(text, sizeof text, "%.1f", value);
    (*this)(key, std::string(text));
  }
};

struct Module {
  void *Library = nullptr;
  IDocumentModule *Instance = nullptr;
  DocumentModuleDestroyFn Destroy = nullptr;

  bool Load(const fs::path &folder, const char *name, std::string &error) {
    // The build tree keeps each in a folder named for it without "Module"
    // (Modules/PDFEdit/libPDFEditModule.so); an install, all in one.
    const std::string file = "lib" + std::string(name) + ".so";
    std::string sub = name;
    if (sub.size() > 6 && sub.compare(sub.size() - 6, 6, "Module") == 0)
      sub.resize(sub.size() - 6);
    std::vector<fs::path> tries = {folder / sub / file, folder / file};
    for (const fs::path &path : tries) {
      if (!fs::exists(path))
        continue;
      Library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
      if (!Library) {
        error = dlerror();
        return false;
      }
      auto create = reinterpret_cast<DocumentModuleCreateFn>(dlsym(Library, "DocumentModule_Create"));
      Destroy = reinterpret_cast<DocumentModuleDestroyFn>(dlsym(Library, "DocumentModule_Destroy"));
      if (!create || !Destroy) {
        error = "not a document module";
        return false;
      }
      Instance = create();
      return Instance != nullptr;
    }
    error = file + " not found in " + folder.string();
    return false;
  }
};

// The pages to render: all, or count of them spread evenly (first and last
// included).
std::vector<uint32_t> PagesToRender(uint32_t total, uint32_t count) {
  std::vector<uint32_t> out;
  if (count == 0 || count >= total) {
    for (uint32_t i = 0; i < total; ++i)
      out.push_back(i);
    return out;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t page = count == 1 ? 0 : static_cast<uint32_t>(uint64_t(i) * (total - 1) / (count - 1));
    if (out.empty() || out.back() != page)
      out.push_back(page);
  }
  return out;
}

void ViewTest(const Options &options, const Format &format, const fs::path &file, const Report &report) {
  Module module;
  std::string error;
  if (!module.Load(options.Modules, format.View, error)) {
    report("error", error);
    return;
  }
  const double before = NowMB();
  auto t0 = Clock::now();
  OpenResult opened = module.Instance->Open(file, "");
  auto t1 = Clock::now();
  if (!opened.Document) {
    report("error", std::string("open failed: ") + OpenErrorToString(opened.Error) + " " + opened.Message);
    return;
  }
  IDocument &doc = *opened.Document;
  const uint32_t pages = doc.GetPageCount();
  report("open_ms", Ms(t0, t1));
  report("pages", std::to_string(pages));
  report("open_mb", NowMB() - before);

  // Every page's size, as the app asks for its layout.
  t0 = Clock::now();
  for (uint32_t i = 0; i < pages; ++i)
    (void)doc.GetPageSize(i);
  report("sizes_ms", Ms(t0, Clock::now()));

  // Rendering: the first page is what the user waits for on opening.
  const std::vector<uint32_t> render = PagesToRender(pages, options.Pages);
  PageBitmap bitmap;
  double total = 0, worst = 0, first = 0;
  uint32_t worstPage = 0, failed = 0;
  for (uint32_t page : render) {
    t0 = Clock::now();
    const bool ok = doc.RenderPage(page, options.Scale, bitmap);
    const double ms = Ms(t0, Clock::now());
    failed += !ok;
    total += ms;
    if (page == render.front())
      first = ms;
    if (ms > worst) {
      worst = ms;
      worstPage = page;
    }
  }
  report("first_render_ms", first);
  report("rendered", std::to_string(render.size()));
  report("render_avg_ms", render.empty() ? 0.0 : total / render.size());
  report("render_worst_ms", worst);
  report("render_worst_page", std::to_string(worstPage + 1));
  if (failed)
    report("render_failed", std::to_string(failed));

  // Text, as selecting and searching read it.
  std::vector<TextWord> words;
  size_t wordCount = 0;
  t0 = Clock::now();
  for (uint32_t page : render) {
    words.clear();
    if (doc.GetPageText(page, words))
      wordCount += words.size();
  }
  report("text_ms", Ms(t0, Clock::now()));
  report("words", std::to_string(wordCount));

  // A spreadsheet, as it's shown: a screen's worth of a sheet at a time,
  // at places all through each; and a search of every cell.
  if (DocumentCore::IGrid *grid = doc.AsGrid()) {
    double all = 0, slowest = 0;
    int drawn = 0;
    for (uint32_t s = 0; s < grid->GetSheetCount(); ++s) {
      const DocumentCore::GridSheet sheet = grid->GetSheet(s);
      const double height = sheet.Rows.StartOf(sheet.UsedRows) * options.Scale;
      for (int i = 0; i < 20; ++i) {
        t0 = Clock::now();
        grid->RenderArea(s, 0, static_cast<int64_t>(height * i / 20), 1536, 1024, options.Scale, bitmap);
        const double ms = Ms(t0, Clock::now());
        all += ms;
        slowest = std::max(slowest, ms);
        ++drawn;
      }
    }
    report("grid_avg_ms", drawn ? all / drawn : 0.0);
    report("grid_worst_ms", slowest);
    DocumentCore::IGrid::GridSearch place;
    std::vector<DocumentCore::GridMatch> found;
    double longest = 0;
    const auto start = Clock::now();
    for (bool more = true; more;) {
      t0 = Clock::now();
      more = grid->Find("nowhere to be found", false, place, found);
      longest = std::max(longest, Ms(t0, Clock::now()));
    }
    report("find_ms", Ms(start, Clock::now()));
    report("find_worst_step_ms", longest);
  }

  std::vector<OutlineItem> outline;
  t0 = Clock::now();
  doc.GetOutline(outline);
  report("outline_ms", Ms(t0, Clock::now()));
  report("view_peak_mb", PeakMB());
  opened.Document.reset();
  module.Destroy(module.Instance);
}

void EditTest(const Options &options, const Format &format, const fs::path &file, const Report &report) {
  Module module;
  std::string error;
  if (!module.Load(options.Modules, format.Edit, error)) {
    report("edit_error", error);
    return;
  }
  auto t0 = Clock::now();
  OpenResult opened = module.Instance->Open(file, "");
  auto t1 = Clock::now();
  IEditableDocument *doc = opened.Document ? opened.Document->AsEditable() : nullptr;
  if (!doc) {
    report("edit_error", std::string("open for editing failed: ") + OpenErrorToString(opened.Error) + " " +
                             opened.Message);
    return;
  }
  report("edit_open_ms", Ms(t0, t1));
  IFlowText *flow = doc->AsFlowText();
  if (flow && options.Typing > 0) {
    // Typing, a character at a time as the app sends them, at the start,
    // in the middle and at the end of the text; each followed by rendering
    // the caret's page, as the app shows it.
    const TextPosition end = flow->Move({0, 0}, CaretMove::End, 0.0f);
    const TextPosition places[] = {{0, 0}, {end.Paragraph / 2, 0}, end};
    const char *names[] = {"start", "middle", "end"};
    PageBitmap bitmap;
    double allWorst = 0, allTotal = 0;
    int typed = 0;
    for (int p = 0; p < 3; ++p) {
      TextPosition caret = places[p];
      double total = 0, worst = 0, render = 0;
      bool ok = true;
      for (int i = 0; i < options.Typing && ok; ++i) {
        bool newStep = false;
        t0 = Clock::now();
        ok = flow->Replace(caret, caret, "x", true, caret, newStep, error);
        const double ms = Ms(t0, Clock::now());
        total += ms;
        worst = std::max(worst, ms);
        uint32_t page = 0;
        DocumentCore::Rect rect{};
        if (ok && flow->CaretAt(caret, page, rect)) {
          t0 = Clock::now();
          doc->RenderPage(page, options.Scale, bitmap);
          render += Ms(t0, Clock::now());
        }
      }
      if (!ok) {
        report(std::string("type_") + names[p] + "_error", error);
        continue;
      }
      report(std::string("type_") + names[p] + "_avg_ms", total / options.Typing);
      report(std::string("type_") + names[p] + "_worst_ms", worst);
      report(std::string("type_") + names[p] + "_render_ms", render / options.Typing);
      allWorst = std::max(allWorst, worst);
      allTotal += total;
      typed += options.Typing;
    }
    if (typed) {
      report("type_avg_ms", allTotal / typed);
      report("type_worst_ms", allWorst);
    }
    // Deleting a paragraph's worth in the middle, then undoing everything.
    const TextPosition middle{end.Paragraph / 2, 0};
    TextPosition next = flow->Move(middle, CaretMove::Down, 0.0f);
    next = flow->Move(next, CaretMove::Down, 0.0f);
    bool newStep = false;
    TextPosition caret;
    t0 = Clock::now();
    if (flow->Replace(middle, next, "", false, caret, newStep, error))
      report("delete_ms", Ms(t0, Clock::now()));
    int undone = 0;
    t0 = Clock::now();
    while (doc->CanUndo() && undone < 10 && doc->Undo(error))
      ++undone;
    report("undo_avg_ms", undone ? Ms(t0, Clock::now()) / undone : 0.0);
    report("pages_after_edit", std::to_string(doc->GetPageCount()));
  }
  DocumentCore::IGrid *grid = opened.Document->AsGrid();
  if (DocumentCore::IGridEdit *cells = grid ? doc->AsGridEdit() : nullptr; cells && options.Typing > 0) {
    // Cells typed in at the top, the middle and the end of the first sheet,
    // each followed by drawing a screenful there, as the app shows it.
    const DocumentCore::GridSheet sheet = grid->GetSheet(0);
    const uint32_t rows = std::max(sheet.UsedRows, 3u);
    const std::pair<const char *, uint32_t> places[] = {{"start", 1}, {"middle", rows / 2}, {"end", rows - 1}};
    PageBitmap bitmap;
    double worst = 0, total = 0;
    int typed = 0;
    for (const auto &[name, row] : places) {
      double here = 0, render = 0;
      int count = 0;
      for (int i = 0; i < options.Typing; ++i) {
        const DocumentCore::CellRef at{row, static_cast<uint32_t>(i) % std::max(sheet.UsedColumns, 1u)};
        t0 = Clock::now();
        if (!cells->SetCells(0, {at.Row, at.Column, at.Row, at.Column}, at, std::to_string(i * 7), error)) {
          report(std::string("type_") + name + "_error", error);
          break;
        }
        const double ms = Ms(t0, Clock::now());
        here += ms;
        worst = std::max(worst, ms);
        ++count;
        t0 = Clock::now();
        grid->RenderArea(0, 0, static_cast<int64_t>(sheet.Rows.StartOf(row) * options.Scale), 1400, 900, options.Scale, bitmap);
        render += Ms(t0, Clock::now());
      }
      if (count) {
        report(std::string("type_") + name + "_avg_ms", here / count);
        report(std::string("type_") + name + "_render_ms", render / count);
      }
      total += here;
      typed += count;
    }
    if (typed) {
      report("type_avg_ms", total / typed);
      report("type_worst_ms", worst);
    }
    // A sum of everything beside it, and a cell it depends on changed.
    const DocumentCore::CellRef beside{0, sheet.UsedColumns + 1};
    const std::string all = "=SUM(A1:" + DocumentCore::CellName({rows - 1, std::max(sheet.UsedColumns, 1u) - 1}) + ")";
    t0 = Clock::now();
    if (cells->SetCells(0, {beside.Row, beside.Column, beside.Row, beside.Column}, beside, all, error))
      report("sum_ms", Ms(t0, Clock::now()));
    t0 = Clock::now();
    if (cells->SetCells(0, {1, 0, 1, 0}, {1, 0}, "42", error))
      report("recalculate_ms", Ms(t0, Clock::now()));
    // A whole column emptied, then everything undone.
    t0 = Clock::now();
    if (cells->ClearCells(0, {0, 0, rows - 1, 0}, error))
      report("delete_ms", Ms(t0, Clock::now()));
    int undone = 0;
    t0 = Clock::now();
    while (doc->CanUndo() && undone < 10 && doc->Undo(error))
      ++undone;
    report("undo_avg_ms", undone ? Ms(t0, Clock::now()) / undone : 0.0);
  }
  // Saving, as autosave and recovery do (a copy on the side).
  const fs::path copy = fs::temp_directory_path() /
                        ("sepia-stress-" + std::to_string(getpid()) + file.extension().string());
  t0 = Clock::now();
  if (doc->SaveCopy(copy, {}, error))
    report("save_ms", Ms(t0, Clock::now()));
  else
    report("save_error", error);
  std::error_code ignored;
  fs::remove(copy, ignored);
  report("edit_peak_mb", PeakMB());
  opened.Document.reset();
  module.Destroy(module.Instance);
}

// Runs test in a child process; its results come back on a pipe.
std::vector<std::pair<std::string, std::string>> InChild(
    const Options &options, void (*test)(const Options &, const Format &, const fs::path &, const Report &),
    const Format &format, const fs::path &file) {
  int fds[2];
  if (pipe(fds) != 0)
    return {{"error", "no pipe"}};
  const auto started = Clock::now();
  const pid_t pid = fork();
  if (pid == 0) {
    close(fds[0]);
    alarm(static_cast<unsigned>(options.Timeout));
    test(options, format, file, Report{fds[1]});
    close(fds[1]);
    _exit(0);
  }
  close(fds[1]);
  std::string text;
  char buffer[4096];
  ssize_t got;
  while ((got = read(fds[0], buffer, sizeof buffer)) > 0)
    text.append(buffer, static_cast<size_t>(got));
  close(fds[0]);
  int status = 0;
  waitpid(pid, &status, 0);
  std::vector<std::pair<std::string, std::string>> out;
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    const size_t eq = line.find('=');
    if (eq != std::string::npos)
      out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
  }
  if (WIFSIGNALED(status)) {
    const int sig = WTERMSIG(status);
    out.emplace_back("error", sig == SIGALRM ? "timed out after " + std::to_string(options.Timeout) + " s"
                                             : std::string("crashed: ") + strsignal(sig));
  }
  char seconds[32];
  std::snprintf(seconds, sizeof seconds, "%.1f", Ms(started, Clock::now()) / 1000.0);
  out.emplace_back("seconds", seconds);
  return out;
}

std::string Get(const std::vector<std::pair<std::string, std::string>> &values, const std::string &key,
                const std::string &fallback = "-") {
  for (const auto &[k, v] : values)
    if (k == key)
      return v;
  return fallback;
}

} // namespace

int main(int argc, char **argv) {
  Options options;
  options.Modules = fs::canonical("/proc/self/exe").parent_path().parent_path().parent_path() / "Modules";
  if (const char *env = std::getenv("SEPIA_MODULE_PATH"))
    options.Modules = env;
  std::vector<fs::path> files;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto value = [&]() -> std::string {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s needs a value\n", arg.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (arg == "--modules")
      options.Modules = value();
    else if (arg == "--scale")
      options.Scale = std::stof(value());
    else if (arg == "--pages")
      options.Pages = static_cast<uint32_t>(std::stoul(value()));
    else if (arg == "--typing")
      options.Typing = std::stoi(value());
    else if (arg == "--timeout")
      options.Timeout = std::stoi(value());
    else if (arg == "--no-edit")
      options.Edit = false;
    else if (arg == "--csv")
      options.Csv = value();
    else if (arg == "-h" || arg == "--help") {
      std::printf("SepiaStress [--modules DIR] [--scale S] [--pages N] [--typing N] [--timeout S]\n"
                  "            [--no-edit] [--csv FILE] FILE...\n"
                  "Make files to test with Tests/Stress/generate.py.\n");
      return 0;
    } else
      files.emplace_back(arg);
  }
  if (files.empty()) {
    std::fprintf(stderr, "No files given (make some with Tests/Stress/generate.py). --help for more.\n");
    return 2;
  }
  std::printf("Modules from %s, render scale %.2f, %s pages\n\n", options.Modules.c_str(), options.Scale,
              options.Pages ? std::to_string(options.Pages).c_str() : "all");

  // Column order for the CSV: every key seen, in first-seen order.
  std::vector<std::string> keys = {"file", "format", "megabytes"};
  std::vector<std::map<std::string, std::string>> rows;
  int failures = 0;
  for (const fs::path &file : files) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    const Format *format = nullptr;
    for (const Format &f : Formats)
      if (std::find(f.Extensions.begin(), f.Extensions.end(), ext) != f.Extensions.end())
        format = &f;
    std::error_code ec;
    const double mb = fs::file_size(file, ec) / 1e6;
    std::printf("%s (%.1f MB)\n", file.filename().c_str(), mb);
    if (!format) {
      std::printf("  no module opens %s files\n\n", ext.c_str());
      ++failures;
      continue;
    }
    std::fflush(stdout);
    std::map<std::string, std::string> row = {{"file", file.filename().string()},
                                              {"format", format->Name},
                                              {"megabytes", std::to_string(mb)}};
    auto view = InChild(options, ViewTest, *format, file);
    std::vector<std::pair<std::string, std::string>> edit;
    if (options.Edit && format->Edit && Get(view, "error") == "-")
      edit = InChild(options, EditTest, *format, file);
    for (auto *part : {&view, &edit})
      for (auto &[k, v] : *part) {
        const std::string key = (part == &edit && k == "seconds") ? "edit_seconds" : k;
        if (std::find(keys.begin(), keys.end(), key) == keys.end())
          keys.push_back(key);
        row[key] = v;
      }
    rows.push_back(row);

    auto field = [&](const char *key) { return row.count(key) ? row[key] : std::string("-"); };
    if (row.count("error")) {
      std::printf("  FAILED: %s\n\n", row["error"].c_str());
      ++failures;
      continue;
    }
    std::printf("  view   open %s ms, %s pages, first page %s ms, render avg %s ms (worst %s ms on page %s, %s pages), "
                "text %s ms, peak %s MB\n",
                field("open_ms").c_str(), field("pages").c_str(), field("first_render_ms").c_str(),
                field("render_avg_ms").c_str(), field("render_worst_ms").c_str(), field("render_worst_page").c_str(),
                field("rendered").c_str(), field("text_ms").c_str(), field("view_peak_mb").c_str());
    if (row.count("grid_avg_ms"))
      std::printf("         cells: a screen avg %s worst %s ms, find %s ms (longest step %s)\n", row["grid_avg_ms"].c_str(),
                  row["grid_worst_ms"].c_str(), row["find_ms"].c_str(), row["find_worst_step_ms"].c_str());
    if (row.count("render_failed"))
      std::printf("         %s pages failed to render\n", row["render_failed"].c_str());
    if (format->Edit && options.Edit) {
      if (row.count("edit_error")) {
        std::printf("  edit   FAILED: %s\n", row["edit_error"].c_str());
        ++failures;
      } else if (!row.count("type_avg_ms")) {
        // Pages that don't flow (a PDF): no typing to time.
        std::printf("  edit   open %s ms, save %s ms, peak %s MB\n", field("edit_open_ms").c_str(),
                    field("save_ms").c_str(), field("edit_peak_mb").c_str());
      } else {
        std::printf("  edit   open %s ms, typing avg %s ms (worst %s ms; start %s, middle %s, end %s), page render "
                    "after typing %s ms, delete %s ms, undo %s ms, save %s ms, peak %s MB\n",
                    field("edit_open_ms").c_str(), field("type_avg_ms").c_str(), field("type_worst_ms").c_str(),
                    field("type_start_avg_ms").c_str(), field("type_middle_avg_ms").c_str(),
                    field("type_end_avg_ms").c_str(), field("type_middle_render_ms").c_str(),
                    field("delete_ms").c_str(), field("undo_avg_ms").c_str(), field("save_ms").c_str(),
                    field("edit_peak_mb").c_str());
        for (const auto &[k, v] : row)
          if (k.size() > 6 && k.compare(k.size() - 6, 6, "_error") == 0 && k != "edit_error") {
            std::printf("         %s: %s\n", k.c_str(), v.c_str());
            ++failures;
          }
      }
    }
    std::printf("\n");
    std::fflush(stdout);
  }

  if (!options.Csv.empty()) {
    std::ofstream csv(options.Csv);
    for (size_t i = 0; i < keys.size(); ++i)
      csv << (i ? "," : "") << keys[i];
    csv << "\n";
    for (auto &row : rows) {
      for (size_t i = 0; i < keys.size(); ++i) {
        std::string v = row.count(keys[i]) ? row[keys[i]] : "";
        if (v.find_first_of(",\"\n") != std::string::npos) {
          std::string quoted = "\"";
          for (char c : v)
            quoted += c == '"' ? std::string("\"\"") : std::string(1, c);
          v = quoted + "\"";
        }
        csv << (i ? "," : "") << v;
      }
      csv << "\n";
    }
    std::printf("Results written to %s\n", options.Csv.c_str());
  }
  std::printf("%zu files, %d problems\n", files.size(), failures);
  return failures ? 1 : 0;
}
