#include "DocumentViewerLayer.h"
#include "Ferret.h"
#include "imgui.h"

namespace Ferret {

void DocumentViewerLayer::OnAttach() {
  m_ShowDemo = Application::Get().GetSettings().Get("show-demo", true);
}

void DocumentViewerLayer::OnUpdate(float deltaTime) { m_DeltaTime = deltaTime; }

void DocumentViewerLayer::OnUIRender() {
  ImGui::Begin("##MAINPAGE");
  {
    ImGui::Text("Welcome to Ferret");
    ImGui::Text("Frame time: %.2f ms", m_DeltaTime * 1000.0f);

    // Saved when the app closes, and read again in OnAttach
    if (ImGui::Checkbox("Show the ImGui demo", &m_ShowDemo))
      Application::Get().GetSettings().Set("show-demo", m_ShowDemo);

    ImGui::End();
  }

  if (m_ShowDemo)
    ImGui::ShowDemoWindow();
}

void DocumentViewerLayer::OnEvent(Event &e) {
  EventDispatcher dispatcher(e);

  dispatcher.Dispatch<KeyPressedEvent>(
      BIND_EVENT_FN(DocumentViewerLayer::OnKeyPressedEvent));
}

bool DocumentViewerLayer::OnKeyPressedEvent(KeyPressedEvent &e) {
  bool ctrl = Input::IsKeyPressed(KeyCode::RightControl) ||
              Input::IsKeyPressed(KeyCode::LeftControl);

  switch (e.GetKeyCode()) {
  case KeyCode::C: {
    if (ctrl)
      FE_CLI_INFO("Ctrl + C Pressed");
    else
      FE_CLI_INFO("C Pressed");
    break;
  }
  default:
    break;
  }
  return false;
}

void DocumentViewerLayer::LogExample() { FE_CLI_INFO("Logging from MenuBar"); }
} // namespace Ferret
