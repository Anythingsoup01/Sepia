#pragma once

#include <imgui.h>

#include <cstdint>
#include <span>

// Toolbar pieces in the style of an office suite: flat icon buttons that
// light up on hover and stay framed while on, thin separators, and colour
// buttons with a drop down palette.
namespace DocumentViewer::Widgets {

// Icons are drawn this much larger than text.
inline constexpr float IconScale = 1.35f;
// Frame padding for toolbars and the status bar.
inline constexpr ImVec2 ToolbarPadding(6.0f, 5.0f);
// Between the rightmost controls and the window edge.
inline constexpr float EdgePadding = 8.0f;

// Puts the next items, width wide, at the right of the line, EdgePadding
// from the edge, or just after the last item if there's no room.
void SameLineRightAligned(float width);
// Items between these are centred on the line, by their width as last
// drawn (pass what EndCentered returned last frame; 0 the first time).
void BeginCentered(float lastWidth);
float EndCentered();

// A square icon button. on frames it as switched on. Returns true when
// clicked. Disabled buttons are dimmed and never clicked.
bool IconButton(const char *icon, const char *tooltip, bool on = false,
                bool enabled = true);
// An icon followed by a label, for a button that needs words ("Edit").
bool IconLabelButton(const char *icon, const char *label, const char *tooltip,
                     bool on = false, bool enabled = true);
// A thin vertical line between groups, on the same line.
void Separator();
// A section's tab, a word that's underlined while chosen. True when clicked.
bool Tab(const char *label, bool active, float padding = -1.0f);
// An icon over a bar of the current colour, with an arrow opening a palette
// of colors. Returns true, with color set, when one is picked.
bool ColorButton(const char *id, const char *icon, const char *tooltip,
                 uint32_t &color, std::span<const uint32_t> colors);

ImU32 ToImColor(uint32_t rgb, uint8_t alpha = 255);

} // namespace DocumentViewer::Widgets
