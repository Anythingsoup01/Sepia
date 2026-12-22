#include "Sepia/UI/Widgets.h"
#include "Sepia/UI/IconFont.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace Sepia::Widgets {

ImU32 ToImColor(uint32_t rgb, uint8_t alpha) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha);
}

// Draws an icon centred on centre by its outline, not by the text line it
// would sit on: icon fonts place glyphs anywhere in the line. Returns its
// width.
static float DrawIcon(ImDrawList *draw, const char *icon, float size,
                      ImVec2 centre, ImU32 color) {
  ImFont *font = ImGui::GetFont();
  unsigned int c = 0;
  ImTextCharFromUtf8(&c, icon, nullptr);
  ImFontBaked *baked = font->GetFontBaked(size);
  const ImFontGlyph *glyph = baked ? baked->FindGlyph(static_cast<ImWchar>(c))
                                   : nullptr;
  if (!glyph) {
    draw->AddText(font, size, centre, color, icon);
    return 0.0f;
  }
  ImVec2 at(centre.x - (glyph->X0 + glyph->X1) * 0.5f,
            centre.y - (glyph->Y0 + glyph->Y1) * 0.5f);
  draw->AddText(font, size, ImVec2(IM_ROUND(at.x), IM_ROUND(at.y)), color,
                icon);
  return glyph->X1 - glyph->X0;
}

static void Tooltip(const char *tooltip) {
  if (tooltip && *tooltip)
    ImGui::SetItemTooltip("%s", tooltip);
}

bool IconButton(const char *icon, const char *tooltip, bool on, bool enabled) {
  const float side = ImGui::GetFrameHeight();
  ImGui::BeginDisabled(!enabled);
  ImGui::PushID(icon);
  ImGui::PushID(tooltip);
  bool pressed = ImGui::InvisibleButton("##icon", ImVec2(side, side));
  ImGui::PopID();
  ImGui::PopID();
  ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
  ImU32 fill = held      ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
               : hovered ? ImGui::GetColorU32(ImGuiCol_ButtonHovered, 0.7f)
               : on      ? ImGui::GetColorU32(ImGuiCol_ButtonActive, 0.6f)
                         : 0;
  if (fill)
    draw->AddRectFilled(min, max, fill, 3.0f);
  if (on)
    draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_ButtonActive), 3.0f);
  // The icon, centred, larger than text.
  DrawIcon(draw, icon, ImGui::GetFontSize() * IconScale,
           ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f),
           ImGui::GetColorU32(ImGuiCol_Text));
  ImGui::EndDisabled();
  Tooltip(tooltip);
  return pressed && enabled;
}

bool IconLabelButton(const char *icon, const char *label, const char *tooltip,
                     bool on, bool enabled) {
  const float height = ImGui::GetFrameHeight();
  const float iconSize = ImGui::GetFontSize() * IconScale;
  const float iconBox = iconSize; // Square room for the icon
  ImVec2 labelExtent = ImGui::CalcTextSize(label);
  const float pad = ImGui::GetStyle().FramePadding.x;
  const float gap = 4.0f;
  ImVec2 size(pad * 2.0f + iconBox + gap + labelExtent.x, height);

  ImGui::BeginDisabled(!enabled);
  ImGui::PushID(label);
  bool pressed = ImGui::InvisibleButton("##icon-label", size);
  ImGui::PopID();
  ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
  ImU32 fill = held      ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
               : hovered ? ImGui::GetColorU32(ImGuiCol_ButtonHovered, 0.7f)
               : on      ? ImGui::GetColorU32(ImGuiCol_ButtonActive, 0.6f)
                         : 0;
  if (fill)
    draw->AddRectFilled(min, max, fill, 3.0f);
  if (on)
    draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_ButtonActive), 3.0f);
  ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  DrawIcon(draw, icon, iconSize,
           ImVec2(min.x + pad + iconBox * 0.5f, (min.y + max.y) * 0.5f), text);
  draw->AddText(ImVec2(min.x + pad + iconBox + gap,
                       min.y + (height - labelExtent.y) * 0.5f),
                text, label);
  ImGui::EndDisabled();
  Tooltip(tooltip);
  return pressed && enabled;
}

bool Tab(const char *label, bool active, float padding) {
  const ImVec2 text = ImGui::CalcTextSize(label);
  if (padding < 0.0f)
    padding = ImGui::GetFontSize() * 0.9f;
  const ImVec2 size(text.x + padding * 2.0f, ImGui::GetFrameHeight());
  const bool clicked = ImGui::InvisibleButton(label, size);
  const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  if (ImGui::IsItemHovered() || ImGui::IsItemActive())
    draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_ButtonHovered, 0.6f),
                        4.0f);
  draw->AddText(ImVec2(std::round(min.x + padding),
                       std::round(min.y + (size.y - text.y) * 0.5f)),
                ImGui::GetColorU32(active ? ImGuiCol_Text : ImGuiCol_TextDisabled),
                label);
  if (active) {
    const float thickness = 2.0f;
    draw->AddRectFilled(ImVec2(min.x + padding * 0.5f, max.y - thickness),
                        ImVec2(max.x - padding * 0.5f, max.y),
                        ImGui::GetColorU32(ImGuiCol_CheckMark), 1.0f);
  }
  return clicked;
}

void BeginCentered(float lastWidth) {
  float start = ImGui::GetCursorPosX();
  float room = ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(start + std::max(0.0f, (room - lastWidth) * 0.5f));
  ImGui::BeginGroup();
}

float EndCentered() {
  ImGui::EndGroup();
  return ImGui::GetItemRectSize().x;
}

void SameLineRightAligned(float width) {
  ImGui::SameLine(0.0f, 0.0f);
  float gap = ImGui::GetContentRegionAvail().x - width - EdgePadding;
  ImGui::SameLine(0.0f, std::max(gap, 24.0f));
}

void Separator() {
  ImGui::SameLine(0.0f, 6.0f);
  const float height = ImGui::GetFrameHeight();
  ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddLine(
      ImVec2(at.x, at.y + height * 0.15f), ImVec2(at.x, at.y + height * 0.85f),
      ImGui::GetColorU32(ImGuiCol_Separator));
  ImGui::Dummy(ImVec2(1.0f, height));
  ImGui::SameLine(0.0f, 6.0f);
}

bool ColorButton(const char *id, const char *icon, const char *tooltip,
                 uint32_t &color, std::span<const uint32_t> colors,
                 const char *noneLabel, bool *none) {
  ImGui::PushID(id);
  const float side = ImGui::GetFrameHeight();
  bool picked = false;
  if (none)
    *none = false;

  // The icon with the colour as a bar under it, like an office suite's font
  // colour button: clicking it applies the shown colour again.
  bool apply = IconButton(icon, tooltip);
  ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
  float inset = side * 0.2f;
  ImGui::GetWindowDrawList()->AddRectFilled(
      ImVec2(min.x + inset, max.y - side * 0.16f),
      ImVec2(max.x - inset, max.y - side * 0.06f), ToImColor(color));
  if (apply)
    picked = true;

  // The arrow opens the palette.
  ImGui::SameLine(0.0f, 0.0f);
  bool open = ImGui::InvisibleButton("##arrow", ImVec2(side * 0.6f, side));
  {
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList *draw = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
      draw->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_ButtonHovered, 0.7f),
                          3.0f);
    DrawIcon(draw, Icons::ChevronDown, ImGui::GetFontSize() * 0.9f,
             ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f),
             ImGui::GetColorU32(ImGuiCol_Text));
  }
  if (open)
    ImGui::OpenPopup("##palette");
  if (ImGui::BeginPopup("##palette")) {
    if (noneLabel) {
      if (ImGui::Selectable(noneLabel)) {
        if (none)
          *none = true;
        picked = true;
        ImGui::CloseCurrentPopup();
      }
      ImGui::Separator();
    }
    int column = 0;
    for (uint32_t c : colors) {
      ImGui::PushID(static_cast<int>(c));
      if (column++ % 6 != 0)
        ImGui::SameLine(0.0f, 4.0f);
      ImVec4 value = ImGui::ColorConvertU32ToFloat4(ToImColor(c));
      if (ImGui::ColorButton("##swatch", value,
                             ImGuiColorEditFlags_NoTooltip |
                                 ImGuiColorEditFlags_NoDragDrop,
                             ImVec2(side, side))) {
        color = c;
        picked = true;
        ImGui::CloseCurrentPopup();
      }
      if (c == color)
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(),
                                            ImGui::GetItemRectMax(),
                                            IM_COL32(255, 255, 255, 255), 0.0f,
                                            0, 2.0f);
      ImGui::PopID();
    }
    ImGui::EndPopup();
  }
  ImGui::PopID();
  return picked;
}

} // namespace Sepia::Widgets
