#include "Sepia/Core/Frames.h"

#include "Ferret.h"

namespace Sepia::Frames {

void Request(float seconds) {
  Ferret::Application::Get().RequestRender(seconds);
}

} // namespace Sepia::Frames
