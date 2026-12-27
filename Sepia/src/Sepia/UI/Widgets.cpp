#include "Sepia/UI/Widgets.h"
#include "Ferret.h"
#include <cstdio>
#include <cctype>
#include <vector>
#include <sstream>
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

// A general palette, as office suites and editors offer: greys, bright
// colours, then lighter and darker tints of each.
static constexpr uint32_t GeneralColors[] = {
    0x000000, 0x434343, 0x666666, 0x999999, 0xB7B7B7, 0xCCCCCC, 0xD9D9D9, 0xEFEFEF, 0xF3F3F3, 0xFFFFFF,
    0x980000, 0xFF0000, 0xFF9900, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x4A86E8, 0x0000FF, 0x9900FF, 0xFF00FF,
    0xE6B8AF, 0xF4CCCC, 0xFCE5CD, 0xFFF2CC, 0xD9EAD3, 0xD0E0E3, 0xC9DAF8, 0xCFE2F3, 0xD9D2E9, 0xEAD1DC,
    0xDD7E6B, 0xEA9999, 0xF9CB9C, 0xFFE599, 0xB6D7A8, 0xA2C4C9, 0xA4C2F4, 0x9FC5E8, 0xB4A7D6, 0xD5A6BD,
    0xCC4125, 0xE06666, 0xF6B26B, 0xFFD966, 0x93C47D, 0x76A5AF, 0x6D9EEB, 0x6FA8DC, 0x8E7CC3, 0xC27BA0,
    0xA61C00, 0xCC0000, 0xE69138, 0xF1C232, 0x6AA84F, 0x45818E, 0x3C78D8, 0x3D85C6, 0x674EA7, 0xA64D79,
    0x85200C, 0x990000, 0xB45F06, 0xBF9000, 0x38761D, 0x134F5C, 0x1155CC, 0x0B5394, 0x351C75, 0x741B47,
};
static constexpr int PaletteColumns = 10;
static constexpr size_t RecentKept = PaletteColumns;

// Colours picked lately with a button, newest first, kept in the settings
// (one list for each button, so text and highlight colours stay apart).
static std::string RecentKey(const char *id) {
  std::string key = "recent-colors-";
  for (const char *c = id; *c; ++c)
    if (std::isalnum(static_cast<unsigned char>(*c)) || *c == '-')
      key += *c;
  return key;
}

static std::vector<uint32_t> RecentColors(const char *id) {
  std::vector<uint32_t> out;
  const std::string text =
      Ferret::Application::Get().GetSettings().Get<std::string>(RecentKey(id), "");
  std::stringstream in(text);
  std::string item;
  while (std::getline(in, item, ',') && out.size() < RecentKept)
    if (!item.empty())
      out.push_back(static_cast<uint32_t>(std::stoul(item, nullptr, 16)) & 0xFFFFFF);
  return out;
}

static void RememberColor(const char *id, uint32_t color) {
  std::vector<uint32_t> recent = RecentColors(id);
  recent.erase(std::remove(recent.begin(), recent.end(), color), recent.end());
  recent.insert(recent.begin(), color);
  if (recent.size() > RecentKept)
    recent.resize(RecentKept);
  std::string text;
  char hex[8];
  for (uint32_t c : recent) {
    std::snprintf(hex, sizeof hex, "%06X", c);
    text += (text.empty() ? "" : ",") + std::string(hex);
  }
  Ferret::Application::Get().GetSettings().Set<std::string>(RecentKey(id), text);
}

// One row (or rows) of swatches. True, with color set, when one is clicked.
static bool Swatches(std::span<const uint32_t> colors, uint32_t &color, float side) {
  bool picked = false;
  int column = 0;
  for (uint32_t c : colors) {
    ImGui::PushID(static_cast<int>(c));
    if (column++ % PaletteColumns != 0)
      ImGui::SameLine(0.0f, 3.0f);
    const ImVec4 value = ImGui::ColorConvertU32ToFloat4(ToImColor(c));
    char tip[16];
    std::snprintf(tip, sizeof tip, "#%06X", c);
    if (ImGui::ColorButton("##swatch", value,
                           ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                           ImVec2(side, side))) {
      color = c;
      picked = true;
    }
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s", tip);
    if (c == color)
      ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                          IM_COL32(255, 255, 255, 255), 0.0f, 0, 2.0f);
    ImGui::PopID();
  }
  return picked;
}

// What the palette pop-up holds: no colour, the general palette, the
// caller's own (standard) colours, recent ones, and a picker for any other.
static bool PaletteContents(const char *id, uint32_t &color, std::span<const uint32_t> colors,
                            const char *noneLabel, bool *none, const char *colorsLabel = "Standard") {
  const float side = ImGui::GetFrameHeight() * 0.8f;
  bool picked = false;
  if (noneLabel) {
    if (ImGui::Selectable(noneLabel)) {
      if (none)
        *none = true;
      ImGui::CloseCurrentPopup();
      return true;
    }
    ImGui::Separator();
  }
  uint32_t chosen = color;
  ImGui::PushID("general");
  picked |= Swatches(GeneralColors, chosen, side);
  ImGui::PopID();
  if (!colors.empty()) {
    ImGui::Spacing();
    ImGui::TextDisabled("%s", colorsLabel);
    ImGui::PushID("standard");
    picked |= Swatches(colors, chosen, side);
    ImGui::PopID();
  }
  const std::vector<uint32_t> recent = RecentColors(id);
  if (!recent.empty()) {
    ImGui::Spacing();
    ImGui::TextDisabled("Recent");
    ImGui::PushID("recent");
    picked |= Swatches(recent, chosen, side);
    ImGui::PopID();
  }
  // Any colour: a picker, applied with its button so dragging through it
  // doesn't change the text at every step.
  ImGui::Spacing();
  ImGuiStorage *storage = ImGui::GetStateStorage();
  const ImGuiID customId = ImGui::GetID("##custom-open");
  bool custom = storage->GetBool(customId, false);
  if (!custom) {
    if (ImGui::Selectable("Custom colour...", false, ImGuiSelectableFlags_NoAutoClosePopups))
      storage->SetBool(customId, custom = true);
  }
  if (custom) {
    static ImVec4 value;
    static ImGuiID valueFor = 0;
    if (valueFor != customId) {
      value = ImGui::ColorConvertU32ToFloat4(ToImColor(color));
      valueFor = customId;
    }
    ImGui::SetNextItemWidth(side * PaletteColumns + 3.0f * (PaletteColumns - 1));
    ImGui::ColorPicker3("##picker", &value.x,
                        ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_DisplayHex |
                            ImGuiColorEditFlags_NoAlpha);
    if (ImGui::Button("Apply")) {
      const ImU32 packed = ImGui::ColorConvertFloat4ToU32(value);
      // ImU32 is ABGR; colours here are 0xRRGGBB.
      chosen = ((packed & 0xFF) << 16) | (packed & 0xFF00) | ((packed >> 16) & 0xFF);
      picked = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Back")) {
      storage->SetBool(customId, false);
      valueFor = 0;
    }
  }
  if (picked) {
    color = chosen;
    if (none)
      *none = false;
    RememberColor(id, color);
    storage->SetBool(customId, false);
    ImGui::CloseCurrentPopup();
  }
  return picked;
}

bool ColorButton(const char *id, const char *icon, const char *tooltip,
                 uint32_t &color, std::span<const uint32_t> colors,
                 const char *noneLabel, bool *none, const char *colorsLabel) {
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
    if (PaletteContents(id, color, colors, noneLabel, none, colorsLabel))
      picked = true;
    ImGui::EndPopup();
  }
  ImGui::PopID();
  return picked;
}

} // namespace Sepia::Widgets
