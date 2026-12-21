// The toolbars, laid out like an office suite's, centred: a standard bar of
// icon buttons (file, undo, tools, pages, and the edit mode switch at the
// far right), and in edit mode a formatting bar under it (font, size,
// styles, colours, alignment).
#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/Widgets.h"

#include "DocumentCore/Fonts.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>

namespace DocumentViewer {

using DocumentCore::PageItem;
using DocumentCore::PageItemType;
using DocumentCore::TextAlign;

static constexpr float FontSizes[] = {6,  7,  8,  9,  10, 10.5f, 11, 12, 13,
                                      14, 15, 16, 18, 20, 22,    24, 26, 28,
                                      32, 36, 40, 44, 48, 54,    60, 66, 72};

void DocumentView::DrawToolbar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 4.0f));

  // The buttons are centred on the window; Edit stays at the right.
  Widgets::BeginCentered(m_ToolbarWidths[0]);
  if (Widgets::IconButton(Icons::FolderOpen, "Open a document (Ctrl+O)"))
    m_OpenRequested = true;

  if (IsEditing()) {
    Widgets::Separator();
    if (Widgets::IconButton(Icons::Undo2, "Undo (Ctrl+Z)", false, CanUndo()))
      Undo();
    ImGui::SameLine();
    if (Widgets::IconButton(Icons::Redo2, "Redo (Ctrl+Y)", false, CanRedo()))
      Redo();

    struct Tool {
      const char *Icon;
      EditTool Value;
      const char *Tooltip;
    };
    static constexpr Tool tools[] = {
        {Icons::MousePointer2, EditTool::Select,
         "Select: click to select, drag to move, double click a line of text "
         "to edit it, fill in form fields (V)"},
        {Icons::Highlighter, EditTool::Highlight,
         "Highlight: drag across text (H)"},
        {Icons::StickyNote, EditTool::Note, "Note: click to add one (N)"},
        {Icons::Type, EditTool::Text,
         "Text: click a line of the page's text to edit it, click or drag "
         "elsewhere to add a text box (T)"},
        {Icons::Image, EditTool::Image,
         "Picture: click where it should go (I)"},
    };
    Widgets::Separator();
    bool first = true;
    for (const Tool &tool : tools) {
      if (!HasTool(tool.Value))
        continue;
      if (!std::exchange(first, false))
        ImGui::SameLine();
      if (Widgets::IconButton(tool.Icon, tool.Tooltip, m_Tool == tool.Value))
        SetTool(tool.Value);
    }

    if (CanEditPages()) {
      // On the pages selected in the sidebar, or the current page.
      Widgets::Separator();
      if (Widgets::IconButton(Icons::RotateCcw, "Rotate pages left"))
        RotatePages(-90);
      ImGui::SameLine();
      if (Widgets::IconButton(Icons::RotateCw, "Rotate pages right"))
        RotatePages(90);
      ImGui::SameLine();
      if (Widgets::IconButton(Icons::FilePlus,
                              "Insert pages from another PDF, after this one"))
        InsertPagesFromFile(m_CurrentPage + 1);
      ImGui::SameLine();
      if (Widgets::IconButton(Icons::Trash2, "Delete pages"))
        DeletePages();
    }
  }
  m_ToolbarWidths[0] = Widgets::EndCentered();

  // At the right: an edit, save or load problem (shown until the next one
  // works), and the switch between viewing and editing, which reopens the
  // document with the other module.
  const std::string &error =
      !m_EditError.empty() ? m_EditError : m_Annotations.GetError();
  const char *editLabel = "Edit";
  float editWidth = ImGui::GetFontSize() * Widgets::IconScale +
                    ImGui::CalcTextSize(editLabel).x +
                    ImGui::GetStyle().FramePadding.x * 2.0f + 6.0f;
  float errorWidth =
      error.empty() ? 0.0f : ImGui::CalcTextSize("Error").x + 12.0f;
  Widgets::SameLineRightAligned(editWidth + errorWidth);
  if (!error.empty()) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "Error");
    ImGui::SetItemTooltip("%s", error.c_str());
    ImGui::SameLine(0.0f, 12.0f);
  }
  const char *editTooltip =
      IsEditing()       ? "Back to viewing: reopens the document read only "
                          "(Ctrl+E)"
      : m_EditAvailable ? "Reopen the document for editing (Ctrl+E)"
                        : "This kind of document can't be edited";
  if (Widgets::IconLabelButton(Icons::SquarePen, editLabel, editTooltip,
                               IsEditing(), IsEditing() || m_EditAvailable))
    m_EditRequest = !IsEditing();

  if (IsEditing()) {
    Widgets::BeginCentered(m_ToolbarWidths[1]);
    DrawFormattingBar();
    m_ToolbarWidths[1] = Widgets::EndCentered();
  }

  ImGui::PopStyleVar(2);
}

// Toggles and alignment for text, as in office suites; Ctrl+E (centre
// there) is the edit mode switch here. Global, so they also work while
// typing in a text box.
void DocumentView::HandleTextShortcuts() {
  if (!CanAddItems() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    return;
  DocumentCore::TextStyle style = CurrentTextStyle();
  const DocumentCore::TextStyle before = style;
  auto pressed = [](ImGuiKey key) {
    return ImGui::Shortcut(ImGuiMod_Ctrl | key, ImGuiInputFlags_RouteGlobal);
  };
  if (pressed(ImGuiKey_B))
    style.Bold = !style.Bold;
  if (pressed(ImGuiKey_I))
    style.Italic = !style.Italic;
  if (pressed(ImGuiKey_U))
    style.Underline = !style.Underline;
  if (pressed(ImGuiKey_L))
    style.Align = TextAlign::Left;
  if (pressed(ImGuiKey_R))
    style.Align = TextAlign::Right;
  if (pressed(ImGuiKey_J))
    style.Align = TextAlign::Justify;
  if (!(style == before))
    SetTextStyle(style);
}

// The font list: every installed family, filtered by what's typed.
bool DocumentView::DrawFontList(std::string &font) {
  bool changed = false;
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
  ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                      ImVec2(FLT_MAX, ImGui::GetFontSize() * 24.0f));
  if (ImGui::BeginCombo("##font", font.c_str(), ImGuiComboFlags_HeightLargest)) {
    if (ImGui::IsWindowAppearing()) {
      m_FontFilter[0] = '\0';
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##font-filter", "Search fonts", m_FontFilter,
                             sizeof(m_FontFilter));
    std::string filter = m_FontFilter;
    std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);
    std::vector<const std::string *> shown;
    for (const std::string &family : DocumentCore::Fonts::ListFamilies()) {
      if (!filter.empty()) {
        std::string lower = family;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower.find(filter) == std::string::npos)
          continue;
      }
      shown.push_back(&family);
    }
    // Enter takes the first match.
    if (!shown.empty() && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
      font = *shown.front();
      changed = true;
      ImGui::CloseCurrentPopup();
    }
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step())
      for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
        const bool current = *shown[i] == font;
        if (ImGui::Selectable(shown[i]->c_str(), current)) {
          font = *shown[i];
          changed = true;
        }
        if (current && ImGui::IsWindowAppearing())
          ImGui::SetScrollHereY();
      }
    if (shown.empty())
      ImGui::TextDisabled("No fonts match");
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("Font");
  return changed;
}

void DocumentView::DrawFormattingBar() {
  DocumentCore::TextStyle style = CurrentTextStyle();
  const DocumentCore::TextStyle before = style;
  const bool text = CanAddItems();

  ImGui::BeginDisabled(!text);
  DrawFontList(style.Font);

  // Size: typed, or picked from the list.
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.2f);
  float typed = style.Size;
  ImGui::InputFloat("##size", &typed, 0.0f, 0.0f, "%g");
  if (ImGui::IsItemDeactivatedAfterEdit())
    style.Size = std::clamp(typed, 1.0f, 500.0f);
  ImGui::SetItemTooltip("Font size, in points");
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  if (ImGui::ArrowButton("##sizes", ImGuiDir_Down))
    ImGui::OpenPopup("##size-list");
  ImGui::PopStyleColor();
  if (ImGui::BeginPopup("##size-list")) {
    for (float option : FontSizes) {
      char label[16];
      std::snprintf(label, sizeof(label), "%g", option);
      if (ImGui::Selectable(label, option == style.Size))
        style.Size = option;
    }
    ImGui::EndPopup();
  }

  Widgets::Separator();
  if (Widgets::IconButton(Icons::Bold, "Bold (Ctrl+B)", style.Bold))
    style.Bold = !style.Bold;
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Italic, "Italic (Ctrl+I)", style.Italic))
    style.Italic = !style.Italic;
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Underline, "Underline (Ctrl+U)",
                          style.Underline))
    style.Underline = !style.Underline;
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Strikethrough, "Strikethrough",
                          style.Strikethrough))
    style.Strikethrough = !style.Strikethrough;

  Widgets::Separator();
  Widgets::ColorButton("##text-color", Icons::Baseline,
                       "Font colour, for text boxes", style.Color, TextColors);
  ImGui::EndDisabled();

  ImGui::SameLine(0.0f, 4.0f);
  ImGui::BeginDisabled(!m_Annotations.CanEdit());
  uint32_t highlight = m_Color;
  if (Widgets::ColorButton("##highlight-color", Icons::Highlighter,
                           "Highlighting colour, for highlights and notes",
                           highlight, AnnotationColors))
    SetColor(highlight);
  ImGui::EndDisabled();

  Widgets::Separator();
  ImGui::BeginDisabled(!text);
  struct Alignment {
    const char *Icon;
    TextAlign Value;
    const char *Tooltip;
  };
  static constexpr Alignment alignments[] = {
      {Icons::AlignLeft, TextAlign::Left, "Align left (Ctrl+L)"},
      {Icons::AlignCenter, TextAlign::Center, "Centre"},
      {Icons::AlignRight, TextAlign::Right, "Align right (Ctrl+R)"},
      {Icons::AlignJustify, TextAlign::Justify, "Justify (Ctrl+J)"},
  };
  for (const Alignment &a : alignments) {
    if (a.Value != TextAlign::Left)
      ImGui::SameLine();
    if (Widgets::IconButton(a.Icon, a.Tooltip, style.Align == a.Value))
      style.Align = a.Value;
  }
  ImGui::EndDisabled();

  if (!(style == before))
    SetTextStyle(style);
}

} // namespace DocumentViewer
