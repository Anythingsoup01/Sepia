#include "Ferret/Core/Application.h"
#include "Ferret/Core/Entrypoint.h"
#include "DocumentViewer/Layer/DocumentViewerLayer.h"
#include "imgui.h"

Ferret::Application *Ferret::CreateApplication(int argc, char **argv) {
  Ferret::ApplicationSpecifications spec;
  spec.Title = "DocumentViewer";
  // Settings and the window layout are saved in ~/.config/DocumentViewer
  spec.AppID = "DocumentViewer";

  Ferret::Application *app = new Ferret::Application(spec);

  // DocumentViewer path/to/file.pdf opens the file at startup.
  std::filesystem::path startupPath = argc > 1 ? argv[1] : "";

  DocumentViewerLayer *layer = new DocumentViewerLayer(startupPath);
  app->PushLayer(layer);
  app->SetMenubarCallback([app, layer]() {
    if (ImGui::BeginMenu("File")) {
      if (ImGui::MenuItem("Open...", "Ctrl+O"))
        layer->RequestOpenDialog();
      if (ImGui::MenuItem("Close", "Ctrl+W", false, layer->HasDocument()))
        layer->CloseDocument();
      ImGui::Separator();
      if (ImGui::MenuItem("Exit"))
        app->OnApplicationExit();

      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
      DocumentViewer::DocumentView &view = layer->GetView();
      if (ImGui::MenuItem("Undo", "Ctrl+Z", false, view.CanUndo()))
        view.Undo();
      if (ImGui::MenuItem("Redo", "Ctrl+Y", false, view.CanRedo()))
        view.Redo();
      ImGui::Separator();
      // Reopens the document with its edit module, or back with the viewer.
      if (ImGui::MenuItem("Edit Mode", "Ctrl+E", layer->IsEditMode(),
                          layer->CanEditDocument()))
        layer->SetEditMode(!layer->IsEditMode());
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
      ImGui::Separator();
      ImGui::MenuItem("Page Sidebar", "F4", &view.ShowSidebar());
      ImGui::MenuItem("Performance", "F3", &layer->ShowPerformance());
      ImGui::EndMenu();
    }
  });

  return app;
}
