#pragma once

#include "DocumentCore/PageItem.h"

struct ImFont;

// System fonts for ImGui, so text boxes are typed in the font they'll be
// drawn in. Loaded on first use and kept; the app's own font stands in for
// characters a font hasn't got.
namespace DocumentViewer::TextFonts {

// The font for a style's family, bold and italic, or null if it can't be
// loaded (then use the default font).
ImFont *Get(const DocumentCore::TextStyle &style);

} // namespace DocumentViewer::TextFonts
