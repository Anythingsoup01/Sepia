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
#include <cfloat>
#include <cstring>
#include <pwd.h>
#include <unistd.h>

namespace Sepia {

using DocumentCore::CaretMove;
using DocumentCore::ParagraphKind;
using DocumentCore::TextAlign;
using DocumentCore::TextPosition;

static const ImU32 FlowSelectionColor = IM_COL32(40, 120, 255, 70);
static const ImU32 FlowPromptColor = IM_COL32(128, 128, 128, 200);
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
  // Chosen shapes have the arrows and Delete.
  return IsWriting() && (m_FlowCursor.has_value() || m_ShapeChoice.has_value());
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
  m_FlowTable.reset();
  m_FlowPicture.reset();
  if (!HasSlides()) // Theirs is the chosen shape's
    m_FlowChart.reset();
  if (m_Flow && m_Worker && HasReview()) {
    std::unique_lock pause = m_Worker->Pause();
    if (!std::exchange(m_FlowAuthorSet, true)) {
      std::string error;
      m_Flow->SetTrackChanges(m_Flow->IsTrackingChanges(), UserName(), error);
    }
    m_Flow->GetComments(m_FlowComments);
    std::vector<DocumentCore::FlowChange> changes;
    m_Flow->GetChanges(changes);
    m_FlowChangeCount = changes.size();
    m_FlowTracking = m_Flow->IsTrackingChanges();
  }
  if (!m_FlowCursor || !m_Flow || !m_Worker)
    return;
  std::unique_lock pause = m_Worker->Pause();
  // Positions are kept inside the text as it is now (the caret's story).
  const TextPosition end = m_Flow->Move(m_FlowCursor->Caret, CaretMove::End, 0.0f);
  auto clampTo = [&](TextPosition &p) {
    // On a slide each end has its own text box: cells of a table can be
    // selected from any to any.
    const TextPosition last = HasSlides() ? m_Flow->Move(p, CaretMove::End, 0.0f) : end;
    if (last < p)
      p = last;
  };
  clampTo(m_FlowCursor->Anchor);
  clampTo(m_FlowCursor->Caret);
  m_FlowCaretValid = m_Flow->CaretAt(m_FlowCursor->Caret, m_FlowCaretPage, m_FlowCaretRect);
  // After an edit, the caret's page now, so what was typed shows with it.
  if (m_FlowCaretValid && m_Cache)
    m_Cache->RenderNow(m_FlowCaretPage);
  if (m_FlowCursor->Anchor != m_FlowCursor->Caret)
    m_Flow->RangeRects(m_FlowCursor->Anchor, m_FlowCursor->Caret, m_FlowRects);
  // The toolbar shows the style where the selection starts.
  const TextPosition start = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  m_FlowStyle = m_Flow->StyleAt(start == m_FlowCursor->Caret ? m_FlowCursor->Caret
                                                             : TextPosition{start.Paragraph, start.Offset + 1});
  // A picture selected: the selection is its one character.
  if (m_EditFeatures & DocumentCore::EditFeature_Pictures) {
    const TextPosition lo = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
    const TextPosition hi = std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret);
    float w = 0, h = 0;
    if (lo.Paragraph == hi.Paragraph && hi.Offset == lo.Offset + 3 && m_Flow->PictureAt(lo, w, h)) {
      m_FlowPicture = FlowPicture{w, h};
      DocumentCore::ChartData chart;
      if ((m_EditFeatures & DocumentCore::EditFeature_Charts) && m_Flow->ChartAt(lo, chart)) {
        std::snprintf(m_ChartTitle, sizeof m_ChartTitle, "%s", chart.Title.c_str());
        m_FlowChart = std::move(chart);
      }
    }
  }
  DocumentCore::TableCell cell;
  if ((m_EditFeatures & DocumentCore::EditFeature_Tables) && m_Flow->TableAt(m_FlowCursor->Caret, cell))
    m_FlowTable = cell;
  else
    m_FlowTable.reset();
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

  // The picture under the mouse: the character before or after the
  // position there, if its box holds the point.
  auto FlowPictureAt = [&](const PagePoint &p, TextPosition &pos) {
    if (!(m_EditFeatures & DocumentCore::EditFeature_Pictures))
      return false;
    std::unique_lock pause = m_Worker->Pause();
    for (int back = 0; back < 2; ++back) {
      if (back && pos.Offset < 3)
        break;
      const TextPosition c{pos.Paragraph, back ? pos.Offset - 3 : pos.Offset};
      float w = 0, h = 0;
      if (!m_Flow->PictureAt(c, w, h))
        continue;
      std::vector<DocumentCore::PageRect> rects;
      m_Flow->RangeRects(c, TextPosition{c.Paragraph, c.Offset + 3}, rects);
      for (const DocumentCore::PageRect &r : rects)
        if (r.Page == p.Page && p.Point.x >= r.Box.X0 && p.Point.x <= r.Box.X1 &&
            p.Point.y >= r.Box.Y0 - h && p.Point.y <= r.Box.Y1) {
          pos = c;
          return true;
        }
    }
    return false;
  };
  TextPosition at;
  if (under && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && positionAt(*under, at)) {
    m_Selected = 0;
    // A double click in the top or bottom margin, where there's no header
    // (or footer) to click in: one made there (as Word does), or the one
    // there gone to.
    bool inMargin = false, footer = false;
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
        (m_EditFeatures & DocumentCore::EditFeature_Stories)) {
      std::unique_lock pause = m_Worker->Pause();
      DocumentCore::PageSetup setup;
      if (m_Flow->Move(at, CaretMove::Start, 0.0f).Paragraph == 0 &&
          m_Flow->GetPageSetup(at, setup)) {
        footer = under->Point.y > setup.Height - setup.Bottom;
        inMargin = under->Point.y < setup.Top || footer;
      }
    }
    if (inMargin) {
      TextPosition caret = at;
      if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
            return flow.GoToHeader(at, footer, caret, error);
          }))
        m_FlowCursor = FlowCursor{caret, caret};
      FlowCaretChanged();
    } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      // A word.
      std::unique_lock pause = m_Worker->Pause();
      TextPosition right = m_Flow->Move(at, CaretMove::WordRight, 0.0f);
      TextPosition left = m_Flow->Move(right, CaretMove::WordLeft, 0.0f);
      if (right.Paragraph != at.Paragraph)
        right = m_Flow->Move(at, CaretMove::ParagraphEnd, 0.0f);
      pause.unlock();
      m_FlowCursor = FlowCursor{left, right};
      FlowCaretChanged();
    } else if (io.KeyCtrl && (m_EditFeatures & DocumentCore::EditFeature_Links) && [&] {
                 std::string target;
                 TextPosition a, b;
                 std::unique_lock pause = m_Worker->Pause();
                 if (!m_Flow->LinkAt(at, target, a, b) || at == b)
                   return false;
                 pause.unlock();
                 DocumentCore::PageLink link;
                 link.Uri = target;
                 FollowLink(link);
                 return true;
               }()) {
      // Ctrl+click on a link: it's followed, as in Word.
    } else if (!io.KeyShift && FlowPictureAt(*under, at)) {
      // On a picture: it's selected, as in Word.
      m_FlowCursor = FlowCursor{at, TextPosition{at.Paragraph, at.Offset + 3}};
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
    if (HasRichText()) {
      if (ImGui::MenuItem("Underline", "Ctrl+U", m_FlowStyle.Underline, selection)) {
        DocumentCore::TextFormat f;
        f.Set = DocumentCore::TextFormat::SetUnderline;
        f.Underline = !m_FlowStyle.Underline;
        FlowFormat(f);
      }
      if (ImGui::MenuItem("Clear Formatting", "Ctrl+Space", false, selection)) {
        const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
        FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.ClearFormatting(a, b, error);
        });
        FlowCaretChanged();
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Line Break", "Shift+Enter"))
        FlowBreak(DocumentCore::FlowBreak::Line);
      if (!HasSlides() && ImGui::MenuItem("Page Break", "Ctrl+Enter"))
        FlowBreak(DocumentCore::FlowBreak::Page);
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
  if (pressed(ImGuiKey_Escape) && ChooseTypedShape())
    return;
  if (pressed(ImGuiKey_Escape)) {
    if (selection)
      FlowMoveTo(cursor.Caret, false);
    return;
  }

  // A word processor's: formatting works with nothing selected too (it's
  // what's typed next), and Tab moves list items.
  if (HasRichText()) {
    using DocumentCore::TextFormat;
    using DocumentCore::TextScript;
    if ((m_EditFeatures & DocumentCore::EditFeature_Links) && chord(ImGuiMod_Ctrl | ImGuiKey_K)) {
      OpenLinkEditor();
      return;
    }
    TextFormat f;
    if (chord(ImGuiMod_Ctrl | ImGuiKey_B)) {
      f.Set = TextFormat::SetBold;
      f.Bold = !m_FlowStyle.Bold;
    } else if (chord(ImGuiMod_Ctrl | ImGuiKey_I)) {
      f.Set = TextFormat::SetItalic;
      f.Italic = !m_FlowStyle.Italic;
    } else if (chord(ImGuiMod_Ctrl | ImGuiKey_U)) {
      f.Set = TextFormat::SetUnderline;
      f.Underline = !m_FlowStyle.Underline;
    } else if (chord(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal)) {
      f.Set = TextFormat::SetScript;
      f.Script = m_FlowStyle.Script == TextScript::Superscript ? TextScript::Normal
                                                               : TextScript::Superscript;
    } else if (chord(ImGuiMod_Ctrl | ImGuiKey_Equal)) {
      f.Set = TextFormat::SetScript;
      f.Script = m_FlowStyle.Script == TextScript::Subscript ? TextScript::Normal
                                                             : TextScript::Subscript;
    } else if (chord(ImGuiMod_Ctrl | ImGuiKey_RightBracket) ||
               chord(ImGuiMod_Ctrl | ImGuiKey_LeftBracket)) {
      const bool larger = ImGui::IsKeyPressed(ImGuiKey_RightBracket);
      f.Set = TextFormat::SetSize;
      f.Size = std::clamp(m_FlowStyle.Size + (larger ? 1.0f : -1.0f), 1.0f, 1638.0f);
    }
    if (f.Set) {
      FlowFormat(f);
      return;
    }
    if (chord(ImGuiMod_Ctrl | ImGuiKey_Space)) {
      FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.ClearFormatting(start, end, error);
      });
      FlowCaretChanged();
      return;
    }
    if (pressed(ImGuiKey_Tab) && FlowTableTab(shift))
      return;
    if (pressed(ImGuiKey_Tab) && !HasSlides()) {
      // A list item at its start, or list items selected: a level down
      // (Shift: up). Anywhere else a tab.
      bool atStart = false;
      if (m_FlowStyle.ListLevel >= 0) {
        std::unique_lock pause = m_Worker->Pause();
        atStart = m_Flow->Move(start, CaretMove::ParagraphStart, 0.0f) == start;
      }
      if (m_FlowStyle.ListLevel >= 0 && (atStart || start.Paragraph != end.Paragraph))
        FlowIndent(shift ? -1 : 1);
      else if (!shift)
        FlowReplace("\t", true);
      return;
    }
    if (!HasSlides() && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))) {
      if (ctrl)
        FlowBreak(DocumentCore::FlowBreak::Page);
      else if (shift)
        FlowBreak(DocumentCore::FlowBreak::Line);
      else
        FlowReplace("\n", false);
      return;
    }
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
      // Backspace in a footnote or endnote with nothing left in it but its
      // mark deletes it (and its mark in the text). Only a story's (not
      // the body's) short paragraph can be one.
      if (back && (m_EditFeatures & DocumentCore::EditFeature_Stories) &&
          m_Flow->Move(cursor.Caret, CaretMove::Start, 0.0f).Paragraph != 0 &&
          m_Flow->GetText({cursor.Caret.Paragraph, 0}, {cursor.Caret.Paragraph, 1u << 30}).size() <= 12) {
        pause.unlock();
        const TextPosition at = cursor.Caret;
        TextPosition caret = at;
        bool deleted = false;
        FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          deleted = flow.DeleteNote(at, true, caret, error);
          return deleted;
        });
        if (deleted) {
          m_FlowCursor = FlowCursor{caret, caret};
          FlowCaretChanged();
          return;
        }
        pause.lock();
      }
      const TextPosition other = m_Flow->Move(
          cursor.Caret, back ? (ctrl ? CaretMove::WordLeft : CaretMove::Left)
                             : (ctrl ? CaretMove::WordRight : CaretMove::Right),
          0.0f);
      pause.unlock();
      if (other == cursor.Caret)
        return;
      cursor.Anchor = other;
      // Tracked, what's deleted stays (struck through): Delete goes past it.
      if (!back && m_FlowTracking) {
        pause.lock();
        const std::string gone = m_Flow->GetText(cursor.Caret, other);
        pause.unlock();
        FlowReplace("", true);
        if (m_FlowCursor) {
          pause.lock();
          const TextPosition at = m_FlowCursor->Caret;
          const TextPosition past = m_Flow->Move(at, ctrl ? CaretMove::WordRight : CaretMove::Right, 0.0f);
          const bool still = m_Flow->GetText(at, past) == gone;
          pause.unlock();
          if (still) {
            m_FlowCursor = FlowCursor{past, past};
            FlowCaretChanged();
          }
        }
        return;
      }
    }
    FlowReplace("", !selection);
    return;
  }
  // Slides: Tab at a paragraph's start, or with several selected, moves
  // them a level in (Shift: out); anywhere else it's a tab.
  if (HasSlides() && pressed(ImGuiKey_Tab)) {
    if (start.Offset == 0 || start.Paragraph != end.Paragraph || shift)
      FlowIndent(shift ? -1 : 1);
    else
      FlowReplace("\t", true);
    return;
  }
  if (HasSlides() && shift && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))) {
    FlowBreak(DocumentCore::FlowBreak::Line);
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
  if (HasSlides())
    DrawFlowPrompts(drawList, scale);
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

void DocumentView::DrawFlowPrompts(ImDrawList *drawList, float scale) {
  if (m_FlowPromptsVersion != m_ContentVersion) {
    m_FlowPrompts.clear();
    m_FlowPromptsVersion = m_ContentVersion;
  }
  for (const VisiblePage &visible : m_Visible) {
    auto it = m_FlowPrompts.find(visible.Page);
    if (it == m_FlowPrompts.end()) {
      std::vector<DocumentCore::FlowPrompt> prompts;
      std::unique_lock pause = m_Worker->Pause();
      m_Flow->GetPrompts(visible.Page, prompts);
      it = m_FlowPrompts.emplace(visible.Page, std::move(prompts)).first;
    }
    for (const DocumentCore::FlowPrompt &prompt : it->second) {
      const ImVec2 min(visible.Min.x + prompt.Box.X0 * scale, visible.Min.y + prompt.Box.Y0 * scale);
      const ImVec2 max(visible.Min.x + prompt.Box.X1 * scale, visible.Min.y + prompt.Box.Y1 * scale);
      drawList->AddRect(min, max, FlowPromptColor);
      // The words go once the caret's there.
      if (m_FlowCursor && m_FlowCaretValid && m_FlowCaretPage == visible.Page &&
          prompt.Box.Contains((m_FlowCaretRect.X0 + m_FlowCaretRect.X1) * 0.5f,
                              (m_FlowCaretRect.Y0 + m_FlowCaretRect.Y1) * 0.5f))
        continue;
      const ImVec2 size = ImGui::CalcTextSize(prompt.Text.c_str());
      if (size.x < max.x - min.x && size.y < max.y - min.y)
        drawList->AddText(ImVec2((min.x + max.x - size.x) * 0.5f, (min.y + max.y - size.y) * 0.5f),
                          FlowPromptColor, prompt.Text.c_str());
    }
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
  if (HasRichText()) {
    DrawRichToolbar();
    return;
  }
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
    for (ParagraphKind kind : kinds) {
      if (ImGui::Selectable(KindName(kind), kind == m_FlowStyle.Kind)) {
        FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.SetParagraphKind(a, b, kind, error);
        });
        FlowCaretChanged();
      }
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

// ---------------------------------------------------------------------------
// A word processor's toolbar

// Word's standard font colours, and its highlighting colours.
static constexpr uint32_t RichTextColors[] = {
    0x000000, 0x595959, 0xC00000, 0xFF0000, 0xFFC000, 0xFFFF00,
    0x92D050, 0x00B050, 0x00B0F0, 0x0070C0, 0x002060, 0x7030A0,
};
static constexpr uint32_t RichHighlights[] = {
    0xFFFF00, 0x00FF00, 0x00FFFF, 0xFF00FF, 0x0000FF, 0xFF0000, 0x000080, 0x008080,
    0x008000, 0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0, 0x000000,
};
// Office's light tints, then its theme colours, for cells.
static constexpr uint32_t CellShadings[] = {
    0xDEEAF6, 0xE2EFD9, 0xFFF2CC, 0xFBE4D5, 0xEDEDED, 0xD9D9D9,
    0x4472C4, 0x70AD47, 0xFFC000, 0xED7D31, 0xA5A5A5, 0x000000,
};
static constexpr float LineSpacings[] = {1.0f, 1.15f, 1.5f, 2.0f, 2.5f, 3.0f};
static const char *LineSpacingMenu = "##line-spacing";

std::span<const uint32_t> DocumentView::TextPalette() {
  if (const std::vector<uint32_t> &theme = SlideColors(); !theme.empty())
    return theme;
  return RichTextColors;
}

void DocumentView::FormatFlow(const FormatFunction &edit) {
  if (!m_FlowCursor) {
    FormatChosenText(edit);
    return;
  }
  const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
  FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) { return edit(flow, a, b, error); });
  FlowCaretChanged();
}

void DocumentView::FlowFormat(const DocumentCore::TextFormat &format) {
  FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
    return flow.SetTextFormat(a, b, format, error);
  });
}

void DocumentView::FlowParagraphFormat(const DocumentCore::ParagraphFormat &format) {
  FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
    return flow.SetParagraphFormat(a, b, format, error);
  });
}

void DocumentView::FlowIndent(int steps) {
  FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
    return flow.ChangeIndent(a, b, steps, error);
  });
}

void DocumentView::FlowBreak(DocumentCore::FlowBreak what) {
  if (!m_FlowCursor)
    return;
  TextPosition from = m_FlowCursor->Anchor, to = m_FlowCursor->Caret;
  if (to < from)
    std::swap(from, to);
  TextPosition caret = from;
  if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.InsertBreak(from, to, what, caret, error);
      }))
    m_FlowCursor = FlowCursor{caret, caret};
  FlowCaretChanged();
}

// How text looks, whatever it's in: a document's, a slide's, or cells'.
void DocumentView::DrawTextTools(const TextTools &tools) {
  using DocumentCore::TextFormat;
  using DocumentCore::TextScript;
  const DocumentCore::FlowStyle &style = tools.Style;
  auto format = [&](uint32_t set, auto fill) {
    TextFormat f;
    f.Set = set;
    fill(f);
    tools.Format(f);
  };

  // The font and its size.
  std::string font = style.Font;
  if (DrawFontList(font, 9.0f))
    format(TextFormat::SetFont, [&](TextFormat &f) { f.Font = font; });
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 2.8f);
  float typed = style.Size;
  ImGui::InputFloat("##rich-size", &typed, 0.0f, 0.0f, "%g");
  if (ImGui::IsItemDeactivatedAfterEdit() && typed != style.Size)
    format(TextFormat::SetSize, [&](TextFormat &f) { f.Size = std::clamp(typed, 1.0f, 1638.0f); });
  ImGui::SetItemTooltip("%s", tools.Cells ? "Font size, in points" : "Font size, in points (Ctrl+[ and Ctrl+] for smaller and larger)");
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
  if (ImGui::ArrowButton("##rich-sizes", ImGuiDir_Down))
    ImGui::OpenPopup("##rich-size-list");
  ImGui::PopStyleColor();
  if (ImGui::BeginPopup("##rich-size-list")) {
    for (float option : Widgets::FontSizes) {
      char label[16];
      std::snprintf(label, sizeof(label), "%g", option);
      if (ImGui::Selectable(label, option == style.Size))
        format(TextFormat::SetSize, [&](TextFormat &f) { f.Size = option; });
    }
    ImGui::EndPopup();
  }

  // How the text looks: with nothing selected, what's typed next.
  Widgets::Separator();
  if (Widgets::IconButton(Icons::Bold, "Bold (Ctrl+B)", style.Bold))
    format(TextFormat::SetBold, [&](TextFormat &f) { f.Bold = !style.Bold; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Italic, "Italic (Ctrl+I)", style.Italic))
    format(TextFormat::SetItalic, [&](TextFormat &f) { f.Italic = !style.Italic; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Underline, "Underline (Ctrl+U)", style.Underline))
    format(TextFormat::SetUnderline, [&](TextFormat &f) { f.Underline = !style.Underline; });
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Strikethrough, "Strikethrough", style.Strike))
    format(TextFormat::SetStrike, [&](TextFormat &f) { f.Strike = !style.Strike; });
  ImGui::SameLine();
  const bool super = style.Script == TextScript::Superscript;
  if (Widgets::IconButton(Icons::Superscript, tools.Cells ? "Superscript" : "Superscript (Ctrl+Shift+=)", super))
    format(TextFormat::SetScript, [&](TextFormat &f) {
      f.Script = super ? TextScript::Normal : TextScript::Superscript;
    });
  ImGui::SameLine();
  const bool sub = style.Script == TextScript::Subscript;
  if (Widgets::IconButton(Icons::Subscript, tools.Cells ? "Subscript" : "Subscript (Ctrl+=)", sub))
    format(TextFormat::SetScript, [&](TextFormat &f) {
      f.Script = sub ? TextScript::Normal : TextScript::Subscript;
    });

  Widgets::Separator();
  bool none = false;
  if (Widgets::ColorButton("##rich-color", Icons::Baseline, "Font colour", m_RichColor,
                           TextPalette(), "Automatic", &none, HasSlides() ? "Theme" : "Standard"))
    format(TextFormat::SetColor, [&](TextFormat &f) {
      if (!none)
        f.Color = m_RichColor;
    });
  ImGui::SameLine(0.0f, 4.0f);
  // (A cell's highlight is all of it.)
  uint32_t &back = tools.Cells ? m_CellFill : m_RichHighlight;
  if (tools.Cells ? Widgets::ColorButton("##cell-fill", Icons::PaintBucket, "Fill colour", back, CellShadings, "No Fill", &none)
                  : Widgets::ColorButton("##rich-highlight", Icons::Highlighter, "Highlight", back, RichHighlights, "No Highlight", &none))
    format(TextFormat::SetHighlight, [&](TextFormat &f) {
      if (!none)
        f.Highlight = back;
    });
  ImGui::SameLine(0.0f, 4.0f);
  if (Widgets::IconButton(Icons::RemoveFormatting, tools.ClearTip))
    tools.Clear();
}

void DocumentView::DrawAlignTools(std::optional<TextAlign> now, const std::function<void(TextAlign)> &align) {
  const bool cells = m_Grid != nullptr;
  const struct {
    const char *Icon;
    TextAlign Align;
    const char *Tip;
  } aligns[] = {{Icons::AlignLeft, TextAlign::Left, cells ? "Align left" : "Align left (Ctrl+L)"},
                {Icons::AlignCenter, TextAlign::Center, "Centre"},
                {Icons::AlignRight, TextAlign::Right, cells ? "Align right" : "Align right (Ctrl+R)"},
                {Icons::AlignJustify, TextAlign::Justify, cells ? "Justify" : "Justify (Ctrl+J)"}};
  bool first = true;
  for (const auto &a : aligns) {
    if (!std::exchange(first, false))
      ImGui::SameLine();
    if (Widgets::IconButton(a.Icon, a.Tip, now == a.Align))
      align(a.Align);
  }
}

void DocumentView::DrawRichToolbar() {
  using DocumentCore::TextFormat;
  // With shapes chosen on a slide, all their text.
  const bool ready = IsWriting() && (m_FlowCursor.has_value() || ShowChosenStyle());
  const DocumentCore::FlowStyle &style = m_FlowStyle;

  ImGui::BeginDisabled(!ready);
  // The paragraph's style, from the document's own; slides have none.
  if (!HasSlides()) {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                        ImVec2(FLT_MAX, ImGui::GetFontSize() * 24.0f));
    if (ImGui::BeginCombo("##paragraph-style", style.Style.c_str(),
                          ImGuiComboFlags_HeightLargest)) {
      if (ImGui::IsWindowAppearing()) {
        std::unique_lock pause = m_Worker->Pause();
        m_ParagraphStyles = m_Flow->GetParagraphStyles();
      }
      for (const std::string &name : m_ParagraphStyles)
        if (ImGui::Selectable(name.c_str(), name == style.Style)) {
          FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
            return flow.SetParagraphStyle(a, b, name, error);
          });
        }
      if (m_ParagraphStyles.empty())
        ImGui::TextDisabled("The document has no styles");
      ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("The paragraph's style: headings make the contents");
    ImGui::SameLine(0.0f, 6.0f);
  }

  DrawTextTools({style, [this](const TextFormat &f) { FlowFormat(f); },
                 [&] {
                   FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
                     return flow.ClearFormatting(a, b, error);
                   });
                 },
                 "Clear formatting: the text looks as its paragraph's style says (Ctrl+Space)"});

  // The paragraph.
  Widgets::Separator();
  DrawAlignTools(style.Align, [&](TextAlign align) {
    FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
      return flow.SetAlignment(a, b, align, error);
    });
  });
  Widgets::Separator();
  auto list = [&](ParagraphKind kind) {
    const ParagraphKind to = style.Kind == kind ? ParagraphKind::Body : kind;
    FormatFlow([&](DocumentCore::IFlowText &flow, TextPosition a, TextPosition b, std::string &error) {
      return flow.SetParagraphKind(a, b, to, error);
    });
  };
  if (Widgets::IconButton(Icons::List, "Bulleted list", style.Kind == ParagraphKind::Bullet))
    list(ParagraphKind::Bullet);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ListOrdered, "Numbered list",
                          style.Kind == ParagraphKind::Numbered))
    list(ParagraphKind::Numbered);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ListIndentDecrease,
                          "Decrease indent: a list item goes up a level (Shift+Tab)"))
    FlowIndent(-1);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ListIndentIncrease,
                          "Increase indent: a list item goes down a level (Tab)"))
    FlowIndent(1);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Pilcrow, "Line and paragraph spacing"))
    ImGui::OpenPopup(LineSpacingMenu);
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f),
                          ImGuiCond_Appearing);
  if (ImGui::BeginPopup(LineSpacingMenu)) {
    using DocumentCore::ParagraphFormat;
    for (float spacing : LineSpacings) {
      char label[16];
      std::snprintf(label, sizeof(label), "%.2g", spacing);
      if (spacing == 1.15f)
        std::snprintf(label, sizeof(label), "1.15");
      if (ImGui::MenuItem(label, nullptr, std::fabs(style.LineSpacing - spacing) < 0.02f)) {
        ParagraphFormat f;
        f.Set = ParagraphFormat::SetLineSpacing;
        f.LineSpacing = spacing;
        FlowParagraphFormat(f);
      }
    }
    ImGui::Separator();
    if (ImGui::MenuItem(style.SpaceBefore > 0 ? "Remove Space Before Paragraph"
                                              : "Add Space Before Paragraph")) {
      ParagraphFormat f;
      f.Set = ParagraphFormat::SetSpaceBefore;
      f.SpaceBefore = style.SpaceBefore > 0 ? 0.0f : 12.0f;
      FlowParagraphFormat(f);
    }
    if (ImGui::MenuItem(style.SpaceAfter > 0 ? "Remove Space After Paragraph"
                                             : "Add Space After Paragraph")) {
      ParagraphFormat f;
      f.Set = ParagraphFormat::SetSpaceAfter;
      f.SpaceAfter = style.SpaceAfter > 0 ? 0.0f : 8.0f;
      FlowParagraphFormat(f);
    }
    ImGui::EndPopup();
  }
  ImGui::EndDisabled();
}

// ---------------------------------------------------------------------------
// Inserting, and tables

bool DocumentView::FlowTableTab(bool back) {
  if (!m_FlowTable || !m_FlowCursor)
    return false;
  // To the next cell, its text selected, as in Word; past the last a new
  // row.
  const TextPosition caret = m_FlowCursor->Caret;
  TextPosition start, end;
  bool found;
  {
    std::unique_lock pause = m_Worker->Pause();
    found = m_Flow->CellText(caret, back ? -1 : 1, start, end);
  }
  if (!found && !back) {
    TextPosition moved = caret;
    if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.EditTable(caret, caret, DocumentCore::TableEdit::RowBelow, moved, error);
        })) {
      std::unique_lock pause = m_Worker->Pause();
      found = m_Flow->CellText(caret, 1, start, end);
    }
  }
  if (found)
    m_FlowCursor = FlowCursor{start, end};
  FlowCaretChanged();
  return true;
}

void DocumentView::FlowTableEdit(DocumentCore::TableEdit what) {
  if (!m_FlowCursor)
    return;
  const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
  TextPosition caret = b;
  if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.EditTable(a, b, what, caret, error);
      })) {
    m_FlowCursor = FlowCursor{caret, caret};
    // A slide's table deleted: nowhere near it to type.
    DocumentCore::TableCell cell;
    std::unique_lock pause = m_Worker->Pause();
    if (HasSlides() && !m_Flow->TableAt(caret, cell))
      m_FlowCursor.reset();
  }
  FlowCaretChanged();
}

bool DocumentView::PickTableSize(uint32_t &rows, uint32_t &columns) {
  bool picked = false;
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f),
                          ImGuiCond_Appearing);
  if (ImGui::BeginPopup("##table-grid")) {
    constexpr int Columns = 10, Rows = 8;
    const float side = ImGui::GetFontSize() * 1.3f, gap = 3.0f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 mouse = ImGui::GetMousePos();
    int hoverColumns = 0, hoverRows = 0;
    if (ImGui::IsWindowHovered()) {
      hoverColumns = std::clamp(static_cast<int>((mouse.x - origin.x) / (side + gap)) + 1, 0, Columns);
      hoverRows = std::clamp(static_cast<int>((mouse.y - origin.y) / (side + gap)) + 1, 0, Rows);
      if (mouse.x < origin.x || mouse.y < origin.y ||
          mouse.x > origin.x + Columns * (side + gap) || mouse.y > origin.y + Rows * (side + gap))
        hoverColumns = hoverRows = 0;
    }
    ImDrawList *draw = ImGui::GetWindowDrawList();
    for (int r = 0; r < Rows; ++r)
      for (int c = 0; c < Columns; ++c) {
        const ImVec2 a(origin.x + c * (side + gap), origin.y + r * (side + gap));
        const bool lit = c < hoverColumns && r < hoverRows;
        draw->AddRectFilled(a, ImVec2(a.x + side, a.y + side),
                            lit ? IM_COL32(70, 130, 220, 255) : IM_COL32(245, 245, 245, 255));
        draw->AddRect(a, ImVec2(a.x + side, a.y + side), IM_COL32(120, 120, 120, 255));
      }
    ImGui::Dummy(ImVec2(Columns * (side + gap), Rows * (side + gap)));
    if (hoverColumns > 0 && hoverRows > 0)
      ImGui::Text("%d \xc3\x97 %d Table", hoverColumns, hoverRows);
    else
      ImGui::TextDisabled("Insert Table");
    if (hoverColumns > 0 && hoverRows > 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      rows = static_cast<uint32_t>(hoverRows);
      columns = static_cast<uint32_t>(hoverColumns);
      picked = true;
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  return picked;
}

std::optional<DocumentCore::ChartType> DocumentView::PickChartType() {
  using DocumentCore::ChartType;
  std::optional<ChartType> picked;
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f),
                          ImGuiCond_Appearing);
  if (ImGui::BeginPopup("##chart-types")) {
    const std::pair<const char *, ChartType> types[] = {
        {"Column", ChartType::Column}, {"Bar", ChartType::Bar},         {"Line", ChartType::Line},
        {"Pie", ChartType::Pie},       {"Doughnut", ChartType::Doughnut}, {"Area", ChartType::Area},
        {"Scatter", ChartType::Scatter}};
    for (const auto &[label, type] : types)
      if (ImGui::MenuItem(label))
        picked = type;
    ImGui::EndPopup();
  }
  return picked;
}

void DocumentView::DrawFlowInsertSection() {
  const bool ready = IsWriting() && m_FlowCursor.has_value();
  ImGui::BeginDisabled(!ready);
  // A table: its size picked on a grid, as in Word.
  const bool tables = (m_EditFeatures & DocumentCore::EditFeature_Tables) != 0;
  if (Widgets::IconLabelButton(Icons::Table, "Table",
                               "A table at the caret: pick how many rows and columns",
                               false, tables))
    ImGui::OpenPopup("##table-grid");
  uint32_t rows = 0, columns = 0;
  if (PickTableSize(rows, columns)) {
    TextPosition at = m_FlowCursor->Caret, caret = at;
    if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.InsertTable(at, rows, columns, caret, error);
        }))
      m_FlowCursor = FlowCursor{caret, caret};
    FlowCaretChanged();
  }
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::ImagePlus, "Picture",
                               "A picture from a file at the caret (PNG, JPEG, GIF or BMP)",
                               false, (m_EditFeatures & DocumentCore::EditFeature_Pictures) != 0))
    m_PictureRequested = true;
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::ChartColumn, "Chart",
                               "A chart at the caret, with data to change", false,
                               (m_EditFeatures & DocumentCore::EditFeature_Charts) != 0))
    ImGui::OpenPopup("##chart-types");
  if (const std::optional<DocumentCore::ChartType> type = PickChartType()) {
    const TextPosition from = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
    const TextPosition to = std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret);
    TextPosition caret = from;
    if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.InsertChart(from, to, *type, caret, error);
        })) {
      // Selected, for its tools.
      m_FlowCursor = FlowCursor{TextPosition{caret.Paragraph, caret.Offset - 3}, caret};
      m_Section = ToolbarSection::Picture;
    }
    FlowCaretChanged();
  }
  ImGui::SameLine();
  if (m_EditFeatures & DocumentCore::EditFeature_Contents) {
    if (Widgets::IconLabelButton(Icons::ListTree, "Contents",
                                 "A table of contents, from the headings"))
      ImGui::OpenPopup("##contents-menu");
    if (ImGui::BeginPopup("##contents-menu")) {
      if (ImGui::MenuItem("Insert Table of Contents")) {
        const TextPosition at = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
        TextPosition caret = at;
        if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
              return flow.InsertContents(at, caret, error);
            }))
          m_FlowCursor = FlowCursor{caret, caret};
        FlowCaretChanged();
      }
      if (ImGui::MenuItem("Update Table of Contents")) {
        uint32_t count = 0;
        FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
          return flow.UpdateContents(count, error);
        });
        FlowCaretChanged();
      }
      ImGui::EndPopup();
    }
    ImGui::SameLine();
  }
  if (Widgets::IconLabelButton(Icons::Link, "Link",
                               "Make the selected text a link to a web address (Ctrl+K)", false,
                               (m_EditFeatures & DocumentCore::EditFeature_Links) != 0))
    OpenLinkEditor();
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::SeparatorHorizontal, "Page Break",
                               "What follows the caret starts a new page (Ctrl+Enter)"))
    FlowBreak(DocumentCore::FlowBreak::Page);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::WrapText, "Line Break",
                               "A new line in the same paragraph (Shift+Enter)"))
    FlowBreak(DocumentCore::FlowBreak::Line);
  if (m_EditFeatures & DocumentCore::EditFeature_PageSetup) {
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::SeparatorHorizontal, "Section Break",
                                 "A new section: it can have its own page size, margins and "
                                 "numbering"))
      ImGui::OpenPopup("##section-breaks");
    if (ImGui::BeginPopup("##section-breaks")) {
      if (ImGui::MenuItem("Next Page"))
        FlowBreak(DocumentCore::FlowBreak::SectionNextPage);
      ImGui::SetItemTooltip("The new section starts on a new page");
      if (ImGui::MenuItem("Continuous"))
        FlowBreak(DocumentCore::FlowBreak::SectionContinuous);
      ImGui::SetItemTooltip("The new section starts on the same page");
      ImGui::EndPopup();
    }
  }
  // Notes (headers, footers and page numbers are in Layout > Page Style).
  if (m_EditFeatures & DocumentCore::EditFeature_Stories) {
    Widgets::Separator();
    auto moveTo = [&](auto edit) {
      const TextPosition at = m_FlowCursor->Caret;
      TextPosition caret = at;
      if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
            return edit(flow, at, caret, error);
          }))
        m_FlowCursor = FlowCursor{caret, caret};
      FlowCaretChanged();
    };
    if (Widgets::IconLabelButton(Icons::TextQuote, "Footnote",
                                 "A footnote referred to at the caret, at the foot of its page"))
      moveTo([](DocumentCore::IFlowText &flow, TextPosition at, TextPosition &caret,
                std::string &error) { return flow.InsertNote(at, false, caret, error); });
    ImGui::SameLine();
    if (Widgets::IconLabelButton(Icons::TextQuote, "Endnote",
                                 "An endnote referred to at the caret, after the end of the text"))
      moveTo([](DocumentCore::IFlowText &flow, TextPosition at, TextPosition &caret,
                std::string &error) { return flow.InsertNote(at, true, caret, error); });
  }
  ImGui::EndDisabled();
}

// Paper sizes, portrait, in points.
static const struct PaperSize {
  const char *Name, *Detail;
  float Width, Height;
} PaperSizes[] = {
    {"Letter", "8.5 \xc3\x97 11 in", 612, 792},     {"Legal", "8.5 \xc3\x97 14 in", 612, 1008},
    {"Tabloid", "11 \xc3\x97 17 in", 792, 1224},    {"Executive", "7.25 \xc3\x97 10.5 in", 522, 756},
    {"A3", "297 \xc3\x97 420 mm", 841.89f, 1190.55f}, {"A4", "210 \xc3\x97 297 mm", 595.28f, 841.89f},
    {"A5", "148 \xc3\x97 210 mm", 419.53f, 595.28f},  {"B5", "176 \xc3\x97 250 mm", 498.9f, 708.66f},
};

void DocumentView::DrawTableSection() {
  using DocumentCore::TableEdit;
  const bool ready = IsWriting() && m_FlowCursor.has_value() && m_FlowTable.has_value();
  ImGui::BeginDisabled(!ready);
  const struct {
    const char *Icon, *Tip;
    TableEdit What;
  } inserts[] = {
      {Icons::BetweenHorizontalStart, "Insert a row above", TableEdit::RowAbove},
      {Icons::BetweenHorizontalEnd, "Insert a row below (Tab in the last cell)",
       TableEdit::RowBelow},
      {Icons::BetweenVerticalStart, "Insert a column to the left", TableEdit::ColumnLeft},
      {Icons::BetweenVerticalEnd, "Insert a column to the right", TableEdit::ColumnRight},
  };
  bool first = true;
  for (const auto &item : inserts) {
    if (!std::exchange(first, false))
      ImGui::SameLine();
    if (Widgets::IconButton(item.Icon, item.Tip))
      FlowTableEdit(item.What);
  }
  Widgets::Separator();
  if (Widgets::IconButton(Icons::TableCellsMerge,
                          "Merge cells: the selected cells become one", false,
                          HasFlowSelection()))
    FlowTableEdit(TableEdit::MergeCells);
  ImGui::SameLine(0.0f, 4.0f);
  if (HasSlides()) {
    if (Widgets::IconButton(Icons::TableCellsSplit, "Split cells: merged cells as they were before"))
      FlowTableEdit(TableEdit::SplitCells);
    ImGui::SameLine(0.0f, 4.0f);
  }
  const std::vector<uint32_t> &theme = SlideColors(); // A slide's; else empty
  bool none = false;
  if (Widgets::ColorButton("##cell-shading", Icons::PaintBucket,
                           "Cell shading: the background of the selected cells",
                           m_TableShading,
                           theme.empty() ? std::span<const uint32_t>(CellShadings)
                                         : std::span<const uint32_t>(theme),
                           "No Colour", &none, theme.empty() ? "Standard" : "Theme")) {
    const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
    const std::optional<uint32_t> color =
        none ? std::nullopt : std::optional<uint32_t>(m_TableShading);
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetCellShading(a, b, color, error);
    });
    FlowCaretChanged();
  }
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::Trash2, "Delete", "Delete rows, columns or the table"))
    ImGui::OpenPopup("##table-delete");
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f),
                          ImGuiCond_Appearing);
  if (ImGui::BeginPopup("##table-delete")) {
    if (ImGui::MenuItem("Delete Rows"))
      FlowTableEdit(TableEdit::DeleteRows);
    if (ImGui::MenuItem("Delete Columns"))
      FlowTableEdit(TableEdit::DeleteColumns);
    if (ImGui::MenuItem("Delete Table"))
      FlowTableEdit(TableEdit::DeleteTable);
    ImGui::EndPopup();
  }
  ImGui::EndDisabled();
}

void DocumentView::FlowInsertPicture(const std::filesystem::path &file) {
  if (!m_FlowCursor)
    return;
  const TextPosition a = m_FlowCursor->Anchor, b = m_FlowCursor->Caret;
  TextPosition caret = b;
  if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
        return flow.InsertPicture(a, b, file.string(), caret, error);
      }))
    m_FlowCursor = FlowCursor{caret, caret};
  FlowCaretChanged();
}

void DocumentView::DrawPictureSection() {
  if (m_Grid) {
    DrawGridChartSection();
    return;
  }
  if (HasSlides()) {
    // A chart chosen; its size and place are its frame's to drag.
    if (!m_FlowChart)
      return;
    DrawFlowChartTools();
    Widgets::Separator();
    if (Widgets::IconLabelButton(Icons::Trash2, "Delete", "Delete the chart (Delete)"))
      RemoveChosenShapes();
    return;
  }
  if (!m_FlowPicture || !m_FlowCursor) {
    ImGui::TextDisabled("Click a picture to change it");
    return;
  }
  if (m_FlowChart) {
    DrawFlowChartTools();
    Widgets::Separator();
  }
  const TextPosition at = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  // In inches, as Word shows them; kept in proportion if asked.
  float width = m_FlowPicture->Width / 72.0f, height = m_FlowPicture->Height / 72.0f;
  const float ratio = m_FlowPicture->Width > 0 ? m_FlowPicture->Height / m_FlowPicture->Width : 1.0f;
  auto resize = [&](float w, float h) {
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetPictureSize(at, w * 72.0f, h * 72.0f, error);
    });
    FlowCaretChanged();
  };
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Width");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.5f);
  ImGui::InputFloat("##picture-width", &width, 0.0f, 0.0f, "%.2f in");
  if (ImGui::IsItemDeactivatedAfterEdit() && width > 0.01f)
    resize(width, m_KeepProportions ? width * ratio : height);
  ImGui::SameLine(0.0f, 10.0f);
  ImGui::TextUnformatted("Height");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.5f);
  ImGui::InputFloat("##picture-height", &height, 0.0f, 0.0f, "%.2f in");
  if (ImGui::IsItemDeactivatedAfterEdit() && height > 0.01f)
    resize(m_KeepProportions && ratio > 0 ? height / ratio : width, height);
  ImGui::SameLine(0.0f, 10.0f);
  ImGui::Checkbox("Keep proportions", &m_KeepProportions);
  Widgets::Separator();
  for (int percent : {50, 75, 150}) {
    char label[16];
    std::snprintf(label, sizeof(label), "%d%%", percent);
    if (ImGui::Button(label))
      resize(width * percent / 100.0f, height * percent / 100.0f);
    ImGui::SameLine();
  }
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::Trash2, "Delete", "Take the picture out (Delete)"))
    FlowReplace("", false);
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


// ---------------------------------------------------------------------------
// Links

void DocumentView::OpenLinkEditor() {
  if (!m_FlowCursor || !m_Flow || !(m_EditFeatures & DocumentCore::EditFeature_Links))
    return;
  std::string target, selected = FlowSelectedText();
  TextPosition a, b;
  {
    std::unique_lock pause = m_Worker->Pause();
    if (!m_Flow->LinkAt(std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret), target, a, b))
      target.clear();
  }
  // A web address chosen is what it links to.
  if (target.empty() && (selected.rfind("http://", 0) == 0 || selected.rfind("https://", 0) == 0 ||
                         selected.rfind("www.", 0) == 0))
    target = selected.rfind("www.", 0) == 0 ? "https://" + selected : selected;
  std::snprintf(m_LinkAddress, sizeof m_LinkAddress, "%s", target.c_str());
  m_LinkRequested = true;
}

void DocumentView::DrawLinkEditor() {
  if (m_LinkRequested) {
    m_LinkRequested = false;
    ImGui::OpenPopup("Link##editor");
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                          ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal("Link##editor", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  if (!m_FlowCursor || !IsWriting()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  const TextPosition from = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  const TextPosition to = std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  std::string existing;
  TextPosition a, b;
  bool onLink = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    onLink = m_Flow->LinkAt(from, existing, a, b);
  }
  ImGui::TextUnformatted("Address");
  if (ImGui::IsWindowAppearing())
    ImGui::SetKeyboardFocusHere();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 26.0f);
  const bool enter = ImGui::InputTextWithHint("##address", "https://", m_LinkAddress,
                                              sizeof m_LinkAddress,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
  if (from == to && !onLink)
    ImGui::TextDisabled("Nothing is selected: the address is put in as the link's text.");
  auto apply = [&](std::string target) {
    TextPosition start = from, end = to;
    if (start == end && !onLink && !target.empty()) {
      // The address is the text.
      FlowReplace(target, false);
      if (!m_FlowCursor)
        return;
      end = m_FlowCursor->Caret;
    }
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetLink(start, end, target, error);
    });
    m_FlowCursor = FlowCursor{end, end};
    FlowCaretChanged();
  };
  std::string address = m_LinkAddress;
  while (!address.empty() && address.back() == ' ')
    address.pop_back();
  while (!address.empty() && address.front() == ' ')
    address.erase(0, 1);
  // As a browser takes them: "example.org" is a web address, "a@b.org" a
  // mail one.
  if (!address.empty() && address.find(':') == std::string::npos && address[0] != '#' &&
      address.find(' ') == std::string::npos) {
    if (address.find('@') != std::string::npos && address.find('/') == std::string::npos)
      address = "mailto:" + address;
    else if (address.find('.') != std::string::npos)
      address = "https://" + address;
  }
  ImGui::BeginDisabled(address.empty());
  if (ImGui::Button(onLink ? "Change" : "Make Link") || (enter && !address.empty())) {
    apply(address);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (onLink && ImGui::Button("Remove Link")) {
    apply(std::string());
    ImGui::CloseCurrentPopup();
  }
  if (onLink)
    ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// Replacing

bool DocumentView::FlowFindFrom(TextPosition from) {
  if (!m_Flow || !m_Worker)
    return false;
  const std::string query = m_Find.Query;
  if (query.empty())
    return false;
  auto lower = [&](std::string s) {
    if (!m_Find.MatchCase)
      for (char &c : s)
        if (c >= 'A' && c <= 'Z')
          c = static_cast<char>(c - 'A' + 'a');
    return s;
  };
  const std::string needle = lower(query);
  std::unique_lock pause = m_Worker->Pause();
  const uint32_t last = m_Flow->Move({~0u >> 1, 0}, CaretMove::End, 0.0f).Paragraph;
  // From the caret to the end, then round from the start.
  for (uint32_t step = 0; step <= last + 1; ++step) {
    const uint32_t k = (from.Paragraph + step) % (last + 1);
    const uint32_t base = m_Flow->Move({k, 0}, CaretMove::ParagraphStart, 0.0f).Offset;
    const std::string text = lower(m_Flow->GetText({k, base}, {k, ~0u >> 1}));
    size_t start = 0;
    if (step == 0 && from.Offset > base)
      start = from.Offset - base;
    const size_t at = text.find(needle, start);
    if (at == std::string::npos)
      continue;
    const TextPosition a{k, base + static_cast<uint32_t>(at)};
    const TextPosition b{k, a.Offset + static_cast<uint32_t>(query.size())};
    pause.unlock();
    m_FlowCursor = FlowCursor{a, b};
    FlowCaretChanged();
    return true;
  }
  return false;
}

void DocumentView::FlowReplaceOne() {
  if (!m_FlowCursor || !IsWriting())
    return;
  // The selection is a match: replaced, then on to the next.
  std::string selected = FlowSelectedText(), query = m_Find.Query;
  if (!m_Find.MatchCase) {
    std::transform(selected.begin(), selected.end(), selected.begin(), ::tolower);
    std::transform(query.begin(), query.end(), query.begin(), ::tolower);
  }
  if (!query.empty() && selected == query)
    FlowReplace(m_ReplaceWith, false);
  m_ReplaceMessage = FlowFindFrom(m_FlowCursor ? std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret)
                                               : TextPosition{})
                         ? std::string()
                         : "No matches";
}

void DocumentView::FlowReplaceAll() {
  if (!IsWriting() || !m_Find.Query[0])
    return;
  uint32_t count = 0;
  const std::string find = m_Find.Query, with = m_ReplaceWith;
  const bool matchCase = m_Find.MatchCase;
  FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
    return flow.ReplaceAll(find, with, matchCase, count, error);
  });
  if (m_FlowCursor)
    m_FlowCursor = FlowCursor{m_FlowCursor->Caret, m_FlowCursor->Caret};
  FlowCaretChanged();
  m_ReplaceMessage = count == 0   ? "No matches"
                     : count == 1 ? "Replaced 1"
                                  : "Replaced " + std::to_string(count);
}

// ---------------------------------------------------------------------------
// Charts

void DocumentView::FlowSetChart(const DocumentCore::ChartData &data) {
  if (HasSlides()) {
    if (!m_ShapeChoice || m_ShapeChoice->Items.size() != 1)
      return;
    const ShapeChoice choice = *m_ShapeChoice;
    EditShapes(choice.Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
      return slides.SetChart(choice.Page, choice.Items[0], data, error);
    });
    return;
  }
  if (!m_FlowCursor)
    return;
  const TextPosition at = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
    return flow.SetChartData(at, data, error);
  });
  FlowCaretChanged();
}

void DocumentView::DrawChartTools(DocumentCore::ChartData chart, const std::function<void(const DocumentCore::ChartData &)> &set,
                                  const std::function<void()> &edit) {
  using DocumentCore::ChartType;
  const char *names[] = {"Column", "Bar", "Line", "Pie", "Area", "Scatter", "Doughnut", "Other"};
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Type");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
  if (ImGui::BeginCombo("##chart-type", names[static_cast<int>(chart.Type)])) {
    for (int i = 0; i < 7; ++i)
      if (ImGui::Selectable(names[i], static_cast<int>(chart.Type) == i) &&
          static_cast<int>(chart.Type) != i) {
        chart.Type = static_cast<ChartType>(i);
        set(chart);
        ImGui::EndCombo();
        return;
      }
    ImGui::EndCombo();
  }
  ImGui::SetItemTooltip(m_Grid ? "Another kind of chart" : "Another kind of chart (in the default look)");
  if (chart.Type == ChartType::Column || chart.Type == ChartType::Bar ||
      chart.Type == ChartType::Area) {
    ImGui::SameLine();
    bool stacked = chart.Stacked;
    if (ImGui::Checkbox("Stacked", &stacked)) {
      chart.Stacked = stacked;
      set(chart);
      return;
    }
  }
  ImGui::SameLine(0.0f, 10.0f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Title");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
  ImGui::InputTextWithHint("##chart-title", "None", m_ChartTitle, sizeof m_ChartTitle);
  if (ImGui::IsItemDeactivatedAfterEdit() && chart.Title != m_ChartTitle) {
    chart.Title = m_ChartTitle;
    set(chart);
    return;
  }
  ImGui::SameLine();
  bool legend = chart.Legend;
  if (ImGui::Checkbox("Legend", &legend)) {
    chart.Legend = legend;
    set(chart);
    return;
  }
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Table, "Edit Data", m_Grid ? "The cells it's of, its series and its axes" : "The chart's numbers, in a table"))
    edit();
}

// The chart chosen in a text, or on a slide.
void DocumentView::DrawFlowChartTools() {
  DrawChartTools(*m_FlowChart, [this](const DocumentCore::ChartData &to) { FlowSetChart(to); }, [this] { OpenChartEditor(); });
}

// The one chosen over a sheet's cells.
void DocumentView::DrawGridChartSection() {
  const DocumentCore::GridChart *chart = m_Grid->GetChart();
  if (!chart)
    return;
  if (m_GridChartShown != m_ContentVersion || !ImGui::IsAnyItemActive()) {
    std::snprintf(m_ChartTitle, sizeof m_ChartTitle, "%s", chart->Title.c_str());
    m_GridChartShown = m_ContentVersion;
  }
  DocumentCore::ChartData shown;
  shown.Type = chart->Type, shown.Stacked = chart->Stacked, shown.Title = chart->Title, shown.Legend = chart->Legend;
  DrawChartTools(shown, [&](const DocumentCore::ChartData &to) {
    DocumentCore::GridChart changed = *chart;
    changed.Type = to.Type, changed.Stacked = to.Stacked, changed.Title = to.Title, changed.Legend = to.Legend;
    m_Grid->SetChart(changed);
  }, [this] { m_Grid->OpenChartData(); });
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::Trash2, "Delete", "Delete the chart (Delete)"))
    m_Grid->RemoveObjects();
}

void DocumentView::OpenChartEditor() {
  if (m_FlowChart) {
    const DocumentCore::ChartData &chart = *m_FlowChart;
    ChartEditor &e = m_ChartEditor;
    e = ChartEditor();
    e.Requested = true;
    for (const std::string &s : chart.Series) {
      e.Series.emplace_back();
      std::snprintf(e.Series.back().data(), e.Series.back().size(), "%s", s.c_str());
    }
    for (size_t k = 0; k < chart.Categories.size(); ++k) {
      e.Categories.emplace_back();
      std::snprintf(e.Categories.back().data(), e.Categories.back().size(), "%s",
                    chart.Categories[k].c_str());
      e.Values.emplace_back(chart.Series.size());
      for (size_t i = 0; i < chart.Series.size(); ++i) {
        const double v = i < chart.Values.size() && k < chart.Values[i].size() ? chart.Values[i][k]
                                                                               : std::nan("");
        if (!std::isnan(v))
          std::snprintf(e.Values.back()[i].data(), e.Values.back()[i].size(), "%.15g", v);
      }
    }
  }
}

void DocumentView::DrawChartEditor() {
  ChartEditor &e = m_ChartEditor;
  if (e.Requested) {
    e.Requested = false;
    ImGui::OpenPopup("Chart Data##editor");
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                          ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal("Chart Data##editor", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  if (!m_FlowChart || !IsWriting()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  const float font = ImGui::GetFontSize();
  const int columns = static_cast<int>(e.Series.size()) + 1;
  ImGui::TextDisabled("Categories down the side, a series in each column.");
  const float height = std::min(font * 1.9f * (e.Categories.size() + 2), font * 24.0f);
  if (ImGui::BeginTable("##chart-data", columns,
                        ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                            ImGuiTableFlags_SizingFixedFit,
                        ImVec2(std::min(font * (10.0f + 7.6f * e.Series.size()), font * 50.0f), height))) {
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled(" ");
    for (size_t i = 0; i < e.Series.size(); ++i) {
      ImGui::TableNextColumn();
      ImGui::PushID(static_cast<int>(i));
      ImGui::SetNextItemWidth(font * 6.5f);
      ImGui::InputText("##series", e.Series[i].data(), e.Series[i].size());
      ImGui::PopID();
    }
    for (size_t k = 0; k < e.Categories.size(); ++k) {
      ImGui::TableNextRow();
      ImGui::PushID(static_cast<int>(1000 + k));
      ImGui::TableNextColumn();
      ImGui::SetNextItemWidth(font * 7.5f);
      ImGui::InputText("##category", e.Categories[k].data(), e.Categories[k].size());
      for (size_t i = 0; i < e.Series.size(); ++i) {
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(font * 6.5f);
        ImGui::InputText("##value", e.Values[k][i].data(), e.Values[k][i].size(),
                         ImGuiInputTextFlags_CharsScientific);
        ImGui::PopID();
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  if (ImGui::Button("Add Category")) {
    e.Categories.emplace_back();
    std::snprintf(e.Categories.back().data(), e.Categories.back().size(), "Category %zu",
                  e.Categories.size());
    e.Values.emplace_back(e.Series.size());
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(e.Categories.size() <= 1);
  if (ImGui::Button("Remove Category")) {
    e.Categories.pop_back();
    e.Values.pop_back();
  }
  ImGui::EndDisabled();
  ImGui::SameLine(0.0f, font);
  if (ImGui::Button("Add Series")) {
    e.Series.emplace_back();
    std::snprintf(e.Series.back().data(), e.Series.back().size(), "Series %zu", e.Series.size());
    for (auto &row : e.Values)
      row.emplace_back();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(e.Series.size() <= 1);
  if (ImGui::Button("Remove Series")) {
    e.Series.pop_back();
    for (auto &row : e.Values)
      row.pop_back();
  }
  ImGui::EndDisabled();
  ImGui::Separator();
  if (ImGui::Button("Apply")) {
    DocumentCore::ChartData data = *m_FlowChart;
    data.Series.clear();
    data.Categories.clear();
    data.Values.assign(e.Series.size(), {});
    for (const auto &s : e.Series)
      data.Series.push_back(s.data());
    for (size_t k = 0; k < e.Categories.size(); ++k) {
      data.Categories.push_back(e.Categories[k].data());
      for (size_t i = 0; i < e.Series.size(); ++i) {
        const char *text = e.Values[k][i].data();
        char *end = nullptr;
        const double v = std::strtod(text, &end);
        data.Values[i].push_back(end != text ? v : std::nan(""));
      }
    }
    FlowSetChart(data);
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// Comments and tracked changes

bool DocumentView::HasReview() const {
  return (m_EditFeatures & DocumentCore::EditFeature_Review) != 0;
}

std::string DocumentView::UserName() {
  // The account's full name, as the system has it; else its login.
  if (const passwd *pw = getpwuid(getuid())) {
    std::string gecos = pw->pw_gecos ? pw->pw_gecos : "";
    gecos = gecos.substr(0, gecos.find(','));
    if (!gecos.empty())
      return gecos;
    if (pw->pw_name && *pw->pw_name)
      return pw->pw_name;
  }
  if (const char *user = std::getenv("USER"); user && *user)
    return user;
  return "Sepia";
}

void DocumentView::FlowGoToChange(bool next) {
  if (!m_FlowCursor || !m_Flow || !m_Worker)
    return;
  std::vector<DocumentCore::FlowChange> changes;
  {
    std::unique_lock pause = m_Worker->Pause();
    m_Flow->GetChanges(changes);
  }
  if (changes.empty()) {
    m_ReviewMessage = "No tracked changes";
    return;
  }
  const TextPosition lo = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  const TextPosition hi = std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret);
  const DocumentCore::FlowChange *found = nullptr;
  if (next) {
    // After what's selected; at the caret, one starting there too.
    for (const auto &c : changes)
      if (lo < c.From || (lo == hi && c.From == lo)) {
        found = &c;
        break;
      }
    if (!found)
      found = &changes.front(); // Round to the first
  } else {
    for (auto it = changes.rbegin(); it != changes.rend(); ++it)
      if (it->From < lo) {
        found = &*it;
        break;
      }
    if (!found)
      found = &changes.back();
  }
  m_ReviewMessage.clear();
  m_FlowCursor = FlowCursor{found->From, found->To};
  FlowCaretChanged();
}

void DocumentView::FlowResolve(bool accept, bool all) {
  if (!m_FlowCursor)
    return;
  const TextPosition from = m_FlowCursor->Anchor, to = m_FlowCursor->Caret;
  uint32_t count = 0;
  std::string message;
  const bool done = FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
    const bool ok = flow.ResolveChanges(from, to, accept, all, count, error);
    if (!ok)
      message = error;
    return ok;
  });
  if (done) {
    const TextPosition at = std::min(from, to);
    m_FlowCursor = FlowCursor{at, at};
    m_ReviewMessage.clear();
  } else {
    m_ReviewMessage = message;
  }
  FlowCaretChanged();
  // On to the next one, as Word does.
  if (done && !all && m_FlowChangeCount > 0)
    FlowGoToChange(true);
}

void DocumentView::DrawReviewSection() {
  if (Widgets::IconLabelButton(Icons::FileDiff, "Track Changes",
                               m_FlowTracking ? "Changes are tracked: click to stop"
                                              : "Track the changes made, to accept or reject later",
                               m_FlowTracking)) {
    const bool on = !m_FlowTracking;
    const std::string author = UserName();
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetTrackChanges(on, author, error);
    });
    FlowCaretChanged();
  }
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::MessageSquarePlus, "New Comment",
                               "A comment on the selection, or at the caret"))
    OpenFlowCommentEditor(-1);
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::ChevronUp, "Previous", "The tracked change before this",
                               false, m_FlowChangeCount > 0))
    FlowGoToChange(false);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::ChevronDown, "Next", "The next tracked change", false,
                               m_FlowChangeCount > 0))
    FlowGoToChange(true);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Check, "Accept", "Keep the change here (or those selected)",
                               false, m_FlowChangeCount > 0))
    FlowResolve(true, false);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::X, "Reject", "Undo the change here (or those selected)",
                               false, m_FlowChangeCount > 0))
    FlowResolve(false, false);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::CheckCheck, "Accept All", "Keep every tracked change",
                               false, m_FlowChangeCount > 0))
    FlowResolve(true, true);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Trash2, "Reject All", "Undo every tracked change", false,
                               m_FlowChangeCount > 0))
    FlowResolve(false, true);
  Widgets::Separator();
  ImGui::AlignTextToFramePadding();
  if (!m_ReviewMessage.empty())
    ImGui::TextDisabled("%s", m_ReviewMessage.c_str());
  else if (m_FlowChangeCount > 0)
    ImGui::TextDisabled("%zu change%s", m_FlowChangeCount, m_FlowChangeCount == 1 ? "" : "s");
  else
    ImGui::TextDisabled("No changes");
}

void DocumentView::OpenFlowCommentEditor(int32_t index) {
  FlowCommentEditor &e = m_FlowCommentEditor;
  e.Requested = true;
  e.Index = index;
  e.Text[0] = '\0';
  for (const auto &c : m_FlowComments)
    if (static_cast<int32_t>(c.Index) == index)
      std::snprintf(e.Text, sizeof e.Text, "%s", c.Text.c_str());
}

void DocumentView::DrawFlowComments(float width) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(40, 40, 44, 255));
  ImGui::BeginChild("##sidebar", ImVec2(width, 0.0f), ImGuiChildFlags_ResizeX);
  ImGui::PopStyleColor();
  if (IsWriting()) {
    if (ImGui::Button("New Comment", ImVec2(-FLT_MIN, 0.0f)))
      OpenFlowCommentEditor(-1);
    ImGui::Spacing();
  }
  if (m_FlowComments.empty()) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("No comments. Select some text and choose New Comment to add one.");
    ImGui::PopTextWrapPos();
  }
  std::optional<uint32_t> remove;
  for (size_t i = 0; i < m_FlowComments.size(); ++i) {
    const DocumentCore::FlowComment &c = m_FlowComments[i];
    ImGui::PushID(static_cast<int>(c.Index));
    ImGui::Separator();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::BeginGroup();
    ImGui::TextUnformatted(c.Author.empty() ? "Unknown" : c.Author.c_str());
    if (c.Date.size() >= 10) {
      ImGui::SameLine();
      ImGui::TextDisabled("%s", c.Date.substr(0, 10).c_str());
    }
    std::string quote;
    if (m_Worker && c.From < c.To) {
      std::unique_lock pause = m_Worker->Pause();
      quote = m_Flow->GetText(c.From, c.To);
    }
    if (quote.size() > 80)
      quote = quote.substr(0, 77) + "...";
    for (char &ch : quote)
      if (ch == '\n' || ch == '\t')
        ch = ' ';
    ImGui::PushTextWrapPos(0.0f);
    if (!quote.empty())
      ImGui::TextDisabled("\"%s\"", quote.c_str());
    ImGui::TextUnformatted(c.Text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    // The whole entry goes to the comment's text.
    const ImVec2 end = ImGui::GetItemRectMax();
    ImGui::SetCursorScreenPos(start);
    if (ImGui::InvisibleButton("##go", ImVec2(std::max(1.0f, end.x - start.x), std::max(1.0f, end.y - start.y)))) {
      m_FlowCursor = FlowCursor{c.From, c.To};
      FlowCaretChanged();
    }
    if (IsWriting()) {
      if (ImGui::SmallButton("Edit"))
        OpenFlowCommentEditor(static_cast<int32_t>(c.Index));
      ImGui::SameLine();
      if (ImGui::SmallButton("Delete"))
        remove = c.Index;
    }
    ImGui::PopID();
  }
  ImGui::EndChild();
  if (remove) {
    const uint32_t index = *remove;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.DeleteComment(index, error);
    });
    FlowCaretChanged();
  }
}

void DocumentView::DrawFlowCommentEditor() {
  FlowCommentEditor &e = m_FlowCommentEditor;
  if (e.Requested) {
    e.Requested = false;
    ImGui::OpenPopup("Comment##flow");
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                          ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal("Comment##flow", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  if (!m_FlowCursor || !IsWriting()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  const float font = ImGui::GetFontSize();
  ImGui::TextDisabled(e.Index < 0 ? "A comment by %s" : "Changing a comment", UserName().c_str());
  if (ImGui::IsWindowAppearing())
    ImGui::SetKeyboardFocusHere();
  ImGui::InputTextMultiline("##comment-text", e.Text, sizeof e.Text, ImVec2(font * 24.0f, font * 7.0f));
  const bool empty = e.Text[0] == '\0';
  ImGui::BeginDisabled(empty);
  const bool ok = ImGui::Button(e.Index < 0 ? "Add Comment" : "Change");
  ImGui::EndDisabled();
  if (ok) {
    const std::string text = e.Text, author = UserName();
    const TextPosition from = m_FlowCursor->Anchor, to = m_FlowCursor->Caret;
    const int32_t index = e.Index;
    FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return index < 0 ? flow.AddComment(from, to, text, author, error)
                       : flow.SetCommentText(static_cast<uint32_t>(index), text, error);
    });
    FlowCaretChanged();
    if (index < 0)
      m_SidebarTab = SidebarTab::Comments;
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// Page style: LibreOffice's dialog, for the caret's section (or all).

// Breaks shown (or not): the pages drawn again.
void DocumentView::ApplyShowBreaks() {
  if (!m_Flow || !m_Worker)
    return;
  {
    std::unique_lock pause = m_Worker->Pause();
    m_Flow->SetShowBreaks(m_ShowBreaks);
  }
  m_Cache->Invalidate();
  m_Sidebar.InvalidatePages();
}

// The dialog's settings, as the document has them now.
bool DocumentView::ReadPageStyle() {
  if (!m_Flow || !IsWriting())
    return false;
  if (!m_FlowCursor)
    m_FlowCursor = FlowCursor{};
  DocumentCore::PageSetup setup;
  {
    std::unique_lock pause = m_Worker->Pause();
    if (!m_Flow->GetPageSetup(m_FlowCursor->Caret, setup))
      return false;
  }
  m_PageStyle.Setup = m_PageStyle.Was = setup;
  m_PageStyle.Restart = setup.NumberStart > 0;
  m_PageStyle.Start = std::max(setup.NumberStart, 1);
  m_PageStyle.Version = GetChangeVersion();
  return true;
}

void DocumentView::OpenPageStyle() {
  if (ReadPageStyle())
    m_PageStyle.Requested = true;
}

void DocumentView::DrawPageStyleDialog() {
  using DocumentCore::PageNumberFormat;
  using DocumentCore::PageNumberPlace;
  using DocumentCore::PageNumberText;
  using DocumentCore::TextAlign;
  PageStyleDialog &d = m_PageStyle;
  if (d.Requested) {
    d.Requested = false;
    ImGui::OpenPopup("Page Style##flow");
  }
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                          ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal("Page Style##flow", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  if (!m_FlowCursor || !IsWriting()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  // The document changed under it (undone, say): what it shows is read again.
  if (d.Version != GetChangeVersion())
    ReadPageStyle();
  DocumentCore::PageSetup &s = d.Setup;
  const float font = ImGui::GetFontSize();
  const float field = font * 9.0f;
  // Inches, shown; points, kept.
  auto inches = [&](const char *label, float &points, float most) {
    float value = points / 72.0f;
    ImGui::SetNextItemWidth(field);
    if (ImGui::InputFloat(label, &value, 0.1f, 0.5f, "%.2f in"))
      points = std::clamp(value, 0.0f, most) * 72.0f;
  };
  ImGui::BeginChild("##page-style-tabs", ImVec2(font * 36.0f, font * 21.0f));
  if (ImGui::BeginTabBar("##page-style")) {
    if (ImGui::BeginTabItem("Page")) {
      const bool landscape = s.Width > s.Height;
      const float shortSide = std::min(s.Width, s.Height), longSide = std::max(s.Width, s.Height);
      const char *current = "Custom";
      for (const PaperSize &size : PaperSizes)
        if (std::fabs(size.Width - shortSide) < 2 && std::fabs(size.Height - longSide) < 2)
          current = size.Name;
      ImGui::SeparatorText("Paper");
      ImGui::SetNextItemWidth(field);
      if (ImGui::BeginCombo("Format", current)) {
        for (const PaperSize &size : PaperSizes) {
          const std::string label = std::string(size.Name) + "  (" + size.Detail + ")";
          if (ImGui::Selectable(label.c_str(), !std::strcmp(current, size.Name))) {
            s.Width = landscape ? size.Height : size.Width;
            s.Height = landscape ? size.Width : size.Height;
          }
        }
        ImGui::EndCombo();
      }
      inches("Width", s.Width, 44.0f);
      inches("Height", s.Height, 44.0f);
      bool portrait = !landscape;
      if (ImGui::RadioButton("Portrait", portrait) && landscape)
        std::swap(s.Width, s.Height);
      ImGui::SameLine();
      if (ImGui::RadioButton("Landscape", !portrait) && !landscape)
        std::swap(s.Width, s.Height);
      ImGui::SeparatorText("Margins");
      const float column = ImGui::GetCursorPosX() + field + font * 6.0f;
      inches("Top", s.Top, 10.0f);
      ImGui::SameLine(column);
      inches("Bottom", s.Bottom, 10.0f);
      inches("Left", s.Left, 10.0f);
      ImGui::SameLine(column);
      inches("Right", s.Right, 10.0f);
      ImGui::SeparatorText("Breaks");
      if (ImGui::Checkbox("Show page and section breaks", &m_ShowBreaks))
        ApplyShowBreaks();
      ImGui::SetItemTooltip("A dashed line where each break is, on screen only (added from "
                            "Insert > Page Break or Section Break)");
      ImGui::EndTabItem();
    }
    // A header's and footer's tabs: the same, but for which.
    auto headerTab = [&](bool footer) {
      bool &on = footer ? s.Footer : s.Header;
      ImGui::Checkbox(footer ? "Footer on" : "Header on", &on);
      ImGui::SetItemTooltip(footer ? "Turning it off deletes every page's footer"
                                   : "Turning it off deletes every page's header");
      ImGui::BeginDisabled(!on);
      bool sameSides = !s.EvenOddDifferent;
      if (ImGui::Checkbox("Same content on left and right pages", &sameSides))
        s.EvenOddDifferent = !sameSides;
      ImGui::SetItemTooltip("Off: even pages have a header and footer of their own");
      bool sameFirst = !s.FirstPageDifferent;
      if (ImGui::Checkbox("Same content on first page", &sameFirst))
        s.FirstPageDifferent = !sameFirst;
      ImGui::SetItemTooltip("Off: the first page has a header and footer of its own");
      inches(footer ? "From the bottom edge" : "From the top edge",
             footer ? s.FooterDistance : s.HeaderDistance, 10.0f);
      ImGui::EndDisabled();
      ImGui::Spacing();
      ImGui::TextDisabled("Pages on both sides, and the first page,\nare set for headers and footers together.");
      ImGui::TextDisabled("Double click a page's top or bottom margin\nto type in its header or footer.");
    };
    if (ImGui::BeginTabItem("Header")) {
      headerTab(false);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Footer")) {
      headerTab(true);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Page Numbers")) {
      ImGui::SeparatorText("Position");
      int place = static_cast<int>(s.Numbers);
      ImGui::RadioButton("None", &place, 0);
      ImGui::SameLine();
      ImGui::RadioButton("In the header", &place, 1);
      ImGui::SameLine();
      ImGui::RadioButton("In the footer", &place, 2);
      s.Numbers = static_cast<PageNumberPlace>(place);
      ImGui::BeginDisabled(s.Numbers == PageNumberPlace::None);
      int align = s.NumbersAlign == TextAlign::Left ? 0 : s.NumbersAlign == TextAlign::Right ? 2 : 1;
      ImGui::RadioButton("Left", &align, 0);
      ImGui::SameLine();
      ImGui::RadioButton("Centre", &align, 1);
      ImGui::SameLine();
      ImGui::RadioButton("Right", &align, 2);
      s.NumbersAlign = align == 0 ? TextAlign::Left : align == 2 ? TextAlign::Right : TextAlign::Center;
      const char *texts[] = {"1", "Page 1", "Page 1 of 9"};
      int text = static_cast<int>(s.NumbersText);
      ImGui::SetNextItemWidth(field);
      if (ImGui::Combo("Text", &text, texts, 3))
        s.NumbersText = static_cast<PageNumberText>(text);
      ImGui::Checkbox("Show on first page", &s.NumbersOnFirstPage);
      ImGui::EndDisabled();
      ImGui::SeparatorText("Numbering");
      const char *formats[] = {"1, 2, 3", "i, ii, iii", "I, II, III", "a, b, c", "A, B, C"};
      int format = static_cast<int>(s.NumberFormat);
      ImGui::SetNextItemWidth(field);
      if (ImGui::Combo("Format", &format, formats, 5))
        s.NumberFormat = static_cast<PageNumberFormat>(format);
      ImGui::Checkbox("Start at", &d.Restart);
      ImGui::SameLine();
      ImGui::BeginDisabled(!d.Restart);
      ImGui::SetNextItemWidth(field);
      ImGui::InputInt("##start", &d.Start);
      d.Start = std::clamp(d.Start, 1, 100000);
      ImGui::EndDisabled();
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
  ImGui::Separator();
  ImGui::Checkbox("Whole document", &d.Everywhere);
  ImGui::SetItemTooltip("Off: only this section's page size, margins and numbering change "
                        "(headers, footers and page numbers are the whole document's)");
  auto apply = [&]() {
    DocumentCore::PageSetup setup = s;
    setup.NumberStart = d.Restart ? d.Start : 0;
    const TextPosition from = std::min(m_FlowCursor->Anchor, m_FlowCursor->Caret);
    const TextPosition to = std::max(m_FlowCursor->Anchor, m_FlowCursor->Caret);
    const bool everywhere = d.Everywhere;
    const bool ok = FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
      return flow.SetPageSetup(from, to, everywhere, setup, error);
    });
    FlowCaretChanged();
    // A header (or footer) turned on is empty: the caret goes in it, to
    // type there.
    if (ok && ((s.Header && !d.Was.Header) || (s.Footer && !d.Was.Footer))) {
      const bool footer = !(s.Header && !d.Was.Header);
      const TextPosition at = m_FlowCursor ? m_FlowCursor->Caret : TextPosition{};
      TextPosition caret = at;
      if (FlowEdit([&](DocumentCore::IFlowText &flow, bool &, std::string &error) {
            return flow.GoToHeader(at, footer, caret, error);
          }))
        m_FlowCursor = FlowCursor{caret, caret};
      FlowCaretChanged();
    }
    // What it is now (a header turned on for numbers, say).
    std::unique_lock pause = m_Worker->Pause();
    if (m_FlowCursor)
      m_Flow->GetPageSetup(m_FlowCursor->Caret, s);
    d.Was = s;
    d.Version = GetChangeVersion();
    return ok;
  };
  if (ImGui::Button("OK") && apply())
    ImGui::CloseCurrentPopup();
  ImGui::SameLine();
  if (ImGui::Button("Apply"))
    apply();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

} // namespace Sepia
