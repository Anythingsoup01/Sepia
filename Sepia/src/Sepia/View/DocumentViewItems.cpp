// Text boxes and pictures on pages, in edit mode. The document draws them
// (they're part of what renders), so the view only shows where they are,
// and moves, resizes, edits and removes them, each as one edit of the
// document and one undo step. Text already on a page becomes a text box to
// be edited, a line at a time: a click on it with the Text tool, or a
// double click.
#include "Sepia/View/DocumentView.h"
#include "Sepia/UI/FileDialog.h"
#include "Sepia/UI/TextFonts.h"

#include "DocumentCore/Fonts.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Sepia {

using DocumentCore::PageItem;
using DocumentCore::PageItemType;

static const char *ItemMenu = "##item-menu";
static const ImU32 ItemOutline = IM_COL32(40, 120, 255, 255);
static constexpr float HandleSize = 7.0f;    // Screen pixels
static constexpr float MinItemSize = 8.0f;   // Points
static constexpr float NewTextWidth = 200.0f; // Points, for a click
static constexpr size_t TextBufferSize = 64 * 1024;

static ImU32 ToImColor(uint32_t rgb) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255);
}

bool DocumentView::CanAddItems() const {
  return m_Editable &&
         (m_EditFeatures & DocumentCore::EditFeature_PageItems) != 0;
}

bool DocumentView::CanConvertText() const {
  return CanAddItems() &&
         (m_EditFeatures & DocumentCore::EditFeature_PageText) != 0;
}

bool DocumentView::ParagraphAt(const PagePoint &at,
                               TextSelection::Paragraph &out) const {
  if (!CanConvertText() || at.Page >= m_Text.size() || !m_Text[at.Page].Ready)
    return false;
  // A line at a time: paragraphs are often guessed wrong, and a line keeps
  // the rest of the page's layout as it was.
  return TextSelection::FindParagraph(m_Text[at.Page].Words, at.Point.x,
                                      at.Point.y, out, false);
}

void DocumentView::ConvertParagraph(uint32_t page,
                                    const TextSelection::Paragraph &paragraph) {
  if (page >= m_Text.size())
    return;
  const std::vector<DocumentCore::TextWord> &words = m_Text[page].Words;
  std::vector<DocumentCore::Rect> boxes;
  for (int i = paragraph.First; i <= paragraph.Last && i < (int)words.size(); ++i)
    boxes.push_back(words[i].Box);
  uint32_t index = 0;
  m_SelectedItem = -1;
  m_HoverParagraph.reset();
  bool ok = EditItems([&](DocumentCore::IEditableDocument &document,
                          std::string &error) {
    return document.ConvertPageText(page, boxes, paragraph.Text,
                                    paragraph.Align, index, error);
  });
  // Straight into typing.
  if (ok && index < m_PageItems.size()) {
    m_SelectedItem = static_cast<int>(index);
    OpenTextEdit(m_SelectedItem, m_PageItems[index]);
  }
}

const PageItem *DocumentView::SelectedItem() const {
  return m_SelectedItem >= 0 &&
                 static_cast<size_t>(m_SelectedItem) < m_PageItems.size()
             ? &m_PageItems[m_SelectedItem]
             : nullptr;
}

int DocumentView::ItemAt(const PagePoint &at) const {
  for (size_t i = m_PageItems.size(); i-- > 0;) // The last is on top
    if (m_PageItems[i].Page == at.Page &&
        m_PageItems[i].Box.Contains(at.Point.x, at.Point.y))
      return static_cast<int>(i);
  return -1;
}

// The selected item's corner under the mouse: 0 top left, then clockwise.
int DocumentView::ItemHandleAt(ImVec2 mouse, float scale) const {
  const PageItem *item = SelectedItem();
  const VisiblePage *page = item ? FindVisible(item->Page) : nullptr;
  if (!page)
    return -1;
  ImVec2 corners[4] = {
      {item->Box.X0, item->Box.Y0}, {item->Box.X1, item->Box.Y0},
      {item->Box.X1, item->Box.Y1}, {item->Box.X0, item->Box.Y1}};
  for (int i = 0; i < 4; ++i) {
    float x = page->Min.x + corners[i].x * scale;
    float y = page->Min.y + corners[i].y * scale;
    if (std::abs(mouse.x - x) <= HandleSize && std::abs(mouse.y - y) <= HandleSize)
      return i;
  }
  return -1;
}

bool DocumentView::EditItems(const EditFunction &edit) {
  bool ok = EditDocument(edit, true);
  if (ok)
    m_Annotations.ContentEdited();
  return ok;
}

// ---------------------------------------------------------------------------
// Input

bool DocumentView::HandleItemInput(const std::optional<PagePoint> &under,
                                   bool overAnnotation, float scale) {
  if (!CanAddItems() || m_Drag)
    return false;
  ImGuiIO &io = ImGui::GetIO();
  // Clicks in the open text box are its own.
  if (m_TextEdit && io.MousePos.x >= m_TextEditMin.x &&
      io.MousePos.x < m_TextEditMax.x && io.MousePos.y >= m_TextEditMin.y &&
      io.MousePos.y < m_TextEditMax.y)
    return true;

  if (m_ItemDrag) {
    if (const VisiblePage *page = FindVisible(m_ItemDrag->Page)) {
      ImVec2 clamped(std::clamp(io.MousePos.x, page->Min.x, page->Max.x),
                     std::clamp(io.MousePos.y, page->Min.y, page->Max.y));
      m_ItemDrag->Current = ImVec2((clamped.x - page->Min.x) / scale,
                                   (clamped.y - page->Min.y) / scale);
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      ItemDrag drag = *m_ItemDrag;
      m_ItemDrag.reset();
      FinishItemDrag(drag, scale);
    }
    return true;
  }
  if (!under)
    return false;

  const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  const int item = overAnnotation ? -1 : ItemAt(*under);
  const PageItem *hovered = item >= 0 ? &m_PageItems[item] : nullptr;

  switch (m_Tool) {
  case EditTool::Select: {
    int handle = overAnnotation ? -1 : ItemHandleAt(io.MousePos, scale);
    if (handle >= 0) {
      ImGui::SetMouseCursor(handle % 2 == 0 ? ImGuiMouseCursor_ResizeNWSE
                                            : ImGuiMouseCursor_ResizeNESW);
      if (clicked) {
        const PageItem &selected = *SelectedItem();
        m_ItemDrag = ItemDrag{ItemDrag::Resize, selected.Page, under->Point,
                              under->Point, m_SelectedItem, handle,
                              selected.Box};
      }
      return true;
    }
    if (hovered) {
      m_HoveredItem = item;
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
      if (clicked) {
        m_SelectedItem = item;
        m_Selected = 0;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
            hovered->Type == PageItemType::Text)
          OpenTextEdit(item, *hovered);
        else
          m_ItemDrag = ItemDrag{ItemDrag::Move, hovered->Page, under->Point,
                                under->Point, item, -1, hovered->Box};
      }
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        m_SelectedItem = item;
        m_Selected = 0;
        ImGui::OpenPopup(ItemMenu);
      }
      return true;
    }
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !overAnnotation) {
      TextSelection::Paragraph paragraph;
      if (ParagraphAt(*under, paragraph)) {
        ConvertParagraph(under->Page, paragraph);
        return true;
      }
    }
    if (clicked)
      m_SelectedItem = -1; // The click goes on to annotations and fields
    return false;
  }

  case EditTool::Text: {
    ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    // Over page text: a click edits it (as a text box).
    TextSelection::Paragraph paragraph;
    if (!hovered && !overAnnotation && ParagraphAt(*under, paragraph)) {
      m_HoverParagraph = std::move(paragraph);
      m_HoverParagraphPage = under->Page;
    }
    if (clicked) {
      if (hovered && hovered->Type == PageItemType::Text) {
        m_SelectedItem = item;
        OpenTextEdit(item, *hovered);
      } else {
        m_SelectedItem = -1;
        m_ItemDrag = ItemDrag{ItemDrag::NewText, under->Page, under->Point,
                              under->Point, -1, -1, {}};
      }
    }
    return true;
  }

  case EditTool::Image:
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (clicked) {
      m_PicturePage = under->Page;
      m_PicturePoint = under->Point;
      m_PictureRequested = true;
    }
    return true;

  case EditTool::Signature:
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (clicked)
      PlaceSignature(under->Page, under->Point);
    return true;

  default:
    return false;
  }
}

void DocumentView::FinishItemDrag(const ItemDrag &drag, float scale) {
  const DocumentCore::PageSize &page = m_Layout.GetSize(drag.Page);
  const float dx = drag.Current.x - drag.Start.x;
  const float dy = drag.Current.y - drag.Start.y;
  const bool moved = std::abs(dx) * scale >= 3.0f || std::abs(dy) * scale >= 3.0f;

  if (drag.Type == ItemDrag::NewText) {
    // A click on page text edits that text; a drag always makes a box.
    TextSelection::Paragraph paragraph;
    if (!moved && ParagraphAt({drag.Page, drag.Start}, paragraph)) {
      ConvertParagraph(drag.Page, paragraph);
      return;
    }
    DocumentCore::Rect box;
    if (moved) {
      box = {std::min(drag.Start.x, drag.Current.x),
             std::min(drag.Start.y, drag.Current.y),
             std::max(drag.Start.x, drag.Current.x),
             std::max(drag.Start.y, drag.Current.y)};
      box.X1 = std::max(box.X1, box.X0 + MinItemSize * 3.0f);
    } else {
      // A click: a box from there, as wide as fits.
      box.X0 = drag.Start.x;
      box.Y0 = drag.Start.y;
      box.X1 = std::min(page.Width, box.X0 + NewTextWidth);
      box.X1 = std::max(box.X1, box.X0 + MinItemSize * 3.0f);
    }
    PageItem item;
    item.Type = PageItemType::Text;
    item.Page = drag.Page;
    item.Style = m_TextStyle;
    if (item.Style.Font.empty())
      item.Style.Font = DocumentCore::Fonts::DefaultFamily();
    box.Y1 = std::max(box.Y1, box.Y0 + item.Style.Size * 1.2f + 4.0f);
    item.Box = box;
    OpenTextEdit(-1, item);
    return;
  }

  if (!moved || drag.Item < 0 ||
      static_cast<size_t>(drag.Item) >= m_PageItems.size())
    return;
  PageItem item = m_PageItems[drag.Item];
  item.Box = ItemDragBox(drag);
  const uint32_t index = static_cast<uint32_t>(drag.Item);
  EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
    return document.UpdatePageItem(index, item, error);
  });
}

// Where a move or resize puts the item, kept on its page.
DocumentCore::Rect DocumentView::ItemDragBox(const ItemDrag &drag) const {
  const DocumentCore::PageSize &page = m_Layout.GetSize(drag.Page);
  DocumentCore::Rect box = drag.StartBox;
  float dx = drag.Current.x - drag.Start.x;
  float dy = drag.Current.y - drag.Start.y;
  if (drag.Type == ItemDrag::Move) {
    float w = box.X1 - box.X0, h = box.Y1 - box.Y0;
    box.X0 = std::clamp(box.X0 + dx, 0.0f, std::max(0.0f, page.Width - w));
    box.Y0 = std::clamp(box.Y0 + dy, 0.0f, std::max(0.0f, page.Height - h));
    box.X1 = box.X0 + w;
    box.Y1 = box.Y0 + h;
    return box;
  }

  // Resize: the dragged corner moves, the opposite one stays.
  bool left = drag.Handle == 0 || drag.Handle == 3;
  bool top = drag.Handle == 0 || drag.Handle == 1;
  float fixedX = left ? box.X1 : box.X0, fixedY = top ? box.Y1 : box.Y0;
  float x = std::clamp((left ? box.X0 : box.X1) + dx, 0.0f, page.Width);
  float y = std::clamp((top ? box.Y0 : box.Y1) + dy, 0.0f, page.Height);
  float w = std::max(std::abs(x - fixedX), MinItemSize);
  float h = std::max(std::abs(y - fixedY), MinItemSize);
  // Pictures keep their shape, unless Shift is held.
  const PageItem *item = drag.Item >= 0 ? &m_PageItems[drag.Item] : nullptr;
  if (item && item->Type == PageItemType::Image && !ImGui::GetIO().KeyShift) {
    float aspect = (box.X1 - box.X0) / std::max(box.Y1 - box.Y0, 0.01f);
    if (w / h > aspect)
      h = w / aspect;
    else
      w = h * aspect;
  }
  box.X0 = left ? fixedX - w : fixedX;
  box.X1 = box.X0 + w;
  box.Y0 = top ? fixedY - h : fixedY;
  box.Y1 = box.Y0 + h;
  return box;
}

// ---------------------------------------------------------------------------
// Actions

void DocumentView::RemoveSelectedItem() {
  if (!SelectedItem())
    return;
  const uint32_t index = static_cast<uint32_t>(m_SelectedItem);
  m_SelectedItem = -1;
  EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
    return document.RemovePageItem(index, error);
  });
}

DocumentCore::TextStyle DocumentView::CurrentTextStyle() const {
  const PageItem *selected = SelectedItem();
  DocumentCore::TextStyle style =
      m_TextEdit ? m_TextEdit->Item.Style
      : selected && selected->Type == PageItemType::Text ? selected->Style
                                                         : m_TextStyle;
  if (style.Font.empty())
    style.Font = DocumentCore::Fonts::DefaultFamily();
  return style;
}

void DocumentView::SetTextStyle(const DocumentCore::TextStyle &style) {
  m_TextStyle = style;
  if (m_TextEdit) {
    m_TextEdit->Item.Style = style;
    return;
  }
  // The selected text box takes the style too.
  const PageItem *selected = SelectedItem();
  if (!selected || selected->Type != PageItemType::Text ||
      selected->Style == style)
    return;
  PageItem item = *selected;
  item.Style = style;
  const uint32_t index = static_cast<uint32_t>(m_SelectedItem);
  EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
    return document.UpdatePageItem(index, item, error);
  });
}

void DocumentView::OpenTextEdit(int index, const PageItem &item) {
  CommitText();
  TextEdit edit;
  edit.Index = index;
  edit.Item = item;
  edit.Buffer.assign(std::max(TextBufferSize, item.Text.size() + 1), '\0');
  std::copy(item.Text.begin(), item.Text.end(), edit.Buffer.begin());
  m_TextStyle = item.Style;
  m_TextEdit = std::move(edit);
}

void DocumentView::CommitText() {
  if (!m_TextEdit)
    return;
  TextEdit edit = std::move(*m_TextEdit);
  m_TextEdit.reset();
  std::string text(edit.Buffer.data());
  edit.Item.Text = text;

  if (edit.Index < 0) {
    if (text.find_first_not_of(" \n") == std::string::npos)
      return; // Nothing typed
    m_SelectedItem = -1; // Indices after it move along
    EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
      return document.AddText(edit.Item, error);
    });
    return;
  }
  if (static_cast<size_t>(edit.Index) >= m_PageItems.size())
    return;
  const PageItem &before = m_PageItems[edit.Index];
  const uint32_t index = static_cast<uint32_t>(edit.Index);
  if (text.find_first_not_of(" \n") == std::string::npos) {
    // Emptied: the box goes.
    m_SelectedItem = -1;
    EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
      return document.RemovePageItem(index, error);
    });
  } else if (text != before.Text || edit.Item.Style != before.Style) {
    EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
      return document.UpdatePageItem(index, edit.Item, error);
    });
  }
}

void DocumentView::AddPicture(const std::filesystem::path &file) {
  const uint32_t page = m_PicturePage;
  const ImVec2 point = m_PicturePoint;
  m_SelectedItem = -1;
  EditItems([&](DocumentCore::IEditableDocument &document, std::string &error) {
    return document.AddImage(page, point.x, point.y, file, 0.0f, error);
  });
}

// ---------------------------------------------------------------------------
// Drawing

void DocumentView::DrawPageItems(ImDrawList *drawList, float scale) {
  if (!CanAddItems())
    return;
  auto screenRect = [&](const VisiblePage &page, const DocumentCore::Rect &r) {
    return std::pair<ImVec2, ImVec2>{
        ImVec2(page.Min.x + r.X0 * scale, page.Min.y + r.Y0 * scale),
        ImVec2(page.Min.x + r.X1 * scale, page.Min.y + r.Y1 * scale)};
  };

  if (m_Tool == EditTool::Select || m_Tool == EditTool::Text) {
    for (size_t i = 0; i < m_PageItems.size(); ++i) {
      const PageItem &item = m_PageItems[i];
      const VisiblePage *page = FindVisible(item.Page);
      if (!page || (m_TextEdit && m_TextEdit->Index == static_cast<int>(i)))
        continue;
      auto [min, max] = screenRect(*page, item.Box);
      bool selected = static_cast<int>(i) == m_SelectedItem;
      if (selected) {
        drawList->AddRect(min, max, ItemOutline, 0.0f, 0, 1.5f);
        ImVec2 corners[4] = {min, {max.x, min.y}, max, {min.x, max.y}};
        for (ImVec2 c : corners) {
          ImVec2 a(c.x - HandleSize * 0.5f, c.y - HandleSize * 0.5f);
          ImVec2 b(c.x + HandleSize * 0.5f, c.y + HandleSize * 0.5f);
          drawList->AddRectFilled(a, b, IM_COL32(255, 255, 255, 255));
          drawList->AddRect(a, b, ItemOutline);
        }
      } else if (static_cast<int>(i) == m_HoveredItem ||
                 item.Type == PageItemType::Text) {
        // Text boxes are outlined faintly, so empty space in one shows.
        drawList->AddRect(min, max,
                          static_cast<int>(i) == m_HoveredItem
                              ? ItemOutline
                              : IM_COL32(40, 120, 255, 70));
      }
    }
  }

  // The page text a click would edit.
  if (m_HoverParagraph && !m_ItemDrag && !m_TextEdit) {
    if (const VisiblePage *page = FindVisible(m_HoverParagraphPage))
      for (const DocumentCore::Rect &line : m_HoverParagraph->Lines) {
        DocumentCore::Rect r{line.X0 - 1, line.Y0 - 1, line.X1 + 1, line.Y1 + 1};
        auto [min, max] = screenRect(*page, r);
        drawList->AddRectFilled(min, max, IM_COL32(40, 120, 255, 25));
        drawList->AddRect(min, max, IM_COL32(40, 120, 255, 140));
      }
  }
  m_HoverParagraph.reset(); // Set again by next frame's input

  // Where a drag puts the item, or the new text box being drawn.
  if (m_ItemDrag) {
    if (const VisiblePage *page = FindVisible(m_ItemDrag->Page)) {
      DocumentCore::Rect box;
      if (m_ItemDrag->Type == ItemDrag::NewText)
        box = {std::min(m_ItemDrag->Start.x, m_ItemDrag->Current.x),
               std::min(m_ItemDrag->Start.y, m_ItemDrag->Current.y),
               std::max(m_ItemDrag->Start.x, m_ItemDrag->Current.x),
               std::max(m_ItemDrag->Start.y, m_ItemDrag->Current.y)};
      else
        box = ItemDragBox(*m_ItemDrag);
      auto [min, max] = screenRect(*page, box);
      drawList->AddRectFilled(min, max, IM_COL32(40, 120, 255, 30));
      drawList->AddRect(min, max, ItemOutline, 0.0f, 0, 1.5f);
    }
  }
  m_HoveredItem = -1; // Set again by next frame's input
}

void DocumentView::DrawTextEditor(float scale) {
  if (m_TextEdit) {
    const PageItem &item = m_TextEdit->Item;
    const VisiblePage *page = FindVisible(item.Page);
    if (!page) {
      CommitText(); // Scrolled away
    } else {
      // In its font, at its size on screen, so lines wrap about where they
      // will.
      const float fontPixels = item.Style.Size * scale;
      ImGui::PushFont(TextFonts::Get(item.Style), std::max(fontPixels, 4.0f));
      ImVec2 min(page->Min.x + item.Box.X0 * scale,
                 page->Min.y + item.Box.Y0 * scale);
      // Tall enough for the text as it wraps, and a line to type on, so it
      // grows instead of scrolling.
      const ImVec2 padding(2.0f * scale, 2.0f * scale);
      const float width = (item.Box.X1 - item.Box.X0) * scale;
      const char *text = m_TextEdit->Buffer.data();
      const float textHeight =
          ImGui::CalcTextSize(text, nullptr, false,
                              std::max(width - padding.x * 2.0f, 1.0f))
              .y;
      ImVec2 size(width,
                  std::max((item.Box.Y1 - item.Box.Y0) * scale,
                           textHeight + ImGui::GetTextLineHeight() +
                               padding.y * 2.0f + 2.0f));
      ImGui::SetCursorScreenPos(min);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, padding);
      ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 0.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
      ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(255, 255, 255, 255));
      ImGui::PushStyleColor(ImGuiCol_Text, ToImColor(item.Style.Color));
      ImGui::PushStyleColor(ImGuiCol_Border, ItemOutline);
      if (m_TextEdit->Focus) {
        ImGui::SetKeyboardFocusHere();
        m_TextEdit->Focus = false;
      }
      ImGui::InputTextMultiline("##text-item", m_TextEdit->Buffer.data(),
                                m_TextEdit->Buffer.size(), size,
                                ImGuiInputTextFlags_WordWrap);
      bool done = ImGui::IsItemDeactivated();
      m_TextEditMin = ImGui::GetItemRectMin();
      m_TextEditMax = ImGui::GetItemRectMax();
      ImGui::PopStyleColor(3);
      ImGui::PopStyleVar(4);
      ImGui::PopFont();
      if (done) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
          m_TextEdit.reset();
        else
          CommitText();
      }
    }
  }

  // The selected item's menu.
  if (ImGui::BeginPopup(ItemMenu)) {
    const PageItem *item = SelectedItem();
    if (!item) {
      ImGui::CloseCurrentPopup();
    } else {
      if (item->Type == PageItemType::Text && ImGui::MenuItem("Edit Text"))
        OpenTextEdit(m_SelectedItem, *item);
      if (ImGui::MenuItem("Delete", "Del"))
        RemoveSelectedItem();
    }
    ImGui::EndPopup();
  }
}

void DocumentView::DrawPictureDialog() {
  if (!m_PictureRequested)
    return;
  m_PictureRequested = false;
  std::string error;
  std::optional<std::filesystem::path> file = FileDialog::Open(
      {{"Pictures", m_Flow || m_Grid ? "png,jpg,jpeg,gif,bmp" : "png,jpg,jpeg"}},
      m_PictureFolder.empty() ? m_Editable->GetPath() : m_PictureFolder, error);
  if (!error.empty())
    m_EditError = error;
  if (!file)
    return;
  m_PictureFolder = file->parent_path();
  // Flowing text: in the text at the caret; a page: where it was clicked.
  if (m_Grid)
    m_Grid->AddPicture(*file);
  else if (HasSlides())
    AddSlidePicture(*file);
  else if (m_Flow)
    FlowInsertPicture(*file);
  else
    AddPicture(*file);
}

} // namespace Sepia
