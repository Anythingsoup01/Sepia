#include "DocumentViewer/View/DocumentView.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>

namespace DocumentViewer {

using DocumentCore::AnnotationType;
using DocumentCore::Rect;

static bool Intersects(const Rect &a, const Rect &b) {
  return a.X0 < b.X1 && b.X0 < a.X1 && a.Y0 < b.Y1 && b.Y0 < a.Y1;
}

size_t DocumentView::GetRedactionCount() const {
  return std::count_if(
      m_Annotations.GetAll().begin(), m_Annotations.GetAll().end(),
      [](const Annotation &a) { return a.Type == AnnotationType::Redact; });
}

// Redact: marking what's to go, then applying the marks.
void DocumentView::DrawRedactSection() {
  if (Widgets::IconButton(Icons::MousePointer2,
                          "Select: click a mark to select it, Delete to "
                          "unmark it (V)",
                          m_Tool == EditTool::Select))
    SetTool(EditTool::Select);
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::Eraser, "Mark Text",
                               "Drag across words to mark them for redaction",
                               m_Tool == EditTool::RedactText,
                               HasTool(EditTool::RedactText)))
    SetTool(EditTool::RedactText);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::SquareDashed, "Mark Area",
                               "Drag out an area to mark for redaction: "
                               "everything in it goes, pictures included",
                               m_Tool == EditTool::RedactArea,
                               HasTool(EditTool::RedactArea)))
    SetTool(EditTool::RedactArea);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Search, "Find and Mark",
                               "Search for words, then mark every match "
                               "for redaction from the find bar (Ctrl+F)"))
    OpenFind();
  Widgets::Separator();
  const size_t count = GetRedactionCount();
  std::string label = count > 0 ? "Apply " + std::to_string(count) +
                                      (count == 1 ? " Redaction" : " Redactions")
                                : std::string("Apply Redactions");
  if (Widgets::IconLabelButton(Icons::ShieldCheck, label.c_str(),
                               count > 0
                                   ? "Remove what's under every mark from "
                                     "the pages, for good once saved"
                                   : "Mark text or areas first",
                               false, count > 0))
    OpenApplyRedactions();
}

void DocumentView::MarkMatchesForRedaction() {
  if (!HasTool(EditTool::RedactText) || m_Find.Matches.empty())
    return;
  // Matches already marked (exactly) aren't marked again.
  std::set<std::pair<uint32_t, std::vector<float>>> marked;
  auto key = [](uint32_t page, const std::vector<Rect> &rects) {
    std::vector<float> v;
    for (const Rect &r : rects)
      v.insert(v.end(), {r.X0, r.Y0, r.X1, r.Y1});
    return std::pair{page, v};
  };
  for (const Annotation &a : m_Annotations.GetAll())
    if (a.Type == AnnotationType::Redact)
      marked.insert(key(a.Page, a.Rects));
  std::vector<Annotation> added;
  for (const FindMatch &match : m_Find.Matches) {
    if (match.Rects.empty() || !marked.insert(key(match.Page, match.Rects)).second)
      continue;
    Annotation a;
    a.Type = AnnotationType::Redact;
    a.Page = match.Page;
    a.Color = RedactColor;
    a.Rects = match.Rects;
    a.Quote = m_Find.Searched;
    added.push_back(std::move(a));
  }
  const size_t n = added.size();
  m_Annotations.AddAll(std::move(added));
  m_Section = ToolbarSection::Redact;
  m_Status = n == 0 ? std::string("Every match was already marked")
                    : "Marked " + std::to_string(n) +
                          (n == 1 ? " match" : " matches") + " for redaction";
}

void DocumentView::OpenApplyRedactions() {
  if (GetRedactionCount() > 0)
    m_RedactRequested = true;
}

void DocumentView::DrawRedactDialog() {
  static const char *popup = "Apply Redactions";
  if (std::exchange(m_RedactRequested, false))
    ImGui::OpenPopup(popup);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return;
  const float font = ImGui::GetFontSize();
  std::set<uint32_t> pages;
  size_t count = 0;
  for (const Annotation &a : m_Annotations.GetAll())
    if (a.Type == AnnotationType::Redact) {
      pages.insert(a.Page);
      ++count;
    }
  ImGui::PushTextWrapPos(font * 26.0f);
  ImGui::Text("Apply %zu %s on %zu %s?", count,
              count == 1 ? "redaction" : "redactions", pages.size(),
              pages.size() == 1 ? "page" : "pages");
  ImGui::Spacing();
  ImGui::TextUnformatted(
      "Everything under the marks is taken out of the pages, not just "
      "covered: text, the parts of pictures there, and comments, links and "
      "form fields over them. Each area is filled in black.");
  ImGui::Spacing();
  ImGui::TextDisabled("You can undo this until the document is closed; once "
                      "it's saved, the file no longer has what was "
                      "removed.");
  ImGui::PopTextWrapPos();
  ImGui::Spacing();
  const float button = font * 6.0f;
  ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - button * 2.0f -
                       ImGui::GetStyle().ItemSpacing.x);
  if (ImGui::Button("Apply", ImVec2(button, 0.0f)) || count == 0) {
    if (count > 0)
      ApplyRedactions();
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel", ImVec2(button, 0.0f)) ||
      ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}

void DocumentView::ApplyRedactions() {
  // The marks, page by page; and every annotation in their areas, which
  // goes with what's under it.
  std::map<uint32_t, std::vector<Rect>> areas;
  std::vector<uint64_t> removed;
  for (const Annotation &a : m_Annotations.GetAll())
    if (a.Type == AnnotationType::Redact) {
      auto &page = areas[a.Page];
      page.insert(page.end(), a.Rects.begin(), a.Rects.end());
      removed.push_back(a.Id);
    }
  if (areas.empty())
    return;
  const float scale = GetScale();
  for (const Annotation &a : m_Annotations.GetAll()) {
    auto page = areas.find(a.Page);
    if (a.Type == AnnotationType::Redact || page == areas.end())
      continue;
    const Rect bounds = AnnotationBounds(a, scale);
    if (std::any_of(page->second.begin(), page->second.end(),
                    [&](const Rect &r) { return Intersects(r, bounds); }))
      removed.push_back(a.Id);
  }
  std::vector<DocumentCore::Redaction> redactions;
  for (auto &[page, rects] : areas)
    redactions.push_back({page, std::move(rects)});

  CommitField();
  CommitText();
  m_Selected = 0;
  m_SelectedItem = -1;
  const bool ok = EditDocument(
      [&](DocumentCore::IEditableDocument &document, std::string &error) {
        return document.ApplyRedactions(redactions, 0x000000, error);
      },
      true);
  if (!ok)
    return;
  m_Annotations.ContentEdited(removed);
  const size_t n = redactions.size();
  m_Status = "Redacted " + std::to_string(n) + (n == 1 ? " page" : " pages");
}

} // namespace DocumentViewer
