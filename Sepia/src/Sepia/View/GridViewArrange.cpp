#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"
#include "Sepia/View/GridView.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

// Cells copied, filled, sorted and formatted; rows and columns put in, taken
// out, sized and hidden; sheets and their tabs; and functions looked for.
namespace Sepia {

using DocumentCore::CellRange;
using DocumentCore::CellRef;
using DocumentCore::GridFormat;
using DocumentCore::GridFunction;
using DocumentCore::GridPaste;
using DocumentCore::IGridEdit;

static const ImU32 ChosenEdge = IM_COL32(33, 135, 80, 255);

bool GridView::Make(const Change &change, bool show) {
  if (!m_Edit || !m_Worker || (m_Typing && !CommitTyping()))
    return false;
  std::string error;
  if (!m_Editor(change, error)) {
    if (!error.empty())
      Say(error);
    return false;
  }
  m_Message.clear();
  if (show)
    ShowChange(m_Edit->GetLastChange());
  return true;
}

void GridView::Format(const GridFormat &format) {
  if (!m_Chosen.empty()) {
    FormatObjects(format);
    return;
  }
  Make([&](IGridEdit &edit, std::string &why) { return edit.FormatCells(m_Sheet, Now().Range, format, why); });
}

// ---------------------------------------------------------------------------
// Copying

void GridView::Copy(bool cut) {
  if (!m_Worker || (m_Typing && !CommitTyping()))
    return;
  if (m_Edit && !m_Chosen.empty()) {
    CopyObjects(cut);
    return;
  }
  m_HeldText.clear();
  std::string text = GetSelectedText();
  m_Copied.reset();
  if (m_Edit) {
    std::string error;
    bool ok = false;
    {
      std::unique_lock pause = m_Worker->Pause();
      ok = m_Edit->CopyCells(m_Sheet, Now().Range, cut, error);
    }
    if (ok)
      m_Copied = Copied{text, Now().Info.Id, Now().Range, cut};
    else if (cut) {
      Say(error);
      return;
    }
  }
  ImGui::SetClipboardText(text.c_str());
}

void GridView::PasteHeld(GridPaste what) {
  const char *held = ImGui::GetClipboardText();
  // (Copied elsewhere since, it's that that's wanted. Some clipboards give
  // back other line ends.)
  auto same = [](const std::string &a, std::string b) {
    std::erase(b, '\r');
    return a == b;
  };
  if (!m_HeldText.empty() && held && same(m_HeldText, held)) {
    PasteObjects();
    return;
  }
  if (!m_Copied || (held && *held && !same(m_Copied->Text, held))) {
    m_Copied.reset();
    if (held)
      Paste(held);
    return;
  }
  CellRange pasted;
  const bool cut = m_Copied->Cut;
  if (!Make([&](IGridEdit &edit, std::string &why) { return edit.PasteCells(m_Sheet, Now().Range, what, pasted, why); }))
    return;
  if (cut)
    m_Copied.reset();
  Select({pasted.Row0, pasted.Column0}, {pasted.Row1, pasted.Column1}, false);
  m_Follow = CellRef{pasted.Row0, pasted.Column0};
}

void GridView::DrawDashed(ImDrawList *draw, ImVec2 a, ImVec2 b, ImU32 colour) {
  const ImVec2 clip0 = draw->GetClipRectMin(), clip1 = draw->GetClipRectMax();
  const float dash = 5.0f, gap = 4.0f;
  auto line = [&](float from, float to, float at, bool across) {
    // (Only what's in sight of it, however long it is.)
    const float low = across ? clip0.x : clip0.y, high = across ? clip1.x : clip1.y;
    const float start = from + std::floor(std::max(0.0f, low - from) / (dash + gap)) * (dash + gap);
    for (float p = start; p < std::min(to, high); p += dash + gap) {
      const float q = std::min(p + dash, to);
      draw->AddLine(across ? ImVec2(p, at) : ImVec2(at, p), across ? ImVec2(q, at) : ImVec2(at, q), colour, 2.0f);
    }
  };
  line(a.x, b.x, a.y, true);
  line(a.x, b.x, b.y - 1, true);
  line(a.y, b.y, a.x, false);
  line(a.y, b.y, b.x - 1, false);
}

// ---------------------------------------------------------------------------
// Filling

void GridView::Fill(bool down) {
  const CellRange r = Now().Range;
  CellRange from = r, to = r;
  if (down ? r.Row1 > r.Row0 : r.Column1 > r.Column0) {
    down ? from.Row1 = r.Row0 : from.Column1 = r.Column0;
  } else {
    // One row (or column) alone is filled from the one before it.
    if (down ? r.Row0 == 0 : r.Column0 == 0)
      return;
    down ? from.Row0 = from.Row1 = to.Row0 = r.Row0 - 1 : from.Column0 = from.Column1 = to.Column0 = r.Column0 - 1;
  }
  Make([&](IGridEdit &edit, std::string &why) { return edit.FillCells(m_Sheet, from, to, false, why); });
}

void GridView::FillTo(const CellRange &to, bool series) {
  const CellRange from = Now().Range;
  if (to == from)
    return;
  if (Make([&](IGridEdit &edit, std::string &why) { return edit.FillCells(m_Sheet, from, to, series, why); }))
    Select({to.Row0, to.Column0}, {to.Row1, to.Column1}, false);
}

// As far down as the column beside them goes.
void GridView::FillDown() {
  const CellRange from = Now().Range;
  CellRange to = from;
  {
    std::unique_lock pause = m_Worker->Pause();
    for (const int side : {-1, 1}) {
      const int64_t column = side < 0 ? int64_t(from.Column0) - 1 : int64_t(from.Column1) + 1;
      if (column < 0 || column >= int64_t(Now().Info.Columns.GetCount()) || to.Row1 > from.Row1)
        continue;
      const CellRef next{from.Row1 + 1, static_cast<uint32_t>(column)};
      if (next.Row >= Now().Info.Rows.GetCount() || m_Grid.GetCell(m_Sheet, next).Input.empty())
        continue;
      const CellRef after{next.Row + 1, next.Column};
      to.Row1 = after.Row >= Now().Info.Rows.GetCount() || m_Grid.GetCell(m_Sheet, after).Input.empty() ? next.Row : m_Grid.GetEdge(m_Sheet, next, 1, 0).Row;
    }
  }
  FillTo(to, true);
}

// ---------------------------------------------------------------------------
// Sorting

void GridView::Sort(bool descending) {
  if (!m_Edit || !m_Worker || (m_Typing && !CommitTyping()))
    return;
  bool headings = false;
  CellRange range;
  {
    std::unique_lock pause = m_Worker->Pause();
    range = m_Edit->GetSortRange(m_Sheet, Now().Range, headings);
  }
  if (headings && range.Row1 > range.Row0)
    ++range.Row0;
  const uint32_t column = std::clamp(Now().Anchor.Column, range.Column0, range.Column1);
  const CellRef at = Now().Anchor;
  if (Make([&](IGridEdit &edit, std::string &why) { return edit.SortCells(m_Sheet, range, {{column, descending}}, why); }))
    Select(at, at, false);
}

void GridView::OpenSort() {
  if (!m_Edit || !m_Worker || (m_Typing && !CommitTyping()))
    return;
  m_Sort = SortDialog();
  {
    std::unique_lock pause = m_Worker->Pause();
    m_Sort.Range = m_Edit->GetSortRange(m_Sheet, Now().Range, m_Sort.Headings);
    for (uint32_t c = m_Sort.Range.Column0; c <= m_Sort.Range.Column1 && c < m_Sort.Range.Column0 + 1000; ++c)
      m_Sort.Names.push_back(m_Grid.GetCell(m_Sheet, {m_Sort.Range.Row0, c}).Text);
  }
  m_Sort.Keys[0] = {static_cast<int>(std::clamp(Now().Anchor.Column, m_Sort.Range.Column0, m_Sort.Range.Column1) - m_Sort.Range.Column0), false};
  Select({m_Sort.Range.Row0, m_Sort.Range.Column0}, {m_Sort.Range.Row1, m_Sort.Range.Column1}, false);
  m_OpenSort = true;
}

void GridView::DrawSort() {
  if (std::exchange(m_OpenSort, false))
    ImGui::OpenPopup("Sort");
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal("Sort", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
    return;
  const float font = ImGui::GetFontSize();
  const CellRange &r = m_Sort.Range;
  ImGui::Text("Rows %u to %u, columns %s to %s", r.Row0 + 1 + (m_Sort.Headings && r.Row1 > r.Row0), r.Row1 + 1, DocumentCore::ColumnName(r.Column0).c_str(),
              DocumentCore::ColumnName(r.Column1).c_str());
  ImGui::Checkbox("The first row is headings", &m_Sort.Headings);
  ImGui::Spacing();
  auto name = [&](int column) {
    if (column < 0)
      return std::string("Nothing");
    const std::string letter = "Column " + DocumentCore::ColumnName(r.Column0 + static_cast<uint32_t>(column));
    const std::string &heading = m_Sort.Names[static_cast<size_t>(column)];
    return m_Sort.Headings && !heading.empty() ? heading + " (" + letter + ")" : letter;
  };
  for (int k = 0; k < 3; ++k) {
    auto &[column, down] = m_Sort.Keys[k];
    if (k > 0 && m_Sort.Keys[k - 1].first < 0)
      break;
    ImGui::PushID(k);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(k ? "Then by" : "Sort by");
    ImGui::SameLine(font * 6.0f);
    ImGui::SetNextItemWidth(font * 14.0f);
    if (ImGui::BeginCombo("##column", name(column).c_str())) {
      for (int c = k ? -1 : 0; c < static_cast<int>(m_Sort.Names.size()); ++c) {
        ImGui::PushID(c);
        if (ImGui::Selectable(name(c).c_str(), c == column))
          column = c;
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(font * 11.0f);
    int order = down;
    if (ImGui::Combo("##order", &order, "A to Z, 0 to 9\0Z to A, 9 to 0\0"))
      down = order != 0;
    ImGui::PopID();
  }
  ImGui::Spacing();
  const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_NoOpenOverExistingPopup);
  if (ImGui::Button("Sort", ImVec2(font * 6.0f, 0.0f)) || enter) {
    CellRange rows = r;
    rows.Row0 += m_Sort.Headings && r.Row1 > r.Row0;
    std::vector<DocumentCore::GridSortKey> keys;
    for (const auto &[column, down] : m_Sort.Keys) {
      if (column < 0)
        break;
      keys.push_back({r.Column0 + static_cast<uint32_t>(column), down});
    }
    Make([&](IGridEdit &edit, std::string &why) { return edit.SortCells(m_Sheet, rows, keys, why); });
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel", ImVec2(font * 6.0f, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// Rows and columns

void GridView::InsertLines(bool rows, bool after) {
  const CellRange r = Now().Range;
  const uint32_t first = rows ? r.Row0 : r.Column0, last = rows ? r.Row1 : r.Column1;
  Make([&](IGridEdit &edit, std::string &why) { return edit.InsertLines(m_Sheet, rows, after ? last + 1 : first, last - first + 1, why); }, true);
}

void GridView::DeleteLines(bool rows) {
  const CellRange r = Now().Range;
  const CellRef at = Now().Anchor;
  if (Make([&](IGridEdit &edit, std::string &why) { return edit.DeleteLines(m_Sheet, rows, rows ? r.Row0 : r.Column0, rows ? r.Row1 : r.Column1, why); })) {
    const CellRef next{rows ? r.Row0 : at.Row, rows ? at.Column : r.Column0};
    Select(next, next, false);
  }
}

void GridView::ShowLines(bool rows, bool shown) {
  const CellRange r = Now().Range;
  Make([&](IGridEdit &edit, std::string &why) { return edit.ShowLines(m_Sheet, rows, rows ? r.Row0 : r.Column0, rows ? r.Row1 : r.Column1, shown, why); });
}

void GridView::SizeLines(bool rows, uint32_t first, uint32_t last, float size) {
  Make([&](IGridEdit &edit, std::string &why) { return edit.SizeLines(m_Sheet, rows, first, last, size, why); });
}

void GridView::DrawLinesMenu(bool rows) {
  const CellRange r = Now().Range;
  const DocumentCore::GridSheet &info = Now().Info;
  const uint32_t first = rows ? r.Row0 : r.Column0, last = rows ? r.Row1 : r.Column1;
  const DocumentCore::GridAxis &axis = rows ? info.Rows : info.Columns;
  const bool all = last - first + 1 >= axis.GetCount();
  // (Without going through a million of them.)
  bool hidden = false;
  for (uint32_t i = first; i <= last && i < first + 5000 && !hidden; ++i)
    hidden = axis.SizeOf(i) <= 0;
  const std::string what = rows ? "Row" : "Column", count = last > first ? std::to_string(last - first + 1) + " " + what + "s" : what;
  if (ImGui::MenuItem(("Insert " + count + (rows ? " Above" : " Before")).c_str(), nullptr, false, !all))
    InsertLines(rows, false);
  if (ImGui::MenuItem(("Insert " + count + (rows ? " Below" : " After")).c_str(), nullptr, false, last + 1 < axis.GetCount()))
    InsertLines(rows, true);
  if (ImGui::MenuItem(("Delete " + count).c_str(), nullptr, false, !all))
    DeleteLines(rows);
  ImGui::Separator();
  if (ImGui::MenuItem(rows ? "Fit Height to Contents" : "Fit Width to Contents"))
    SizeLines(rows, first, last, 0);
  if (ImGui::MenuItem(("Hide " + count).c_str(), nullptr, false, !all))
    ShowLines(rows, false);
  if (ImGui::MenuItem(("Show Hidden " + what + "s").c_str(), nullptr, false, hidden))
    ShowLines(rows, true);
}

void GridView::DrawCellMenu(std::optional<bool> lines) {
  if (m_Edit && ImGui::MenuItem("Cut", "Ctrl+X"))
    Copy(true);
  if (ImGui::MenuItem("Copy", "Ctrl+C"))
    Copy(false);
  if (m_Edit) {
    // (Asked for once: whoever has it may be slow to say.)
    if (ImGui::IsWindowAppearing()) {
      const char *held = ImGui::GetClipboardText();
      m_CanPaste = m_Copied || (held && *held);
    }
    if (ImGui::MenuItem("Paste", "Ctrl+V", false, m_CanPaste))
      PasteHeld(GridPaste::All);
    if (ImGui::BeginMenu("Paste Only", m_Copied && !m_Copied->Cut)) {
      if (ImGui::MenuItem("Values", "Ctrl+Shift+V"))
        PasteHeld(GridPaste::Values);
      if (ImGui::MenuItem("Formulas"))
        PasteHeld(GridPaste::Formulas);
      if (ImGui::MenuItem("Formatting"))
        PasteHeld(GridPaste::Formats);
      ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Clear", "Del"))
      ClearCells();
    ImGui::Separator();
    if (lines) {
      DrawLinesMenu(*lines);
    } else {
      for (const bool rows : {true, false})
        if (ImGui::BeginMenu(rows ? "Rows" : "Columns")) {
          DrawLinesMenu(rows);
          ImGui::EndMenu();
        }
      if (ImGui::BeginMenu("Sort")) {
        if (ImGui::MenuItem("A to Z"))
          Sort(false);
        if (ImGui::MenuItem("Z to A"))
          Sort(true);
        if (ImGui::MenuItem("By More Columns..."))
          OpenSort();
        ImGui::EndMenu();
      }
    }
    ImGui::Separator();
  }
  if (!lines && ImGui::BeginMenu("Panes")) {
    DrawPanesMenu();
    ImGui::EndMenu();
  }
  if (ImGui::MenuItem("Select All", "Ctrl+A"))
    SelectAll();
}

// Where a row or a column starts, on screen.
float GridView::LineAt(bool rows, uint32_t index, std::optional<bool> lead) const {
  const Sheet &s = m_Sheets[m_Sheet];
  const DocumentCore::GridAxis &axis = rows ? s.Info.Rows : s.Info.Columns;
  const uint32_t frozen = rows ? s.Info.FrozenRows : s.Info.FrozenColumns;
  const float grid = rows ? m_GridMin.y : m_GridMin.x, cells = rows ? m_CellsMin.y : m_CellsMin.x;
  const double at = double(Pixel(axis.StartOf(index)));
  if (IsSplit(rows) && lead.value_or(rows ? s.InLeadY : s.InLeadX))
    return grid + static_cast<float>(std::clamp(at - double(std::llround((rows ? s.LeadY : s.LeadX) * m_Scale)), -1e6, 1e6));
  if (index < frozen || (index == frozen && frozen && (rows ? s.Y : s.X) > 0))
    return grid + static_cast<float>(at);
  return cells + static_cast<float>(std::clamp(at - double(Pixel(axis.StartOf(frozen))) - double(std::llround((rows ? s.Y : s.X) * m_Scale)), -1e6, 1e6));
}

// The line whose far edge the mouse is over, among the headings.
std::optional<uint32_t> GridView::EdgeUnder(bool rows, ImVec2 mouse, uint32_t under) const {
  const DocumentCore::GridAxis &axis = rows ? m_Sheets[m_Sheet].Info.Rows : m_Sheets[m_Sheet].Info.Columns;
  const float at = rows ? mouse.y : mouse.x, near = std::min(5.0f, axis.SizeOf(under) * m_Scale * 0.4f);
  const bool lead = at < (rows ? m_CellsMin.y : m_CellsMin.x);
  if (std::fabs(at - LineAt(rows, under + 1, lead)) <= near)
    return under;
  if (under > 0 && std::fabs(at - LineAt(rows, under, lead)) <= near) {
    // (Of those hidden there, the last that isn't.)
    uint32_t before = under - 1;
    for (int i = 0; i < 5000 && before > 0 && axis.SizeOf(before) <= 0; ++i)
      --before;
    return before;
  }
  return {};
}

// ---------------------------------------------------------------------------
// Sheets

bool GridView::NameSheet(uint32_t sheet, const std::string &name) {
  return Make([&](IGridEdit &edit, std::string &why) { return edit.RenameSheet(sheet, name, why); });
}

void GridView::DrawTabs() {
  static constexpr uint32_t colours[] = {0xC00000, 0xFF0000, 0xFFC000, 0xFFFF00, 0x92D050, 0x00B050, 0x00B0F0, 0x0070C0, 0x002060, 0x7030A0};
  const ImGuiStyle &style = ImGui::GetStyle();
  if (m_Edit) {
    if (Widgets::IconButton(Icons::Plus, "A new sheet, after this one"))
      Make([&](IGridEdit &edit, std::string &why) { return edit.AddSheet(m_Sheet + 1, why); }, true);
    ImGui::SameLine(0.0f, 2.0f);
  }
  if (Widgets::IconButton(Icons::List, "All sheets"))
    ImGui::OpenPopup("##sheets");
  uint32_t chosen = m_Sheet;
  size_t hidden = 0, shown = 0;
  for (const Sheet &s : m_Sheets)
    ++(s.Info.Hidden ? hidden : shown);
  std::optional<uint32_t> unhide;
  auto hiddenOnes = [&] {
    for (uint32_t i = 0; i < m_Sheets.size(); ++i)
      if (m_Sheets[i].Info.Hidden) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::MenuItem(m_Sheets[i].Info.Name.c_str()))
          unhide = i;
        ImGui::PopID();
      }
  };
  if (ImGui::BeginPopup("##sheets")) {
    for (uint32_t i = 0; i < m_Sheets.size(); ++i) {
      if (m_Sheets[i].Info.Hidden)
        continue;
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::MenuItem(m_Sheets[i].Info.Name.c_str(), nullptr, i == m_Sheet))
        chosen = i, m_TabFollow = true;
      ImGui::PopID();
    }
    if (m_Edit && hidden) {
      ImGui::SeparatorText("Hidden: click to show");
      hiddenOnes();
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::BeginChild("##tabs", ImVec2(-Widgets::EdgePadding, ImGui::GetFrameHeight()), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar |
                        ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  // The wheel goes along them, when there are more than fit.
  if (ImGui::IsWindowHovered())
    if (const float wheel = ImGui::GetIO().MouseWheel + ImGui::GetIO().MouseWheelH; wheel != 0.0f)
      ImGui::SetScrollX(ImGui::GetScrollX() - wheel * ImGui::GetFontSize() * 4.0f);
  ImDrawList *draw = ImGui::GetWindowDrawList();
  bool first = true;
  Change change; // Asked for in a menu, made once they're all drawn
  bool show = false;
  std::optional<uint32_t> dropAt; // Where one being dragged would go
  float dropX = 0;
  bool dropped = false;
  const float mouseX = ImGui::GetMousePos().x;
  for (uint32_t i = 0; i < m_Sheets.size(); ++i) {
    const DocumentCore::GridSheet &info = m_Sheets[i].Info;
    if (info.Hidden)
      continue;
    if (!std::exchange(first, false))
      ImGui::SameLine(0.0f, 2.0f);
    ImGui::PushID(static_cast<int>(info.Id));
    if (m_Naming == info.Id) {
      // Its name typed where the tab is.
      ImGui::SetNextItemWidth(std::max(ImGui::CalcTextSize(m_SheetName).x + ImGui::GetFontSize() * 2.0f, ImGui::GetFontSize() * 6.0f));
      if (std::exchange(m_NamingStarts, false))
        ImGui::SetKeyboardFocusHere();
      const bool enter = ImGui::InputText("##name", m_SheetName, sizeof(m_SheetName), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
      if (enter || ImGui::IsItemDeactivated()) {
        const std::string name = m_SheetName;
        const bool leave = !enter && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        m_Naming.reset();
        m_TypingEnded = true;
        if (!leave && name != info.Name)
          change = [i, name](IGridEdit &edit, std::string &why) { return edit.RenameSheet(i, name, why); };
      }
      ImGui::PopID();
      continue;
    }
    const ImVec2 text = ImGui::CalcTextSize(info.Name.c_str());
    const ImVec2 size(text.x + ImGui::GetFontSize() * 1.6f, ImGui::GetFrameHeight());
    const ImVec2 min = ImGui::GetCursorScreenPos(), max(min.x + size.x, min.y + size.y);
    if (ImGui::InvisibleButton("##tab", size) && !m_DraggedTab)
      chosen = i;
    const bool now = i == m_Sheet, hovered = ImGui::IsItemHovered();
    if (m_Edit && hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
      StartNaming(i);
    if (m_Edit && !m_Typing && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 8.0f))
      m_DraggedTab = info.Id;
    if (m_DraggedTab) {
      // Before this one if the mouse is over its first half, or past it.
      const uint32_t dragged = static_cast<uint32_t>(std::find_if(m_Sheets.begin(), m_Sheets.end(), [&](const Sheet &s) { return s.Info.Id == *m_DraggedTab; }) - m_Sheets.begin());
      if (mouseX >= (min.x + max.x) / 2 || !dropAt) {
        const bool after = mouseX >= (min.x + max.x) / 2;
        const uint32_t gap = after ? i + 1 : i;
        dropAt = gap > dragged ? gap - 1 : gap;
        dropX = after ? max.x + 1 : min.x - 1;
      }
    }
    if (now || hovered)
      draw->AddRectFilled(min, max, ImGui::GetColorU32(now ? ImGuiCol_FrameBgActive : ImGuiCol_FrameBgHovered), 3.0f);
    draw->AddText(ImVec2(min.x + (size.x - text.x) / 2, min.y + style.FramePadding.y),
                  ImGui::GetColorU32(now ? ImGuiCol_Text : ImGuiCol_TextDisabled, now || !hovered ? 1.0f : 1.4f), info.Name.c_str());
    if (info.TabColour >= 0)
      draw->AddRectFilled(ImVec2(min.x + 3, max.y - 3), ImVec2(max.x - 3, max.y), Widgets::ToImColor(static_cast<uint32_t>(info.TabColour)));
    else if (now)
      draw->AddRectFilled(ImVec2(min.x + 3, max.y - 2), ImVec2(max.x - 3, max.y), ChosenEdge);
    if (now && std::exchange(m_TabFollow, false))
      ImGui::SetScrollHereX(0.5f);
    if (m_Edit && !m_Typing && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      chosen = i;
      ImGui::OpenPopup("##tab-menu");
    }
    if (ImGui::BeginPopup("##tab-menu")) {
      auto make = [&](Change what, bool shows = false) { change = std::move(what), show = shows; };
      if (ImGui::MenuItem("Insert Sheet"))
        make([i](IGridEdit &edit, std::string &why) { return edit.AddSheet(i, why); }, true);
      if (ImGui::MenuItem("Duplicate"))
        make([i](IGridEdit &edit, std::string &why) { return edit.CopySheet(i, why); }, true);
      if (ImGui::MenuItem("Rename...", "Double click"))
        StartNaming(i);
      if (ImGui::MenuItem("Delete", nullptr, false, shown > 1))
        make([i](IGridEdit &edit, std::string &why) { return edit.DeleteSheet(i, why); });
      ImGui::Separator();
      auto beside = [&](int by) {
        for (int64_t k = int64_t(i) + by; k >= 0 && k < int64_t(m_Sheets.size()); k += by)
          if (!m_Sheets[static_cast<size_t>(k)].Info.Hidden)
            return std::optional(static_cast<uint32_t>(k));
        return std::optional<uint32_t>();
      };
      for (const int by : {-1, 1}) {
        const auto to = beside(by);
        if (ImGui::MenuItem(by < 0 ? "Move Left" : "Move Right", nullptr, false, to.has_value()))
          make([i, to](IGridEdit &edit, std::string &why) { return edit.MoveSheet(i, *to, why); });
      }
      if (ImGui::BeginMenu("Tab Colour")) {
        for (size_t c = 0; c < std::size(colours); ++c) {
          ImGui::PushID(static_cast<int>(c));
          if (c % 5)
            ImGui::SameLine(0.0f, 4.0f);
          if (ImGui::ColorButton("##colour", ImColor(Widgets::ToImColor(colours[c])), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop)) {
            make([i, colour = static_cast<int32_t>(colours[c])](IGridEdit &edit, std::string &why) { return edit.ColourSheet(i, colour, why); });
            ImGui::CloseCurrentPopup();
          }
          ImGui::PopID();
        }
        if (ImGui::MenuItem("No Colour"))
          make([i](IGridEdit &edit, std::string &why) { return edit.ColourSheet(i, -1, why); });
        ImGui::EndMenu();
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Hide", nullptr, false, shown > 1))
        make([i](IGridEdit &edit, std::string &why) { return edit.ShowSheet(i, false, why); });
      if (ImGui::BeginMenu("Show Hidden", hidden > 0)) {
        hiddenOnes();
        ImGui::EndMenu();
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  if (m_DraggedTab) {
    if (dropAt)
      draw->AddLine(ImVec2(dropX, ImGui::GetWindowPos().y), ImVec2(dropX, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()), ChosenEdge, 2.0f);
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      const uint32_t id = *std::exchange(m_DraggedTab, std::nullopt);
      for (uint32_t i = 0; i < m_Sheets.size(); ++i)
        if (m_Sheets[i].Info.Id == id && dropAt && *dropAt != i)
          change = [i, to = *dropAt](IGridEdit &edit, std::string &why) { return edit.MoveSheet(i, to, why); };
      dropped = true;
    }
  }
  ImGui::EndChild();
  if (chosen != m_Sheet && !dropped) {
    if (m_Typing && !CanPoint() && !CommitTyping())
      return;
    ShowSheet(chosen);
  }
  if (unhide) {
    change = [i = *unhide](IGridEdit &edit, std::string &why) { return edit.ShowSheet(i, true, why); };
    show = false;
  }
  if (change && Make(change, show) && unhide)
    ShowSheet(*unhide);
}

void GridView::StartNaming(uint32_t sheet) {
  if (m_Typing && !CommitTyping())
    return;
  m_Naming = m_Sheets[sheet].Info.Id;
  m_NamingStarts = true;
  std::snprintf(m_SheetName, sizeof(m_SheetName), "%s", m_Sheets[sheet].Info.Name.c_str());
}

// ---------------------------------------------------------------------------
// Functions to choose from

void GridView::OpenFunctions() {
  if (m_Edit)
    m_OpenFunctions = true;
}

// Every function, by what's typed or by kind, with what each is for.
void GridView::DrawFunctions(ImVec2 below) {
  if (std::exchange(m_OpenFunctions, false)) {
    m_FunctionFilter[0] = 0;
    m_FunctionAt = 0;
    ImGui::OpenPopup("##function-list");
  }
  const float font = ImGui::GetFontSize();
  ImGui::SetNextWindowPos(below, ImGuiCond_Appearing);
  ImGui::SetNextWindowBgAlpha(1.0f);
  if (!ImGui::BeginPopup("##function-list"))
    return;
  if (ImGui::IsWindowAppearing())
    ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(font * 16.0f);
  if (ImGui::InputTextWithHint("##look", "Search, such as average or date", m_FunctionFilter, sizeof(m_FunctionFilter)))
    m_FunctionAt = 0;
  std::vector<std::string> groups;
  for (const GridFunction &f : m_Functions)
    if (std::find(groups.begin(), groups.end(), f.Group) == groups.end())
      groups.push_back(f.Group);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(font * 9.0f);
  if (ImGui::BeginCombo("##kind", m_FunctionGroup.empty() ? "All kinds" : m_FunctionGroup.c_str())) {
    if (ImGui::Selectable("All kinds", m_FunctionGroup.empty()))
      m_FunctionGroup.clear(), m_FunctionAt = 0;
    for (const std::string &g : groups)
      if (ImGui::Selectable(g.c_str(), g == m_FunctionGroup))
        m_FunctionGroup = g, m_FunctionAt = 0;
    ImGui::EndCombo();
  }
  // Those whose names it starts first, then those it's in, or what they do.
  auto upper = [](std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
  };
  const std::string wanted = upper(m_FunctionFilter);
  std::vector<std::pair<int, const GridFunction *>> found;
  for (const GridFunction &f : m_Functions) {
    if (!m_FunctionGroup.empty() && f.Group != m_FunctionGroup)
      continue;
    const int rank = wanted.empty() || f.Name.starts_with(wanted) ? 0 : f.Name.find(wanted) != std::string::npos ? 1 : upper(f.About).find(wanted) != std::string::npos ? 2 : 3;
    if (rank < 3)
      found.emplace_back(rank, &f);
  }
  std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first != b.first ? a.first < b.first : a.second->Name < b.second->Name; });
  const int count = static_cast<int>(found.size());
  int by = ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? -1 : ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 10 : ImGui::IsKeyPressed(ImGuiKey_PageUp) ? -10 : 0;
  m_FunctionAt = std::clamp(m_FunctionAt + by, 0, std::max(count - 1, 0));
  const GridFunction *picked = nullptr;
  if (ImGui::BeginChild("##list", ImVec2(font * 34.0f, ImGui::GetTextLineHeightWithSpacing() * 12.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNav)) {
    ImGuiListClipper clipper;
    clipper.Begin(count);
    if (by && count)
      clipper.IncludeItemByIndex(m_FunctionAt);
    while (clipper.Step())
      for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
        const GridFunction &f = *found[static_cast<size_t>(i)].second;
        ImGui::PushID(i);
        if (ImGui::Selectable(f.Name.c_str(), i == m_FunctionAt, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups)) {
          m_FunctionAt = i;
          if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            picked = &f;
        }
        if (by && i == m_FunctionAt)
          ImGui::SetScrollHereY(0.5f);
        ImGui::SameLine(font * 10.0f);
        ImGui::TextDisabled("%s", f.About.c_str());
        ImGui::PopID();
      }
    if (!count)
      ImGui::TextDisabled("No function is called that, or does it");
  }
  ImGui::EndChild();
  const GridFunction *now = count ? found[static_cast<size_t>(m_FunctionAt)].second : nullptr;
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + font * 34.0f);
  ImGui::TextUnformatted(now ? now->Use.c_str() : " ");
  ImGui::PopTextWrapPos();
  ImGui::BeginDisabled(!now);
  if (ImGui::Button("Insert") || (now && ImGui::IsKeyPressed(ImGuiKey_Enter, false)))
    picked = now;
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel"))
    ImGui::CloseCurrentPopup();
  if (picked)
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
  if (picked)
    InsertFunction(picked->Name);
}

} // namespace Sepia
