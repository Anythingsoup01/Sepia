#include "DocumentViewer/View/CombineDialog.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <system_error>
#include <utility>

namespace DocumentViewer {

static const char *Popup = "Combine Files";

void CombineDialog::Open(std::vector<std::filesystem::path> files) {
  m_Files = std::move(files);
  m_Selected = m_Files.empty() ? -1 : 0;
  if (!m_Files.empty())
    m_Folder = m_Files.front().parent_path();
  m_Requested = true;
}

std::optional<std::vector<std::filesystem::path>>
CombineDialog::Draw(const std::vector<FileDialog::Filter> &filters,
                    std::string &error) {
  if (std::exchange(m_Requested, false))
    ImGui::OpenPopup(Popup);
  const float font = ImGui::GetFontSize();
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(font * 36.0f, font * 26.0f),
                           ImGuiCond_Appearing);
  if (!ImGui::BeginPopupModal(Popup, nullptr, ImGuiWindowFlags_NoSavedSettings))
    return std::nullopt;

  ImGui::TextWrapped("The files are put together, in this order, into a new "
                     "document. Drag them to change the order. The files "
                     "themselves aren't changed.");
  ImGui::Spacing();

  // Add, move and remove, above the list.
  const int count = static_cast<int>(m_Files.size());
  const bool chosen = m_Selected >= 0 && m_Selected < count;
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  if (Widgets::IconLabelButton(Icons::FilePlus, "Add Files...",
                               "Add files to the end of the list")) {
    std::vector<std::filesystem::path> added =
        FileDialog::OpenMany(filters, m_Folder, error);
    if (!added.empty()) {
      m_Folder = added.front().parent_path();
      m_Files.insert(m_Files.end(), added.begin(), added.end());
      m_Selected = static_cast<int>(m_Files.size() - added.size());
    }
  }
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ChevronUp, "Move up", false,
                          chosen && m_Selected > 0)) {
    std::swap(m_Files[m_Selected], m_Files[m_Selected - 1]);
    --m_Selected;
  }
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::ChevronDown, "Move down", false,
                          chosen && m_Selected + 1 < count)) {
    std::swap(m_Files[m_Selected], m_Files[m_Selected + 1]);
    ++m_Selected;
  }
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::Trash2, "Remove from the list (the file "
                                         "stays where it is)",
                          false, chosen)) {
    m_Files.erase(m_Files.begin() + m_Selected);
    m_Selected = std::min(m_Selected, static_cast<int>(m_Files.size()) - 1);
  }
  ImGui::PopStyleVar();

  // The list, numbered, with each file's folder dimmed after its name.
  const float buttonsHeight = ImGui::GetFrameHeightWithSpacing() * 2.0f;
  ImGui::BeginChild("##files", ImVec2(0, -buttonsHeight),
                    ImGuiChildFlags_Borders);
  if (m_Files.empty())
    ImGui::TextDisabled("Add two or more files to combine them.");
  int moveFrom = -1, moveTo = -1;
  for (int i = 0; i < static_cast<int>(m_Files.size()); ++i) {
    const std::filesystem::path &file = m_Files[i];
    std::error_code ec;
    const bool missing = !std::filesystem::exists(file, ec);
    ImGui::PushID(i);
    std::string label = std::to_string(i + 1) + ".  " + file.filename().string();
    if (ImGui::Selectable(label.c_str(), i == m_Selected))
      m_Selected = i;
    // Dragging a row past its neighbour swaps them, as in ImGui's demo.
    if (ImGui::IsItemActive() && !ImGui::IsItemHovered()) {
      const float dy = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).y;
      const int next = i + (dy < 0.0f ? -1 : 1);
      if (next >= 0 && next < static_cast<int>(m_Files.size())) {
        moveFrom = i;
        moveTo = next;
        ImGui::ResetMouseDragDelta();
      }
    }
    ImGui::SetItemTooltip("%s", file.string().c_str());
    ImGui::SameLine();
    if (missing)
      ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "(no longer there)");
    else
      ImGui::TextDisabled("%s", file.parent_path().string().c_str());
    ImGui::PopID();
  }
  if (moveFrom >= 0) {
    std::swap(m_Files[moveFrom], m_Files[moveTo]);
    m_Selected = moveTo;
  }
  ImGui::EndChild();

  bool anyMissing = false;
  for (const std::filesystem::path &file : m_Files) {
    std::error_code ec;
    anyMissing = anyMissing || !std::filesystem::exists(file, ec);
  }
  if (anyMissing)
    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f},
                       "Remove the files that are no longer there first.");
  else
    ImGui::TextDisabled("%zu files", m_Files.size());

  std::optional<std::vector<std::filesystem::path>> result;
  ImGui::BeginDisabled(m_Files.size() < 2 || anyMissing);
  if (ImGui::Button("Combine")) {
    result = m_Files;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
  return result;
}

} // namespace DocumentViewer
