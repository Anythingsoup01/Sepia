// The toolbars, laid out like an office suite's, centred: a standard bar of
// icon buttons (file, undo, tools, pages, and the edit mode switch at the
// far right), and in edit mode a formatting bar under it (font, size,
// styles, colours, alignment).
#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace DocumentViewer {

using DocumentCore::PageItem;
using DocumentCore::PageItemType;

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
         "Select: click to select, drag to move, double click to edit text, "
         "fill in form fields (V)"},
        {Icons::Highlighter, EditTool::Highlight,
         "Highlight: drag across text (H)"},
        {Icons::StickyNote, EditTool::Note, "Note: click to add one (N)"},
        {Icons::Type, EditTool::Text,
         "Text box: click or drag to add one, click one to edit it (T)"},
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

void DocumentView::DrawFormattingBar() {
  // The style shown is the text box being typed in, else the selected one,
  // else what new text boxes get.
  const PageItem *selected = SelectedItem();
  const bool forSelected = selected && selected->Type == PageItemType::Text;
  float size = m_TextEdit    ? m_TextEdit->Item.FontSize
               : forSelected ? selected->FontSize
                             : m_TextSize;
  uint32_t textColor = m_TextEdit    ? m_TextEdit->Item.Color
                       : forSelected ? selected->Color
                                     : m_TextColor;
  const bool text = CanAddItems();

  ImGui::BeginDisabled(!text);
  // Font: only the PDF standard Helvetica until system fonts arrive.
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
  if (ImGui::BeginCombo("##font", "Helvetica")) {
    ImGui::Selectable("Helvetica", true);
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("Font");

  // Size: typed, or picked from the list.
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.2f);
  float typed = size;
  ImGui::InputFloat("##size", &typed, 0.0f, 0.0f, "%g");
  if (ImGui::IsItemDeactivatedAfterEdit())
    SetTextStyle(std::clamp(typed, 1.0f, 500.0f), textColor);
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
      if (ImGui::Selectable(label, option == size))
        SetTextStyle(option, textColor);
    }
    ImGui::EndPopup();
  }

  // Character styles and alignment arrive with system fonts.
  Widgets::Separator();
  const char *soon = "Coming with font support";
  Widgets::IconButton(Icons::Bold, soon, false, false);
  ImGui::SameLine();
  Widgets::IconButton(Icons::Italic, soon, false, false);
  ImGui::SameLine();
  Widgets::IconButton(Icons::Underline, soon, false, false);
  ImGui::SameLine();
  Widgets::IconButton(Icons::Strikethrough, soon, false, false);

  Widgets::Separator();
  if (Widgets::ColorButton("##text-color", Icons::Baseline,
                           "Font colour, for text boxes", textColor,
                           TextColors))
    SetTextStyle(size, textColor);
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
  Widgets::IconButton(Icons::AlignLeft, soon, false, false);
  ImGui::SameLine();
  Widgets::IconButton(Icons::AlignCenter, soon, false, false);
  ImGui::SameLine();
  Widgets::IconButton(Icons::AlignRight, soon, false, false);
  ImGui::SameLine();
  Widgets::IconButton(Icons::AlignJustify, soon, false, false);
}

} // namespace DocumentViewer
