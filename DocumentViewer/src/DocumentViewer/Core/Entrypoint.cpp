#include "Ferret/Core/Application.h"
#include "Ferret/Core/Entrypoint.h"
#include "DocumentViewer/Layer/DocumentViewerLayer.h"
#include "imgui.h"

Ferret::Application *Ferret::CreateApplication(int argc, char **argv) {
  Ferret::ApplicationSpecifications spec;
  spec.Title = "DocumentViewer";
  // Settings and the window layout are saved in ~/.config/DocumentViewer
  spec.AppID = "DocumentViewer";
  // Closing the window asks the layer, which may need to save first.
  spec.ClientControlsExitEvent = true;

  Ferret::Application *app = new Ferret::Application(spec);

  // DocumentViewer path/to/file.pdf opens the file at startup.
  std::filesystem::path startupPath = argc > 1 ? argv[1] : "";

  DocumentViewerLayer *layer = new DocumentViewerLayer(startupPath);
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
      DocumentViewer::DocumentView &view = layer->GetView();
      if (ImGui::MenuItem("Undo", "Ctrl+Z", false, view.CanUndo()))
        view.Undo();
      if (ImGui::MenuItem("Redo", "Ctrl+Y", false, view.CanRedo()))
        view.Redo();
      ImGui::Separator();
      if (ImGui::MenuItem("Copy", "Ctrl+C", false, view.HasTextSelection()))
        view.CopySelection();
      if (ImGui::MenuItem("Select All on Page", "Ctrl+A", false,
                          view.HasDocument() && !view.IsEditing()))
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
      using DocumentViewer::EditTool;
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
      if (ImGui::BeginMenu("Pages", view.CanEditPages())) {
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
      DocumentViewer::DocumentView &view = layer->GetView();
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
      if (ImGui::MenuItem("Two Pages", nullptr, &twoPages))
        view.SetTwoPages(twoPages);
      bool night = view.GetNight();
      if (ImGui::MenuItem("Night Colours", nullptr, &night))
        view.SetNight(night);
      if (ImGui::MenuItem("Full Screen", "F11", layer->IsFullScreen()))
        layer->SetFullScreen(!layer->IsFullScreen());
      if (ImGui::MenuItem("Presentation", "F5", false, open))
        view.StartPresenting();
      ImGui::Separator();
      ImGui::MenuItem("Page Sidebar", "F4", &view.ShowSidebar());
      if (ImGui::MenuItem("Comments List", nullptr, false, open))
        view.ShowComments();
      // While editing they're always shown.
      bool shown = view.AnnotationsShown();
      if (ImGui::MenuItem("Annotations", "Ctrl+Shift+A", &shown,
                          open && !view.IsEditing()))
        view.ShowAnnotations() = shown;
      ImGui::SetItemTooltip("Highlights and notes, with what they say beside "
                            "the pages");
      ImGui::MenuItem("Performance", "F3", &layer->ShowPerformance());
      ImGui::EndMenu();
    }
  });

  return app;
}
