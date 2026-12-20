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
