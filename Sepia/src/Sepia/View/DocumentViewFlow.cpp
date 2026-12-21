// Editing text that flows from page to page (an e-book): a caret placed with
// the mouse, typing and the usual keys, selecting, and the paragraph and
// text styles, chapters and whole-book cleanups on the toolbar. The
// document lays its pages out again after each edit; the pages shown are
// refreshed in place, and annotations are put back on their text.
#include "Sepia/View/DocumentView.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace Sepia {

using DocumentCore::CaretMove;
using DocumentCore::ParagraphKind;
using DocumentCore::TextAlign;
using DocumentCore::TextPosition;

static const ImU32 FlowSelectionColor = IM_COL32(40, 120, 255, 70);
static const char *FlowMenu = "##flow-menu";
static const char *CleanupMenu = "##cleanup-menu";
static const char *BookInfoPopup = "Book Details";

static void AppendUtf8(std::string &out, unsigned int c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

bool DocumentView::WantsTextKeys() const {
  return IsWriting() && m_FlowCursor.has_value();
}

// ---------------------------------------------------------------------------
// Edits

void DocumentView::RelocateKept() {
  if (!m_Keeps || !m_Document || !m_Worker)
    return;
  std::vector<DocumentCore::Annotation> placed = m_Annotations.GetForSaving();
  if (placed.empty())
    return;
  {
    std::unique_lock pause = m_Worker->Pause();
    m_Document->PlaceAnnotations(placed);
  }
  m_Annotations.Relocate(placed);
}

bool DocumentView::FlowEdit(const FlowFunction &edit) {
  if (!m_Flow)
    return false;
  uint64_t before = 0, after = 0;
  bool ok = EditDocument(
      [&](DocumentCore::IEditableDocument &, std::string &error) {
        before = m_Flow->GetStepCount();
        bool newStep = false;
        const bool done = edit(*m_Flow, newStep, error);
        after = m_Flow->GetStepCount();
        return done;
      },
      true);
  // One step here for each the document made, so undo keeps them in line.
  if (after != before)
    m_Annotations.ContentEdited();
  if (ok)
    RelocateKept();
  return ok;
}

void DocumentView::FlowReplace(const std::string &text, bool typing) {
  if (!m_FlowCursor)
    return;
  TextPosition from = m_FlowCursor->Anchor, to = m_FlowCursor->Caret;
  if (to < from)
    std::swap(from, to);
  TextPosition caret = from;
  if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &newStep, std::string &error) {
        return flow.Replace(from, to, text, typing, caret, newStep, error);
      }))
    m_FlowCursor = FlowCursor{caret, caret};
  FlowCaretChanged();
}

std::string DocumentView::FlowSelectedText() const {
  if (!m_FlowCursor || !m_Flow || !m_Worker)
    return {};
  TextPosition from = m_FlowCursor->Anchor, to = m_FlowCursor->Caret;
  if (to < from)
    std::swap(from, to);
  std::unique_lock pause = m_Worker->Pause();
  return m_Flow->GetText(from, to);
}

// ---------------------------------------------------------------------------
// The caret

void DocumentView::FlowCaretChanged() {
  m_FlowCaretValid = false;
  m_FlowRects.clear();
  if (!m_FlowCursor || !m_Flow || !m_Worker)
    return;
  std::unique_lock pause = m_Worker->Pause();
  // Positions are kept inside the text as it is now.
  const TextPosition end = m_Flow->Move({0, 0}, CaretMove::End, 0.0f);
  auto clampTo = [&](TextPosition &p) {
    if (end < p)
      p = end;
  };
  clampTo(m_FlowCursor->Anchor);
  clampTo(m_FlowCursor->Caret);
  m_FlowCaretValid = m_Flow->CaretAt(m_FlowCursor->Caret, m_FlowCaretPage, m_FlowCaretRect);
  if (m_FlowCursor->Anchor != m_FlowCursor->Caret)
    m_Flow->RangeRects(m_FlowCursor->Anchor, m_FlowCursor->Caret, m_FlowRects);
  // The toolbar shows the style where the selection starts.
  const TextPosition start = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  m_FlowStyle = m_Flow->StyleAt(start == m_FlowCursor->Caret ? m_FlowCursor->Caret
                                                             : TextPosition{start.Paragraph, start.Offset + 1});
  m_FlowMoved = ImGui::GetTime();
  m_FlowFollow = true;
  if (m_FlowCaretValid)
    m_CurrentPage = m_FlowCaretPage;
}

void DocumentView::FlowMoveTo(TextPosition at, bool extend, bool keepX) {
  if (!m_FlowCursor)
    m_FlowCursor = FlowCursor{at, at};
  m_FlowCursor->Caret = at;
  if (!extend)
    m_FlowCursor->Anchor = at;
  if (!keepX)
    m_FlowCursor->X = -1.0f;
  FlowCaretChanged();
}

// ---------------------------------------------------------------------------
// The mouse

void DocumentView::HandleFlowInput(const std::optional<PagePoint> &under) {
  ImGuiIO &io = ImGui::GetIO();
  if (under)
    ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
  auto positionAt = [&](const PagePoint &p, TextPosition &out) {
    std::unique_lock pause = m_Worker->Pause();
    return m_Flow->PositionAt(p.Page, {p.Point.x, p.Point.y}, out);
  };

  TextPosition at;
  if (under && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && positionAt(*under, at)) {
    m_Selected = 0;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      // A word.
      std::unique_lock pause = m_Worker->Pause();
      TextPosition right = m_Flow->Move(at, CaretMove::WordRight, 0.0f);
      TextPosition left = m_Flow->Move(right, CaretMove::WordLeft, 0.0f);
      if (right.Paragraph != at.Paragraph)
        right = m_Flow->Move(at, CaretMove::ParagraphEnd, 0.0f);
      pause.unlock();
      m_FlowCursor = FlowCursor{left, right};
      FlowCaretChanged();
    } else {
      FlowMoveTo(at, io.KeyShift && m_FlowCursor.has_value());
      m_FlowSelecting = true;
    }
  }
  if (m_FlowSelecting) {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      m_FlowSelecting = false;
    } else if (under && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) &&
               positionAt(*under, at) && m_FlowCursor && at != m_FlowCursor->Caret) {
      FlowMoveTo(at, true);
    }
  }

  // Right click: what can be done here.
  if (under && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && positionAt(*under, at)) {
    // A click outside the selection moves the caret there first.
    bool inside = false;
    if (m_FlowCursor) {
      const TextPosition a = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
      const TextPosition b = std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret);
      inside = !(at < a) && !(b < at) && a != b;
    }
    if (!inside)
      FlowMoveTo(at, false);
    ImGui::OpenPopup(FlowMenu);
  }
  if (ImGui::BeginPopup(FlowMenu)) {
    const bool selection = HasFlowSelection();
    if (ImGui::MenuItem("Cut", "Ctrl+X", false, selection)) {
      CopySelection();
      FlowReplace("", false);
    }
    if (ImGui::MenuItem("Copy", "Ctrl+C", false, selection))
      CopySelection();
    const char *clipboard = ImGui::GetClipboardText();
    if (ImGui::MenuItem("Paste", "Ctrl+V", false, clipboard && *clipboard))
      FlowReplace(clipboard, false);
    if (ImGui::MenuItem("Select All", "Ctrl+A"))
      SelectAllText();
    ImGui::Separator();
    if (ImGui::MenuItem("Bold", "Ctrl+B", m_FlowStyle.Bold, selection)) {
      const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
      const bool bold = !m_FlowStyle.Bold;
      FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.SetBold(a, b, bold, error);
      });
      FlowCaretChanged();
    }
    if (ImGui::MenuItem("Italic", "Ctrl+I", m_FlowStyle.Italic, selection)) {
      const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
      const bool italic = !m_FlowStyle.Italic;
      FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.SetItalic(a, b, italic, error);
      });
      FlowCaretChanged();
    }
    if (m_EditFeatures & DocumentCore::EditFeature_Book) {
      ImGui::Separator();
      if (ImGui::MenuItem("Start a New Chapter Here") && m_FlowCursor) {
        const TextPosition here = m_FlowCursor->Caret;
        FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.StartChapter(here, error);
        });
        FlowCaretChanged();
      }
    }
    ImGui::EndPopup();
  }
}

// ---------------------------------------------------------------------------
// The keyboard

void DocumentView::HandleFlowKeys() {
  ImGuiIO &io = ImGui::GetIO();
  if (!IsWriting() || !m_FlowCursor || io.WantTextInput || m_EditorOpen ||
      m_BookInfoOpen || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
    return;
  }
  const bool ctrl = io.KeyCtrl, shift = io.KeyShift;
  auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };
  auto chord = [](ImGuiKeyChord keys) { return ImGui::IsKeyChordPressed(keys); };
  FlowCursor &cursor = *m_FlowCursor;
  const bool selection = cursor.Anchor != cursor.Caret;
  const TextPosition start = std::min(cursor.Anchor, cursor.Caret);
  const TextPosition end = std::max(cursor.Anchor, cursor.Caret);

  // Moving, and with Shift selecting.
  auto move = [&](CaretMove how) {
    float x = cursor.X >= 0.0f ? cursor.X : m_FlowCaretRect.X0;
    const bool vertical = how == CaretMove::Up || how == CaretMove::Down;
    TextPosition to;
    {
      std::unique_lock pause = m_Worker->Pause();
      to = m_Flow->Move(cursor.Caret, how, x);
    }
    if (vertical)
      cursor.X = x;
    FlowMoveTo(to, shift, vertical);
  };
  if (pressed(ImGuiKey_LeftArrow)) {
    if (selection && !shift)
      FlowMoveTo(start, false);
    else
      move(ctrl ? CaretMove::WordLeft : CaretMove::Left);
    return;
  }
  if (pressed(ImGuiKey_RightArrow)) {
    if (selection && !shift)
      FlowMoveTo(end, false);
    else
      move(ctrl ? CaretMove::WordRight : CaretMove::Right);
    return;
  }
  if (pressed(ImGuiKey_UpArrow)) {
    move(ctrl ? CaretMove::ParagraphStart : CaretMove::Up);
    return;
  }
  if (pressed(ImGuiKey_DownArrow)) {
    move(ctrl ? CaretMove::ParagraphEnd : CaretMove::Down);
    return;
  }
  if (pressed(ImGuiKey_Home)) {
    move(ctrl ? CaretMove::Start : CaretMove::LineStart);
    return;
  }
  if (pressed(ImGuiKey_End)) {
    move(ctrl ? CaretMove::End : CaretMove::LineEnd);
    return;
  }
  if (pressed(ImGuiKey_Escape)) {
    if (selection)
      FlowMoveTo(cursor.Caret, false);
    return;
  }

  // Styles.
  if (chord(ImGuiMod_Ctrl | ImGuiKey_B) && selection) {
    const bool bold = !m_FlowStyle.Bold;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetBold(start, end, bold, error);
    });
    FlowCaretChanged();
    return;
  }
  if (chord(ImGuiMod_Ctrl | ImGuiKey_I) && selection) {
    const bool italic = !m_FlowStyle.Italic;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetItalic(start, end, italic, error);
    });
    FlowCaretChanged();
    return;
  }
  const struct {
    ImGuiKey Key;
    TextAlign Align;
  } aligns[] = {{ImGuiKey_L, TextAlign::Left},
                {ImGuiKey_R, TextAlign::Right},
                {ImGuiKey_J, TextAlign::Justify}};
  for (const auto &a : aligns)
    if (chord(ImGuiMod_Ctrl | a.Key)) {
      FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.SetAlignment(start, end, a.Align, error);
      });
      FlowCaretChanged();
      return;
    }

  // The clipboard (Ctrl+C is the layer's, and comes to CopySelection).
  if (chord(ImGuiMod_Ctrl | ImGuiKey_X) && selection) {
    CopySelection();
    FlowReplace("", false);
    return;
  }
  if (chord(ImGuiMod_Ctrl | ImGuiKey_V)) {
    const char *clipboard = ImGui::GetClipboardText();
    if (clipboard && *clipboard)
      FlowReplace(clipboard, false);
    return;
  }

  // Deleting.
  if (pressed(ImGuiKey_Backspace) || pressed(ImGuiKey_Delete)) {
    if (!selection) {
      const bool back = ImGui::IsKeyPressed(ImGuiKey_Backspace, true);
      std::unique_lock pause = m_Worker->Pause();
      const TextPosition other = m_Flow->Move(
          cursor.Caret, back ? (ctrl ? CaretMove::WordLeft : CaretMove::Left)
                             : (ctrl ? CaretMove::WordRight : CaretMove::Right),
          0.0f);
      pause.unlock();
      if (other == cursor.Caret)
        return;
      cursor.Anchor = other;
    }
    FlowReplace("", !selection);
    return;
  }
  if (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) {
    // Shift+Enter: a line break inside the paragraph isn't offered by the
    // book's text model; both start a paragraph.
    FlowReplace("\n", false);
    return;
  }

  // Typing.
  if (!ctrl && !io.InputQueueCharacters.empty()) {
    std::string text;
    for (ImWchar c : io.InputQueueCharacters)
      if (c >= 0x20 && c != 0x7F)
        AppendUtf8(text, static_cast<unsigned int>(c));
    io.InputQueueCharacters.resize(0);
    if (!text.empty())
      FlowReplace(text, true);
  }
}

// ---------------------------------------------------------------------------
// Drawing

void DocumentView::DrawFlow(ImDrawList *drawList, float scale) {
  if (!IsWriting())
    return;
  // What a cleanup did, at the top of the pages for a moment.
  if (!m_FlowNotice.empty()) {
    if (ImGui::GetTime() - m_FlowNoticeTime > FlowNoticeSeconds) {
      m_FlowNotice.clear();
    } else {
      const ImVec2 size = ImGui::CalcTextSize(m_FlowNotice.c_str());
      const ImVec2 pos(m_ViewPos.x + (m_ViewSize.x - size.x) * 0.5f,
                       m_ViewPos.y + ImGui::GetFontSize());
      const float pad = ImGui::GetFontSize() * 0.6f;
      ImDrawList *top = ImGui::GetForegroundDrawList();
      top->AddRectFilled(ImVec2(pos.x - pad, pos.y - pad * 0.6f),
                         ImVec2(pos.x + size.x + pad, pos.y + size.y + pad * 0.6f),
                         IM_COL32(40, 40, 44, 235), 6.0f);
      top->AddText(pos, IM_COL32(255, 255, 255, 255), m_FlowNotice.c_str());
    }
  }
  if (!m_FlowCursor)
    return;
  for (const VisiblePage &visible : m_Visible) {
    for (const DocumentCore::PageRect &rect : m_FlowRects)
      if (rect.Page == visible.Page)
        drawList->AddRectFilled(
            ImVec2(visible.Min.x + rect.Box.X0 * scale, visible.Min.y + rect.Box.Y0 * scale),
            ImVec2(visible.Min.x + rect.Box.X1 * scale, visible.Min.y + rect.Box.Y1 * scale),
            FlowSelectionColor);
    if (!m_FlowCaretValid || visible.Page != m_FlowCaretPage)
      continue;
    // Steady while it moves, then blinking.
    const double since = ImGui::GetTime() - m_FlowMoved;
    const bool on = since < 0.5 || std::fmod(since - 0.5, 1.06) < 0.53;
    if (on && !m_FlowSelecting) {
      const float x = std::round(visible.Min.x + (m_FlowCaretRect.X0 + m_FlowCaretRect.X1) * 0.5f * scale);
      drawList->AddLine(ImVec2(x, visible.Min.y + m_FlowCaretRect.Y0 * scale),
                        ImVec2(x, visible.Min.y + m_FlowCaretRect.Y1 * scale),
                        m_Night ? IM_COL32(240, 240, 240, 255) : IM_COL32(0, 0, 0, 255),
                        std::max(1.0f, scale * 0.9f));
    }
  }

  // Kept in view: scrolled only as far as it takes.
  if (m_FlowFollow && m_FlowCaretValid && m_FlowCaretPage < GetPageCount()) {
    m_FlowFollow = false;
    const float margin = ImGui::GetFontSize() * 2.0f;
    const float top = GetPageTop(m_FlowCaretPage) + m_FlowCaretRect.Y0 * scale;
    const float bottom = GetPageTop(m_FlowCaretPage) + m_FlowCaretRect.Y1 * scale;
    ImVec2 scroll = m_PendingScroll.value_or(m_Scroll);
    if (top < scroll.y + margin)
      scroll.y = std::max(0.0f, top - margin);
    else if (bottom > scroll.y + m_ViewSize.y - margin)
      scroll.y = bottom - m_ViewSize.y + margin;
    if (scroll.y != m_Scroll.y)
      m_PendingScroll = scroll;
  }
}

// ---------------------------------------------------------------------------
// The toolbar

static const char *KindName(ParagraphKind kind) {
  switch (kind) {
  case ParagraphKind::Body: return "Body Text";
  case ParagraphKind::Heading1: return "Heading 1";
  case ParagraphKind::Heading2: return "Heading 2";
  case ParagraphKind::Heading3: return "Heading 3";
  case ParagraphKind::Quote: return "Quotation";
  case ParagraphKind::Bullet: return "Bulleted List";
  case ParagraphKind::Numbered: return "Numbered List";
  default: return "Other";
  }
}

void DocumentView::DrawFlowToolbar() {
  const bool ready = IsWriting() && m_FlowCursor.has_value();
  const bool selection = HasFlowSelection();
  const TextPosition a = m_FlowCursor ? m_FlowCursor->Anchor : TextPosition{};
  const TextPosition b = m_FlowCursor ? m_FlowCursor->Caret : TextPosition{};

  ImGui::BeginDisabled(!ready);
  // The paragraph's kind.
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
  if (ImGui::BeginCombo("##paragraph-kind", KindName(m_FlowStyle.Kind))) {
    const ParagraphKind kinds[] = {ParagraphKind::Body,     ParagraphKind::Heading1,
                                   ParagraphKind::Heading2, ParagraphKind::Heading3,
                                   ParagraphKind::Quote,    ParagraphKind::Bullet,
                                   ParagraphKind::Numbered};
    for (ParagraphKind kind : kinds)
      if (ImGui::Selectable(KindName(kind), kind == m_FlowStyle.Kind)) {
        FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.SetParagraphKind(a, b, kind, error);
        });
        FlowCaretChanged();
      }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip("What the paragraph is: body text, a heading, a quotation "
                        "or a list item. Headings make the contents.");
  ImGui::SameLine(0.0f, 6.0f);
  if (Widgets::IconButton(Icons::Bold, "Bold (Ctrl+B)", m_FlowStyle.Bold, selection)) {
    const bool bold = !m_FlowStyle.Bold;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetBold(a, b, bold, error);
    });
    FlowCaretChanged();
  }
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Italic, "Italic (Ctrl+I)", m_FlowStyle.Italic, selection)) {
    const bool italic = !m_FlowStyle.Italic;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetItalic(a, b, italic, error);
    });
    FlowCaretChanged();
  }
  Widgets::Separator();
  const struct {
    const char *Icon;
    TextAlign Align;
    const char *Tip;
  } aligns[] = {{Icons::AlignLeft, TextAlign::Left, "Align left (Ctrl+L)"},
                {Icons::AlignCenter, TextAlign::Center, "Centre"},
                {Icons::AlignRight, TextAlign::Right, "Align right (Ctrl+R)"},
                {Icons::AlignJustify, TextAlign::Justify, "Justify (Ctrl+J)"}};
  bool firstAlign = true;
  for (const auto &align : aligns) {
    if (!std::exchange(firstAlign, false))
      ImGui::SameLine();
    if (Widgets::IconButton(align.Icon, align.Tip, m_FlowStyle.Align == align.Align)) {
      FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.SetAlignment(a, b, align.Align, error);
      });
      FlowCaretChanged();
    }
  }
  // A book's own tools; a document that isn't one stops here.
  if (!(m_EditFeatures & DocumentCore::EditFeature_Book)) {
    ImGui::EndDisabled();
    return;
  }
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::FilePlus, "New Chapter",
                               "Start a new chapter at the caret: what follows "
                               "goes on a new page, in a file of its own")) {
    const TextPosition here = b;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.StartChapter(here, error);
    });
    FlowCaretChanged();
  }
  ImGui::EndDisabled();

  // The whole book: these don't need the caret.
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Eraser, "Clean Up",
                               "Fix a badly made book all at once"))
    ImGui::OpenPopup(CleanupMenu);
  // Dropping down from the button, not over the toolbar.
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f),
                          ImGuiCond_Appearing);
  if (ImGui::BeginPopup(CleanupMenu)) {
    struct Item {
      const char *Label, *Tip;
      DocumentCore::Cleanup What;
    };
    const Item items[] = {
        {"Join Lines Broken Mid-Sentence",
         "Paragraphs and lines split in the middle of a sentence (as scanned or "
         "converted books often are) are joined up",
         DocumentCore::Cleanup::JoinBrokenLines},
        {"Use the Reader's Fonts",
         "The book's own typefaces and body text sizes are taken out, so its "
         "text is set in the reader's",
         DocumentCore::Cleanup::PlainFonts},
        {"Rebuild the Contents",
         "The table of contents is made again from the headings (Heading 1 to 3)",
         DocumentCore::Cleanup::RebuildContents},
    };
    for (const Item &item : items) {
      if (ImGui::MenuItem(item.Label)) {
        size_t changed = 0;
        const bool ok =
            FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
              return flow.Clean(item.What, changed, error);
            });
        if (ok) {
          char notice[160];
          switch (item.What) {
          case DocumentCore::Cleanup::JoinBrokenLines:
            std::snprintf(notice, sizeof(notice),
                          changed ? "Joined %zu broken lines" : "No broken lines found",
                          changed);
            break;
          case DocumentCore::Cleanup::PlainFonts:
            std::snprintf(notice, sizeof(notice),
                          changed ? "Took out %zu font settings"
                                  : "The book has no fonts of its own to take out",
                          changed);
            break;
          case DocumentCore::Cleanup::RebuildContents:
            std::snprintf(notice, sizeof(notice), "The contents now list %zu headings",
                          changed);
            break;
          }
          m_FlowNotice = notice;
          m_FlowNoticeTime = ImGui::GetTime();
        }
        FlowCaretChanged();
      }
      ImGui::SetItemTooltip("%s", item.Tip);
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::BookOpen, "Book Details",
                               "The book's title, author and language")) {
    std::unique_lock pause = m_Worker->Pause();
    const DocumentCore::BookInfo info = m_Flow->GetInfo();
    pause.unlock();
    std::snprintf(m_BookTitle, sizeof(m_BookTitle), "%s", info.Title.c_str());
    std::snprintf(m_BookAuthor, sizeof(m_BookAuthor), "%s", info.Author.c_str());
    std::snprintf(m_BookLanguage, sizeof(m_BookLanguage), "%s", info.Language.c_str());
    m_BookInfoRequested = true;
  }
}

void DocumentView::DrawBookInfo() {
  if (m_BookInfoRequested) {
    ImGui::OpenPopup(BookInfoPopup);
    m_BookInfoRequested = false;
  }
  m_BookInfoOpen = ImGui::IsPopupOpen(BookInfoPopup);
  if (!ImGui::BeginPopupModal(BookInfoPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  const float width = ImGui::GetFontSize() * 22.0f;
  if (ImGui::IsWindowAppearing())
    ImGui::SetKeyboardFocusHere();
  ImGui::TextUnformatted("Title");
  ImGui::SetNextItemWidth(width);
  ImGui::InputText("##title", m_BookTitle, sizeof(m_BookTitle));
  ImGui::TextUnformatted("Author");
  ImGui::SetNextItemWidth(width);
  ImGui::InputText("##author", m_BookAuthor, sizeof(m_BookAuthor));
  ImGui::TextUnformatted("Language");
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
  ImGui::InputText("##language", m_BookLanguage, sizeof(m_BookLanguage));
  ImGui::SameLine();
  ImGui::TextDisabled("A code such as en, fr or pt-BR");
  ImGui::Spacing();
  const bool titled = m_BookTitle[0] != '\0';
  ImGui::BeginDisabled(!titled);
  if (ImGui::Button("OK") || (titled && ImGui::IsKeyPressed(ImGuiKey_Enter, false))) {
    DocumentCore::BookInfo info{m_BookTitle, m_BookAuthor, m_BookLanguage};
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetInfo(info, error);
    });
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

} // namespace Sepia
