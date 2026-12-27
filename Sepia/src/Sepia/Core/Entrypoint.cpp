#include "Ferret/Core/Application.h"
#include "Ferret/Core/Entrypoint.h"
#include "Sepia/Core/SingleInstance.h"
#include "Sepia/Layer/SepiaLayer.h"
#include "imgui.h"

#ifdef __GLIBC__
#include <malloc.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <system_error>

// Raised with each release, and tagged v<this> in git.
static const char *Version = "0.1.0";

static const char *Usage =
    "Usage: sepia [options] [files...]\n"
    "\n"
    "Opens each file in a tab. If the app is already running, the files\n"
    "open in its window.\n"
    "\n"
    "  --new          Start a new document from a template\n"
    "  --new-window   Start another copy of the app, in a window of its own\n"
    "  --version      Show which version this is\n"
    "  --help         Show this\n";

// The app was called DocumentViewer, and kept its settings, notes,
// signatures and recovery files in ~/.config/DocumentViewer. They move to
// Sepia's folder the first time it starts, unless it already has one.
static void MoveOldSettings() {
  std::filesystem::path config;
  if (const char *xdg = std::getenv("XDG_CONFIG_HOME");
      xdg && std::filesystem::path(xdg).is_absolute())
    config = xdg;
  else if (const char *home = std::getenv("HOME");
           home && std::filesystem::path(home).is_absolute())
    config = std::filesystem::path(home) / ".config";
  else
    return;
  const std::filesystem::path from = config / "DocumentViewer";
  const std::filesystem::path to = config / "Sepia";
  std::error_code ec;
  if (std::filesystem::exists(to, ec) || !std::filesystem::is_directory(from, ec))
    return;
  std::filesystem::rename(from, to, ec);
  if (ec)
    std::fprintf(stderr, "sepia: couldn't move %s to %s: %s\n",
                 from.c_str(), to.c_str(), ec.message().c_str());
}

Ferret::Application *Ferret::CreateApplication(int argc, char **argv) {
#ifdef __GLIBC__
  // Big blocks (rendered pages, pictures) get memory of their own, given
  // back as soon as they're freed. Left to itself, glibc raises this limit
  // after the first few are freed, and serves the rest from the heaps of
  // the threads that render them, which keep it when the document closes.
  mallopt(M_MMAP_THRESHOLD, 128 * 1024);
#endif
  // What to do at start, as the requests a running copy would be sent.
  std::vector<std::string> requests;
  bool newWindow = false;
  for (int i = 1; i < argc; ++i) {
    const char *arg = argv[i];
    if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
      std::fputs(Usage, stdout);
      std::exit(0);
    } else if (std::strcmp(arg, "--version") == 0) {
      std::printf("Sepia %s\n", Version);
      std::exit(0);
    } else if (std::strcmp(arg, "--new-window") == 0) {
      newWindow = true;
    } else if (std::strcmp(arg, "--new") == 0) {
      requests.push_back("new");
    } else if (arg[0] == '-' && arg[1] == '-') {
      std::fprintf(stderr, "sepia: unknown option %s\n\n%s", arg, Usage);
      std::exit(2);
    } else {
      // Absolute: the running copy has its own working folder.
      std::error_code ec;
      std::filesystem::path path = std::filesystem::absolute(arg, ec);
      requests.push_back("open " + (ec ? std::string(arg) : path.string()));
    }
  }
  // Already running: it does them, and this copy goes.
  if (!newWindow) {
    std::vector<std::string> forwarded = requests;
    forwarded.push_back("activate");
    if (Sepia::SingleInstance::Forward(forwarded))
      std::exit(0);
  }

  MoveOldSettings();
  Ferret::ApplicationSpecifications spec;
  spec.Title = "Sepia";
  // The desktop entry's name, which the desktop finds the icon by
  spec.AppID = "io.github.anythingsoup01.Sepia";
  // Settings and the window layout are saved in ~/.config/Sepia
  spec.SettingsFolder = "Sepia";
  // Closing the window asks the layer, which may need to save first.
  spec.ClientControlsExitEvent = true;
  // A document only changes when something happens to it: the window is
  // drawn when asked (see Core/Frames.h), not all the time.
  spec.ClientControlsRender = true;

  Ferret::Application *app = new Ferret::Application(spec);

  SepiaLayer *layer = new SepiaLayer(std::move(requests));
  app->PushLayer(layer);
  app->SetMenubarCallback([layer]() {
    if (ImGui::BeginMenu("File")) {
      // With a document open, another of its kind; otherwise the templates.
      if (ImGui::MenuItem("New", "Ctrl+N"))
        layer->RequestNew();
      if (ImGui::MenuItem("New from Template...", "Ctrl+Shift+N"))
        layer->ShowTemplates();
      if (ImGui::MenuItem("Combine Files..."))
        layer->RequestCombine();
      ImGui::Separator();
      if (ImGui::MenuItem("Open...", "Ctrl+O"))
        layer->RequestOpenDialog();
      const auto &recent = layer->GetRecent().GetEntries();
      if (ImGui::BeginMenu("Open Recent", !recent.empty())) {
        for (size_t i = 0; i < recent.size() && i < 10; ++i) {
          std::string label = recent[i].Path.filename().string() + "##" +
                              std::to_string(i);
          if (ImGui::MenuItem(label.c_str()))
            layer->RequestOpen(recent[i].Path);
          ImGui::SetItemTooltip("%s", recent[i].Path.string().c_str());
        }
        ImGui::EndMenu();
      }
      if (ImGui::MenuItem("Save", "Ctrl+S", false,
                          layer->IsEditMode() &&
                              (layer->IsModified() || layer->IsUntitled())))
        layer->Save();
      if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S", false,
                          layer->IsEditMode()))
        layer->RequestSaveAs();
      ImGui::MenuItem("Autosave", nullptr, &layer->AutosaveEnabled());
      ImGui::SetItemTooltip("Keep a copy of documents being edited as they "
                            "change, to recover them if the app closes "
                            "without saving");
      if (ImGui::MenuItem("Export...", "Ctrl+Shift+E", false,
                          layer->HasDocument() && !layer->GetView().IsExporting()))
        layer->RequestExport();
      if (ImGui::MenuItem("Print...", "Ctrl+P", false, layer->HasDocument()))
        layer->RequestPrint();
      ImGui::Separator();
      if (ImGui::MenuItem("Close", "Ctrl+W", false, layer->HasDocument()))
        layer->RequestClose();
      ImGui::Separator();
      if (ImGui::MenuItem("Exit"))
        layer->RequestExit();

      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
      Sepia::DocumentView &view = layer->GetView();
      if (ImGui::MenuItem("Undo", "Ctrl+Z", false, view.CanUndo()))
        view.Undo();
      if (ImGui::MenuItem("Redo", "Ctrl+Y", false, view.CanRedo()))
        view.Redo();
      ImGui::Separator();
      if (ImGui::MenuItem("Copy", "Ctrl+C", false, view.HasTextSelection()))
        view.CopySelection();
      if (ImGui::MenuItem(view.HasGrid() ? "Select All" : "Select All on Page", "Ctrl+A", false,
                          view.HasDocument() && (!view.IsEditing() || view.HasGrid())))
        view.SelectAllText();
      if (ImGui::MenuItem("Find...", "Ctrl+F", false, view.HasDocument()))
        view.OpenFind();
      if (ImGui::MenuItem("Find Next", "Ctrl+G", false, view.HasDocument()))
        view.FindNext(false);
      if (ImGui::MenuItem("Find Previous", "Ctrl+Shift+G", false,
                          view.HasDocument()))
        view.FindNext(true);
      ImGui::Separator();
      // Reopens the document with its edit module, or back with the viewer.
      if (ImGui::MenuItem("Edit Mode", "Ctrl+E", layer->IsEditMode(),
                          layer->CanEditDocument() && !layer->IsUntitled()))
        layer->RequestEditMode(!layer->IsEditMode());
      using Sepia::EditTool;
      if (ImGui::MenuItem("Select", "V", view.GetTool() == EditTool::Select,
                          view.HasTool(EditTool::Select)))
        view.SetTool(EditTool::Select);
      if (ImGui::MenuItem("Highlight", "H",
                          view.GetTool() == EditTool::Highlight,
                          view.HasTool(EditTool::Highlight)))
        view.SetTool(EditTool::Highlight);
      if (ImGui::MenuItem("Note", "N", view.GetTool() == EditTool::Note,
                          view.HasTool(EditTool::Note)))
        view.SetTool(EditTool::Note);
      if (ImGui::MenuItem("Text", "T", view.GetTool() == EditTool::Text,
                          view.HasTool(EditTool::Text)))
        view.SetTool(EditTool::Text);
      if (ImGui::MenuItem("Picture", "I", view.GetTool() == EditTool::Image,
                          view.HasTool(EditTool::Image)))
        view.SetTool(EditTool::Image);
      if (ImGui::MenuItem("Sign...", nullptr,
                          view.GetTool() == EditTool::Signature,
                          view.HasTool(EditTool::Signature)))
        view.OpenSignatures();
      if (ImGui::BeginMenu("Redact", view.HasTool(EditTool::RedactArea))) {
        if (ImGui::MenuItem("Mark Text", nullptr,
                            view.GetTool() == EditTool::RedactText))
          view.SetTool(EditTool::RedactText);
        if (ImGui::MenuItem("Mark Area", nullptr,
                            view.GetTool() == EditTool::RedactArea))
          view.SetTool(EditTool::RedactArea);
        if (ImGui::MenuItem("Find and Mark...", "Ctrl+F"))
          view.OpenFind();
        ImGui::Separator();
        if (ImGui::MenuItem("Apply Redactions...", nullptr, false,
                            view.GetRedactionCount() > 0))
          view.OpenApplyRedactions();
        ImGui::EndMenu();
      }
      if (ImGui::MenuItem("Recognize Text...", nullptr, false,
                          view.CanRecognizeText() && !view.IsRecognizing()))
        view.OpenRecognizeText();
      ImGui::Separator();
      // On the pages selected in the sidebar, or the current page.
      if (view.HasSlides()) {
        if (ImGui::BeginMenu("Slides", view.CanEditPages())) {
          if (ImGui::MenuItem("New Slide", "Ctrl+M"))
            view.NewSlide();
          if (ImGui::BeginMenu("New Slide with Layout")) {
            view.DrawLayoutMenu();
            ImGui::EndMenu();
          }
          if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
            view.DuplicatePages();
          if (ImGui::MenuItem("Delete", nullptr, false, view.GetPageCount() > 1))
            view.DeletePages();
          ImGui::Separator();
          if (ImGui::MenuItem("Extract Slides..."))
            view.ExtractPages();
          if (ImGui::MenuItem("Split Presentation..."))
            view.OpenSplit();
          ImGui::EndMenu();
        }
      } else if (ImGui::BeginMenu("Pages", view.CanEditPages())) {
        if (ImGui::MenuItem("Rotate Left"))
          view.RotatePages(-90);
        if (ImGui::MenuItem("Rotate Right"))
          view.RotatePages(90);
        if (ImGui::MenuItem("Delete"))
          view.DeletePages();
        ImGui::Separator();
        uint32_t page = view.GetCurrentPage();
        if (ImGui::MenuItem("Insert Blank Page Before"))
          view.InsertBlankPage(page);
        if (ImGui::MenuItem("Insert Blank Page After"))
          view.InsertBlankPage(page + 1);
        if (ImGui::MenuItem("Insert Pages from File..."))
          view.InsertPagesFromFile(page + 1);
        ImGui::Separator();
        if (ImGui::MenuItem("Extract Pages..."))
          view.ExtractPages();
        if (ImGui::MenuItem("Split Document..."))
          view.OpenSplit();
        ImGui::EndMenu();
      }
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
      Sepia::DocumentView &view = layer->GetView();
      bool open = view.HasDocument();
      if (ImGui::MenuItem("Zoom In", "Ctrl+=", false, open))
        view.ZoomIn();
      if (ImGui::MenuItem("Zoom Out", "Ctrl+-", false, open))
        view.ZoomOut();
      if (ImGui::MenuItem("Actual Size", "Ctrl+0", false, open))
        view.SetZoom(1.0f);
      if (ImGui::MenuItem("Fit Width", nullptr, false, open))
        view.FitWidth();
      if (ImGui::MenuItem("Fit Page", nullptr, false, open))
        view.FitPage();
      if (ImGui::MenuItem("Back", "Alt+Left", false, view.CanGoBack()))
        view.GoBack();
      ImGui::Separator();
      bool twoPages = view.GetTwoPages();
      // A spreadsheet has no pages on screen to go side by side or list.
      const bool paged = !view.HasGrid();
      if (ImGui::MenuItem("Two Pages", nullptr, &twoPages, paged))
        view.SetTwoPages(twoPages);
      bool night = view.GetNight();
      if (ImGui::MenuItem("Night Colours", nullptr, &night))
        view.SetNight(night);
      if (ImGui::MenuItem("Full Screen", "F11", layer->IsFullScreen()))
        layer->SetFullScreen(!layer->IsFullScreen());
      if (ImGui::MenuItem("Presentation", "F5", false, open))
        view.StartPresenting();
      ImGui::Separator();
      ImGui::MenuItem("Page Sidebar", "F4", &view.ShowSidebar(), paged);
      ImGui::MenuItem("Speaker Notes", nullptr, &view.ShowNotes(), open && view.HasSpeakerNotes());
      if (ImGui::MenuItem("Comments List", nullptr, false, open && paged))
        view.ShowComments();
      // While editing they're always shown.
      bool shown = view.AnnotationsShown();
      if (ImGui::MenuItem("Annotations", "Ctrl+Shift+A", &shown,
                          open && paged && !view.IsEditing()))
        view.ShowAnnotations() = shown;
      ImGui::SetItemTooltip("Highlights and notes, with what they say beside "
                            "the pages");
      ImGui::MenuItem("Performance", "F3", &layer->ShowPerformance());
      ImGui::EndMenu();
    }
  });

  return app;
}
