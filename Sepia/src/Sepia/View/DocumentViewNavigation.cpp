// Finding text, choosing and copying it, following links, going back, and
// the table of contents.
#include "Sepia/View/DocumentView.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <spawn.h>
#include <sys/wait.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <thread>

extern char **environ;

namespace Sepia {

// Matches: every one faint, the one being looked at strong.
static const ImU32 MatchColor = IM_COL32(255, 170, 0, 80);
static const ImU32 CurrentMatchColor = IM_COL32(255, 120, 0, 140);
static const ImU32 CurrentMatchEdge = IM_COL32(230, 90, 0, 255);
static const ImU32 TextSelectionColor = IM_COL32(50, 120, 255, 80);
// How far, in view units, the mouse must move before a press is a drag.
static constexpr float SelectThreshold = 3.0f;
// Pages whose text find asks for at once, so rendering isn't held up: page
// text goes before renders in the worker.
static constexpr uint32_t FindRequestsAhead = 4;

static std::string ToLower(std::string text) {
  for (char &c : text)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// Runs of spaces and line breaks as one space, none at the ends: page text
// has a single space between words, wherever the line breaks.
static std::string NormalizeQuery(const char *query) {
  std::string out;
  for (const char *c = query; *c; ++c) {
    if (std::isspace(static_cast<unsigned char>(*c))) {
      if (!out.empty() && out.back() != ' ')
        out += ' ';
    } else {
      out += *c;
    }
  }
  while (!out.empty() && out.back() == ' ')
    out.pop_back();
  return out;
}

// ---------------------------------------------------------------------------
// Links and contents

void DocumentView::ReadNavigation() {
  m_PressLink = nullptr;
  m_Links.clear();
  m_Outline.clear();
  if (!m_Document)
    return;
  m_Document->GetLinks(m_Links);
  m_Document->GetOutline(m_Outline);
}

void DocumentView::ResetTextAndFind() {
  m_Text.assign(m_Layout.GetCount(), PageText{});
  m_SearchText.assign(m_Layout.GetCount(), SearchText{});
  m_TextSelection.reset();
  m_Selecting = false;
  // The same search runs again over the new text.
  m_Find.Searched.clear();
  m_Find.Matches.clear();
  m_Find.Current = -1;
}

const DocumentCore::PageLink *DocumentView::LinkAt(const PagePoint &at) const {
  for (const DocumentCore::PageLink &link : m_Links)
    if (link.Page == at.Page && link.Area.Contains(at.Point.x, at.Point.y))
      return &link;
  return nullptr;
}

void DocumentView::GoTo(const DocumentCore::Destination &target) {
  if (target.Page < 0 || static_cast<uint32_t>(target.Page) >= GetPageCount())
    return;
  // Where the top of the view is now, to come back to.
  const float scale = GetScale();
  const uint32_t page = GetPageAtY(m_Scroll.y);
  m_Back.emplace_back(page, (m_Scroll.y - GetPageTop(page)) / scale);
  if (m_Back.size() > 100)
    m_Back.erase(m_Back.begin());

  const uint32_t to = static_cast<uint32_t>(target.Page);
  if (target.Y < 0.0f) {
    GoToPage(to);
    return;
  }
  // A little above the place, so its line isn't against the edge.
  m_PendingScroll =
      ImVec2(m_Scroll.x, std::max(0.0f, GetPageTop(to) + target.Y * scale -
                                             ImGui::GetFontSize()));
}

void DocumentView::GoBack() {
  if (m_Back.empty())
    return;
  auto [page, y] = m_Back.back();
  m_Back.pop_back();
  if (page >= GetPageCount())
    return;
  m_PendingScroll =
      ImVec2(m_Scroll.x, std::max(0.0f, GetPageTop(page) + y * GetScale()));
}

// Web and mail addresses open in the user's browser or mail app; anything
// else a PDF might link to (files, scripts) is left alone.
static bool OpenUri(const std::string &uri) {
  std::string lower = ToLower(uri.substr(0, 8));
  if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0 &&
      lower.rfind("mailto:", 0) != 0)
    return false;
  char program[] = "xdg-open";
  std::string address = uri;
  char *argv[] = {program, address.data(), nullptr};
  pid_t pid = 0;
  if (posix_spawnp(&pid, program, nullptr, nullptr, argv, environ) != 0)
    return false;
  // Waited for elsewhere, so it doesn't linger as a zombie.
  std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
  return true;
}

void DocumentView::FollowLink(const DocumentCore::PageLink &link) {
  if (!link.Uri.empty())
    OpenUri(link.Uri);
  else
    GoTo(link.Target);
}

// The deepest entry at or before the current page, to mark where you are.
static const DocumentCore::OutlineItem *
CurrentEntry(const std::vector<DocumentCore::OutlineItem> &items,
             uint32_t page, const DocumentCore::OutlineItem *best) {
  for (const DocumentCore::OutlineItem &item : items) {
    if (item.Target.Page >= 0 && static_cast<uint32_t>(item.Target.Page) <= page)
      best = &item;
    best = CurrentEntry(item.Children, page, best);
  }
  return best;
}

void DocumentView::DrawOutlineItems(
    const std::vector<DocumentCore::OutlineItem> &items,
    const DocumentCore::OutlineItem *current) {
  for (const DocumentCore::OutlineItem &item : items) {
    ImGui::PushID(&item);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                               ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_FramePadding;
    if (item.Children.empty())
      flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (&item == current)
      flags |= ImGuiTreeNodeFlags_Selected;
    if (!item.Children.empty())
      ImGui::SetNextItemOpen(item.Open, ImGuiCond_Once);
    const char *title = item.Title.empty() ? "(untitled)" : item.Title.c_str();
    bool open = ImGui::TreeNodeEx("##entry", flags, "%s", title);
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
      GoTo(item.Target);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      if (item.Target.Page >= 0)
        ImGui::SetTooltip("%s\nPage %d", title, item.Target.Page + 1);
      else
        ImGui::SetTooltip("%s", title);
    }
    if (open && !item.Children.empty()) {
      DrawOutlineItems(item.Children, current);
      ImGui::TreePop();
    }
    ImGui::PopID();
  }
}

void DocumentView::DrawContents(float width) {
  // The same child window as the page thumbnails, so both tabs share the
  // width the user drags it to.
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(40, 40, 44, 255));
  ImGui::BeginChild("##sidebar", ImVec2(width, 0.0f), ImGuiChildFlags_ResizeX);
  ImGui::PopStyleColor();
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 3.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, ImGui::GetFontSize());
  DrawOutlineItems(m_Outline, CurrentEntry(m_Outline, m_CurrentPage, nullptr));
  ImGui::PopStyleVar(2);
  ImGui::EndChild();
}

// ---------------------------------------------------------------------------
// Find

void DocumentView::OpenFind() {
  if (!HasDocument())
    return;
  m_Find.Open = true;
  m_Find.Focus = true;
}

void DocumentView::RestartFind() {
  m_Find.Searched = NormalizeQuery(m_Find.Query);
  m_Find.SearchedCase = m_Find.MatchCase;
  m_Find.Matches.clear();
  m_Find.Current = -1;
  m_Find.Start = m_CurrentPage;
  m_Find.Scanned = 0;
  m_Find.JumpPending = !m_Find.Searched.empty();
}

void DocumentView::SearchPage(uint32_t page) {
  const SearchText &text = m_SearchText[page];
  const std::string &haystack = m_Find.SearchedCase ? text.Text : text.Lower;
  const std::string needle =
      m_Find.SearchedCase ? m_Find.Searched : ToLower(m_Find.Searched);
  if (needle.empty() || text.Starts.empty())
    return;

  std::vector<FindMatch> found;
  for (size_t at = haystack.find(needle); at != std::string::npos;
       at = haystack.find(needle, at + 1)) {
    const size_t end = at + needle.size();
    FindMatch match;
    match.Page = page;
    // The words it covers, and of each the part it covers, as a share of
    // the word's width (by bytes: close enough to mark it).
    size_t word = std::upper_bound(text.Starts.begin(), text.Starts.end(),
                                   static_cast<uint32_t>(at)) -
                  text.Starts.begin() - 1;
    for (; word < text.Starts.size() && text.Starts[word] < end; ++word) {
      const size_t start = text.Starts[word];
      const size_t length =
          (word + 1 < text.Starts.size() ? text.Starts[word + 1]
                                         : haystack.size()) -
          start - 1; // Less the space after it
      if (length == 0 || end <= start || at >= start + length)
        continue;
      const float from = float(std::max(at, start) - start) / float(length);
      const float to = float(std::min(end, start + length) - start) /
                       float(length);
      const DocumentCore::Rect &box = text.Boxes[word];
      DocumentCore::Rect r{box.X0 + (box.X1 - box.X0) * from, box.Y0,
                           box.X0 + (box.X1 - box.X0) * to, box.Y1};
      // On the same line as the last part: one rectangle.
      if (!match.Rects.empty()) {
        DocumentCore::Rect &last = match.Rects.back();
        float middle = (r.Y0 + r.Y1) * 0.5f;
        if (middle > last.Y0 && middle < last.Y1 && r.X0 >= last.X0) {
          last.X1 = std::max(last.X1, r.X1);
          last.Y0 = std::min(last.Y0, r.Y0);
          last.Y1 = std::max(last.Y1, r.Y1);
          continue;
        }
      }
      match.Rects.push_back(r);
    }
    if (!match.Rects.empty())
      found.push_back(std::move(match));
  }
  if (found.empty())
    return;

  // Kept in page order; the one being looked at stays the same.
  auto at = std::lower_bound(
      m_Find.Matches.begin(), m_Find.Matches.end(), page,
      [](const FindMatch &m, uint32_t p) { return m.Page < p; });
  const int index = static_cast<int>(at - m_Find.Matches.begin());
  m_Find.Matches.insert(at, std::make_move_iterator(found.begin()),
                        std::make_move_iterator(found.end()));
  if (m_Find.Current >= index)
    m_Find.Current += static_cast<int>(found.size());
  if (m_Find.JumpPending) {
    m_Find.JumpPending = false;
    ShowMatch(index);
  }
}

void DocumentView::UpdateFind() {
  if (!m_Find.Open || !m_Worker)
    return;
  if (NormalizeQuery(m_Find.Query) != m_Find.Searched ||
      m_Find.MatchCase != m_Find.SearchedCase)
    RestartFind();
  if (m_Find.Searched.empty())
    return;

  const uint32_t count = GetPageCount();
  // Pages are searched in order from where the search started, as their
  // text arrives.
  while (m_Find.Scanned < count) {
    uint32_t page = (m_Find.Start + m_Find.Scanned) % count;
    if (!m_SearchText[page].Ready)
      break;
    SearchPage(page);
    ++m_Find.Scanned;
  }
  // Ask for the next few pages' text.
  for (uint32_t i = 0;
       i < FindRequestsAhead && m_Find.Scanned + i < count; ++i) {
    uint32_t page = (m_Find.Start + m_Find.Scanned + i) % count;
    if (!m_SearchText[page].Ready && !m_Text[page].Requested) {
      m_Worker->RequestText(page);
      m_Text[page].Requested = true;
      m_Text[page].ForSearch = true;
    }
  }
}

void DocumentView::ShowMatch(int index) {
  if (index < 0 || index >= static_cast<int>(m_Find.Matches.size()))
    return;
  m_Find.Current = index;
  const FindMatch &match = m_Find.Matches[index];
  ScrollToRect(match.Page, match.Rects.front());
}

// Scrolls so rect shows, a third of the way down, unless it already does.
void DocumentView::ScrollToRect(uint32_t page, const DocumentCore::Rect &rect) {
  const float scale = GetScale();
  const float top = GetPageTop(page) + rect.Y0 * scale;
  const float bottom = GetPageTop(page) + rect.Y1 * scale;
  ImVec2 scroll = m_PendingScroll.value_or(m_Scroll);
  if (top < scroll.y || bottom > scroll.y + m_ViewSize.y)
    scroll.y = std::max(0.0f, top - m_ViewSize.y / 3.0f);
  // Sideways too, when zoomed in past the window's width.
  for (const VisiblePage &visible : m_Visible) {
    if (visible.Page != page)
      continue;
    const float left = visible.Min.x - m_ViewPos.x + m_Scroll.x;
    const float x0 = left + rect.X0 * scale, x1 = left + rect.X1 * scale;
    if (x0 < scroll.x || x1 > scroll.x + m_ViewSize.x)
      scroll.x = std::max(0.0f, x0 - m_ViewSize.x / 3.0f);
  }
  if (scroll.x != m_Scroll.x || scroll.y != m_Scroll.y)
    m_PendingScroll = scroll;
}

void DocumentView::FindNext(bool backwards) {
  if (!m_Find.Open) {
    OpenFind();
    return;
  }
  const int count = static_cast<int>(m_Find.Matches.size());
  if (count == 0)
    return;
  int next = m_Find.Current < 0 ? 0
             : backwards        ? (m_Find.Current + count - 1) % count
                                : (m_Find.Current + 1) % count;
  ShowMatch(next);
}

void DocumentView::DrawFindBar() {
  if (!m_Find.Open)
    return;
  ImGuiIO &io = ImGui::GetIO();
  const float font = ImGui::GetFontSize();

  if (m_Find.Focus) {
    ImGui::SetKeyboardFocusHere();
    m_Find.Focus = false;
  }
  ImGui::SetNextItemWidth(font * 18.0f);
  bool enter = ImGui::InputTextWithHint(
      "##find", "Find in document", m_Find.Query, sizeof(m_Find.Query),
      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
  bool escape = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape);
  if (enter) {
    // Enter for the next match, Shift+Enter the one before; the cursor stays.
    UpdateFind();
    FindNext(io.KeyShift);
    ImGui::SetKeyboardFocusHere(-1);
  }

  ImGui::SameLine();
  const bool any = !m_Find.Matches.empty();
  if (Widgets::IconButton(Icons::ChevronUp, "Previous match (Shift+Enter)",
                          false, any))
    FindNext(true);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ChevronDown, "Next match (Enter)", false,
                          any))
    FindNext(false);
  ImGui::SameLine();
  ImGui::Checkbox("Match case", &m_Find.MatchCase);
  // Writing: what to put in its place.
  if (IsWriting() && m_Flow) {
    ImGui::SameLine(0.0f, font);
    ImGui::SetNextItemWidth(font * 12.0f);
    const bool replaceEnter = ImGui::InputTextWithHint(
        "##replace", "Replace with", m_ReplaceWith, sizeof(m_ReplaceWith),
        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::Replace, "Replace",
                                 "Replace the selected match and find the next (Enter in the box)",
                                 false, m_Find.Query[0] != 0) ||
        replaceEnter) {
      FlowReplaceOne();
      if (replaceEnter)
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::Replace, "Replace All", "Replace every match at once",
                                 false, m_Find.Query[0] != 0))
      FlowReplaceAll();
    if (!m_ReplaceMessage.empty()) {
      ImGui::SameLine();
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%s", m_ReplaceMessage.c_str());
    }
  }

  // How many, and how far the search has got.
  ImGui::SameLine(0.0f, font);
  ImGui::AlignTextToFramePadding();
  const uint32_t pages = GetPageCount();
  const bool searching = !m_Find.Searched.empty() && m_Find.Scanned < pages;
  if (m_Find.Searched.empty()) {
    ImGui::TextDisabled(" ");
  } else if (any) {
    ImGui::Text("%d of %zu%s", m_Find.Current + 1, m_Find.Matches.size(),
                searching ? "+" : "");
  } else if (!searching) {
    ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "No matches");
  } else {
    ImGui::TextDisabled("Searching");
  }
  if (searching) {
    ImGui::SameLine();
    ImGui::TextDisabled("(%u%%)", m_Find.Scanned * 100 / std::max(pages, 1u));
  }

  // While editing: every match marked for redaction, once the search has
  // been through the whole document.
  const bool redact = HasTool(EditTool::RedactText);
  const float markWidth =
      redact ? ImGui::GetFontSize() * Widgets::IconScale +
                   ImGui::CalcTextSize("Mark All for Redaction").x +
                   ImGui::GetStyle().FramePadding.x * 2.0f + 6.0f +
                   ImGui::GetStyle().ItemSpacing.x
             : 0.0f;
  Widgets::SameLineRightAligned(ImGui::GetFrameHeight() + markWidth);
  if (redact) {
    if (Widgets::IconLabelButton(
            Icons::Eraser, "Mark All for Redaction",
            searching ? "Wait for the search to reach the end of the document"
                      : "Mark every match for redaction; apply them from the "
                        "Redact tools",
            false, any && !searching))
      MarkMatchesForRedaction();
    ImGui::SameLine();
  }
  if (Widgets::IconButton(Icons::X, "Close (Escape)") || escape ||
      (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false) &&
       !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)))
    m_Find.Open = false;
}

void DocumentView::DrawFindMatches(ImDrawList *drawList,
                                   const VisiblePage &page, float scale) {
  if (!m_Find.Open)
    return;
  auto first = std::lower_bound(
      m_Find.Matches.begin(), m_Find.Matches.end(), page.Page,
      [](const FindMatch &m, uint32_t p) { return m.Page < p; });
  for (auto it = first; it != m_Find.Matches.end() && it->Page == page.Page;
       ++it) {
    const bool current = it - m_Find.Matches.begin() == m_Find.Current;
    for (const DocumentCore::Rect &r : it->Rects) {
      ImVec2 min(page.Min.x + r.X0 * scale - 1.0f, page.Min.y + r.Y0 * scale);
      ImVec2 max(page.Min.x + r.X1 * scale + 1.0f, page.Min.y + r.Y1 * scale);
      drawList->AddRectFilled(min, max,
                              current ? CurrentMatchColor : MatchColor, 2.0f);
      if (current)
        drawList->AddRect(min, max, CurrentMatchEdge, 2.0f, 0, 1.5f);
    }
  }
}

// ---------------------------------------------------------------------------
// Choosing and copying text

bool DocumentView::SelectionOn(uint32_t page, int &first, int &last) const {
  if (!m_TextSelection || page >= m_Text.size() || !m_Text[page].Ready ||
      m_Text[page].Words.empty())
    return false;
  TextPoint a = m_TextSelection->Anchor, b = m_TextSelection->Focus;
  if (b < a)
    std::swap(a, b);
  if (page < a.Page || page > b.Page)
    return false;
  const int words = static_cast<int>(m_Text[page].Words.size());
  first = page == a.Page ? a.Word : 0;
  last = page == b.Page ? b.Word : words - 1;
  first = std::clamp(first, 0, words - 1);
  last = std::clamp(last, 0, words - 1);
  return first <= last;
}

void DocumentView::DrawTextSelection(ImDrawList *drawList,
                                     const VisiblePage &page, float scale) {
  int first = 0, last = 0;
  if (!SelectionOn(page.Page, first, last))
    return;
  for (const DocumentCore::Rect &r :
       TextSelection::LineRects(m_Text[page.Page].Words, first, last))
    drawList->AddRectFilled(
        ImVec2(page.Min.x + r.X0 * scale, page.Min.y + r.Y0 * scale),
        ImVec2(page.Min.x + r.X1 * scale, page.Min.y + r.Y1 * scale),
        TextSelectionColor);
}

void DocumentView::CopySelection() {
  if (HasFlowSelection()) {
    ImGui::SetClipboardText(FlowSelectedText().c_str());
    return;
  }
  if (!m_TextSelection)
    return;
  TextPoint a = m_TextSelection->Anchor, b = m_TextSelection->Focus;
  if (b < a)
    std::swap(a, b);
  std::string text;
  for (uint32_t page = a.Page; page <= b.Page; ++page) {
    int first = 0, last = 0;
    if (!SelectionOn(page, first, last))
      continue;
    if (!text.empty())
      text += '\n';
    text += TextSelection::JoinText(m_Text[page].Words, first, last);
  }
  if (!text.empty())
    ImGui::SetClipboardText(text.c_str());
}

void DocumentView::SelectAllText() {
  if (IsWriting()) {
    // The caret's story: the body, or the header or note it's in.
    const DocumentCore::TextPosition from = m_FlowCursor ? m_FlowCursor->Caret
                                                         : DocumentCore::TextPosition{};
    std::unique_lock pause = m_Worker->Pause();
    const DocumentCore::TextPosition start =
        m_Flow->Move(from, DocumentCore::CaretMove::Start, 0.0f);
    const DocumentCore::TextPosition end = m_Flow->Move(from, DocumentCore::CaretMove::End, 0.0f);
    pause.unlock();
    m_FlowCursor = FlowCursor{start, end};
    FlowCaretChanged();
    return;
  }
  if (IsEditing() || m_CurrentPage >= m_Text.size())
    return;
  const PageText &text = m_Text[m_CurrentPage];
  if (!text.Ready || text.Words.empty())
    return;
  m_TextSelection = TextRange{
      {m_CurrentPage, 0},
      {m_CurrentPage, static_cast<int>(text.Words.size()) - 1}};
}

void DocumentView::HandleViewInput(const std::optional<PagePoint> &under,
                                   float scale) {
  ImGuiIO &io = ImGui::GetIO();
  const bool hovered = ImGui::IsWindowHovered();
  const DocumentCore::PageLink *link =
      under && !m_Selecting ? LinkAt(*under) : nullptr;
  const PageText *text =
      under && under->Page < m_Text.size() && m_Text[under->Page].Ready
          ? &m_Text[under->Page]
          : nullptr;
  auto wordAt = [&](const PagePoint &at) {
    return TextSelection::FindWord(m_Text[at.Page].Words, at.Point.x,
                                   at.Point.y);
  };

  // What the mouse is over: a link, or text to choose.
  if (link) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 min(io.MousePos.x - (under->Point.x - link->Area.X0) * scale,
                     io.MousePos.y - (under->Point.y - link->Area.Y0) * scale);
    ImGui::GetWindowDrawList()->AddRect(
        min,
        ImVec2(min.x + (link->Area.X1 - link->Area.X0) * scale,
               min.y + (link->Area.Y1 - link->Area.Y0) * scale),
        IM_COL32(50, 120, 255, 160), 2.0f);
    if (!link->Uri.empty())
      ImGui::SetTooltip("%s", link->Uri.c_str());
    else
      ImGui::SetTooltip("Go to page %d\n(Alt+Left comes back)",
                        link->Target.Page + 1);
  } else if (text && !text->Words.empty()) {
    for (const DocumentCore::TextWord &word : text->Words)
      if (word.Box.Contains(under->Point.x, under->Point.y)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        break;
      }
  }

  // Pressing starts choosing text: a double click picks a word, a triple
  // click a line.
  if (hovered && under && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    m_PressPos = io.MousePos;
    m_PressLink = link;
    // A click on a mark of one's own opens it (unless it's on a link).
    m_PressMark = !link && CanMarkWhileViewing() ? m_HoveredAnnotation : 0;
    m_MarkBar = false;
    m_Selecting = true;
    m_SelectionMoved = false;
    const int clicks = ImGui::GetMouseClickedCount(ImGuiMouseButton_Left);
    m_PressWord.reset();
    if (text && !text->Words.empty()) {
      int word = wordAt(*under);
      if (clicks == 2) {
        m_TextSelection = TextRange{{under->Page, word}, {under->Page, word}};
        m_SelectionMoved = true;
      } else if (clicks >= 3) {
        TextSelection::Paragraph line;
        if (TextSelection::FindParagraph(text->Words, under->Point.x,
                                         under->Point.y, line, false)) {
          m_TextSelection =
              TextRange{{under->Page, line.First}, {under->Page, line.Last}};
          m_SelectionMoved = true;
        }
      } else {
        // Shown once the mouse moves: a click alone chooses nothing.
        m_TextSelection.reset();
        m_PressWord = TextPoint{under->Page, word};
      }
    } else if (clicks == 1) {
      m_TextSelection.reset();
    }
  }

  if (m_Selecting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    const float dx = io.MousePos.x - m_PressPos.x;
    const float dy = io.MousePos.y - m_PressPos.y;
    if (std::abs(dx) >= SelectThreshold || std::abs(dy) >= SelectThreshold)
      m_SelectionMoved = true;
    if (m_SelectionMoved && m_PressWord) {
      m_TextSelection = TextRange{*m_PressWord, *m_PressWord};
      m_PressWord.reset();
    }
    // The end follows the mouse, onto other pages too.
    if (m_SelectionMoved && m_TextSelection && under && text &&
        !text->Words.empty() &&
        ImGui::GetMouseClickedCount(ImGuiMouseButton_Left) <= 1)
      m_TextSelection->Focus = {under->Page, wordAt(*under)};
    // Near the top or bottom edge, the view scrolls to choose further.
    const float edge = ImGui::GetFontSize() * 2.0f;
    float speed = 0.0f;
    if (io.MousePos.y < m_ViewPos.y + edge)
      speed = io.MousePos.y - (m_ViewPos.y + edge);
    else if (io.MousePos.y > m_ViewPos.y + m_ViewSize.y - edge)
      speed = io.MousePos.y - (m_ViewPos.y + m_ViewSize.y - edge);
    if (speed != 0.0f && m_SelectionMoved)
      ImGui::SetScrollY(ImGui::GetScrollY() + speed * io.DeltaTime * 12.0f);
  }

  if (m_Selecting && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    m_Selecting = false;
    m_PressWord.reset();
    if (!m_SelectionMoved) {
      // A click, not a drag: it follows a link, opens a mark, or clears
      // the selection.
      m_TextSelection.reset();
      if (m_PressLink && under && LinkAt(*under) == m_PressLink)
        FollowLink(*m_PressLink);
      else if (m_PressMark && m_PressMark == m_HoveredAnnotation)
        OpenEditor(m_PressMark, io.MousePos);
    } else if (m_TextSelection && CanMarkWhileViewing()) {
      // Text chosen: the marks it can have, just below the mouse.
      m_MarkBar = true;
      m_MarkBarPos = ImVec2(io.MousePos.x - ImGui::GetFontSize() * 2.0f,
                            io.MousePos.y + ImGui::GetFontSize() * 1.2f);
    }
    m_PressLink = nullptr;
    m_PressMark = 0;
  }

  // Right click: copy, and marking for documents that keep their own.
  if (hovered && under && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    m_MenuPoint = under;
    m_MarkBar = false;
    ImGui::OpenPopup("##text-menu");
  }
  if (ImGui::BeginPopup("##text-menu")) {
    if (CanMarkWhileViewing()) {
      if (ImGui::MenuItem("Highlight", nullptr, false, HasTextSelection()))
        MarkSelection(AnnotationType::Highlight, m_Color, false);
      if (ImGui::MenuItem("Underline", nullptr, false, HasTextSelection()))
        MarkSelection(AnnotationType::Underline, m_InkColor, false);
      if (ImGui::MenuItem("Highlight with a Note...", nullptr, false,
                          HasTextSelection()))
        MarkSelection(AnnotationType::Highlight, m_Color, true);
      if (ImGui::MenuItem("Add Note Here...") && m_MenuPoint) {
        // An icon where the menu was opened, kept once it has text.
        const DocumentCore::PageSize &size = m_Layout.GetSize(m_MenuPoint->Page);
        const float icon = 22.0f;
        Annotation note;
        note.Type = AnnotationType::Note;
        note.Page = m_MenuPoint->Page;
        note.Color = m_Color;
        note.X = std::clamp(m_MenuPoint->Point.x - icon * 0.5f, 0.0f,
                            std::max(0.0f, size.Width - icon));
        note.Y = std::clamp(m_MenuPoint->Point.y - icon * 0.5f, 0.0f,
                            std::max(0.0f, size.Height - icon));
        m_PendingNote = note;
        OpenEditor(0, io.MousePos);
      }
      ImGui::Separator();
    }
    if (ImGui::MenuItem("Copy", "Ctrl+C", false, HasTextSelection()))
      CopySelection();
    if (ImGui::MenuItem("Select All on Page", "Ctrl+A"))
      SelectAllText();
    ImGui::Separator();
    if (ImGui::MenuItem("Find...", "Ctrl+F"))
      OpenFind();
    if (ImGui::MenuItem("Back", "Alt+Left", false, CanGoBack()))
      GoBack();
    ImGui::EndPopup();
  }
}

void DocumentView::HandleNavigationKeys() {
  ImGuiIO &io = ImGui::GetIO();
  if (io.WantTextInput)
    return;
  // Alt+Left, or the mouse's back button.
  if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_LeftArrow) ||
      ImGui::IsMouseClicked(3))
    GoBack();
}

} // namespace Sepia
