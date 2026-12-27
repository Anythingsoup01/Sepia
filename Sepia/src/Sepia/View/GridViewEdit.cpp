#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"
#include "Sepia/View/GridView.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

// Typing in cells: in place or in the bar above, with cells chosen for a
// formula by clicking them, functions offered as they're typed, and lists
// for cells that have one.
namespace Sepia {

using DocumentCore::CellRange;
using DocumentCore::CellRef;
using DocumentCore::GridFunction;

static const ImU32 ReferenceColours[] = {IM_COL32(40, 100, 220, 255), IM_COL32(200, 60, 50, 255),  IM_COL32(140, 70, 190, 255),
                                         IM_COL32(20, 140, 120, 255), IM_COL32(200, 120, 20, 255), IM_COL32(170, 40, 120, 255)};

static bool IsWord(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$' || static_cast<unsigned char>(c) >= 0x80; }

// Whether a place in a formula is inside a text in quotes, or a sheet's name.
static bool IsQuoted(const std::string &text, int at) {
  char open = 0;
  for (int i = 0; i < at && i < int(text.size()); ++i)
    if (open ? text[i] == open : text[i] == '"' || text[i] == '\'')
      open = open ? 0 : text[i];
  return open != 0;
}

void GridView::SetEditor(DocumentCore::IGridEdit *edit, Editor editor) {
  m_Edit = edit;
  m_Editor = std::move(editor);
  if (edit)
    m_Functions = edit->GetFunctions(), m_ThemeColours = edit->GetThemeColours();
}

bool GridView::NeedsFrame() const {
  return m_Dragging || m_ObjectDrag || m_Splitting || (m_ObjectText && m_ObjectText->Focus) || m_Sizing || m_Filling || m_DraggedTab || IsSearching() || m_TypingEnded || (m_Typing && (m_Typing->Focus || m_Typing->Replaced)) || !m_Message.empty();
}

void GridView::Refresh() {
  // The sheets there are now, each as it was left wherever it's been moved.
  std::vector<Sheet> now;
  const uint32_t shown = m_Sheets[m_Sheet].Info.Id;
  bool same = m_Grid.GetSheetCount() == m_Sheets.size();
  std::vector<std::optional<uint32_t>> places(m_Sheets.size()); // Where each has gone
  for (uint32_t i = 0; i < m_Grid.GetSheetCount(); ++i) {
    Sheet sheet;
    DocumentCore::GridSheet info = m_Grid.GetSheet(i);
    const auto was = std::find_if(m_Sheets.begin(), m_Sheets.end(), [&](const Sheet &s) { return s.Info.Id == info.Id; });
    if (was != m_Sheets.end()) {
      const uint32_t before = static_cast<uint32_t>(was - m_Sheets.begin());
      places[before] = i;
      same &= before == i;
      sheet = *was;
    } else {
      same = false;
      sheet.Range = info.Selected;
      sheet.Anchor = sheet.Active = {sheet.Range.Row0, sheet.Range.Column0};
    }
    sheet.Info = std::move(info);
    now.push_back(std::move(sheet));
  }
  if (now.empty())
    return;
  // In place, as whatever made the change (a drag, a key) may be using them.
  if (now.size() == m_Sheets.size())
    std::move(now.begin(), now.end(), m_Sheets.begin());
  else
    m_Sheets = std::move(now);
  if (!same) {
    // What's kept by sheets' places.
    m_Sheet = std::min(places[m_Sheet].value_or(m_Sheet), static_cast<uint32_t>(m_Sheets.size() - 1));
    std::erase_if(m_Back, [&](auto &b) {
      const auto to = std::get<0>(b) < places.size() ? places[std::get<0>(b)] : std::nullopt;
      std::get<0>(b) = to.value_or(0);
      return !to;
    });
    m_Matches.clear();
    m_Match = -1;
    m_SearchFrom = {m_Sheet, Now().Active};
    m_Tiles.clear();
    m_Bytes = 0;
    m_TabFollow = true;
  }
  if (Now().Info.Hidden) {
    // The nearest that isn't.
    for (uint32_t by = 1; by < m_Sheets.size() && Now().Info.Hidden; ++by)
      for (const int64_t i : {int64_t(m_Sheet) + by, int64_t(m_Sheet) - by})
        if (i >= 0 && i < int64_t(m_Sheets.size()) && !m_Sheets[static_cast<size_t>(i)].Info.Hidden) {
          m_Sheet = static_cast<uint32_t>(i);
          break;
        }
    m_TabFollow = true;
  }
  if (m_Sheets[m_Sheet].Info.Id != shown)
    m_Dragging = false;
  if (m_Copied && m_Copied->Cut)
    m_Copied.reset(); // Something else was changed first, or it's been put in
  if (m_Worker) {
    // (Any drawn before it changed aren't what it looks like now.)
    m_Worker->SetQueue(m_Client, {});
    std::vector<RenderWorker::Result> old;
    m_Worker->TakeResults(m_Client, 100000, old);
    for (RenderWorker::Result &result : old)
      m_Worker->Recycle(std::move(result.Bitmap));
  }
  for (auto &[key, tile] : m_Tiles)
    tile.Stale = true;
  m_Hovered.reset();
  m_Stale = m_ObjectsStale = true;
  m_ChartData.Read &= !m_ChartData.Error.empty(); // (Unless it's being put right)
}

void GridView::ShowChange(const DocumentCore::GridChange &change) {
  if (change.Sheet >= m_Sheets.size() || m_Sheets[change.Sheet].Info.Hidden)
    return;
  ShowSheet(change.Sheet);
  if (change.Objects)
    return;
  Select({change.Range.Row0, change.Range.Column0}, {change.Range.Row1, change.Range.Column1}, false);
  m_Follow = CellRef{change.Range.Row0, change.Range.Column0};
}

void GridView::Say(const std::string &message) {
  m_Message = message;
  m_MessageUntil = ImGui::GetTime() + 8.0;
}

// ---------------------------------------------------------------------------
// Typing

bool GridView::BeginTyping(const std::string &text, bool arrows, bool inBar) {
  if (!m_Edit || !m_Worker)
    return false;
  std::string error;
  bool can = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    can = m_Edit->CanChange(m_Sheet, Now().Anchor, error);
  }
  if (!can) {
    Say(error);
    return false;
  }
  m_Message.clear();
  Typing typing;
  typing.Sheet = m_Sheet;
  typing.At = Now().Anchor;
  typing.Before = m_Current.Input;
  typing.Text = text;
  typing.Arrows = arrows;
  typing.InBar = inBar;
  typing.Caret = static_cast<int>(text.size());
  typing.Replaced = !inBar;
  m_Typing = std::move(typing);
  ++m_TypingCount;
  m_Dragging = false;
  if (!inBar)
    m_Follow = m_Typing->At;
  return true;
}

void GridView::CancelTyping() {
  if (!m_Typing)
    return;
  const uint32_t sheet = m_Typing->Sheet;
  m_Typing.reset();
  m_TypingEnded = true;
  m_Pointing = m_Dragging = false;
  m_Message.clear();
  // (Its box isn't drawn again, or shows something else now.)
  ImGui::ClearActiveID();
  ImGui::SetNavCursorVisible(false);
  ShowSheet(sheet);
}

bool GridView::CommitTyping(bool wholeRange) {
  if (!m_Typing)
    return true;
  if (m_Typing->Text == m_Typing->Before && !wholeRange) {
    CancelTyping();
    return true;
  }
  const uint32_t sheet = m_Typing->Sheet;
  const CellRef at = m_Typing->At;
  const CellRange range = wholeRange ? m_Sheets[sheet].Range : CellRange{at.Row, at.Column, at.Row, at.Column};
  std::string error;
  if (!m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetCells(sheet, range, at, m_Typing->Text, why); }, error)) {
    Say(error);
    m_MessageUntil = 1e18; // For as long as it's wrong
    m_Typing->Focus = true;
    m_Typing->Replaced = true;
    return false;
  }
  CancelTyping();
  return true;
}

void GridView::SetText(std::string text, int caret) {
  m_Typing->Text = std::move(text);
  m_Typing->Caret = std::clamp(caret, 0, static_cast<int>(m_Typing->Text.size()));
  m_Typing->Replaced = true;
  m_Typing->Focus |= !m_Typing->Active;
}

void GridView::HandleTyping() {
  ImGuiIO &io = ImGui::GetIO();
  if (!m_Message.empty() && ImGui::GetTime() > m_MessageUntil)
    m_Message.clear();
  if (!io.WantTextInput)
    m_TypingEnded = false;
  if (!m_Typing)
    return;
  Typing &t = *m_Typing;
  const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
  // Whatever took the keyboard (a button, say) and has finished with it.
  if (!t.Active && !t.Focus && !popup && ImGui::GetActiveID() == 0 && !io.WantTextInput)
    t.Focus = t.Replaced = true;
  if (!t.Active && !t.Focus)
    return;
  if (popup)
    return;
  // What's typed while the box isn't there yet isn't lost.
  if (!t.Active && !io.InputQueueCharacters.empty()) {
    std::string more;
    for (const ImWchar c : io.InputQueueCharacters) {
      char utf8[5];
      if (c >= 32 && c != 127)
        more.append(utf8, static_cast<size_t>(ImTextCharToUtf8(utf8, c)));
    }
    io.InputQueueCharacters.resize(0);
    std::string text = t.Text;
    text.insert(static_cast<size_t>(t.Caret), more);
    SetText(std::move(text), t.Caret + static_cast<int>(more.size()));
  }

  auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };
  // Keys that are the cells' aren't the box's too.
  const ImGuiID mine = ImGui::GetID("##typing-keys");
  auto take = [&](ImGuiKey key) { ImGui::SetKeyOwner(key, mine, ImGuiInputFlags_LockThisFrame); };
  auto leave = [&](int rows, int columns, bool tab) {
    if (!CommitTyping())
      return;
    const CellRef from = Now().Anchor;
    CellRef next = Step(from, rows, columns);
    if (tab) {
      if (!m_TabColumn)
        m_TabColumn = from.Column;
    } else {
      if (rows > 0 && m_TabColumn)
        next.Column = *m_TabColumn;
      m_TabColumn.reset();
    }
    Select(next, next);
  };

  int from = 0;
  const auto hints = Hints(from);
  const int count = static_cast<int>(hints.size());
  t.Hint = count ? std::clamp(t.Hint, 0, count - 1) : 0;
  // With only "=" there the arrows choose cells, until the list's gone into.
  const bool all = HintsAll();
  t.Browsing &= all;
  const bool chosen = count && (!all || t.Browsing);

  if (pressed(ImGuiKey_Escape)) {
    take(ImGuiKey_Escape);
    if (count) {
      t.NoHints = true;
    } else {
      CancelTyping();
    }
    return;
  }
  for (const ImGuiKey key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter})
    if (pressed(key)) {
      take(key);
      if (io.KeyAlt) {
        // Another line. A box of one line can't have it.
        std::string text = t.Text;
        text.insert(static_cast<size_t>(t.Caret), "\n");
        if (t.InBar && t.Sheet == m_Sheet) {
          t.InBar = false;
          t.Active = false;
        }
        SetText(std::move(text), t.Caret + 1);
      } else if (io.KeyCtrl) {
        CommitTyping(true);
      } else if (t.Browsing) {
        TakeHint(*hints[static_cast<size_t>(t.Hint)], from);
      } else {
        leave(io.KeyShift ? -1 : 1, 0, false);
      }
      return;
    }
  if (pressed(ImGuiKey_Tab) && !io.KeyCtrl) {
    take(ImGuiKey_Tab);
    if (chosen) {
      TakeHint(*hints[static_cast<size_t>(t.Hint)], from);
    } else {
      leave(0, io.KeyShift ? -1 : 1, true);
    }
    return;
  }
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) {
    m_SaveRequested = CommitTyping();
    return;
  }
  if (pressed(ImGuiKey_F2)) {
    t.Arrows = !t.Arrows;
    return;
  }
  if (pressed(ImGuiKey_F4)) {
    TurnReference();
    return;
  }
  const int down = pressed(ImGuiKey_DownArrow) ? 1 : pressed(ImGuiKey_UpArrow) ? -1 : 0;
  const int right = pressed(ImGuiKey_RightArrow) ? 1 : pressed(ImGuiKey_LeftArrow) ? -1 : 0;
  if (const int page = pressed(ImGuiKey_PageDown) ? 1 : pressed(ImGuiKey_PageUp) ? -1 : 0; page && count) {
    t.Hint = std::exchange(t.Browsing, all) || !all ? std::clamp(t.Hint + page * 10, 0, count - 1) : 0;
    t.Replaced = true;
    return;
  }
  if (down && chosen) {
    t.Hint = (t.Hint + down + count) % count;
    t.Replaced = true; // The caret stays where it was
    return;
  }
  if ((down || right) && !t.Arrows) {
    if (CanPoint()) {
      CellRef to = t.Pointed && t.PointedSheet == m_Sheet ? t.PointActive : t.Sheet == m_Sheet ? t.At : Now().Anchor;
      if (io.KeyCtrl) {
        std::unique_lock pause = m_Worker->Pause();
        to = m_Grid.GetEdge(m_Sheet, to, down, right);
      } else {
        to = Step(to, down, right);
      }
      Point(io.KeyShift && t.Pointed ? t.PointAnchor : to, to);
      m_Follow = to;
    } else {
      leave(down, right, false);
    }
  }
}

// ---------------------------------------------------------------------------
// The box

// A box for text, in the cell or the bar. True when it's just been given
// the keyboard.
bool GridView::DrawTyping(const char *id, std::string &text, bool multiline, ImVec2 size, ImGuiInputTextFlags flags) {
  struct Ends {
    std::string *Text;
    Typing *Of;
  };
  Typing *of = m_Typing && &text == &m_Typing->Text ? &*m_Typing : nullptr;
  Ends ends{&text, of};
  auto callback = [](ImGuiInputTextCallbackData *data) {
    Ends &e = *static_cast<Ends *>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
      e.Text->resize(static_cast<size_t>(data->BufTextLen));
      data->Buf = e.Text->data();
    } else if (data->EventFlag == ImGuiInputTextFlags_CallbackAlways && e.Of) {
      if (e.Of->Replaced) {
        // (A copy: putting it in the box writes over it.)
        const std::string wanted = *e.Text;
        if (wanted != std::string_view(data->Buf, static_cast<size_t>(data->BufTextLen))) {
          data->DeleteChars(0, data->BufTextLen);
          data->InsertChars(0, wanted.data(), wanted.data() + wanted.size());
        }
        data->CursorPos = data->SelectionStart = data->SelectionEnd = std::min(e.Of->Caret, data->BufTextLen);
        e.Of->Replaced = false;
      }
      if (e.Of->Caret != data->CursorPos)
        e.Of->Pointed.reset(), e.Of->Hint = 0;
      e.Of->Caret = data->CursorPos;
    }
    return 0;
  };
  if (of && of->Focus && !of->Active)
    ImGui::SetKeyboardFocusHere();
  const std::string before = of ? text : std::string();
  flags |= ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways;
  if (multiline)
    ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, size, flags | ImGuiInputTextFlags_CtrlEnterForNewLine, callback, &ends);
  else
    ImGui::InputText(id, text.data(), text.capacity() + 1, flags, callback, &ends);
  const bool active = ImGui::IsItemActive();
  if (of) {
    of->Active = active;
    if (active)
      of->Focus = false;
    if (text != before) {
      of->NoHints = false;
      of->Hint = 0;
      m_Message.clear();
    }
  }
  return ImGui::IsItemActivated();
}

void GridView::CellBox(CellRef cell, ImVec2 &min, ImVec2 &max) const {
  const Sheet &s = m_Sheets[m_Sheet];
  const CellRange *merged = MergedAt(cell);
  const bool splitX = IsSplit(false), splitY = IsSplit(true);
  const CellRange r = merged ? *merged : CellRange{cell.Row, cell.Column, cell.Row, cell.Column};
  auto along = [&](const DocumentCore::GridAxis &axis, uint32_t index, uint32_t frozen, float origin, float past, double scrolled) {
    const double start = axis.StartOf(index);
    if (index < frozen || !frozen)
      return origin + static_cast<float>(std::clamp(double(Pixel(start)) - (frozen ? 0.0 : double(std::llround(scrolled * m_Scale))), -1e5, 1e5));
    return past + static_cast<float>(std::clamp(double(Pixel(start) - Pixel(axis.StartOf(frozen)) - std::llround(scrolled * m_Scale)), -1e5, 1e5));
  };
  min = ImVec2(along(s.Info.Columns, r.Column0, s.Info.FrozenColumns, m_GridMin.x, m_CellsMin.x, s.X),
               along(s.Info.Rows, r.Row0, s.Info.FrozenRows, m_GridMin.y, m_CellsMin.y, s.Y));
  if (splitX)
    min.x = LineAt(false, r.Column0);
  if (splitY)
    min.y = LineAt(true, r.Row0);
  max = ImVec2(min.x + static_cast<float>(Pixel(s.Info.Columns.StartOf(r.Column1 + 1)) - Pixel(s.Info.Columns.StartOf(r.Column0))),
               min.y + static_cast<float>(Pixel(s.Info.Rows.StartOf(r.Row1 + 1)) - Pixel(s.Info.Rows.StartOf(r.Row0))));
}

void GridView::DrawTypingInCell(ImVec2 min, ImVec2 max) {
  ImVec2 a, b;
  CellBox(m_Typing->At, a, b);
  const ImGuiStyle &style = ImGui::GetStyle();
  // As large as the cells' usual text, and never too small to read.
  const float pixels = std::clamp(11.0f * m_Scale, 13.0f, 40.0f);
  ImGui::PushFont(nullptr, pixels / std::max(0.1f, style.FontScaleMain * style.FontScaleDpi));
  const ImVec2 padding(3.0f, 2.0f);
  // As wide as what's typed, to the edge of the window; then on more lines.
  const float room = std::max(80.0f, max.x - std::max(a.x, min.x) - 4.0f);
  const float wanted = ImGui::CalcTextSize(m_Typing->Text.c_str()).x + padding.x * 2.0f + ImGui::GetFontSize() * 1.2f;
  const float width = std::clamp(std::max(b.x - a.x + 1.0f, wanted), 40.0f, room);
  const std::string shown = m_Typing->Text + (m_Typing->Text.ends_with('\n') || m_Typing->Text.empty() ? " " : "");
  const float height = std::min(ImGui::CalcTextSize(shown.c_str(), nullptr, false, width - padding.x * 2.0f - 1.0f).y + padding.y * 2.0f + 2.0f, max.y - min.y);
  const ImVec2 size(width, std::max(height, std::min(b.y - a.y + 1.0f, max.y - min.y)));
  // Always somewhere in sight.
  const ImVec2 at(std::clamp(a.x - 1.0f, min.x, std::max(min.x, max.x - size.x)), std::clamp(a.y - 1.0f, min.y, std::max(min.y, max.y - size.y)));
  const bool night = m_Worker->IsNight();
  if (m_Typing->InBar) {
    // Typed above: only shown here.
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + size.x, at.y + size.y);
    draw->PushClipRect(min, max, true);
    draw->AddRectFilled(at, end, night ? IM_COL32(40, 40, 40, 255) : IM_COL32_WHITE);
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(at.x + padding.x, at.y + padding.y),
                  night ? IM_COL32(230, 230, 230, 255) : IM_COL32(20, 20, 20, 255), m_Typing->Text.c_str(), nullptr, width - padding.x * 2.0f);
    draw->AddRect(ImVec2(at.x - 1, at.y - 1), ImVec2(end.x + 1, end.y + 1), IM_COL32(33, 135, 80, 255), 0, 0, 2.0f);
    draw->PopClipRect();
    ImGui::PopFont();
    return;
  }
  ImGui::SetCursorScreenPos(at);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, padding);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, night ? IM_COL32(40, 40, 40, 255) : IM_COL32_WHITE);
  ImGui::PushStyleColor(ImGuiCol_Text, night ? IM_COL32(230, 230, 230, 255) : IM_COL32(20, 20, 20, 255));
  ImGui::PushStyleColor(ImGuiCol_InputTextCursor, night ? IM_COL32_WHITE : IM_COL32_BLACK);
  ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, IM_COL32(33, 135, 80, 110));
  ImGui::PushID(m_TypingCount);
  DrawTyping("##in-cell", m_Typing->Text, true, size, ImGuiInputTextFlags_WordWrap);
  ImGui::PopID();
  ImGui::PopStyleColor(4);
  ImGui::PopStyleVar(3);
  ImGui::PopFont();
  ImGui::GetForegroundDrawList()->AddRect(ImVec2(at.x - 1, at.y - 1), ImVec2(at.x + size.x + 1, at.y + size.y + 1), IM_COL32(33, 135, 80, 255), 0, 0, 2.0f);
  DrawHints(ImVec2(at.x, at.y + size.y + 4.0f));
}

// ---------------------------------------------------------------------------
// Functions

// Those that begin with what's being typed, and where that starts.
std::vector<const GridFunction *> GridView::Hints(int &from) const {
  std::vector<const GridFunction *> out;
  if (!m_Typing || m_Typing->NoHints || m_Typing->Pointed || m_Typing->Text.empty() || m_Typing->Text[0] != '=')
    return out;
  const std::string &text = m_Typing->Text;
  const int caret = std::min(m_Typing->Caret, static_cast<int>(text.size()));
  from = caret;
  if (HintsAll()) {
    for (const GridFunction &f : m_Functions)
      out.push_back(&f);
    std::sort(out.begin(), out.end(), [](const GridFunction *a, const GridFunction *b) { return a->Name < b->Name; });
    return out;
  }
  while (from > 1 && IsWord(text[static_cast<size_t>(from - 1)]))
    --from;
  if (from == caret || (caret < int(text.size()) && (IsWord(text[size_t(caret)]) || text[size_t(caret)] == '(')) || IsQuoted(text, from) ||
      !std::isalpha(static_cast<unsigned char>(text[size_t(from)])))
    return out;
  const std::string typed = text.substr(size_t(from), size_t(caret - from));
  for (const GridFunction &f : m_Functions)
    if (ImStrnicmp(f.Name.c_str(), typed.c_str(), typed.size()) == 0)
      out.push_back(&f);
  std::stable_sort(out.begin(), out.end(), [](const GridFunction *a, const GridFunction *b) { return a->Name < b->Name; });
  return out;
}

bool GridView::HintsAll() const { return m_Typing && m_Typing->Text == "=" && m_Typing->Caret == 1; }

void GridView::TakeHint(const GridFunction &function, int from) {
  const std::string name = function.Name + "(";
  std::string text = m_Typing->Text;
  text.replace(static_cast<size_t>(from), static_cast<size_t>(m_Typing->Caret - from), name);
  SetText(std::move(text), from + static_cast<int>(name.size()));
}

void GridView::DrawHints(ImVec2 below) {
  int from = 0;
  const auto hints = Hints(from);
  const GridFunction *in = nullptr;
  if (hints.empty() && !m_Typing->NoHints && !m_Typing->Text.empty() && m_Typing->Text[0] == '=') {
    // The function the caret's among what's given to.
    const std::string &text = m_Typing->Text;
    int depth = 0;
    char quoted = 0;
    for (int i = std::min(m_Typing->Caret, int(text.size())) - 1; i > 0 && !in; --i) {
      const char c = text[size_t(i)];
      if (quoted ? c == quoted : c == '"' || c == '\'')
        quoted = quoted ? 0 : c;
      else if (quoted)
        continue;
      else if (c == ')')
        ++depth;
      else if (c == '(' && depth-- == 0) {
        int start = i;
        while (start > 1 && IsWord(text[size_t(start - 1)]))
          --start;
        const std::string name = text.substr(size_t(start), size_t(i - start));
        for (const GridFunction &f : m_Functions)
          if (ImStricmp(f.Name.c_str(), name.c_str()) == 0)
            in = &f;
        depth = 0;
      }
    }
  }
  if (hints.empty() && !in && m_Message.empty())
    return;
  if (!m_Message.empty()) {
    DrawMessage(below);
    return;
  }
  ImGui::SetNextWindowPos(below, ImGuiCond_Always);
  // Over everything, without taking the keyboard from the box.
  const GridFunction *taken = nullptr;
  ImGui::SetNextWindowBgAlpha(1.0f);
  if (ImGui::Begin("##hints", nullptr,
                   ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
    const float font = ImGui::GetFontSize();
    const bool all = HintsAll();
    if (const int count = static_cast<int>(hints.size())) {
      const int now = all && !m_Typing->Browsing ? -1 : m_Typing->Hint;
      const bool follow = now != m_HintShown;
      m_HintShown = now;
      const float line = ImGui::GetTextLineHeightWithSpacing();
      const float room = ImGui::GetMainViewport()->WorkPos.y + ImGui::GetMainViewport()->WorkSize.y - below.y - line * 3.0f;
      const int most = std::clamp(static_cast<int>(room / line), 4, 10);
      ImGui::BeginChild("##offered", ImVec2(font * 36.0f, line * static_cast<float>(std::min(count, most))), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);
      ImGuiListClipper clipper;
      clipper.Begin(count);
      if (follow && now >= 0)
        clipper.IncludeItemByIndex(now);
      while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
          const GridFunction &f = *hints[static_cast<size_t>(i)];
          ImGui::PushID(i);
          if (ImGui::Selectable(f.Name.c_str(), i == now))
            taken = &f;
          if (follow && i == now)
            ImGui::SetScrollHereY(0.5f);
          ImGui::SameLine(font * 9.0f);
          ImGui::TextDisabled("%s", f.About.c_str());
          ImGui::PopID();
        }
      ImGui::EndChild();
      if (all)
        ImGui::TextDisabled("%d functions: type the start of one, click it, or go through them with Page Down", count);
      else
        ImGui::TextDisabled("Tab puts it in");
    }
    if (in) {
      ImGui::TextUnformatted(in->Use.c_str());
      ImGui::TextDisabled("%s", in->About.c_str());
    }
  }
  ImGui::End();
  if (taken)
    TakeHint(*taken, from);
}

void GridView::DrawMessage(ImVec2 below) {
  ImGui::SetNextWindowPos(below, ImGuiCond_Always);
  if (ImGui::Begin("##message", nullptr,
                   ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.55f, 1.0f), "%s", m_Message.c_str());
    ImGui::PopTextWrapPos();
  }
  ImGui::End();
}

void GridView::InsertFunction(const std::string &name) {
  if (!m_Edit)
    return;
  if (!m_Typing || m_Typing->Text.empty() || m_Typing->Text[0] != '=') {
    if (m_Typing && !CommitTyping())
      return;
    if (BeginTyping("=" + name + "()", false))
      m_Typing->Caret = static_cast<int>(name.size()) + 2;
    return;
  }
  std::string text = m_Typing->Text;
  int at = std::max(1, m_Typing->Caret);
  // (In place of the start of a name.)
  int from = 0;
  if (!Hints(from).empty() && from >= 1 && from < at)
    text.erase(static_cast<size_t>(from), static_cast<size_t>(at - from)), at = from;
  text.insert(static_cast<size_t>(at), name + "()");
  SetText(std::move(text), at + static_cast<int>(name.size()) + 1);
}

// The numbers above the cell added up, or those left of it; for several
// rows chosen, each column's under it.
void GridView::InsertSum() {
  if (!m_Edit || !m_Worker || (m_Typing && !CommitTyping()))
    return;
  const Sheet &s = Now();
  const CellRange r = s.Range;
  auto sum = [](const CellRange &of) {
    const std::string first = DocumentCore::CellName({of.Row0, of.Column0}), last = DocumentCore::CellName({of.Row1, of.Column1});
    return "=SUM(" + (first == last ? first : first + ":" + last) + ")";
  };
  const CellRange *merged = MergedAt(s.Anchor);
  if (r.Row1 > r.Row0 && !(merged && *merged == r) && r.Row1 + 1 < s.Info.Rows.GetCount()) {
    uint32_t row = r.Row1 + 1;
    {
      std::unique_lock pause = m_Worker->Pause();
      if (m_Grid.GetTotals(m_Sheet, {r.Row1, r.Column0, r.Row1, r.Column1}).Filled == 0)
        row = r.Row1;
    }
    const std::string text = sum({r.Row0, r.Column0, row - 1, r.Column0});
    const CellRange to{row, r.Column0, row, r.Column1};
    std::string error;
    if (!m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetCells(m_Sheet, to, {row, r.Column0}, text, why); }, error))
      Say(error);
    else
      m_Follow = CellRef{row, r.Column0};
    return;
  }
  CellRange of{s.Anchor.Row, s.Anchor.Column, s.Anchor.Row, s.Anchor.Column};
  bool any = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    auto number = [&](uint32_t row, uint32_t column) { return m_Grid.GetTotals(m_Sheet, {row, column, row, column}).Numbers > 0; };
    const CellRef at = s.Anchor;
    uint32_t to = at.Row;
    // Up over a gap of a row or so, then as far as there are numbers.
    while (to > 0 && at.Row - to < 2 && !number(to - 1, at.Column))
      --to;
    uint32_t first = to;
    while (first > 0 && to - first < 20000 && number(first - 1, at.Column))
      --first;
    if (first < to) {
      of = {first, at.Column, to - 1, at.Column};
      any = true;
    } else {
      to = first = at.Column;
      while (first > 0 && number(at.Row, first - 1))
        --first;
      if (first < to) {
        of = {at.Row, first, at.Row, to - 1};
        any = true;
      }
    }
  }
  const std::string text = any ? sum(of) : "=SUM()";
  if (!BeginTyping(text, false))
    return;
  m_Typing->Caret = static_cast<int>(text.size()) - 1;
  if (any) {
    // Choosing other cells puts them in place of these.
    m_Typing->Pointed = {5, m_Typing->Caret};
    m_Typing->PointedSheet = m_Sheet;
    m_Typing->PointAnchor = {of.Row0, of.Column0};
    m_Typing->PointActive = {of.Row1, of.Column1};
  }
}

// ---------------------------------------------------------------------------
// References

bool GridView::CanPoint() const {
  if (!m_Typing || m_Typing->Text.empty() || (m_Typing->Text[0] != '=' && m_Typing->Text[0] != '+'))
    return false;
  const std::string &text = m_Typing->Text;
  const int caret = std::min(m_Typing->Caret, static_cast<int>(text.size()));
  if (m_Typing->Pointed && m_Typing->Pointed->second == caret)
    return true;
  if (caret == 0 || IsQuoted(text, caret))
    return false;
  int before = caret - 1, after = caret;
  while (before > 0 && text[size_t(before)] == ' ')
    --before;
  while (after < int(text.size()) && text[size_t(after)] == ' ')
    ++after;
  return std::string_view("=(,+-*/^&<>:;{").find(text[size_t(before)]) != std::string_view::npos &&
         (after == int(text.size()) || std::string_view("),+-*/^&<>:;}=").find(text[size_t(after)]) != std::string_view::npos);
}

void GridView::Point(CellRef anchor, CellRef active) {
  if (!m_Typing)
    return;
  Typing &t = *m_Typing;
  const auto &info = Now().Info;
  const CellRange r = Grown({std::min(anchor.Row, active.Row), std::min(anchor.Column, active.Column), std::max(anchor.Row, active.Row),
                             std::max(anchor.Column, active.Column)});
  const CellRange *merged = MergedAt(anchor);
  std::string name;
  if (r.Row0 == 0 && r.Row1 + 1 == info.Rows.GetCount())
    name = DocumentCore::ColumnName(r.Column0) + ":" + DocumentCore::ColumnName(r.Column1);
  else if (r.Column0 == 0 && r.Column1 + 1 == info.Columns.GetCount())
    name = std::to_string(r.Row0 + 1) + ":" + std::to_string(r.Row1 + 1);
  else if ((r.Row0 == r.Row1 && r.Column0 == r.Column1) || (merged && *merged == r))
    name = DocumentCore::CellName({r.Row0, r.Column0});
  else
    name = DocumentCore::CellName({r.Row0, r.Column0}) + ":" + DocumentCore::CellName({r.Row1, r.Column1});
  if (m_Sheet != t.Sheet) {
    std::string sheet;
    bool plain = !std::isdigit(static_cast<unsigned char>(info.Name.empty() ? '0' : info.Name[0]));
    for (const char c : info.Name) {
      plain &= std::isalnum(static_cast<unsigned char>(c)) || c == '_';
      sheet += c == '\'' ? "''" : std::string(1, c);
    }
    // (One such as "AB12" would be a cell.)
    plain &= !DocumentCore::ReadCellName(info.Name);
    name = (plain ? sheet : "'" + sheet + "'") + "!" + name;
  }
  std::string text = t.Text;
  const int from = t.Pointed ? t.Pointed->first : t.Caret, to = t.Pointed ? t.Pointed->second : t.Caret;
  text.replace(static_cast<size_t>(from), static_cast<size_t>(to - from), name);
  SetText(std::move(text), from + static_cast<int>(name.size()));
  t.Pointed = {from, t.Caret};
  t.PointedSheet = m_Sheet;
  t.PointAnchor = anchor;
  t.PointActive = active;
}

namespace {
// A reference in a formula: where it is, and what to.
struct Reference {
  int From = 0, To = 0;
  std::string Sheet;
  CellRange Range;
};

std::vector<Reference> ReferencesIn(const std::string &text) {
  std::vector<Reference> out;
  const int size = static_cast<int>(text.size());
  for (int i = 1; i < size;) {
    const char c = text[size_t(i)];
    if (c == '"') {
      for (++i; i < size && text[size_t(i)] != '"'; ++i) {
      }
      ++i;
      continue;
    }
    if (c != '\'' && !IsWord(c)) {
      ++i;
      continue;
    }
    Reference r;
    r.From = i;
    if (c == '\'') {
      for (++i; i < size && (text[size_t(i)] != '\'' || (i + 1 < size && text[size_t(i + 1)] == '\'')); ++i) {
        i += text[size_t(i)] == '\'';
        r.Sheet += text[size_t(i)];
      }
      ++i;
      if (i >= size || text[size_t(i)] != '!')
        continue;
      ++i;
    }
    int start = i;
    while (i < size && IsWord(text[size_t(i)]))
      ++i;
    if (r.Sheet.empty() && i < size && text[size_t(i)] == '!') {
      r.Sheet = text.substr(size_t(start), size_t(i - start));
      start = ++i;
      while (i < size && IsWord(text[size_t(i)]))
        ++i;
    }
    if (i < size && (text[size_t(i)] == '(' || text[size_t(i)] == '['))
      continue; // A function, a table
    if (i < size && text[size_t(i)] == ':') {
      int end = i + 1;
      while (end < size && IsWord(text[size_t(end)]))
        ++end;
      if (const auto whole = DocumentCore::ReadCellName(text.substr(size_t(start), size_t(end - start)))) {
        r.To = i = end;
        r.Range = *whole;
        out.push_back(r);
        continue;
      }
    }
    if (const auto one = i > start ? DocumentCore::ReadCellName(text.substr(size_t(start), size_t(i - start))) : std::nullopt) {
      r.To = i;
      r.Range = *one;
      out.push_back(r);
    }
    if (i == start)
      ++i;
  }
  return out;
}
} // namespace

void GridView::DrawReferences(ImDrawList *draw, const std::function<void(const CellRange &, ImVec2 &, ImVec2 &)> &box) {
  if (m_Typing->Text.empty() || m_Typing->Text[0] != '=')
    return;
  size_t i = 0;
  for (const Reference &r : ReferencesIn(m_Typing->Text)) {
    const ImU32 colour = ReferenceColours[i++ % std::size(ReferenceColours)];
    const uint32_t sheet = r.Sheet.empty() ? m_Typing->Sheet : [&] {
      for (uint32_t k = 0; k < m_Sheets.size(); ++k)
        if (ImStricmp(m_Sheets[k].Info.Name.c_str(), r.Sheet.c_str()) == 0)
          return k;
      return UINT32_MAX;
    }();
    if (sheet != m_Sheet)
      continue;
    const CellRange *merged = MergedAt({r.Range.Row0, r.Range.Column0});
    const bool one = r.Range.Row0 == r.Range.Row1 && r.Range.Column0 == r.Range.Column1;
    ImVec2 a, b;
    box(merged && one ? *merged : r.Range, a, b);
    draw->AddRectFilled(a, b, (colour & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 28));
    draw->AddRect(a, ImVec2(b.x - 1, b.y - 1), colour, 0, 0, 1.5f);
  }
}

void GridView::TurnReference() {
  if (m_Typing->Text.empty() || m_Typing->Text[0] != '=')
    return;
  for (const Reference &r : ReferencesIn(m_Typing->Text)) {
    if (m_Typing->Caret < r.From || m_Typing->Caret > r.To)
      continue;
    std::string part = m_Typing->Text.substr(size_t(r.From), size_t(r.To - r.From));
    const size_t mark = part.rfind('!');
    const std::string sheet = mark == std::string::npos ? "" : part.substr(0, mark + 1);
    std::string cells = part.substr(sheet.size());
    // Both kept, the row, the column, neither.
    const std::string first = cells.substr(0, cells.find(':'));
    const bool column = first.starts_with('$'), row = first.find('$', 1) != std::string::npos;
    const bool nextColumn = (!column && !row) || (!column && row), nextRow = (!column && !row) || (column && row);
    std::string out;
    for (size_t i = 0; i < cells.size(); ++i) {
      if (cells[i] == '$')
        continue;
      const bool starts = out.empty() || out.back() == ':';
      const bool digit = std::isdigit(static_cast<unsigned char>(cells[i])) != 0;
      if (starts && !digit && cells[i] != ':' && nextColumn)
        out += '$';
      else if (digit && (starts || !std::isdigit(static_cast<unsigned char>(out.back()))) && nextRow)
        out += '$';
      out += cells[i];
    }
    std::string text = m_Typing->Text;
    text.replace(size_t(r.From), size_t(r.To - r.From), sheet + out);
    SetText(std::move(text), r.From + static_cast<int>(sheet.size() + out.size()));
    m_Typing->Pointed.reset();
    return;
  }
}

// ---------------------------------------------------------------------------
// Without a box

void GridView::HandleEditKeys() {
  ImGuiIO &io = ImGui::GetIO();
  if (!m_Edit || m_Typing || (io.WantTextInput && !m_TypingEnded) || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup))
    return;
  auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
  if (io.KeyAlt) {
    if (pressed(ImGuiKey_DownArrow) && m_HasList)
      m_OpenList = true;
    else if (pressed(ImGuiKey_Equal) && m_Chosen.empty())
      InsertSum();
    return;
  }
  if (io.KeyCtrl) {
    using DocumentCore::TextFormat;
    auto text = [&](uint32_t what, bool TextFormat::*to, bool now) {
      DocumentCore::GridFormat f;
      f.Text.Set = what;
      f.Text.*to = !now;
      Format(f);
    };
    if (pressed(ImGuiKey_V))
      PasteHeld(io.KeyShift ? DocumentCore::GridPaste::Values : DocumentCore::GridPaste::All);
    else if (pressed(ImGuiKey_X))
      Copy(true);
    else if (io.KeyShift)
      return;
    else if (pressed(ImGuiKey_D))
      Fill(true);
    else if (pressed(ImGuiKey_R))
      Fill(false);
    else if (pressed(ImGuiKey_B))
      text(TextFormat::SetBold, &TextFormat::Bold, m_Style.Text.Bold);
    else if (pressed(ImGuiKey_I))
      text(TextFormat::SetItalic, &TextFormat::Italic, m_Style.Text.Italic);
    else if (pressed(ImGuiKey_U))
      text(TextFormat::SetUnderline, &TextFormat::Underline, m_Style.Text.Underline);
    return;
  }
  if (pressed(ImGuiKey_Escape) && m_Copied) {
    m_Copied.reset();
  } else if (pressed(ImGuiKey_F2)) {
    BeginTyping(m_Current.Input, true);
  } else if (pressed(ImGuiKey_Delete)) {
    ClearCells();
  } else if (pressed(ImGuiKey_Backspace)) {
    BeginTyping("", false);
  } else if (!io.InputQueueCharacters.empty()) {
    std::string typed;
    for (const ImWchar c : io.InputQueueCharacters) {
      char utf8[5];
      if (c >= 32 && c != 127)
        typed.append(utf8, static_cast<size_t>(ImTextCharToUtf8(utf8, c)));
    }
    // (Shift and space choose the row.)
    if (typed.empty() || (typed == " " && io.KeyShift))
      return;
    io.InputQueueCharacters.resize(0);
    // A percent's cell keeps its sign.
    if (BeginTyping(typed, false) && m_Current.Text.ends_with('%') && typed.size() == 1 && std::isdigit(static_cast<unsigned char>(typed[0]))) {
      m_Typing->Text += "%";
      m_Typing->Caret = 1;
    }
  }
}

void GridView::ClearCells() {
  if (!m_Edit)
    return;
  std::string error;
  if (!m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.ClearCells(m_Sheet, Now().Range, why); }, error))
    Say(error);
}

void GridView::Paste(const std::string &text) {
  if (!m_Edit || text.empty())
    return;
  // Rows on lines and cells between tabs, as spreadsheets and web pages'
  // tables copy; one with either in it is in quotes.
  std::vector<std::vector<std::string>> rows(1);
  std::string cell;
  bool quoted = false, start = true;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quoted) {
      if (c == '"' && i + 1 < text.size() && text[i + 1] == '"')
        cell += '"', ++i;
      else if (c == '"')
        quoted = false;
      else if (c != '\r')
        cell += c;
      continue;
    }
    if (c == '"' && start) {
      // Only if it ends as one does.
      size_t end = i + 1;
      while (end < text.size() && (text[end] != '"' || (end + 1 < text.size() && text[end + 1] == '"')))
        end += text[end] == '"' ? 2 : 1;
      const char next = end + 1 < text.size() ? text[end + 1] : '\n';
      const std::string_view in = std::string_view(text).substr(i, std::min(end, text.size()) - i);
      if (end < text.size() && (next == '\t' || next == '\n' || next == '\r') && in.find_first_of("\t\n\"", 1) != std::string_view::npos) {
        quoted = true;
        start = false;
        continue;
      }
    }
    start = false;
    if (c == '\t') {
      rows.back().push_back(std::move(cell));
      cell.clear();
      start = true;
    } else if (c == '\n') {
      rows.back().push_back(std::move(cell));
      cell.clear();
      rows.emplace_back();
      start = true;
    } else if (c != '\r') {
      cell += c;
    }
  }
  if (!cell.empty() || !rows.back().empty())
    rows.back().push_back(std::move(cell));
  else if (rows.size() > 1)
    rows.pop_back(); // The last line's end
  size_t widest = 0;
  for (const auto &row : rows)
    widest = std::max(widest, row.size());
  if (!widest)
    return;
  const uint32_t sheet = m_Sheet;
  const CellRange r = Now().Range;
  std::string error;
  bool ok = false;
  CellRange into = r;
  if (rows.size() == 1 && widest == 1) {
    // One thing goes in every cell chosen.
    ok = m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetCells(sheet, r, {r.Row0, r.Column0}, rows[0][0], why); }, error);
  } else {
    into = {r.Row0, r.Column0, r.Row0 + static_cast<uint32_t>(rows.size()) - 1, r.Column0 + static_cast<uint32_t>(widest) - 1};
    ok = m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetTexts(sheet, {r.Row0, r.Column0}, rows, why); }, error);
  }
  if (!ok) {
    Say(error);
    return;
  }
  Select({into.Row0, into.Column0}, {into.Row1, into.Column1}, false);
  m_Follow = CellRef{into.Row0, into.Column0};
}

void GridView::DrawChoices(ImVec2 min, ImVec2 max) {
  const CellRef at = Now().Anchor;
  ImVec2 a, b;
  CellBox(at, a, b);
  const bool inSight = b.x > min.x && a.x < max.x && b.y > min.y && a.y < max.y;
  if (!m_Message.empty() && inSight)
    DrawMessage(ImVec2(std::max(a.x, min.x), std::min(b.y + 4.0f, max.y - 20.0f)));
  const float size = std::floor(ImGui::GetFontSize() * 1.2f);
  if (m_HasList && inSight) {
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 p(b.x, b.y - size - 1), q(b.x + size, b.y - 1);
    const bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, q);
    draw->PushClipRect(min, max, true);
    draw->AddRectFilled(p, q, over ? IM_COL32(210, 210, 215, 255) : IM_COL32(232, 232, 236, 255));
    draw->AddRect(p, q, IM_COL32(130, 130, 135, 255));
    const ImVec2 c((p.x + q.x) / 2, (p.y + q.y) / 2);
    const float k = size * 0.22f;
    draw->AddTriangleFilled(ImVec2(c.x - k, c.y - k * 0.6f), ImVec2(c.x + k, c.y - k * 0.6f), ImVec2(c.x, c.y + k * 0.8f), IM_COL32(60, 60, 65, 255));
    draw->PopClipRect();
  }
  if (std::exchange(m_OpenList, false) && m_HasList) {
    m_ChoiceFilter[0] = 0;
    ImGui::OpenPopup("##choices");
  }
  ImGui::SetNextWindowPos(ImVec2(std::max(a.x, min.x), b.y + 1.0f), ImGuiCond_Appearing);
  if (!ImGui::BeginPopup("##choices"))
    return;
  std::optional<std::string> chosen;
  if (m_Choices.empty()) {
    ImGui::TextDisabled("This cell's list is empty: the cells it was made from aren't there");
  } else {
    float width = b.x - a.x;
    for (size_t i = 0; i < m_Choices.size() && i < 500; ++i)
      width = std::max(width, ImGui::CalcTextSize(m_Choices[i].c_str()).x);
    width = std::min(width + ImGui::GetFontSize() * 2.0f, ImGui::GetFontSize() * 36.0f);
    bool enter = false;
    if (m_Choices.size() > 12) {
      if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
      ImGui::SetNextItemWidth(width);
      enter = ImGui::InputTextWithHint("##filter", "Type to narrow the list", m_ChoiceFilter, sizeof(m_ChoiceFilter), ImGuiInputTextFlags_EnterReturnsTrue);
    }
    std::vector<size_t> shown;
    for (size_t i = 0; i < m_Choices.size(); ++i)
      if (!m_ChoiceFilter[0] || ImStristr(m_Choices[i].c_str(), nullptr, m_ChoiceFilter, nullptr))
        shown.push_back(i);
    if (enter && !shown.empty())
      chosen = m_Choices[shown[0]];
    const float line = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##list", ImVec2(width, line * std::clamp<float>(float(shown.size()), 1.0f, 12.0f) + 4.0f))) {
      const bool appearing = ImGui::IsWindowAppearing();
      ImGuiListClipper clipper;
      clipper.Begin(static_cast<int>(shown.size()));
      if (appearing)
        for (size_t i = 0; i < shown.size(); ++i)
          if (m_Choices[shown[i]] == m_Current.Text)
            clipper.IncludeItemByIndex(static_cast<int>(i));
      while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
          const std::string &choice = m_Choices[shown[size_t(i)]];
          const bool now = choice == m_Current.Text;
          ImGui::PushID(i);
          if (ImGui::Selectable(choice.c_str(), now))
            chosen = choice;
          if (now && appearing)
            ImGui::SetScrollHereY(0.3f);
          ImGui::PopID();
        }
    }
    ImGui::EndChild();
  }
  if (chosen) {
    ImGui::CloseCurrentPopup();
    std::string error;
    const uint32_t sheet = m_Sheet;
    const std::string text = *chosen; // (Read again after the change)
    if (!m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetCells(sheet, {at.Row, at.Column, at.Row, at.Column}, at, text, why); }, error))
      Say(error);
  }
  ImGui::EndPopup();
}

} // namespace Sepia
