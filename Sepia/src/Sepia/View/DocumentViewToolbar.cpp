// The toolbar, laid out like an office suite's tabbed one. The top row has
// the file actions at the far left, the sections (Home, Insert, Comment,
// Pages) in the middle and the edit mode switch at the far right; in edit
// mode the row under it holds the chosen section's tools.
#include "Sepia/View/DocumentView.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"

#include "DocumentCore/Fonts.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>

namespace Sepia {

using DocumentCore::PageItem;
using DocumentCore::PageItemType;
using DocumentCore::TextAlign;

void DocumentView::DrawToolbar() {
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 4.0f));

  // Top row: file actions at the far left, the sections in the middle and
  // the edit mode switch at the far right. Only drawn with a document open:
  // the start page has its own New and Open.
  if (Widgets::IconButton(Icons::FilePlusCorner,
                          "New document of this kind (Ctrl+N)"))
    m_NewRequested = true;
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::FolderOpen, "Open a document (Ctrl+O)"))
    m_OpenRequested = true;
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Printer, "Print (Ctrl+P)"))
    m_PrintRequested = true;
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::FileOutput,
                          "Export pages as pictures or text (Ctrl+Shift+E)",
                          false, !m_Export))
    OpenExport();
  if (IsEditing()) {
    Widgets::Separator();
    if (Widgets::IconButton(Icons::Undo2, "Undo (Ctrl+Z)", false, CanUndo()))
      Undo();
    ImGui::SameLine();
    if (Widgets::IconButton(Icons::Redo2, "Redo (Ctrl+Y)", false, CanRedo()))
      Redo();
    // A word processor's pages: size, margins, headers, footers, numbers.
    if (m_Flow && (m_EditFeatures & DocumentCore::EditFeature_PageSetup) && IsWriting()) {
      ImGui::SameLine();
      if (Widgets::IconButton(Icons::FileSliders,
                              "Page Style: size and margins, headers and footers, page numbers "
                              "and breaks"))
        OpenPageStyle();
    }
  }
  const float leftEnd = ImGui::GetItemRectMax().x;

  if (IsEditing()) {
    struct Section {
      ToolbarSection Value;
      const char *Label;
      bool Shown;
    };
    const Section sections[] = {
        {ToolbarSection::Home, "Home", true},
        {ToolbarSection::Data, "Data", m_Grid != nullptr},
        {ToolbarSection::Insert, "Insert",
         CanAddItems() || (m_Flow && (HasRichText() || HasSlides())) || (m_Grid && m_Grid->CanEdit())},
        {ToolbarSection::Table, "Table", m_Flow && m_FlowTable.has_value() && IsWriting()},
        {ToolbarSection::Picture, m_FlowChart || m_Grid ? "Chart" : "Picture",
         (m_Flow && (m_FlowPicture.has_value() || (HasSlides() && m_FlowChart)) && IsWriting()) ||
             (m_Grid && m_Grid->GetChart())},
        {ToolbarSection::Review, "Review", m_Flow && HasReview() && IsWriting()},
        {ToolbarSection::Comment, "Comment",
         HasTool(EditTool::Highlight) || HasTool(EditTool::Note) ||
             HasTool(EditTool::Underline) || HasTool(EditTool::Rectangle)},
        {ToolbarSection::Shape, "Shape",
         (m_ShapeChoice.has_value() && IsWriting()) || (m_Grid && m_Grid->HasChosenObjects())},
        {ToolbarSection::Pages, HasSlides() ? "Slides" : "Pages", CanEditPages()},
        {ToolbarSection::Redact, "Redact", HasTool(EditTool::RedactArea)},
    };
    // One that isn't offered (another kind of document) falls back to Home.
    for (const Section &s : sections)
      if (s.Value == m_Section && !s.Shown)
        m_Section = ToolbarSection::Home;
    // Centred on the window, but never over the file actions.
    ImGui::SameLine();
    const float windowLeft = ImGui::GetWindowPos().x;
    const float centre = windowLeft + ImGui::GetWindowWidth() * 0.5f;
    const float x = std::max(centre - m_SectionsWidth * 0.5f,
                             leftEnd + ImGui::GetFontSize() * 2.0f);
    ImGui::SetCursorPosX(x - windowLeft);
    ImGui::BeginGroup();
    bool first = true;
    for (const Section &s : sections) {
      if (!s.Shown)
        continue;
      if (!std::exchange(first, false))
        ImGui::SameLine(0.0f, 2.0f);
      if (Widgets::Tab(s.Label, m_Section == s.Value))
        m_Section = s.Value;
    }
    ImGui::EndGroup();
    m_SectionsWidth = ImGui::GetItemRectSize().x;
  }

  // At the right: an edit, save or load problem (shown until the next one
  // works), and the switch between viewing and editing, which reopens the
  // document with the other module.
  const std::string &error =
      !m_EditError.empty() ? m_EditError : m_Annotations.GetError();
  const char *editLabel = "Edit";
  float editWidth = ImGui::GetFontSize() * Widgets::IconScale +
                    ImGui::CalcTextSize(editLabel).x +
                    ImGui::GetStyle().FramePadding.x * 2.0f + 6.0f;
  float errorWidth = error.empty() ? 0.0f : ImGui::CalcTextSize("Error").x + 12.0f;
  Widgets::SameLineRightAligned(editWidth + errorWidth);
  if (!error.empty()) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored({1.0f, 0.4f, 0.4f, 1.0f}, "Error");
    ImGui::SetItemTooltip("%s", error.c_str());
    ImGui::SameLine(0.0f, 12.0f);
  }
  const char *editTooltip =
      IsEditing() && !m_ViewAvailable
          ? "A new document is edited until it's saved: save it to view it "
            "read only"
      : IsEditing()     ? "Back to viewing: reopens the document read only "
                          "(Ctrl+E)"
      : m_EditAvailable ? "Reopen the document for editing (Ctrl+E)"
                        : "This kind of document can't be edited";
  if (Widgets::IconLabelButton(
          Icons::SquarePen, editLabel, editTooltip, IsEditing(),
          IsEditing() ? m_ViewAvailable : m_EditAvailable))
    m_EditRequest = !IsEditing();

  // Second row: the chosen section's tools, centred.
  if (IsEditing()) {
    Widgets::BeginCentered(m_ToolbarWidths[1]);
    switch (m_Section) {
    case ToolbarSection::Insert:
      if (HasSlides() || m_Grid)
        DrawSlideInsertSection();
      else if (m_Flow)
        DrawFlowInsertSection();
      else
        DrawInsertSection();
      break;
    case ToolbarSection::Data:
      DrawDataSection();
      break;
    case ToolbarSection::Table:
      DrawTableSection();
      break;
    case ToolbarSection::Picture:
      DrawPictureSection();
      break;
    case ToolbarSection::Review:
      DrawReviewSection();
      break;
    case ToolbarSection::Shape:
      DrawShapeSection();
      break;
    case ToolbarSection::Pages:
      DrawPagesSection();
      break;
    case ToolbarSection::Comment:
      DrawCommentSection();
      break;
    case ToolbarSection::Redact:
      DrawRedactSection();
      break;
    default:
      DrawHomeSection();
      break;
    }
    m_ToolbarWidths[1] = Widgets::EndCentered();
  }

  ImGui::PopStyleVar(2);
}

// Home: choosing and marking up (select, edit text, highlight, note), then
// how text looks.
void DocumentView::DrawHomeSection() {
  if (m_Grid) {
    DrawGridSection();
    return;
  }
  // An e-book: the caret for typing, choosing and marking up, then the
  // paragraph's style and the book's own tools.
  if (m_Flow) {
    const struct {
      const char *Icon;
      EditTool Value;
      const char *Tooltip;
    } tools[] = {
        {Icons::Type, EditTool::Write, "Write: click in the text to type there"},
        {Icons::MousePointer2, EditTool::Select,
         "Select: click a highlight or note to change or move it (V)"},
        {Icons::Highlighter, EditTool::Highlight, "Highlight: drag across text (H)"},
        {Icons::StickyNote, EditTool::Note, "Note: click to add one (N)"},
    };
    // Writing alone (a Word document's case) needs no button: it's always on.
    int shown = 0;
    for (const auto &tool : tools)
      shown += HasTool(tool.Value);
    bool first = true;
    for (const auto &tool : tools) {
      if (shown < 2 || !HasTool(tool.Value))
        continue;
      if (!std::exchange(first, false))
        ImGui::SameLine();
      if (Widgets::IconButton(tool.Icon, tool.Tooltip, m_Tool == tool.Value))
        SetTool(tool.Value);
    }
    if (!first)
      Widgets::Separator();
    if (HasSlides()) {
      DrawNewSlideButton();
      Widgets::Separator();
    }
    DrawFlowToolbar();
    return;
  }
  struct Tool {
    const char *Icon;
    EditTool Value;
    const char *Tooltip;
  };
  static constexpr Tool tools[] = {
      {Icons::MousePointer2, EditTool::Select,
       "Select: click to select, drag to move, double click a line of text "
       "to edit it, fill in form fields (V)"},
      {Icons::Type, EditTool::Text,
       "Edit text: click a line of the page's text to edit it, click or drag "
       "elsewhere to add a text box (T)"},
      {Icons::Highlighter, EditTool::Highlight,
       "Highlight: drag across text (H)"},
      {Icons::StickyNote, EditTool::Note, "Note: click to add one (N)"},
  };
  bool first = true;
  for (const Tool &tool : tools) {
    if (!HasTool(tool.Value))
      continue;
    if (!std::exchange(first, false))
      ImGui::SameLine();
    if (Widgets::IconButton(tool.Icon, tool.Tooltip, m_Tool == tool.Value))
      SetTool(tool.Value);
  }
  Widgets::Separator();
  DrawFormattingBar();
}

// A spreadsheet's: the text tools every document has, then what's cells' own.
void DocumentView::DrawGridSection() {
  using DocumentCore::GridFormat;
  const DocumentCore::GridStyle style = m_Grid->GetStyle();
  auto format = [&](auto fill) {
    GridFormat f;
    fill(f);
    m_Grid->Format(f);
  };
  // Something over the cells with no text in it has none to format.
  const std::vector<DocumentCore::GridObject> objects = m_Grid->GetChosenObjects();
  const bool typed = std::any_of(objects.begin(), objects.end(), [](const DocumentCore::GridObject &o) { return o.CanType; });
  ImGui::BeginDisabled(!m_Grid->CanEdit() || (m_Grid->HasChosenObjects() && !typed));
  DrawTextTools({style.Text, [&](const DocumentCore::TextFormat &t) { format([&](GridFormat &f) { f.Text = t; }); },
                 [&] { format([&](GridFormat &f) { f.Clear = true; }); }, "Clear formatting: plain cells, what's in them kept", true});
  Widgets::Separator();
  const std::optional<TextAlign> now = style.Usual ? std::nullopt : std::optional(style.Text.Align);
  DrawAlignTools(now, [&](TextAlign align) {
    // (Again, and it's as what's in the cell usually is.)
    format([&](GridFormat &f) { now == align ? void(f.AlignUsual = true) : void(f.Align = align); });
  });
  ImGui::EndDisabled();
  ImGui::BeginDisabled(!m_Grid->CanEdit() || m_Grid->HasChosenObjects());
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ListIndentDecrease, "Decrease indent"))
    format([&](GridFormat &f) { f.Indent = -1; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ListIndentIncrease, "Increase indent"))
    format([&](GridFormat &f) { f.Indent = 1; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::WrapText, "Wrap text: onto as many lines as it takes", style.Wrap))
    format([&](GridFormat &f) { f.Wrap = !style.Wrap; });

  // What numbers look like.
  Widgets::Separator();
  static constexpr struct {
    const char *Name, *Code, *Example;
  } numbers[] = {{"General", "General", "1234.5"},
                 {"Number", "#,##0.00", "1,234.50"},
                 {"Currency", "\"$\"#,##0.00", "$1,234.50"},
                 {"Accounting", "_(\"$\"* #,##0.00_);_(\"$\"* (#,##0.00);_(\"$\"* \"-\"?\?_);_(@_)", "$ 1,234.50"},
                 {"Percent", "0.00%", "12.50%"},
                 {"Fraction", "# ?/?", "1/2"},
                 {"Scientific", "0.00E+00", "1.23E+03"},
                 {"Date", "m/d/yyyy", "3/14/2026"},
                 {"Long Date", "[$-409]dddd, mmmm d, yyyy", "Saturday, March 14, 2026"},
                 {"Time", "h:mm AM/PM", "1:30 PM"},
                 {"Text", "@", "As it's typed"}};
  const char *name = "Custom";
  for (const auto &n : numbers)
    if (style.Number == n.Code)
      name = n.Name;
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.5f);
  if (ImGui::BeginCombo("##number-format", name, ImGuiComboFlags_HeightLargest)) {
    for (const auto &n : numbers) {
      if (ImGui::Selectable(n.Name, name == n.Name, 0, ImVec2(ImGui::GetFontSize() * 7.0f, 0.0f)))
        format([&](GridFormat &f) { f.Number = n.Code; });
      ImGui::SameLine();
      ImGui::TextDisabled("%s", n.Example);
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("What numbers and dates look like: %s", style.Number.c_str());
  ImGui::SameLine(0.0f, 4.0f);
  if (Widgets::IconButton(Icons::DollarSign, "Currency"))
    format([&](GridFormat &f) { f.Number = "\"$\"#,##0.00"; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Percent, "Percent"))
    format([&](GridFormat &f) { f.Number = "0%"; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::DecimalsArrowLeft, "Fewer digits after the point"))
    format([&](GridFormat &f) { f.Decimals = -1; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::DecimalsArrowRight, "More digits after the point"))
    format([&](GridFormat &f) { f.Decimals = 1; });
  ImGui::EndDisabled();
}

// What's worked out, sorted, put in and taken out.
void DocumentView::DrawDataSection() {
  ImGui::BeginDisabled(!m_Grid->CanEdit());
  if (Widgets::IconLabelButton(Icons::SquareFunction, "Function", "Look for a function, and put it in the cell"))
    m_Grid->OpenFunctions();
  Widgets::Separator();
  if (Widgets::IconButton(Icons::ArrowDownAZ, "Sort the rows by this column, A to Z, smallest first"))
    m_Grid->Sort(false);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ArrowDownZA, "Sort the rows by this column, Z to A, largest first"))
    m_Grid->Sort(true);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::ArrowDownUp, "Sort", "Sort by up to three columns"))
    m_Grid->OpenSort();
  Widgets::Separator();
  for (const bool rows : {true, false}) {
    const char *menu = rows ? "##row-menu" : "##column-menu";
    if (Widgets::IconLabelButton(rows ? Icons::Rows3 : Icons::Columns3, rows ? "Rows" : "Columns",
                                 rows ? "Put rows in, take them out, hide them" : "Put columns in, take them out, hide them"))
      ImGui::OpenPopup(menu);
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopup(menu)) {
      m_Grid->DrawLinesMenu(rows);
      ImGui::EndPopup();
    }
    if (rows)
      ImGui::SameLine();
  }
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::TableCellsSplit, "Panes", "Keep rows and columns in sight, or split the sheet in parts that scroll by themselves"))
    ImGui::OpenPopup("##panes-menu");
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
  if (ImGui::BeginPopup("##panes-menu")) {
    m_Grid->DrawPanesMenu();
    ImGui::EndPopup();
  }
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::Eraser, "Clear", "Empty the chosen cells (Delete)", false, !m_Grid->IsTyping()))
    m_Grid->ClearCells();
  ImGui::EndDisabled();
}

// Insert: things put on pages. Tables and forms will join them.
void DocumentView::DrawInsertSection() {
  if (Widgets::IconLabelButton(Icons::Type, "Text Box",
                               "Click or drag on a page to add a text box (T)",
                               m_Tool == EditTool::Text, HasTool(EditTool::Text)))
    SetTool(EditTool::Text);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Image, "Picture",
                               "Click on a page where the picture should go, "
                               "then pick a PNG or JPEG (I)",
                               m_Tool == EditTool::Image,
                               HasTool(EditTool::Image)))
    SetTool(EditTool::Image);
  Widgets::Separator();
  if (Widgets::IconLabelButton(
          Icons::Signature, "Sign",
          m_Signature.empty()
              ? "Make a signature, by drawing, typing or from a picture, "
                "then click on a page to sign there"
              : "Click on a page to sign there; click again to change "
                "your signature",
          m_Tool == EditTool::Signature, HasTool(EditTool::Signature))) {
    if (m_Tool == EditTool::Signature || m_Signature.empty())
      OpenSignatures();
    else
      SetTool(EditTool::Signature);
  }
}

// Comment: marking up, as a reviewer would. Marks on words, notes, shapes
// and drawing, their colours and line width, and the list of them all.
void DocumentView::DrawCommentSection() {
  struct Tool {
    const char *Icon;
    EditTool Value;
    const char *Tooltip;
  };
  static constexpr Tool marks[] = {
      {Icons::Highlighter, EditTool::Highlight, "Highlight: drag across text (H)"},
      {Icons::Underline, EditTool::Underline, "Underline: drag across text (U)"},
      {Icons::Strikethrough, EditTool::StrikeOut,
       "Strike out: drag across text to cross it out"},
      {Icons::SpellCheck2, EditTool::Squiggly,
       "Squiggly line: drag across text to put a wavy line under it"},
      {Icons::StickyNote, EditTool::Note, "Note: click to add one (N)"},
  };
  static constexpr Tool shapes[] = {
      {Icons::Square, EditTool::Rectangle,
       "Rectangle: drag from corner to corner; hold Shift for a square (R)"},
      {Icons::Circle, EditTool::Ellipse,
       "Ellipse: drag from corner to corner; hold Shift for a circle (E)"},
      {Icons::Slash, EditTool::Line,
       "Line: drag from end to end; hold Shift for steps of 45 degrees (L)"},
      {Icons::MoveUpRight, EditTool::Arrow,
       "Arrow: drag from its tail to where it points; hold Shift for steps "
       "of 45 degrees (A)"},
      {Icons::Pencil, EditTool::Pen, "Pen: draw freehand (P)"},
  };
  if (Widgets::IconButton(Icons::MousePointer2,
                          "Select: click to select, drag notes and shapes to "
                          "move them, double click to comment (V)",
                          m_Tool == EditTool::Select))
    SetTool(EditTool::Select);
  Widgets::Separator();
  auto row = [&](const Tool *tools, size_t count) {
    for (size_t i = 0; i < count; ++i) {
      if (i > 0)
        ImGui::SameLine();
      if (Widgets::IconButton(tools[i].Icon, tools[i].Tooltip,
                              m_Tool == tools[i].Value,
                              HasTool(tools[i].Value)))
        SetTool(tools[i].Value);
    }
  };
  row(marks, std::size(marks));
  Widgets::Separator();
  row(shapes, std::size(shapes));

  Widgets::Separator();
  ImGui::BeginDisabled(!m_Annotations.CanEdit());
  uint32_t highlight = m_Color;
  if (Widgets::ColorButton("##comment-highlight-color", Icons::Highlighter,
                           "Highlighting colour, for highlights and notes",
                           highlight, AnnotationColors))
    SetColor(highlight);
  ImGui::SameLine(0.0f, 4.0f);
  uint32_t ink = m_InkColor;
  if (Widgets::ColorButton("##ink-color", Icons::Pencil,
                           "Line colour, for underlines, strike outs, "
                           "squiggly lines, shapes and drawing",
                           ink, InkColors))
    SetInkColor(ink);
  ImGui::SameLine(0.0f, 4.0f);
  // The line width, for shapes and drawing.
  char preview[16];
  std::snprintf(preview, sizeof(preview), "%g pt", m_LineWidth);
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
  if (ImGui::BeginCombo("##line-width", preview)) {
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
    for (float width : LineWidths) {
      char label[16];
      std::snprintf(label, sizeof(label), "%g pt", width);
      const ImVec2 start = ImGui::GetCursorScreenPos();
      if (ImGui::Selectable(label, width == m_LineWidth))
        SetLineWidth(width);
      // A sample of the line beside its number.
      const float y = start.y + ImGui::GetTextLineHeight() * 0.5f;
      const float x0 = start.x + ImGui::GetFontSize() * 2.6f;
      ImGui::GetWindowDrawList()->AddLine(
          ImVec2(x0, y), ImVec2(ImGui::GetItemRectMax().x - 4.0f, y), color,
          std::max(1.0f, width * 96.0f / 72.0f));
    }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("Line width, for shapes and drawing");
  ImGui::EndDisabled();

  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::MessagesSquare, "Comments",
                               "Show every comment and mark in the sidebar",
                               m_ShowSidebar &&
                                   m_SidebarTab == SidebarTab::Comments)) {
    if (m_ShowSidebar && m_SidebarTab == SidebarTab::Comments)
      m_SidebarTab = SidebarTab::Pages;
    else
      ShowComments();
  }
}

// Pages: on the pages selected in the sidebar, or the current page.
// New Slide, and an arrow for a menu of layouts.
void DocumentView::DrawNewSlideButton() {
  if (Widgets::IconLabelButton(Icons::SquarePlus, "New Slide",
                               "A new slide after this one, ready to type its "
                               "title (Ctrl+M)"))
    NewSlide();
  ImGui::SameLine(0.0f, 0.0f);
  if (Widgets::IconButton(Icons::ChevronDown, "Choose the new slide's layout"))
    ImGui::OpenPopup("##slide-layouts");
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f),
                          ImGuiCond_Appearing);
  if (ImGui::BeginPopup("##slide-layouts")) {
    DrawLayoutMenu();
    ImGui::EndPopup();
  }
}

void DocumentView::DrawPagesSection() {
  if (HasSlides()) {
    DrawNewSlideButton();
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::CopyPlus, "Duplicate",
                                 "Copy the selected slides (Ctrl+D)"))
      DuplicatePages();
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::Trash2, "Delete",
                                 "Delete the selected slides", false,
                                 GetTargetPages().size() < GetPageCount()))
      DeletePages();
    Widgets::Separator();
    if (Widgets::IconLabelButton(Icons::FileUp, "Extract",
                                 "Save the selected slides as a new presentation"))
      ExtractPages();
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::Scissors, "Split",
                                 "Split the presentation into several files: every "
                                 "few slides, or before each selected slide"))
      OpenSplit();
    Widgets::Separator();
    if (Widgets::IconLabelButton(Icons::PanelLeft, "Slide List",
                                 "Show or hide the slide list, to select slides "
                                 "and drag them into a new order (F4)",
                                 m_ShowSidebar))
      m_ShowSidebar = !m_ShowSidebar;
    return;
  }
  if (Widgets::IconLabelButton(Icons::RotateCcw, "Rotate Left",
                               "Rotate the selected pages a quarter turn left"))
    RotatePages(-90);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::RotateCw, "Rotate Right",
                               "Rotate the selected pages a quarter turn right"))
    RotatePages(90);
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::FilePlus, "Insert Pages",
                               "Insert the pages of another PDF after this one"))
    InsertPagesFromFile(m_CurrentPage + 1);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Trash2, "Delete Pages",
                               "Delete the selected pages"))
    DeletePages();
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::FileUp, "Extract",
                               "Save the selected pages as a new document"))
    ExtractPages();
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Scissors, "Split",
                               "Split the document into several files: every "
                               "few pages, or before each selected page"))
    OpenSplit();
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Combine, "Combine",
                               "Put several files together into a new "
                               "document"))
    m_CombineRequested = true;
  Widgets::Separator();
  if (Widgets::IconLabelButton(
          Icons::ScanText, "Recognize Text",
          IsRecognizing()
              ? "Recognizing text..."
              : "Find the text in scanned pages, so it can be searched, "
                "chosen and copied",
          false, CanRecognizeText() && !IsRecognizing()))
    OpenRecognizeText();
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::PanelLeft, "Page List",
                               "Show or hide the page list, to select pages "
                               "and drag them into a new order (F4)",
                               m_ShowSidebar))
    m_ShowSidebar = !m_ShowSidebar;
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
bool DocumentView::DrawFontList(std::string &font, float width) {
  bool changed = false;
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * width);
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
    for (float option : Widgets::FontSizes) {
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

} // namespace Sepia
