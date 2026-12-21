#include "DocumentViewer/Core/Frames.h"

#include "Ferret.h"

namespace DocumentViewer::Frames {

void Request(float seconds) {
  Ferret::Application::Get().RequestRender(seconds);
}

} // namespace DocumentViewer::Frames
