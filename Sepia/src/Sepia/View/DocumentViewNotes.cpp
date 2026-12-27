// A presentation's speaker notes: a box under the slides with the current
// slide's, typed in while editing. Each change is made in the document
// straight away, all from one visit to the box one undo step.
#include "Sepia/View/DocumentView.h"

#include <imgui.h>

#include <algorithm>
#include <utility>

namespace Sepia {

static constexpr float NotesGrip = 6.0f; // Dragged to make the box taller

// Lets ImGui make the string it's typing in longer.
static int Resized(ImGuiInputTextCallbackData *data) {
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    std::string &text = *static_cast<std::string *>(data->UserData);
    text.resize(static_cast<size_t>(data->BufTextLen));
    data->Buf = text.data();
  }
  return 0;
}

bool DocumentView::HasSpeakerNotes() const { return HasDocument() && m_Document->HasPageNotes(); }

float DocumentView::NotesHeight() const {
  if (!m_ShowNotes || !HasSpeakerNotes())
    return 0.0f;
  const float least = ImGui::GetFrameHeight() * 2.0f + NotesGrip;
  const float most = std::max(least, ImGui::GetContentRegionAvail().y * 0.6f);
  return std::clamp(m_NotesHeight > 0.0f ? m_NotesHeight : ImGui::GetTextLineHeight() * 6.0f, least, most);
}

void DocumentView::DrawNotes(float height) {
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
  ImGui::InvisibleButton("##notes-grip", ImVec2(std::max(1.0f, ImGui::GetContentRegionAvail().x), NotesGrip));
  if (ImGui::IsItemHovered() || ImGui::IsItemActive())
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  if (ImGui::IsItemActive())
    m_NotesHeight = std::max(1.0f, height - ImGui::GetIO().MouseDelta.y);
  ImGui::PopStyleVar();

  if (m_CurrentPage >= GetPageCount() || !m_Worker)
    return;
  if (m_NotesPage != m_CurrentPage || m_NotesVersion != m_ContentVersion) {
    std::unique_lock pause = m_Worker->Pause();
    m_NotesText = m_Document->GetPageNotes(m_CurrentPage);
    if (m_NotesPage != m_CurrentPage)
      m_NotesTyped = false;
    m_NotesPage = m_CurrentPage;
    m_NotesVersion = m_ContentVersion;
  }
  const bool writing = SlideShapes() != nullptr;
  ImGui::PushID(static_cast<int>(m_NotesPage)); // Each slide's its own box
  ImGui::PushID(m_NotesBox);
  const bool changed = ImGui::InputTextMultiline(
      "##notes", m_NotesText.data(), m_NotesText.capacity() + 1, ImVec2(-1.0f, -1.0f),
      ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CallbackResize | (writing ? 0 : ImGuiInputTextFlags_ReadOnly),
      Resized, &m_NotesText);
  if (ImGui::IsItemActivated()) {
    // Keys are the box's now, not the slide's.
    m_NotesTyped = false;
    m_ShapeChoice.reset();
    if (m_FlowCursor) {
      m_FlowCursor.reset();
      FlowCaretChanged();
    }
  }
  if (m_NotesText.empty() && !ImGui::IsItemActive()) {
    const ImVec2 at = ImGui::GetItemRectMin(), padding = ImGui::GetStyle().FramePadding;
    ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + padding.x, at.y + padding.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                        writing ? "Click to add speaker notes" : "This slide has no speaker notes");
  }
  ImGui::PopID();
  ImGui::PopID();
  if (changed && writing) {
    const uint32_t page = m_NotesPage;
    const std::string text = m_NotesText;
    const bool join = std::exchange(m_NotesTyped, true);
    if (FlowEdit([&](DocumentCore::IFlowText &, bool &, std::string &error) {
          return m_Editable->AsSlideShapes()->SetNotes(page, text, join, error);
        })) {
      m_NotesVersion = m_ContentVersion;
    } else {
      // Not taken: a new box, showing what the slide does have.
      m_NotesPage = ~0u;
      ++m_NotesBox;
    }
  }
}

} // namespace Sepia
