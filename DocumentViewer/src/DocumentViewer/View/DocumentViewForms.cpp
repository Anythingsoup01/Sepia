// Filling in forms in edit mode: the document's fields are drawn by its
// module (Poppler draws their appearance on the page), and the view adds a
// tint to show where they are, and the controls to change them. Each value
// set is one edit of the document and one undo step.
#include "DocumentViewer/View/DocumentView.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>

namespace DocumentViewer {

using DocumentCore::FormField;
using DocumentCore::FormFieldType;
using DocumentCore::FormWidget;

static const char *ChoicePopup = "##form-choice";
// Room for what's typed in a text field, in bytes.
static constexpr size_t FieldBufferSize = 64 * 1024;

bool DocumentView::CanFillForms() const {
  return m_Editable &&
         (m_EditFeatures & DocumentCore::EditFeature_Forms) != 0;
}

int DocumentView::FormWidgetAt(const PagePoint &at) const {
  // The last one drawn is on top.
  for (size_t i = m_FormWidgets.size(); i-- > 0;) {
    const FormWidget &widget = m_FormWidgets[i];
    if (widget.Page == at.Page && !m_FormFields[widget.Field].ReadOnly &&
        widget.Box.Contains(at.Point.x, at.Point.y))
      return static_cast<int>(i);
  }
  return -1;
}

void DocumentView::ClickFormWidget(uint32_t index, ImVec2 screenPos) {
  if (m_Field && m_Field->Widget == index)
    return; // Already typing in it
  // What was typed elsewhere goes in first. Indices stay the same: setting
  // a value never adds or removes a field.
  CommitField();
  if (index >= m_FormWidgets.size())
    return;
  const FormWidget widget = m_FormWidgets[index];
  const FormField &field = m_FormFields[widget.Field];
  if (field.ReadOnly)
    return;

  switch (field.Type) {
  case FormFieldType::Text: {
    FieldEdit edit;
    edit.Widget = index;
    edit.Buffer.assign(std::max(FieldBufferSize, field.Value.size() + 1), '\0');
    std::copy(field.Value.begin(), field.Value.end(), edit.Buffer.begin());
    m_Field = std::move(edit);
    break;
  }
  case FormFieldType::CheckBox:
    SetFieldValue(widget.Field, widget.Checked ? "Off" : widget.OnValue);
    break;
  case FormFieldType::Radio:
    if (!widget.Checked)
      SetFieldValue(widget.Field, widget.OnValue);
    break;
  case FormFieldType::ComboBox:
  case FormFieldType::ListBox:
    // The list opens under the field.
    m_ChoiceField = widget.Field;
    m_ChoicePos = screenPos;
    if (const VisiblePage *page = FindVisible(widget.Page)) {
      float scale = GetScale();
      m_ChoicePos = ImVec2(page->Min.x + widget.Box.X0 * scale,
                           page->Min.y + widget.Box.Y1 * scale);
    }
    m_ChoiceRequested = true;
    break;
  }
}

void DocumentView::SetFieldValue(uint32_t field, const std::string &value) {
  bool ok = EditDocument(
      [&](DocumentCore::IEditableDocument &document, std::string &error) {
        return document.SetFieldValue(field, value, error);
      },
      true);
  if (ok)
    m_Annotations.ContentEdited();
}

void DocumentView::CommitField() {
  if (!m_Field)
    return;
  const FormWidget &widget = m_FormWidgets[m_Field->Widget];
  uint32_t field = widget.Field;
  std::string value(m_Field->Buffer.data());
  m_Field.reset();
  if (value != m_FormFields[field].Value)
    SetFieldValue(field, value);
}

void DocumentView::CloseField() { m_Field.reset(); }

void DocumentView::DrawForm(ImDrawList *drawList, float scale) {
  // Fields are shown, and can be clicked, with the Select tool.
  if (!CanFillForms() || m_Tool != EditTool::Select)
    return;
  for (size_t i = 0; i < m_FormWidgets.size(); ++i) {
    const FormWidget &widget = m_FormWidgets[i];
    if (m_FormFields[widget.Field].ReadOnly)
      continue;
    const VisiblePage *page = FindVisible(widget.Page);
    if (!page)
      continue;
    ImVec2 min(page->Min.x + widget.Box.X0 * scale,
               page->Min.y + widget.Box.Y0 * scale);
    ImVec2 max(page->Min.x + widget.Box.X1 * scale,
               page->Min.y + widget.Box.Y1 * scale);
    bool hovered = static_cast<int>(i) == m_HoveredWidget;
    drawList->AddRectFilled(min, max,
                            hovered ? IM_COL32(80, 140, 255, 60)
                                    : IM_COL32(80, 140, 255, 28));
    if (hovered)
      drawList->AddRect(min, max, IM_COL32(80, 140, 255, 200));
  }
}

// Keeps a text field to its maximum length, in characters.
static int LimitLength(ImGuiInputTextCallbackData *data) {
  uint32_t max = *static_cast<const uint32_t *>(data->UserData);
  uint32_t count = 0;
  for (int i = 0; i < data->BufTextLen; ++i)
    if ((static_cast<unsigned char>(data->Buf[i]) & 0xC0) != 0x80 &&
        ++count > max) {
      data->DeleteChars(i, data->BufTextLen - i);
      break;
    }
  return 0;
}

void DocumentView::DrawFieldEditor(float scale) {
  // A text box over the field being typed in, at the field's size.
  if (m_Field) {
    const FormWidget &widget = m_FormWidgets[m_Field->Widget];
    const FormField &field = m_FormFields[widget.Field];
    const VisiblePage *page = FindVisible(widget.Page);
    if (!page) {
      CommitField(); // Scrolled away
    } else {
      ImVec2 min(page->Min.x + widget.Box.X0 * scale,
                 page->Min.y + widget.Box.Y0 * scale);
      ImVec2 size((widget.Box.X1 - widget.Box.X0) * scale,
                  (widget.Box.Y1 - widget.Box.Y0) * scale);
      float padY = std::max(0.0f, (size.y - ImGui::GetFontSize()) * 0.5f);
      ImGui::SetCursorScreenPos(min);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                          ImVec2(4.0f, field.Multiline ? 4.0f : padY));
      ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
      ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 255, 255, 255));
      ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 255));
      ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(80, 140, 255, 255));
      ImGui::PushID(static_cast<int>(m_Field->Widget));
      if (m_Field->Focus) {
        ImGui::SetKeyboardFocusHere();
        m_Field->Focus = false;
      }

      ImGuiInputTextFlags flags = 0;
      if (field.Password)
        flags |= ImGuiInputTextFlags_Password;
      uint32_t maxLength = field.MaxLength;
      if (maxLength > 0)
        flags |= ImGuiInputTextFlags_CallbackEdit;
      bool enter = false;
      if (field.Multiline) {
        ImGui::InputTextMultiline("##field", m_Field->Buffer.data(),
                                  m_Field->Buffer.size(), size, flags,
                                  maxLength ? LimitLength : nullptr,
                                  &maxLength);
      } else {
        ImGui::SetNextItemWidth(size.x);
        enter = ImGui::InputText(
            "##field", m_Field->Buffer.data(), m_Field->Buffer.size(),
            flags | ImGuiInputTextFlags_EnterReturnsTrue,
            maxLength ? LimitLength : nullptr, &maxLength);
      }
      bool done = ImGui::IsItemDeactivated();
      ImGui::SetItemTooltip("%s", field.Multiline
                                      ? "Click outside to finish, Escape to "
                                        "cancel"
                                      : "Enter to finish, Escape to cancel");
      ImGui::PopID();
      ImGui::PopStyleColor(3);
      ImGui::PopStyleVar(3);

      // Enter or a click elsewhere keeps the text; Escape drops it.
      if (enter)
        CommitField();
      else if (done) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
          CloseField();
        else
          CommitField();
      }
    }
  }

  // The list of a choice field.
  if (m_ChoiceRequested) {
    m_ChoiceRequested = false;
    ImGui::OpenPopup(ChoicePopup);
    ImGui::SetNextWindowPos(m_ChoicePos);
  }
  if (!ImGui::BeginPopup(ChoicePopup)) {
    m_ChoiceField.reset();
    return;
  }
  if (m_ChoiceField && *m_ChoiceField < m_FormFields.size()) {
    const FormField &field = m_FormFields[*m_ChoiceField];
    std::optional<std::string> chosen;
    if (field.Options.empty())
      ImGui::TextDisabled("No choices");
    for (size_t i = 0; i < field.Options.size(); ++i) {
      bool selected = field.OptionValues[i] == field.Value;
      const std::string &label = field.Options[i];
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(label.empty() ? "(empty)" : label.c_str(),
                            selected))
        chosen = field.OptionValues[i];
      ImGui::PopID();
    }
    if (chosen) {
      // Setting it reads the form again, so field isn't used after this.
      uint32_t index = *m_ChoiceField;
      ImGui::CloseCurrentPopup();
      m_ChoiceField.reset();
      if (*chosen != m_FormFields[index].Value)
        SetFieldValue(index, *chosen);
    }
  } else {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

} // namespace DocumentViewer
