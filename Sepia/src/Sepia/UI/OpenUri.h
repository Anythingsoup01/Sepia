#pragma once

#include <string>

namespace Sepia {

// Web and mail addresses open in the user's browser or mail app; anything
// else a PDF might link to (files, scripts) is left alone.
bool OpenUri(const std::string &uri);

} // namespace Sepia
