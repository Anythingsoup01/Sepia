// Annotations in the view: finding them under the mouse, adding and moving
// them, drawing them, the cards beside the pages with what they say, the
// comment editor, and the comments list in the sidebar.
#include "Sepia/View/DocumentView.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"
#include "Sepia/View/TextSelection.h"

#include "DocumentCore/AnnotationShapes.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <span>

namespace Sepia {

namespace Shapes = DocumentCore::AnnotationShapes;
using DocumentCore::Point;
using DocumentCore::Rect;

// A note's icon, in view units: the same size on screen at any zoom.
static constexpr float NoteIconSize = 22.0f;
// How far, in view units, the mouse must move before a press is a drag.
static constexpr float DragThreshold = 3.0f;
// How close, in view units, the mouse must be to a shape's line to pick it.
static constexpr float PickDistance = 5.0f;
// How opaque highlights are drawn over the page.
static constexpr uint8_t HighlightAlpha = 110;
static const ImU32 SelectionColor = IM_COL32(40, 120, 255, 255);
static const char *EditorPopup = "##annotation-editor";
static const char *CommentMenu = "##comment-menu";
// The cards beside the pages with what notes say, in font sizes: their
// width, and the gap between them and the page.
static constexpr float MarginCardEms = 14.0f;
static constexpr float MarginGapEms = 1.5f;
// The most lines of a note a card shows; the rest is in its tooltip.
static constexpr float MarginCardLines = 8.0f;
// The same in the comments list, which is narrower.
static constexpr float ListCardLines = 4.0f;

// 0xRRGGBB to an ImGui colour.
static ImU32 ToImColor(uint32_t rgb, uint8_t alpha = 255) {
  return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, alpha);
}

// A row of round colour buttons; true with color set when one is clicked.
static bool Swatches(const char *id, std::span<const uint32_t> colors,
                     uint32_t current, uint32_t &chosen) {
  bool clicked = false;
  const float size = ImGui::GetFrameHeight() * 0.8f;
  ImGui::PushID(id);
  for (size_t i = 0; i < colors.size(); ++i) {
    if (i > 0)
      ImGui::SameLine(0.0f, 4.0f);
    ImGui::PushID(static_cast<int>(i));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##swatch", ImVec2(size, size))) {
      chosen = colors[i];
      clicked = true;
    }
    const ImVec2 centre(pos.x + size * 0.5f, pos.y + size * 0.5f);
    ImDrawList *draw = ImGui::GetWindowDrawList();
    draw->AddCircleFilled(centre, size * 0.42f, ToImColor(colors[i]));
    if (colors[i] == current || ImGui::IsItemHovered())
      draw->AddCircle(centre, size * 0.5f - 0.5f, ImGui::GetColorU32(ImGuiCol_Text),
                      0, colors[i] == current ? 2.0f : 1.0f);
    ImGui::PopID();
  }
  ImGui::PopID();
  return clicked;
}

static ImU32 Darker(uint32_t rgb, float amount) {
  auto channel = [&](int shift) {
    return static_cast<uint32_t>(((rgb >> shift) & 0xFF) * (1.0f - amount));
  };
  return ToImColor((channel(16) << 16) | (channel(8) << 8) | channel(0));
}

// A line's colour on night pages, changed as the pages are (light and dark
// swapped, the colour kept), so black ink stays readable on them.
static uint32_t NightInk(uint32_t rgb) {
  constexpr int Darkest = 28, Lightest = 215;
  const int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
  const int luma = (r * 77 + g * 150 + b * 29) >> 8;
  const int target = Darkest + (255 - luma) * (Lightest - Darkest) / 255;
  auto channel = [&](int c) {
    return static_cast<uint32_t>(std::clamp(target + (c - luma) * 3 / 4, 0, 255));
  };
  return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

// What each kind is called, in the editor and the comments list.
static const char *TypeName(const Annotation &a) {
  switch (a.Type) {
  case AnnotationType::Highlight:
    return "Highlight";
  case AnnotationType::Note:
    return "Note";
  case AnnotationType::Underline:
    return "Underline";
  case AnnotationType::StrikeOut:
    return "Strike out";
  case AnnotationType::Squiggly:
    return "Squiggly line";
  case AnnotationType::Rectangle:
    return "Rectangle";
  case AnnotationType::Ellipse:
    return "Ellipse";
  case AnnotationType::Line:
    return a.Arrow ? "Arrow" : "Line";
  case AnnotationType::Ink:
    return "Drawing";
  case AnnotationType::Redact:
    return "Marked for redaction";
  }
  return "Comment";
}

static const char *TypeIcon(const Annotation &a) {
  switch (a.Type) {
  case AnnotationType::Highlight:
    return Icons::Highlighter;
  case AnnotationType::Note:
    return Icons::StickyNote;
  case AnnotationType::Underline:
    return Icons::Underline;
  case AnnotationType::StrikeOut:
    return Icons::Strikethrough;
  case AnnotationType::Squiggly:
    return Icons::SpellCheck2;
  case AnnotationType::Rectangle:
    return Icons::Square;
  case AnnotationType::Ellipse:
    return Icons::Circle;
  case AnnotationType::Line:
    return a.Arrow ? Icons::MoveUpRight : Icons::Slash;
  case AnnotationType::Ink:
    return Icons::Pencil;
  case AnnotationType::Redact:
    return Icons::Eraser;
  }
  return Icons::StickyNote;
}

// The text mark a tool makes, for the tools that make one.
static std::optional<AnnotationType> MarkType(EditTool tool) {
  switch (tool) {
  case EditTool::Highlight:
    return AnnotationType::Highlight;
  case EditTool::Underline:
    return AnnotationType::Underline;
  case EditTool::StrikeOut:
    return AnnotationType::StrikeOut;
  case EditTool::Squiggly:
    return AnnotationType::Squiggly;
  case EditTool::RedactText:
    return AnnotationType::Redact;
  default:
    return std::nullopt;
  }
}

static bool IsShapeTool(EditTool tool) {
  return tool == EditTool::Rectangle || tool == EditTool::Ellipse ||
         tool == EditTool::Line || tool == EditTool::Arrow ||
         tool == EditTool::RedactArea;
}

// Notes and shapes can be picked up and moved; text marks stay on their words.
static bool CanMove(const Annotation &a) {
  return a.Type == AnnotationType::Note || IsShape(a.Type);
}

static void Offset(Annotation &a, float dx, float dy) {
  a.X += dx;
  a.Y += dy;
  for (Rect &r : a.Rects)
    r = {r.X0 + dx, r.Y0 + dy, r.X1 + dx, r.Y1 + dy};
  for (std::vector<Point> &stroke : a.Strokes)
    for (Point &p : stroke)
      p = {p.X + dx, p.Y + dy};
}

static float LineWidth(const Annotation &a) {
  return a.Width > 0.0f ? a.Width : Shapes::DefaultWidth;
}

// How far a point is from a line segment.
static float SegmentDistance(ImVec2 p, Point a, Point b) {
  const float dx = b.X - a.X, dy = b.Y - a.Y;
  const float length = dx * dx + dy * dy;
  float t = length > 0.0f ? ((p.x - a.X) * dx + (p.y - a.Y) * dy) / length : 0.0f;
  t = std::clamp(t, 0.0f, 1.0f);
  const float x = a.X + t * dx - p.x, y = a.Y + t * dy - p.y;
  return std::sqrt(x * x + y * y);
}

// Whether a point (in page points) is on a shape's line, within reach.
static bool OnShape(const Annotation &a, ImVec2 p, float reach) {
  reach += LineWidth(a) * 0.5f;
  if (a.Type == AnnotationType::Rectangle && !a.Rects.empty()) {
    const Rect &r = a.Rects.front();
    const bool outer = p.x >= r.X0 - reach && p.x <= r.X1 + reach &&
                       p.y >= r.Y0 - reach && p.y <= r.Y1 + reach;
    const bool inner = p.x > r.X0 + reach && p.x < r.X1 - reach &&
                       p.y > r.Y0 + reach && p.y < r.Y1 - reach;
    return outer && !inner;
  }
  if (a.Type == AnnotationType::Ellipse && !a.Rects.empty()) {
    const Rect &r = a.Rects.front();
    const float rx = std::max(r.Width() * 0.5f, 0.01f);
    const float ry = std::max(r.Height() * 0.5f, 0.01f);
    const float x = (p.x - (r.X0 + r.X1) * 0.5f) / rx;
    const float y = (p.y - (r.Y0 + r.Y1) * 0.5f) / ry;
    // Near enough to the curve, measured along the shorter radius.
    return std::abs(std::sqrt(x * x + y * y) - 1.0f) * std::min(rx, ry) <= reach;
  }
  for (const std::vector<Point> &stroke : a.Strokes)
    for (size_t i = 0; i < stroke.size(); ++i)
      if (SegmentDistance(p, stroke[i], stroke[i + 1 < stroke.size() ? i + 1 : i]) <=
          reach)
        return true;
  return false;
}

// ---------------------------------------------------------------------------
// Finding things under the mouse

DocumentCore::Rect DocumentView::AnnotationBounds(const Annotation &a,
                                                  float scale) const {
  if (a.Type == AnnotationType::Note) {
    const float icon = NoteIconSize / scale;
    return {a.X, a.Y, a.X + icon, a.Y + icon};
  }
  Rect box{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
  auto add = [&](float x, float y) {
    box.X0 = std::min(box.X0, x), box.Y0 = std::min(box.Y0, y);
    box.X1 = std::max(box.X1, x), box.Y1 = std::max(box.Y1, y);
  };
  for (const Rect &r : a.Rects) {
    add(r.X0, r.Y0);
    add(r.X1, r.Y1);
  }
  for (const std::vector<Point> &stroke : a.Strokes)
    for (const Point &p : stroke)
      add(p.X, p.Y);
  if (box.X0 > box.X1)
    return {};
  if (IsShape(a.Type)) {
    // Its line's width, and the arrowhead's sides, which may stick out.
    const float grow = LineWidth(a) * 0.5f + (a.Arrow ? 5.0f + LineWidth(a) * 3.0f : 0.0f);
    box = {box.X0 - grow, box.Y0 - grow, box.X1 + grow, box.Y1 + grow};
  }
  return box;
}

ImVec2 DocumentView::DragOffset(const Annotation &a) const {
  if (!m_Drag || m_Drag->Type != Drag::Move || m_Drag->Target != a.Id)
    return ImVec2(0.0f, 0.0f);
  // Follows the mouse, kept on the page.
  const DocumentCore::PageSize &size = m_Layout.GetSize(a.Page);
  const Rect box = AnnotationBounds(a, GetScale());
  float dx = m_Drag->Current.x - m_Drag->Start.x;
  float dy = m_Drag->Current.y - m_Drag->Start.y;
  dx = std::max(-box.X0, std::min(dx, size.Width - box.X1));
  dy = std::max(-box.Y0, std::min(dy, size.Height - box.Y1));
  return ImVec2(dx, dy);
}

const Annotation &DocumentView::Shown(const Annotation &a,
                                      Annotation &scratch) const {
  const ImVec2 offset = DragOffset(a);
  if (offset.x == 0.0f && offset.y == 0.0f)
    return a;
  scratch = a;
  Offset(scratch, offset.x, offset.y);
  return scratch;
}

uint64_t DocumentView::HitTest(const PagePoint &at, float scale) const {
  const std::vector<Annotation> &all = m_Annotations.GetAll();
  const float reach = PickDistance / scale;
  Annotation scratch;

  // Notes on top, then shapes, then text marks; later ones over earlier.
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    if (it->Page != at.Page || it->Type != AnnotationType::Note)
      continue;
    if (AnnotationBounds(Shown(*it, scratch), scale).Contains(at.Point.x, at.Point.y))
      return it->Id;
  }
  for (auto it = all.rbegin(); it != all.rend(); ++it)
    if (it->Page == at.Page && IsShape(it->Type) &&
        OnShape(Shown(*it, scratch), at.Point, reach))
      return it->Id;
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    if (it->Page != at.Page || !IsTextMarkup(it->Type))
      continue;
    for (const Rect &rect : it->Rects)
      if (rect.Contains(at.Point.x, at.Point.y))
        return it->Id;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// The mouse

void DocumentView::HandlePageInput(float scale) {
  ImGuiIO &io = ImGui::GetIO();
  const bool hovered = ImGui::IsWindowHovered() && !m_EditorOpen;
  std::optional<PagePoint> under =
      hovered ? PageAt(io.MousePos, scale) : std::nullopt;
  const uint64_t hit =
      under && AnnotationsShown() ? HitTest(*under, scale) : 0;
  const Annotation *hitAnnotation = hit ? m_Annotations.Find(hit) : nullptr;
  m_HoveredAnnotation = IsEditing() ? 0 : hit;

  // What it says, on hover; while viewing, the cards beside the page show
  // it instead.
  if (hitAnnotation && !m_Drag && !hitAnnotation->Text.empty() &&
      !m_HasMarginNotes) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(hitAnnotation->Text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }

  m_HoveredWidget = -1;
  if (!IsEditing()) {
    HandleViewInput(under, scale);
    return;
  }
  // Typing into text that flows: clicks place the caret (a note can still
  // be opened with a double click).
  if (IsWriting() && !(hit && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
    if (!HandleShapeInput(under, scale))
      HandleFlowInput(under);
    return;
  }
  // Text and pictures are under annotations, over form fields.
  if (HandleItemInput(under, hit != 0, scale))
    return;

  const bool onNote =
      hitAnnotation && hitAnnotation->Type == AnnotationType::Note;
  const bool drawing =
      MarkType(m_Tool) || IsShapeTool(m_Tool) || m_Tool == EditTool::Pen;
  // Form fields can be filled in with the Select tool, unless an annotation
  // is over them.
  if (under && !hit && !m_Drag && m_Tool == EditTool::Select &&
      CanFillForms())
    m_HoveredWidget = FormWidgetAt(*under);
  const DocumentCore::FormField *hoveredField =
      m_HoveredWidget >= 0
          ? &m_FormFields[m_FormWidgets[m_HoveredWidget].Field]
          : nullptr;

  // The cursor says what a click will do.
  if (m_Drag && m_Drag->Type == Drag::Move)
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  else if (hoveredField)
    ImGui::SetMouseCursor(hoveredField->Type ==
                                  DocumentCore::FormFieldType::Text
                              ? ImGuiMouseCursor_TextInput
                              : ImGuiMouseCursor_Hand);
  else if (under && (onNote || (m_Tool == EditTool::Select && hit)))
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  else if (under && MarkType(m_Tool))
    ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);

  if (under && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    Drag drag;
    drag.Page = under->Page;
    drag.Start = drag.Current = under->Point;
    // Notes can be picked up with any tool but those that draw; otherwise
    // the tool decides.
    if (hoveredField) {
      m_Selected = 0;
      ClickFormWidget(static_cast<uint32_t>(m_HoveredWidget), io.MousePos);
    } else if (m_Tool == EditTool::Select || (onNote && !drawing)) {
      m_Selected = hit;
      if (hitAnnotation && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        OpenEditor(hit, io.MousePos);
      } else if (hitAnnotation && CanMove(*hitAnnotation)) {
        drag.Type = Drag::Move;
        drag.Target = hit;
        m_Drag = drag;
      }
    } else if (MarkType(m_Tool)) {
      m_Selected = 0;
      drag.Type = Drag::Mark;
      m_Drag = drag;
    } else if (IsShapeTool(m_Tool)) {
      m_Selected = 0;
      drag.Type = Drag::Shape;
      m_Drag = drag;
    } else if (m_Tool == EditTool::Pen) {
      m_Selected = 0;
      drag.Type = Drag::Pen;
      drag.Points.push_back({under->Point.x, under->Point.y});
      m_Drag = drag;
    } else if (m_Tool == EditTool::Note) {
      // Centred on the click and kept on the page; added once it has text.
      const DocumentCore::PageSize &size = m_Layout.GetSize(under->Page);
      float icon = NoteIconSize / scale;
      Annotation note;
      note.Type = AnnotationType::Note;
      note.Page = under->Page;
      note.Color = m_Color;
      note.X = std::clamp(under->Point.x - icon * 0.5f, 0.0f,
                          std::max(0.0f, size.Width - icon));
      note.Y = std::clamp(under->Point.y - icon * 0.5f, 0.0f,
                          std::max(0.0f, size.Height - icon));
      m_PendingNote = note;
      m_Selected = 0;
      OpenEditor(0, io.MousePos);
    }
  }

  if (m_Drag) {
    // The drag stays on the page it started on, even if the mouse leaves it.
    if (const VisiblePage *page = FindVisible(m_Drag->Page)) {
      ImVec2 clamped(std::clamp(io.MousePos.x, page->Min.x, page->Max.x),
                     std::clamp(io.MousePos.y, page->Min.y, page->Max.y));
      m_Drag->Current = ImVec2((clamped.x - page->Min.x) / scale,
                               (clamped.y - page->Min.y) / scale);
    }
    m_Drag->Constrain = io.KeyShift;
    // A pen stroke keeps a point every pixel or so of the way.
    if (m_Drag->Type == Drag::Pen) {
      const Point &last = m_Drag->Points.back();
      const float dx = (m_Drag->Current.x - last.X) * scale;
      const float dy = (m_Drag->Current.y - last.Y) * scale;
      if (dx * dx + dy * dy >= 2.0f * 2.0f)
        m_Drag->Points.push_back({m_Drag->Current.x, m_Drag->Current.y});
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      FinishDrag(scale);
      m_Drag.reset();
    }
  }
}

DocumentView::HighlightShape
DocumentView::GetHighlightShape(const Drag &drag, float scale) const {
  HighlightShape shape;
  float dx = (drag.Current.x - drag.Start.x) * scale;
  float dy = (drag.Current.y - drag.Start.y) * scale;
  if (std::abs(dx) < DragThreshold && std::abs(dy) < DragThreshold)
    return shape; // A click, not a drag

  const PageText &text = m_Text[drag.Page];
  if (text.Ready && !text.Words.empty()) {
    int first = TextSelection::FindWord(text.Words, drag.Start.x, drag.Start.y);
    int last =
        TextSelection::FindWord(text.Words, drag.Current.x, drag.Current.y);
    if (first > last)
      std::swap(first, last);
    shape.Rects = TextSelection::LineRects(text.Words, first, last);
    shape.Quote = TextSelection::JoinText(text.Words, first, last);
    return shape;
  }

  // No text (a scanned page), or not read yet: the dragged area.
  shape.Rects.push_back({std::min(drag.Start.x, drag.Current.x),
                         std::min(drag.Start.y, drag.Current.y),
                         std::max(drag.Start.x, drag.Current.x),
                         std::max(drag.Start.y, drag.Current.y)});
  return shape;
}

std::optional<Annotation>
DocumentView::DraggedAnnotation(const Drag &drag, float scale) const {
  Annotation a;
  a.Page = drag.Page;
  if (drag.Type == Drag::Mark) {
    std::optional<AnnotationType> type = MarkType(m_Tool);
    if (!type)
      return std::nullopt;
    HighlightShape shape = GetHighlightShape(drag, scale);
    if (shape.Rects.empty())
      return std::nullopt;
    a.Type = *type;
    a.Color = *type == AnnotationType::Highlight ? m_Color
              : *type == AnnotationType::Redact  ? RedactColor
                                                 : m_InkColor;
    a.Rects = std::move(shape.Rects);
    a.Quote = std::move(shape.Quote);
    return a;
  }

  a.Color = m_InkColor;
  a.Width = m_LineWidth;
  if (drag.Type == Drag::Pen) {
    if (drag.Points.size() < 2)
      return std::nullopt;
    a.Type = AnnotationType::Ink;
    a.Strokes.push_back(drag.Points);
    return a;
  }
  if (drag.Type != Drag::Shape)
    return std::nullopt;

  ImVec2 start = drag.Start, end = drag.Current;
  float dx = end.x - start.x, dy = end.y - start.y;
  if (std::abs(dx) * scale < DragThreshold && std::abs(dy) * scale < DragThreshold)
    return std::nullopt; // A click, not a drag
  if (m_Tool == EditTool::Line || m_Tool == EditTool::Arrow) {
    if (drag.Constrain) {
      // To the nearest 45 degrees, the same length.
      const float length = std::sqrt(dx * dx + dy * dy);
      const float step = 3.14159265f / 4.0f;
      const float angle = std::round(std::atan2(dy, dx) / step) * step;
      end = ImVec2(start.x + std::cos(angle) * length,
                   start.y + std::sin(angle) * length);
    }
    a.Type = AnnotationType::Line;
    a.Arrow = m_Tool == EditTool::Arrow;
    a.Strokes.push_back({{start.x, start.y}, {end.x, end.y}});
    return a;
  }
  if (m_Tool == EditTool::RedactArea) {
    a.Type = AnnotationType::Redact;
    a.Color = RedactColor;
    a.Width = 0.0f;
    a.Rects.push_back({std::min(start.x, end.x), std::min(start.y, end.y),
                       std::max(start.x, end.x), std::max(start.y, end.y)});
    return a;
  }
  if (drag.Constrain) {
    // A square or circle, as big as the drag's longer side.
    const float side = std::max(std::abs(dx), std::abs(dy));
    end = ImVec2(start.x + (dx < 0 ? -side : side),
                 start.y + (dy < 0 ? -side : side));
  }
  a.Type = m_Tool == EditTool::Rectangle ? AnnotationType::Rectangle
                                         : AnnotationType::Ellipse;
  a.Rects.push_back({std::min(start.x, end.x), std::min(start.y, end.y),
                     std::max(start.x, end.x), std::max(start.y, end.y)});
  return a;
}

void DocumentView::FinishDrag(float scale) {
  const Drag &drag = *m_Drag;
  if (drag.Type == Drag::Move) {
    const Annotation *target = m_Annotations.Find(drag.Target);
    if (!target)
      return;
    const ImVec2 offset = DragOffset(*target);
    if (offset.x != 0.0f || offset.y != 0.0f) {
      Annotation moved = *target;
      Offset(moved, offset.x, offset.y);
      // Somewhere else in the text now.
      moved.Anchor.clear();
      m_Annotations.Update(Anchored(std::move(moved)));
    }
    return;
  }
  if (std::optional<Annotation> added = DraggedAnnotation(drag, scale))
    m_Annotations.Add(Anchored(std::move(*added)));
}

// ---------------------------------------------------------------------------
// Drawing

void DocumentView::DrawNote(ImDrawList *drawList, ImVec2 min, uint32_t color,
                            bool selected) const {
  const float s = NoteIconSize;
  const float fold = s * 0.3f;
  ImVec2 max(min.x + s, min.y + s);
  ImU32 edge = Darker(color, 0.45f);

  drawList->AddRectFilled(ImVec2(min.x + 2.0f, min.y + 2.0f),
                          ImVec2(max.x + 2.0f, max.y + 2.0f),
                          IM_COL32(0, 0, 0, 70), 2.0f); // Shadow
  // A sheet with its top right corner folded down.
  ImVec2 sheet[] = {min, ImVec2(max.x - fold, min.y), ImVec2(max.x, min.y + fold),
                    max, ImVec2(min.x, max.y)};
  drawList->AddConvexPolyFilled(sheet, 5, ToImColor(color));
  drawList->AddPolyline(sheet, 5, edge, ImDrawFlags_Closed, 1.0f);
  drawList->AddTriangleFilled(ImVec2(max.x - fold, min.y),
                              ImVec2(max.x - fold, min.y + fold),
                              ImVec2(max.x, min.y + fold), edge);
  // Lines of "text"
  for (int i = 0; i < 3; ++i) {
    float y = min.y + s * (0.45f + 0.17f * i);
    drawList->AddLine(ImVec2(min.x + s * 0.2f, y), ImVec2(max.x - s * 0.2f, y),
                      edge, 1.0f);
  }

  if (selected)
    drawList->AddRect(ImVec2(min.x - 3.0f, min.y - 3.0f),
                      ImVec2(max.x + 3.0f, max.y + 3.0f), SelectionColor, 2.0f,
                      0, 2.0f);
}

void DocumentView::DrawAnnotation(ImDrawList *drawList, const Annotation &a,
                                  const VisiblePage &page, float scale,
                                  bool selected) {
  auto toScreen = [&](float x, float y) {
    return ImVec2(page.Min.x + x * scale, page.Min.y + y * scale);
  };
  auto at = [&](Point p) { return toScreen(p.X, p.Y); };
  const ImU32 ink = ToImColor(m_Night ? NightInk(a.Color) : a.Color);

  switch (a.Type) {
  case AnnotationType::Highlight:
    for (const Rect &r : a.Rects)
      drawList->AddRectFilled(toScreen(r.X0, r.Y0), toScreen(r.X1, r.Y1),
                              ToImColor(a.Color, HighlightAlpha));
    break;
  case AnnotationType::Underline:
  case AnnotationType::StrikeOut:
  case AnnotationType::Squiggly:
    for (const Rect &r : a.Rects) {
      const Shapes::MarkLine line = Shapes::GetMarkLine(a.Type, r);
      const float thickness = std::max(1.0f, line.Thickness * scale);
      if (a.Type == AnnotationType::Squiggly) {
        std::vector<ImVec2> points;
        for (const Point &p : Shapes::SquigglyPoints(r))
          points.push_back(at(p));
        drawList->AddPolyline(points.data(), static_cast<int>(points.size()),
                              ink, ImDrawFlags_None, thickness);
      } else {
        drawList->AddLine(toScreen(r.X0, line.Y), toScreen(r.X1, line.Y), ink,
                          thickness);
      }
    }
    break;
  case AnnotationType::Redact:
    // A faint fill with a firm outline: what will go, but still readable,
    // so it can be checked before applying.
    for (const Rect &r : a.Rects) {
      drawList->AddRectFilled(toScreen(r.X0, r.Y0), toScreen(r.X1, r.Y1),
                              ToImColor(a.Color, 46));
      drawList->AddRect(toScreen(r.X0, r.Y0), toScreen(r.X1, r.Y1),
                        ToImColor(a.Color), 0.0f, 0, 1.5f);
    }
    break;
  case AnnotationType::Note:
    DrawNote(drawList, toScreen(a.X, a.Y), a.Color, selected);
    return; // It draws its own selection
  case AnnotationType::Rectangle:
  case AnnotationType::Ellipse:
  case AnnotationType::Line:
  case AnnotationType::Ink: {
    const float thickness = std::max(1.0f, LineWidth(a) * scale);
    if (a.Type == AnnotationType::Rectangle && !a.Rects.empty()) {
      const Rect &r = a.Rects.front();
      drawList->AddRect(toScreen(r.X0, r.Y0), toScreen(r.X1, r.Y1), ink, 0.0f,
                        0, thickness);
    } else if (a.Type == AnnotationType::Ellipse && !a.Rects.empty()) {
      const Rect &r = a.Rects.front();
      drawList->AddEllipse(toScreen((r.X0 + r.X1) * 0.5f, (r.Y0 + r.Y1) * 0.5f),
                           ImVec2(r.Width() * 0.5f * scale, r.Height() * 0.5f * scale),
                           ink, 0.0f, 0, thickness);
    } else {
      for (const std::vector<Point> &stroke : a.Strokes) {
        std::vector<ImVec2> points;
        for (const Point &p : stroke)
          points.push_back(at(p));
        drawList->AddPolyline(points.data(), static_cast<int>(points.size()),
                              ink, ImDrawFlags_None, thickness);
        // Round joins and ends, as saved, once the line is thick enough to
        // show its corners.
        if (thickness > 2.5f)
          for (const ImVec2 &p : points)
            drawList->AddCircleFilled(p, thickness * 0.5f, ink);
      }
      if (a.Arrow && !a.Strokes.empty() && a.Strokes.front().size() >= 2) {
        const std::vector<Point> &s = a.Strokes.front();
        auto [left, right] = Shapes::ArrowWings(s.front(), s.back(), LineWidth(a));
        const ImVec2 head[] = {at(left), at(s.back()), at(right)};
        drawList->AddPolyline(head, 3, ink, ImDrawFlags_None, thickness);
      }
    }
    break;
  }
  }

  if (selected) {
    if (IsTextMarkup(a.Type)) {
      for (const Rect &r : a.Rects)
        drawList->AddRect(toScreen(r.X0 - 1.0f / scale, r.Y0 - 1.0f / scale),
                          toScreen(r.X1 + 1.0f / scale, r.Y1 + 1.0f / scale),
                          SelectionColor, 0.0f, 0, 2.0f);
    } else {
      const Rect box = AnnotationBounds(a, scale);
      const float pad = 3.0f / scale;
      drawList->AddRect(toScreen(box.X0 - pad, box.Y0 - pad),
                        toScreen(box.X1 + pad, box.Y1 + pad), SelectionColor,
                        2.0f, 0, 1.5f);
    }
  }
}

void DocumentView::DrawAnnotationOutline(ImDrawList *drawList,
                                         const Annotation &a,
                                         const VisiblePage &page, float scale,
                                         ImU32 color) {
  auto toScreen = [&](float x, float y) {
    return ImVec2(page.Min.x + x * scale, page.Min.y + y * scale);
  };
  if (IsTextMarkup(a.Type)) {
    for (const Rect &r : a.Rects)
      drawList->AddRect(ImVec2(toScreen(r.X0, r.Y0).x - 1.0f, toScreen(r.X0, r.Y0).y - 1.0f),
                        ImVec2(toScreen(r.X1, r.Y1).x + 1.0f, toScreen(r.X1, r.Y1).y + 1.0f),
                        color, 0.0f, 0, 2.0f);
    return;
  }
  const Rect box = AnnotationBounds(a, scale);
  const ImVec2 min = toScreen(box.X0, box.Y0), max = toScreen(box.X1, box.Y1);
  drawList->AddRect(ImVec2(min.x - 2.0f, min.y - 2.0f),
                    ImVec2(max.x + 2.0f, max.y + 2.0f), color, 3.0f, 0, 2.0f);
}

void DocumentView::DrawAnnotations(ImDrawList *drawList,
                                   const VisiblePage &page, float scale) {
  // Highlights under everything, so the marks and shapes over them stay
  // clear; notes on top, so they're always there to click.
  Annotation scratch;
  const std::vector<Annotation> &all = m_Annotations.GetAll();
  for (int layer = 0; layer < 3; ++layer)
    for (const Annotation &a : all) {
      if (a.Page != page.Page)
        continue;
      const int wanted = a.Type == AnnotationType::Highlight ? 0
                         : a.Type == AnnotationType::Note    ? 2
                                                             : 1;
      if (wanted != layer)
        continue;
      DrawAnnotation(drawList, Shown(a, scratch), page, scale,
                     a.Id == m_Selected);
    }

  // What's being dragged out
  if (m_Drag && m_Drag->Page == page.Page)
    if (std::optional<Annotation> dragged = DraggedAnnotation(*m_Drag, scale))
      DrawAnnotation(drawList, *dragged, page, scale, false);

  if (m_PendingNote && m_PendingNote->Page == page.Page)
    DrawNote(drawList,
             ImVec2(page.Min.x + m_PendingNote->X * scale,
                    page.Min.y + m_PendingNote->Y * scale),
             m_PendingNote->Color, true);

  // Pointed at in the comments list, or just gone to from it.
  const double now = ImGui::GetTime();
  for (const Annotation &a : all) {
    if (a.Page != page.Page)
      continue;
    if (a.Id == m_ListHovered)
      DrawAnnotationOutline(drawList, Shown(a, scratch), page, scale,
                            ToImColor(a.Color == 0 ? 0x1971C2 : a.Color));
    else if (a.Id == m_Flash && now < m_FlashUntil) {
      // Fading out over its last half second.
      const float alpha = std::min(1.0f, float(m_FlashUntil - now) * 2.0f);
      DrawAnnotationOutline(drawList, Shown(a, scratch), page, scale,
                            IM_COL32(40, 120, 255, int(255 * alpha)));
    }
  }
}

// ---------------------------------------------------------------------------
// What they say, beside the pages

float DocumentView::GetMarginWidth() const {
  if (!m_HasMarginNotes)
    return 0.0f;
  return ImGui::GetFontSize() * (MarginCardEms + MarginGapEms);
}

// The start of text that fits in width, with "..." if it was cut short.
static std::string FitLine(const std::string &text, float width) {
  std::string line = text.substr(0, text.find('\n'));
  if (ImGui::CalcTextSize(line.c_str()).x <= width && line.size() == text.size())
    return line;
  const float dots = ImGui::CalcTextSize("...").x;
  while (!line.empty() &&
         ImGui::CalcTextSize(line.c_str()).x + dots > width) {
    line.pop_back();
    // Never in the middle of a character's bytes.
    while (!line.empty() && (static_cast<unsigned char>(line.back()) & 0xC0) == 0x80)
      line.pop_back();
  }
  return line + "...";
}

void DocumentView::DrawMarginNotes(ImDrawList *drawList, float scale) {
  const float font = ImGui::GetFontSize();
  const float line = ImGui::GetTextLineHeight();
  const float width = font * MarginCardEms;
  const float gap = font * MarginGapEms;
  const float padding = font * 0.45f;
  const float accent = 3.0f;
  // Where text starts inside a card, and how wide it wraps.
  const float textLeft = padding + accent + padding * 0.8f;
  const float wrap = width - textLeft - padding;
  const float maxText = line * MarginCardLines;

  struct Card {
    const Annotation *Note;
    const VisiblePage *Page;
    ImVec2 Anchor;       // Where it points on the page
    std::string Quote;   // A text mark's words, on one line
    float TextHeight = 0;
    bool Clipped = false;
    float Height = 0;
    float Top = 0;       // Where it went
  };
  std::vector<Card> sides[2]; // Left, right
  Annotation scratch;

  for (const VisiblePage &page : m_Visible) {
    const float pageWidth = m_Layout.GetSize(page.Page).Width;
    auto toScreen = [&](float x, float y) {
      return ImVec2(page.Min.x + x * scale, page.Min.y + y * scale);
    };
    for (const Annotation &original : m_Annotations.GetAll()) {
      if (original.Page != page.Page || original.Text.empty())
        continue;
      const Annotation &a = Shown(original, scratch);
      Card card{&original, &page};
      const Rect box = AnnotationBounds(a, scale);
      if (box.X1 <= box.X0 && a.Type != AnnotationType::Note)
        continue;
      // The side nearer its middle, level with its first line (a text
      // mark's), or its middle.
      const int side = (box.X0 + box.X1) * 0.5f < pageWidth * 0.5f ? 0 : 1;
      float y = (box.Y0 + box.Y1) * 0.5f;
      if (IsTextMarkup(a.Type) && !a.Rects.empty()) {
        y = (a.Rects.front().Y0 + a.Rects.front().Y1) * 0.5f;
        if (!a.Quote.empty())
          card.Quote = "\"" + FitLine(a.Quote, wrap - font) + "\"";
      }
      card.Anchor = toScreen(side == 0 ? box.X0 : box.X1, y);
      card.TextHeight =
          ImGui::CalcTextSize(a.Text.c_str(), nullptr, false, wrap).y;
      card.Clipped = card.TextHeight > maxText;
      card.TextHeight = std::min(card.TextHeight, maxText);
      card.Height = padding * 2.0f + card.TextHeight +
                    (card.Quote.empty() ? 0.0f : line);
      sides[side].push_back(std::move(card));
    }
  }

  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const bool windowHovered = ImGui::IsWindowHovered();
  const ImU32 background = IM_COL32(44, 44, 48, 250);
  const ImU32 hoveredBackground = IM_COL32(60, 60, 66, 255);
  const ImU32 border = IM_COL32(255, 255, 255, 36);
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);

  for (int side = 0; side < 2; ++side) {
    std::vector<Card> &cards = sides[side];
    std::sort(cards.begin(), cards.end(), [](const Card &a, const Card &b) {
      return a.Anchor.y < b.Anchor.y;
    });

    // Each card wants its first line level with what it points at. One that
    // would overlap the card above joins it, under it, in the same box.
    struct Group {
      size_t First, End;
      float Top, Bottom;
    };
    std::vector<Group> groups;
    for (size_t i = 0; i < cards.size(); ++i) {
      float top = cards[i].Anchor.y - padding - line * 0.5f -
                  (cards[i].Quote.empty() ? 0.0f : line);
      if (!groups.empty() && top < groups.back().Bottom + padding) {
        Group &group = groups.back();
        cards[i].Top = group.Bottom;
        group.Bottom += cards[i].Height;
        group.End = i + 1;
      } else {
        cards[i].Top = top;
        groups.push_back({i, i + 1, top, top + cards[i].Height});
      }
    }

    for (const Group &group : groups) {
      const VisiblePage &page = *cards[group.First].Page;
      const float x0 = side == 0 ? page.Min.x - gap - width : page.Max.x + gap;
      const float x1 = x0 + width;
      drawList->AddRectFilled(ImVec2(x0 + 2.0f, group.Top + 2.0f),
                              ImVec2(x1 + 2.0f, group.Bottom + 2.0f),
                              IM_COL32(0, 0, 0, 70), 5.0f); // Shadow
      drawList->AddRectFilled(ImVec2(x0, group.Top), ImVec2(x1, group.Bottom),
                              background, 5.0f);

      for (size_t i = group.First; i < group.End; ++i) {
        const Card &card = cards[i];
        const Annotation &a = *card.Note;
        const ImVec2 min(x0, card.Top), max(x1, card.Top + card.Height);
        const bool overCard = windowHovered && mouse.x >= min.x &&
                              mouse.x < max.x && mouse.y >= min.y &&
                              mouse.y < max.y;
        const bool hovered = overCard || m_HoveredAnnotation == a.Id ||
                             m_ListHovered == a.Id;
        if (hovered)
          drawList->AddRectFilled(
              min, max, hoveredBackground, 5.0f,
              (i == group.First ? ImDrawFlags_RoundCornersTop : 0) |
                  (i + 1 == group.End ? ImDrawFlags_RoundCornersBottom : 0) |
                  (i != group.First && i + 1 != group.End
                       ? ImDrawFlags_RoundCornersNone
                       : 0));
        if (i != group.First)
          drawList->AddLine(ImVec2(x0 + padding, min.y),
                            ImVec2(x1 - padding, min.y), border);

        // Its colour down the side.
        drawList->AddRectFilled(ImVec2(x0 + padding, min.y + padding),
                                ImVec2(x0 + padding + accent, max.y - padding),
                                ToImColor(a.Color), 1.5f);
        float y = min.y + padding;
        if (!card.Quote.empty()) {
          drawList->AddText(ImVec2(x0 + textLeft, y), dim, card.Quote.c_str());
          y += line;
        }
        const ImVec4 clip(x0, y, x1, y + card.TextHeight);
        drawList->AddText(ImGui::GetFont(), font, ImVec2(x0 + textLeft, y),
                          text, a.Text.c_str(), nullptr, wrap, &clip);

        // A line from the card to what it's about.
        const float cardY = min.y + padding + line * 0.5f +
                            (card.Quote.empty() ? 0.0f : line);
        const ImVec2 edge(side == 0 ? x1 : x0, cardY);
        drawList->AddLine(card.Anchor, edge,
                          ToImColor(a.Color, hovered ? 230 : 110),
                          hovered ? 2.0f : 1.0f);
        if (a.Type != AnnotationType::Note)
          drawList->AddCircleFilled(card.Anchor, hovered ? 3.5f : 2.5f,
                                    ToImColor(a.Color, 230));

        // What it's about, outlined, while the card is pointed at.
        if (overCard) {
          DrawAnnotationOutline(drawList, Shown(a, scratch), page, scale,
                                ToImColor(a.Color));
          if (card.Clipped) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(font * 24.0f);
            ImGui::TextUnformatted(a.Text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
          }
        }
      }
      drawList->AddRect(ImVec2(x0, group.Top), ImVec2(x1, group.Bottom),
                        border, 5.0f);
    }
  }
}

// ---------------------------------------------------------------------------
// The comments list

void DocumentView::ShowComments() {
  if (!HasDocument())
    return;
  m_ShowSidebar = true;
  m_SidebarTab = SidebarTab::Comments;
}

void DocumentView::ShowAnnotation(uint64_t id) {
  const Annotation *a = m_Annotations.Find(id);
  if (!a)
    return;
  // Going to one means wanting to see it.
  if (!AnnotationsShown())
    ToggleAnnotations();
  ScrollToRect(a->Page, AnnotationBounds(*a, GetScale()));
  m_Flash = id;
  m_FlashUntil = ImGui::GetTime() + 1.5;
  if (IsEditing())
    m_Selected = id;
}

static std::string Lower(std::string text) {
  for (char &c : text)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

void DocumentView::DrawCommentsList(float width) {
  if (m_Flow && HasReview()) {
    DrawFlowComments(width);
    return;
  }
  // The same child window as the page thumbnails, so every tab shares the
  // width the user drags it to.
  ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(40, 40, 44, 255));
  ImGui::BeginChild("##sidebar", ImVec2(width, 0.0f), ImGuiChildFlags_ResizeX);
  ImGui::PopStyleColor();

  ImGui::SetNextItemWidth(-FLT_MIN);
  ImGui::InputTextWithHint("##comment-filter", "Search comments",
                           m_CommentFilter, sizeof(m_CommentFilter));
  const std::string filter = Lower(m_CommentFilter);

  // In page order, top to bottom.
  const float scale = GetScale();
  std::vector<const Annotation *> shown;
  const std::vector<Annotation> &all = m_Annotations.GetAll();
  for (const Annotation &a : all) {
    if (!filter.empty() && Lower(a.Text).find(filter) == std::string::npos &&
        Lower(a.Quote).find(filter) == std::string::npos &&
        Lower(TypeName(a)).find(filter) == std::string::npos)
      continue;
    shown.push_back(&a);
  }
  std::stable_sort(shown.begin(), shown.end(),
                   [&](const Annotation *a, const Annotation *b) {
                     if (a->Page != b->Page)
                       return a->Page < b->Page;
                     const Rect ra = AnnotationBounds(*a, scale);
                     const Rect rb = AnnotationBounds(*b, scale);
                     return ra.Y0 != rb.Y0 ? ra.Y0 < rb.Y0 : ra.X0 < rb.X0;
                   });

  if (shown.empty()) {
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);
    if (!all.empty())
      ImGui::TextDisabled("Nothing matches.");
    else if (m_Annotations.CanEdit())
      ImGui::TextDisabled("No comments yet. Highlights, notes, shapes and "
                          "drawings show up here as you add them.");
    else
      ImGui::TextDisabled("This document has no comments.");
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    return;
  }
  ImGui::TextDisabled("%zu of %zu", shown.size(), all.size());

  const float font = ImGui::GetFontSize();
  const float line = ImGui::GetTextLineHeight();
  const float padding = font * 0.4f;
  const float accent = 3.0f;
  const float textLeft = padding + accent + padding;
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
  const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
  const bool canEdit = m_Annotations.CanEdit();
  uint32_t lastPage = UINT32_MAX;
  static uint64_t s_MenuTarget = 0;

  for (const Annotation *a : shown) {
    if (a->Page != lastPage) {
      lastPage = a->Page;
      char heading[32];
      std::snprintf(heading, sizeof(heading), "Page %u", a->Page + 1);
      ImGui::SeparatorText(heading);
    }
    ImGui::PushID(static_cast<int>(a->Id));
    const float cardWidth = ImGui::GetContentRegionAvail().x;
    const float wrap = std::max(cardWidth - textLeft - padding, font * 4.0f);
    const std::string quote =
        a->Quote.empty() ? std::string()
                         : "\"" + FitLine(a->Quote, wrap) + "\"";
    const std::string body = a->Text.empty() ? "No comment" : a->Text;
    float bodyHeight = ImGui::CalcTextSize(body.c_str(), nullptr, false, wrap).y;
    const bool clipped = bodyHeight > line * ListCardLines;
    bodyHeight = std::min(bodyHeight, line * ListCardLines);
    const float height =
        padding * 2.0f + line + (quote.empty() ? 0.0f : line) + bodyHeight;

    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + cardWidth, min.y + height);
    ImGui::InvisibleButton("##card", ImVec2(cardWidth, height));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered)
      m_ListHovered = a->Id;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
      ShowAnnotation(a->Id);
      if (canEdit && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        OpenEditor(a->Id, ImGui::GetIO().MousePos);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      s_MenuTarget = a->Id;
      ImGui::OpenPopup(CommentMenu);
    }
    if (clipped && hovered) {
      ImGui::BeginTooltip();
      ImGui::PushTextWrapPos(font * 24.0f);
      ImGui::TextUnformatted(a->Text.c_str());
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
    }

    const bool selected = IsEditing() && a->Id == m_Selected;
    draw->AddRectFilled(min, max,
                        selected  ? IM_COL32(45, 75, 120, 255)
                        : hovered ? IM_COL32(60, 60, 66, 255)
                                  : IM_COL32(48, 48, 53, 255),
                        4.0f);
    draw->AddRectFilled(ImVec2(min.x + padding, min.y + padding),
                        ImVec2(min.x + padding + accent, max.y - padding),
                        ToImColor(a->Color), 1.5f);
    float y = min.y + padding;
    // Its kind, with its icon.
    ImFont *iconFont = ImGui::GetFont();
    draw->AddText(iconFont, font, ImVec2(min.x + textLeft, y), dim, TypeIcon(*a));
    draw->AddText(ImVec2(min.x + textLeft + font * 1.4f, y), dim, TypeName(*a));
    y += line;
    if (!quote.empty()) {
      draw->AddText(ImVec2(min.x + textLeft, y), dim, quote.c_str());
      y += line;
    }
    const ImVec4 clip(min.x, y, max.x, y + bodyHeight);
    draw->AddText(ImGui::GetFont(), font, ImVec2(min.x + textLeft, y),
                  a->Text.empty() ? dim : text, body.c_str(), nullptr, wrap,
                  &clip);
    ImGui::PopID();
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
  }

  if (ImGui::BeginPopup(CommentMenu)) {
    const Annotation *target = m_Annotations.Find(s_MenuTarget);
    if (!target) {
      ImGui::CloseCurrentPopup();
    } else {
      if (ImGui::MenuItem("Go To"))
        ShowAnnotation(target->Id);
      if (canEdit && ImGui::MenuItem(target->Text.empty() ? "Add Comment..."
                                                          : "Edit Comment..."))
        OpenEditor(target->Id, ImGui::GetIO().MousePos);
      if (ImGui::MenuItem("Copy Text", nullptr, false, !target->Text.empty()))
        ImGui::SetClipboardText(target->Text.c_str());
      if (canEdit) {
        ImGui::Separator();
        if (ImGui::MenuItem("Delete")) {
          if (m_Selected == target->Id)
            m_Selected = 0;
          m_Annotations.Remove(target->Id);
        }
      }
    }
    ImGui::EndPopup();
  }
  ImGui::EndChild();
}

// ---------------------------------------------------------------------------
// The text editor

void DocumentView::OpenEditor(uint64_t id, ImVec2 screenPos) {
  const Annotation *target =
      id ? m_Annotations.Find(id)
         : (m_PendingNote ? &*m_PendingNote : nullptr);
  if (!target)
    return;
  std::snprintf(m_EditorBuffer, sizeof(m_EditorBuffer), "%s",
                target->Text.c_str());
  m_EditorId = id;
  m_EditorPos = ImVec2(screenPos.x + 12.0f, screenPos.y + 12.0f);
  m_EditorRequested = true;
  m_EditorDelete = false;
  m_Drag.reset();
}

void DocumentView::DrawEditor() {
  // OpenPopup and BeginPopup must share an ID stack, so the popup is opened
  // here, in the document window, rather than in the pages' child window.
  if (m_EditorRequested) {
    ImGui::OpenPopup(EditorPopup);
    m_EditorRequested = false;
    m_EditorOpen = true;
    // Until it's been drawn once, about its size.
    m_EditorSize = ImVec2(ImGui::GetFontSize() * 23.0f, ImGui::GetFontSize() * 13.0f);
  }
  if (!m_EditorOpen)
    return;
  // Where it was opened, but never past the window's edges.
  {
    const ImGuiViewport *viewport = ImGui::GetMainViewport();
    const float margin = ImGui::GetFontSize() * 0.5f;
    ImVec2 pos = m_EditorPos;
    pos.x = std::max(viewport->WorkPos.x + margin,
                     std::min(pos.x, viewport->WorkPos.x + viewport->WorkSize.x -
                                         m_EditorSize.x - margin));
    pos.y = std::max(viewport->WorkPos.y + margin,
                     std::min(pos.y, viewport->WorkPos.y + viewport->WorkSize.y -
                                         m_EditorSize.y - margin));
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
  }

  const Annotation *target =
      m_EditorId ? m_Annotations.Find(m_EditorId)
                 : (m_PendingNote ? &*m_PendingNote : nullptr);

  if (target && ImGui::BeginPopup(EditorPopup)) {
    m_EditorSize = ImGui::GetWindowSize();
    if (target->Type == AnnotationType::Note)
      ImGui::TextUnformatted("Note");
    else
      ImGui::Text("Comment on %s", Lower(TypeName(*target)).c_str());
    if (!target->Quote.empty()) {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22.0f);
      ImGui::TextDisabled("\"%s\"", target->Quote.c_str());
      ImGui::PopTextWrapPos();
    }

    // Its colour, for one that's already there.
    if (m_EditorId && m_Annotations.CanEdit() &&
        (IsTextMarkup(target->Type) || target->Type == AnnotationType::Note) &&
        target->Type != AnnotationType::Redact) {
      const bool ink = target->Type != AnnotationType::Highlight &&
                       target->Type != AnnotationType::Note;
      uint32_t color = target->Color;
      if (Swatches("##editor-color", ink ? std::span<const uint32_t>(InkColors)
                                         : std::span<const uint32_t>(AnnotationColors),
                   target->Color, color)) {
        Annotation changed = *target;
        changed.Color = color;
        m_Annotations.Update(changed);
        target = m_Annotations.Find(m_EditorId);
      }
    }

    if (ImGui::IsWindowAppearing())
      ImGui::SetKeyboardFocusHere();
    ImGui::InputTextMultiline("##text", m_EditorBuffer, sizeof(m_EditorBuffer),
                              ImVec2(ImGui::GetFontSize() * 22.0f,
                                     ImGui::GetTextLineHeight() * 6.0f),
                              ImGuiInputTextFlags_WordWrap);

    bool done = ImGui::Button("Done");
    ImGui::SetItemTooltip("Ctrl+Enter");
    ImGui::SameLine();
    if (ImGui::Button(m_EditorId ? "Delete" : "Cancel")) {
      m_EditorDelete = true;
      done = true;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape))
      done = true;
    if (done)
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  // Closed by a button, a key, or a click elsewhere: keep what was typed.
  if (!target || !ImGui::IsPopupOpen(EditorPopup))
    CloseEditor();
}

void DocumentView::CloseEditor() {
  m_EditorOpen = false;
  std::string text = m_EditorBuffer;
  // Trailing new lines and spaces aren't worth keeping.
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.pop_back();

  if (m_EditorId == 0) {
    // A new note is only kept once it has something in it.
    if (m_PendingNote && !m_EditorDelete && !text.empty()) {
      m_PendingNote->Text = std::move(text);
      const uint64_t id = m_Annotations.Add(Anchored(std::move(*m_PendingNote)));
      if (IsEditing())
        m_Selected = id;
    }
    m_PendingNote.reset();
    return;
  }

  const Annotation *target = m_Annotations.Find(m_EditorId);
  if (!target)
    return;
  if (m_EditorDelete) {
    m_Annotations.Remove(m_EditorId);
    if (m_Selected == m_EditorId)
      m_Selected = 0;
  } else if (target->Text != text) {
    Annotation changed = *target;
    changed.Text = std::move(text);
    m_Annotations.Update(changed);
  }
}

// ---------------------------------------------------------------------------
// Marking while viewing, for documents that keep their own annotations

void DocumentView::AnchorAnnotations(std::vector<DocumentCore::Annotation> &annotations) {
  if (!m_Keeps || !m_Document || annotations.empty())
    return;
  // The document lays text out to find it: rendering waits.
  if (m_Worker) {
    std::unique_lock pause = m_Worker->Pause();
    m_Document->PlaceAnnotations(annotations);
  } else {
    m_Document->PlaceAnnotations(annotations);
  }
}

Annotation DocumentView::Anchored(Annotation annotation) {
  if (!m_Keeps)
    return annotation;
  std::vector<DocumentCore::Annotation> one{annotation};
  AnchorAnnotations(one);
  static_cast<DocumentCore::Annotation &>(annotation) = one.front();
  return annotation;
}

void DocumentView::MarkSelection(AnnotationType type, uint32_t color, bool comment) {
  m_MarkBar = false;
  if (!m_TextSelection || !m_Annotations.CanEdit())
    return;
  TextPoint a = m_TextSelection->Anchor, b = m_TextSelection->Focus;
  if (b < a)
    std::swap(a, b);
  // A mark is on one page: one for each page the words are on.
  std::vector<DocumentCore::Annotation> marks;
  for (uint32_t page = a.Page; page <= b.Page; ++page) {
    int first = 0, last = 0;
    if (!SelectionOn(page, first, last))
      continue;
    DocumentCore::Annotation mark;
    mark.Type = type;
    mark.Page = page;
    mark.Color = color;
    mark.Rects = TextSelection::LineRects(m_Text[page].Words, first, last);
    mark.Quote = TextSelection::JoinText(m_Text[page].Words, first, last);
    if (!mark.Rects.empty())
      marks.push_back(std::move(mark));
  }
  AnchorAnnotations(marks);
  std::vector<Annotation> added;
  for (DocumentCore::Annotation &mark : marks) {
    Annotation item;
    static_cast<DocumentCore::Annotation &>(item) = std::move(mark);
    added.push_back(std::move(item));
  }
  const std::vector<uint64_t> ids = m_Annotations.AddAll(std::move(added));
  m_TextSelection.reset();
  if (!AnnotationsShown())
    ToggleAnnotations();
  // With a note: what it says, typed now, on the first part.
  if (comment && !ids.empty())
    OpenEditor(ids.front(), ImVec2(m_MarkBarPos.x, m_MarkBarPos.y));
}

void DocumentView::DrawMarkBar() {
  if (!m_MarkBar)
    return;
  if (!m_TextSelection || !CanMarkWhileViewing() || m_EditorOpen) {
    m_MarkBar = false;
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    m_MarkBar = false;
    m_TextSelection.reset();
    return;
  }
  // Beside the selection, but never past the window's edges.
  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  const float margin = ImGui::GetFontSize() * 0.5f;
  ImVec2 pos = m_MarkBarPos;
  pos.x = std::max(viewport->WorkPos.x + margin,
                   std::min(pos.x, viewport->WorkPos.x + viewport->WorkSize.x -
                                       m_MarkBarSize.x - margin));
  pos.y = std::max(viewport->WorkPos.y + margin,
                   std::min(pos.y, viewport->WorkPos.y + viewport->WorkSize.y -
                                       m_MarkBarSize.y - margin));
  ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 5.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
  if (ImGui::Begin("##mark-bar", nullptr, flags)) {
    m_MarkBarSize = ImGui::GetWindowSize();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
    uint32_t color = m_Color;
    if (Swatches("##highlight", AnnotationColors, m_Color, color)) {
      SetColor(color);
      m_Color = color;
      MarkSelection(AnnotationType::Highlight, color, false);
    }
    ImGui::SetItemTooltip("Highlight in this colour");
    const struct {
      const char *Icon;
      const char *Tip;
      AnnotationType Type;
    } lines[] = {{Icons::Underline, "Underline", AnnotationType::Underline},
                 {Icons::Strikethrough, "Strike out", AnnotationType::StrikeOut},
                 {Icons::SpellCheck2, "Squiggly line under it",
                  AnnotationType::Squiggly}};
    for (const auto &line : lines) {
      ImGui::SameLine(0.0f, 6.0f);
      if (m_MarkBar && Widgets::IconButton(line.Icon, line.Tip))
        MarkSelection(line.Type, m_InkColor, false);
    }
    ImGui::SameLine(0.0f, 6.0f);
    if (m_MarkBar &&
        Widgets::IconButton(Icons::StickyNote, "Highlight it and write a note"))
      MarkSelection(AnnotationType::Highlight, m_Color, true);
    ImGui::SameLine(0.0f, 6.0f);
    if (m_MarkBar && Widgets::IconButton(Icons::FileText, "Copy (Ctrl+C)")) {
      CopySelection();
      m_MarkBar = false;
    }
    ImGui::PopStyleVar();
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
}

void DocumentView::SaveKeptAnnotations() {
  // While viewing, a document that keeps its own annotations saves them as
  // soon as they change; while editing, they're saved with the document.
  if (!m_Keeps || IsEditing() || !m_Document || !m_Annotations.CanEdit() ||
      m_Annotations.GetRevision() == m_KeptSaved)
    return;
  m_KeptSaved = m_Annotations.GetRevision();
  const std::vector<DocumentCore::Annotation> annotations =
      m_Annotations.GetForSaving();
  std::string error;
  bool saved;
  if (m_Worker) {
    std::unique_lock pause = m_Worker->Pause();
    saved = m_Document->SaveAnnotations(annotations, error);
  } else {
    saved = m_Document->SaveAnnotations(annotations, error);
  }
  m_Annotations.SetError(saved ? std::string() : error);
  if (saved)
    m_Annotations.MarkSaved();
}

} // namespace Sepia
