// Shapes on slides, while editing a presentation: picked up by their edges
// or insides, moved, turned, resized, drawn, copied, reordered and deleted,
// each as one edit of the document and one undo step. The document draws
// them; the view shows what's chosen and where a drag will put it. A click
// on a shape's text goes to the text instead (DocumentViewFlow.cpp).
#include "Sepia/View/DocumentView.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Sepia {

using DocumentCore::Rect;
using DocumentCore::ShapeOrder;
using DocumentCore::SlideShape;

static const char *ShapeMenu = "##shape-menu";
static const ImU32 ShapeOutline = IM_COL32(40, 120, 255, 255);
static const ImU32 ShapeFaint = IM_COL32(40, 120, 255, 110);
static constexpr float ShapeHandle = 8.0f;  // Screen pixels
static constexpr float EdgeSlop = 5.0f;     // Either side of an edge
static constexpr float TurnDistance = 24.0f; // The turning handle, above
static constexpr float MinShape = 4.0f;     // Points
static constexpr int TurnHandle = 8;        // After the eight round the box

static ImVec2 Turned(ImVec2 p, ImVec2 about, float degrees) {
  const float a = degrees * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
  const float x = p.x - about.x, y = p.y - about.y;
  return ImVec2(about.x + x * c - y * s, about.y + x * s + y * c);
}

static ImVec2 Middle(const Rect &r) { return ImVec2((r.X0 + r.X1) * 0.5f, (r.Y0 + r.Y1) * 0.5f); }

// A line's ends, on the page.
static void EndsOf(const SlideShape &s, ImVec2 &from, ImVec2 &to) {
  from = ImVec2(s.FlipH ? s.Box.X1 : s.Box.X0, s.FlipV ? s.Box.Y1 : s.Box.Y0);
  to = ImVec2(s.FlipH ? s.Box.X0 : s.Box.X1, s.FlipV ? s.Box.Y0 : s.Box.Y1);
  from = Turned(from, Middle(s.Box), s.Rotation);
  to = Turned(to, Middle(s.Box), s.Rotation);
}

static void SetEnds(SlideShape &s, ImVec2 from, ImVec2 to) {
  s.Box = {std::min(from.x, to.x), std::min(from.y, to.y), std::max(from.x, to.x), std::max(from.y, to.y)};
  s.FlipH = to.x < from.x;
  s.FlipV = to.y < from.y;
  s.Rotation = 0.0f;
}

// Handle k of a box: 0 top left, then clockwise by corners and middles;
// where it is in the box, 0 to 1.
static ImVec2 HandleShare(int k) {
  static const ImVec2 at[8] = {{0, 0}, {0.5f, 0}, {1, 0}, {1, 0.5f}, {1, 1}, {0.5f, 1}, {0, 1}, {0, 0.5f}};
  return at[k];
}

static float DistanceTo(ImVec2 p, ImVec2 a, ImVec2 b) {
  const ImVec2 d(b.x - a.x, b.y - a.y);
  const float length = d.x * d.x + d.y * d.y;
  const float t = length > 0 ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / length, 0.0f, 1.0f) : 0.0f;
  return std::hypot(p.x - a.x - d.x * t, p.y - a.y - d.y * t);
}

// ---------------------------------------------------------------------------
// What's there

DocumentCore::ISlideShapes *DocumentView::SlideShapes() const {
  return HasSlides() && m_Editable && IsWriting() ? m_Editable->AsSlideShapes() : nullptr;
}

const std::vector<SlideShape> &DocumentView::ShapesOn(uint32_t page) {
  if (m_ShapesVersion != m_ContentVersion) {
    m_Shapes.clear();
    m_ShapesVersion = m_ContentVersion;
  }
  auto it = m_Shapes.find(page);
  if (it == m_Shapes.end()) {
    std::vector<SlideShape> shapes;
    if (DocumentCore::ISlideShapes *slides = SlideShapes(); slides && m_Worker && page < GetPageCount()) {
      std::unique_lock pause = m_Worker->Pause();
      slides->GetShapes(page, shapes);
    }
    it = m_Shapes.emplace(page, std::move(shapes)).first;
    // What was chosen is only known by its number: gone when there are
    // more or fewer (undoing).
    if (m_ShapeChoice && m_ShapeChoice->Page == page && m_ShapeChoice->Count != it->second.size())
      m_ShapeChoice.reset();
  }
  return it->second;
}

void DocumentView::ChooseShapes(uint32_t page, std::vector<uint32_t> items) {
  m_ShapeChoice.reset();
  const size_t count = ShapesOn(page).size();
  std::erase_if(items, [&](uint32_t i) { return i >= count; });
  std::sort(items.begin(), items.end());
  if (items.empty())
    return;
  m_ShapeChoice = ShapeChoice{page, std::move(items), count};
  m_ChosenStyleShown = false;
  if (m_FlowCursor) {
    m_FlowCursor.reset();
    FlowCaretChanged();
  }
}

std::vector<SlideShape> DocumentView::ChosenShapes() {
  std::vector<SlideShape> out;
  if (m_Grid) {
    // What's over a sheet's cells, as far as the tools go by it.
    using DocumentCore::GridObject;
    for (const GridObject &o : m_Grid->GetChosenObjects()) {
      SlideShape s;
      s.Type = o.Type == GridObject::Line ? SlideShape::Line : o.Type == GridObject::Chart ? SlideShape::Chart : SlideShape::Shape;
      s.Index = o.Id;
      s.Look = o.Look;
      s.CanFill = o.CanFill, s.CanOutline = o.CanOutline, s.CanType = o.CanType, s.Turns = o.Turns;
      out.push_back(std::move(s));
    }
    return out;
  }
  if (!m_ShapeChoice)
    return out;
  const uint32_t page = m_ShapeChoice->Page;
  const std::vector<SlideShape> &shapes = ShapesOn(page);
  if (m_ShapeChoice) // Still there
    for (uint32_t i : m_ShapeChoice->Items)
      out.push_back(shapes[i]);
  return out;
}

DocumentView::ShapeHit DocumentView::ShapeAt(const PagePoint &at, float scale) {
  const std::vector<SlideShape> &shapes = ShapesOn(at.Page);
  const float slop = EdgeSlop / scale;
  ShapeHit empty; // A text box with nothing there: only if nothing's under it
  for (size_t k = shapes.size(); k-- > 0;) {
    const SlideShape &s = shapes[k];
    if (s.Type == SlideShape::Line) {
      ImVec2 a, b;
      EndsOf(s, a, b);
      if (DistanceTo(at.Point, a, b) <= slop)
        return {static_cast<int>(k), false};
      continue;
    }
    const ImVec2 p = Turned(at.Point, Middle(s.Box), -s.Rotation);
    if (p.x < s.Box.X0 - slop || p.x > s.Box.X1 + slop || p.y < s.Box.Y0 - slop || p.y > s.Box.Y1 + slop)
      continue;
    // Small shapes keep an inside.
    const float edgeX = std::min(slop, s.Box.Width() * 0.2f), edgeY = std::min(slop, s.Box.Height() * 0.2f);
    const bool edge = p.x < s.Box.X0 + edgeX || p.x > s.Box.X1 - edgeX || p.y < s.Box.Y0 + edgeY || p.y > s.Box.Y1 - edgeY;
    if (edge)
      return {static_cast<int>(k), false};
    for (const Rect &r : s.TextAreas)
      if (r.Contains(at.Point.x, at.Point.y))
        return {static_cast<int>(k), true};
    if (s.TypesAnywhere) {
      if (empty.Index < 0)
        empty = {static_cast<int>(k), true};
    } else if (s.Solid) {
      return {static_cast<int>(k), false};
    }
  }
  return empty;
}

// The chosen shape's handle under the mouse, or -1. A line has one at each
// end (0 and 1).
int DocumentView::ShapeHandleAt(ImVec2 mouse, float scale) {
  const std::vector<SlideShape> chosen = ChosenShapes();
  const VisiblePage *page = chosen.size() == 1 ? FindVisible(m_ShapeChoice->Page) : nullptr;
  if (!page)
    return -1;
  auto near = [&](ImVec2 at) {
    return std::fabs(mouse.x - page->Min.x - at.x * scale) <= ShapeHandle &&
           std::fabs(mouse.y - page->Min.y - at.y * scale) <= ShapeHandle;
  };
  const SlideShape &s = chosen[0];
  if (s.Type == SlideShape::Line) {
    ImVec2 a, b;
    EndsOf(s, a, b);
    return near(b) ? 1 : near(a) ? 0 : -1;
  }
  if (s.Turns && near(Turned(ImVec2((s.Box.X0 + s.Box.X1) * 0.5f, s.Box.Y0 - TurnDistance / scale), Middle(s.Box), s.Rotation)))
    return TurnHandle;
  // Corners over the middles of small shapes' sides.
  for (int k : {4, 2, 6, 0, 3, 5, 1, 7}) {
    const ImVec2 share = HandleShare(k);
    if (near(Turned(ImVec2(s.Box.X0 + s.Box.Width() * share.x, s.Box.Y0 + s.Box.Height() * share.y), Middle(s.Box), s.Rotation)))
      return k;
  }
  return -1;
}

// ---------------------------------------------------------------------------
// Edits

void DocumentView::FormatChosenText(const FormatFunction &edit) {
  if (!m_ShapeChoice)
    return;
  const ShapeChoice choice = *m_ShapeChoice;
  EditShapes(choice.Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
    return slides.FormatText(choice.Page, choice.Items, edit, error);
  });
}

bool DocumentView::ShowChosenStyle() {
  const std::vector<SlideShape> chosen = ChosenShapes();
  const auto text = std::find_if(chosen.begin(), chosen.end(), [](const SlideShape &s) { return s.CanFormatText; });
  if (text == chosen.end() || !m_Flow || !m_Worker)
    return false;
  if (!m_ChosenStyleShown || m_ChosenStyleVersion != m_ContentVersion) {
    std::unique_lock pause = m_Worker->Pause();
    m_FlowStyle = m_Flow->StyleAt(text->TextStart);
    m_ChosenStyleShown = true;
    m_ChosenStyleVersion = m_ContentVersion;
  }
  return true;
}

void DocumentView::SetShapeLook(const DocumentCore::ShapeLook &look) {
  if (m_Grid)
    return m_Grid->SetObjectLook(look);
  if (!m_ShapeChoice)
    return;
  const ShapeChoice choice = *m_ShapeChoice;
  EditShapes(choice.Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
    return slides.SetLook(choice.Page, choice.Items, look, error);
  });
}

const std::vector<uint32_t> &DocumentView::SlideColors() {
  if (m_Grid)
    return m_Grid->GetThemeColours();
  DocumentCore::ISlideShapes *slides = SlideShapes();
  if (!slides || !m_Worker) {
    m_SlideColors.clear();
    m_SlideColorsPage = ~0u;
  } else if (m_SlideColorsPage != m_CurrentPage || m_SlideColorsVersion != m_ContentVersion) {
    std::unique_lock pause = m_Worker->Pause();
    m_SlideColors = slides->GetThemeColors(m_CurrentPage);
    m_SlideColorsPage = m_CurrentPage;
    m_SlideColorsVersion = m_ContentVersion;
  }
  return m_SlideColors;
}

bool DocumentView::EditShapes(uint32_t page, const ShapeFunction &edit) {
  if (!SlideShapes())
    return false;
  const bool ok = FlowEdit([&](DocumentCore::IFlowText &, bool &, std::string &error) {
    return edit(*m_Editable->AsSlideShapes(), error);
  });
  // Shown where it is now straight away, not where it was.
  if (ok && m_Cache)
    m_Cache->RenderNow(page);
  return ok;
}

void DocumentView::PlaceShapes(const std::vector<SlideShape> &shapes, bool join) {
  if (!m_ShapeChoice || shapes.empty())
    return;
  EditShapes(m_ShapeChoice->Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
    return slides.PlaceShapes(m_ShapeChoice->Page, shapes, join, error);
  });
}

void DocumentView::RemoveChosenShapes() {
  if (m_Grid)
    return m_Grid->RemoveObjects();
  if (!m_ShapeChoice)
    return;
  const ShapeChoice choice = *m_ShapeChoice;
  m_ShapeChoice.reset();
  EditShapes(choice.Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
    return slides.RemoveShapes(choice.Page, choice.Items, error);
  });
}

void DocumentView::DuplicateChosenShapes() {
  if (m_Grid)
    return m_Grid->DuplicateObjects();
  if (!m_ShapeChoice)
    return;
  const ShapeChoice choice = *m_ShapeChoice;
  std::vector<uint32_t> copies;
  if (EditShapes(choice.Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
        return slides.DuplicateShapes(choice.Page, choice.Items, copies, error);
      }))
    ChooseShapes(choice.Page, copies);
}

void DocumentView::OrderChosenShapes(ShapeOrder order) {
  if (m_Grid)
    return m_Grid->OrderObjects(order);
  if (!m_ShapeChoice)
    return;
  const uint32_t page = m_ShapeChoice->Page;
  std::vector<uint32_t> items = m_ShapeChoice->Items;
  if (EditShapes(page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
        return slides.OrderShapes(page, items, order, error);
      }))
    ChooseShapes(page, items);
}

void DocumentView::TurnChosenShapes(float degrees) {
  if (m_Grid)
    return m_Grid->TurnObjects(degrees);
  std::vector<SlideShape> shapes = ChosenShapes();
  std::erase_if(shapes, [](const SlideShape &s) { return !s.Turns; });
  for (SlideShape &s : shapes)
    s.Rotation = std::fmod(s.Rotation + degrees + 360.0f, 360.0f);
  PlaceShapes(shapes, false);
}

void DocumentView::TypeInShape(uint32_t page, uint32_t item) {
  const std::vector<SlideShape> &shapes = ShapesOn(page);
  if (item >= shapes.size() || !shapes[item].CanType)
    return;
  const DocumentCore::TextPosition at = shapes[item].TextEnd;
  m_ShapeChoice.reset();
  m_FlowCursor = FlowCursor{at, at};
  FlowCaretChanged();
}

int DocumentView::TypedShape() {
  if (!SlideShapes() || !m_FlowCursor || !m_FlowCaretValid)
    return -1;
  const ImVec2 caret = Middle(m_FlowCaretRect);
  const std::vector<SlideShape> &shapes = ShapesOn(m_FlowCaretPage);
  int found = -1;
  for (size_t k = shapes.size(); k-- > 0;) {
    const SlideShape &s = shapes[k];
    const ImVec2 p = Turned(caret, Middle(s.Box), -s.Rotation);
    // The one whose text ends in this paragraph, or the front one there.
    if (s.CanType && s.TextEnd.Paragraph == m_FlowCursor->Caret.Paragraph)
      return static_cast<int>(k);
    if (found < 0 && (s.CanType || !s.TextAreas.empty()) && s.Box.Contains(p.x, p.y))
      found = static_cast<int>(k);
  }
  return found;
}

bool DocumentView::ChooseTypedShape() {
  const int typed = TypedShape();
  if (typed < 0)
    return false;
  ChooseShapes(m_FlowCaretPage, {static_cast<uint32_t>(typed)});
  return true;
}

void DocumentView::DrawNewShape(const std::string &outline) {
  if (m_Grid)
    return m_Grid->DrawNewObject(outline);
  m_ShapeChoice.reset();
  m_NewShape = m_NewShape == outline ? std::string() : outline;
}

void DocumentView::AddDrawnShape(const ShapeDrag &drag, bool moved) {
  DocumentCore::NewSlideShape shape;
  shape.Outline = m_NewShape;
  m_NewShape.clear();
  const bool line = shape.Outline == "line" || shape.Outline == "arrow", text = shape.Outline == "text";
  ImVec2 to = drag.Current;
  if (!moved) // A click: an ordinary size from there
    to = ImVec2(drag.Start.x + (text ? 200.0f : line ? 144.0f : 108.0f), drag.Start.y + (text || line ? 0.0f : 72.0f));
  SlideShape placed;
  SetEnds(placed, drag.Start, to);
  shape.Box = placed.Box;
  if (line) {
    shape.FlipH = placed.FlipH;
    shape.FlipV = placed.FlipV;
  } else if (text) {
    // As tall as a line of its text (18 points), and room to type in.
    shape.Box.X1 = std::max(shape.Box.X1, shape.Box.X0 + 36.0f);
    shape.Box.Y1 = shape.Box.Y0 + 29.08f;
  } else {
    shape.Box.X1 = std::max(shape.Box.X1, shape.Box.X0 + MinShape);
    shape.Box.Y1 = std::max(shape.Box.Y1, shape.Box.Y0 + MinShape);
  }
  uint32_t index = 0;
  if (!EditShapes(drag.Page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
        return slides.AddShape(drag.Page, shape, index, error);
      }))
    return;
  if (text)
    TypeInShape(drag.Page, index);
  else
    ChooseShapes(drag.Page, {index});
}

void DocumentView::AddSlidePicture(const std::filesystem::path &file) {
  const uint32_t page = m_CurrentPage;
  const DocumentCore::PageSize size = m_Layout.GetSize(page);
  uint32_t index = 0;
  if (EditShapes(page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
        return slides.AddPicture(page, {size.Width * 0.5f, size.Height * 0.5f}, file, index, error);
      }))
    ChooseShapes(page, {index});
}

void DocumentView::AddSlideTable(uint32_t rows, uint32_t columns) {
  const uint32_t page = m_CurrentPage;
  uint32_t index = 0;
  if (!EditShapes(page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
        return slides.AddTable(page, rows, columns, index, error);
      }))
    return;
  // In its first cell, to be filled in.
  const std::vector<SlideShape> &shapes = ShapesOn(page);
  if (index >= shapes.size() || !shapes[index].CanFormatText)
    return;
  const DocumentCore::TextPosition at = shapes[index].TextStart;
  m_ShapeChoice.reset();
  m_FlowCursor = FlowCursor{at, at};
  FlowCaretChanged();
  m_Section = ToolbarSection::Table;
}

void DocumentView::AddSlideChart(DocumentCore::ChartType type) {
  const uint32_t page = m_CurrentPage;
  uint32_t index = 0;
  if (EditShapes(page, [&](DocumentCore::ISlideShapes &slides, std::string &error) {
        return slides.AddChart(page, type, index, error);
      })) {
    ChooseShapes(page, {index});
    UpdateSlideChart();
    m_Section = ToolbarSection::Picture;
  }
}

void DocumentView::UpdateSlideChart() {
  if (!HasSlides())
    return;
  const std::vector<SlideShape> chosen = ChosenShapes();
  if (chosen.size() != 1 || chosen[0].Type != SlideShape::Chart || !m_Worker) {
    m_FlowChart.reset();
    m_SlideChart.reset();
    return;
  }
  const std::tuple now{m_ShapeChoice->Page, chosen[0].Index, m_ContentVersion};
  if (m_SlideChart == now)
    return;
  m_SlideChart = now;
  DocumentCore::ChartData data;
  std::unique_lock pause = m_Worker->Pause();
  if (SlideShapes()->GetChart(m_ShapeChoice->Page, chosen[0].Index, data)) {
    std::snprintf(m_ChartTitle, sizeof m_ChartTitle, "%s", data.Title.c_str());
    m_FlowChart = std::move(data);
  } else {
    m_FlowChart.reset(); // A newer kind that can only be looked at
  }
}

// ---------------------------------------------------------------------------
// Dragging

// What a drag makes of the shapes it started with.
std::vector<SlideShape> DocumentView::DraggedShapes(const ShapeDrag &drag) const {
  std::vector<SlideShape> shapes = drag.Shapes;
  const bool shift = ImGui::GetIO().KeyShift;
  ImVec2 by(drag.Current.x - drag.Start.x, drag.Current.y - drag.Start.y);
  if (drag.Type == ShapeDrag::Move) {
    if (shift) // Along one way only
      (std::fabs(by.x) > std::fabs(by.y) ? by.y : by.x) = 0.0f;
    for (SlideShape &s : shapes)
      s.Box = {s.Box.X0 + by.x, s.Box.Y0 + by.y, s.Box.X1 + by.x, s.Box.Y1 + by.y};
    return shapes;
  }
  if (shapes.empty())
    return shapes;
  SlideShape &s = shapes[0];
  if (drag.Type == ShapeDrag::End) {
    ImVec2 ends[2];
    EndsOf(s, ends[0], ends[1]);
    ImVec2 &end = ends[drag.Handle];
    const ImVec2 other = ends[1 - drag.Handle];
    end = ImVec2(end.x + by.x, end.y + by.y);
    if (shift)
      end = Steadied(other, end);
    SetEnds(s, ends[0], ends[1]);
    return shapes;
  }
  const ImVec2 middle = Middle(s.Box);
  if (drag.Type == ShapeDrag::Turn) {
    float degrees = std::atan2(drag.Current.y - middle.y, drag.Current.x - middle.x) * 180.0f / 3.14159265f + 90.0f;
    degrees = std::fmod(degrees + 360.0f, 360.0f);
    // In steps with Shift, and easily back to straight.
    if (shift)
      degrees = std::round(degrees / 15.0f) * 15.0f;
    else if (const float square = std::round(degrees / 90.0f) * 90.0f; std::fabs(degrees - square) < 2.0f)
      degrees = square;
    s.Rotation = std::fmod(degrees, 360.0f);
    return shapes;
  }

  // Resize: in the shape's own directions, the opposite side staying where
  // it is on the page.
  by = Turned(by, ImVec2(0, 0), -s.Rotation);
  const ImVec2 share = HandleShare(drag.Handle);
  const float w = s.Box.Width(), h = s.Box.Height();
  float nw = w, nh = h;
  if (share.x != 0.5f)
    nw = std::max(MinShape, w + (share.x > 0.5f ? by.x : -by.x));
  if (share.y != 0.5f)
    nh = std::max(MinShape, h + (share.y > 0.5f ? by.y : -by.y));
  const bool corner = share.x != 0.5f && share.y != 0.5f;
  if (corner && s.KeepsRatio != shift && w > 0 && h > 0) {
    const float grow = std::max(nw / w, nh / h);
    nw = w * grow;
    nh = h * grow;
  }
  const ImVec2 fixed(1.0f - share.x, 1.0f - share.y);
  auto stays = [&](float bw, float bh) { // The fixed point, from the middle
    return Turned(ImVec2((fixed.x - 0.5f) * bw, (fixed.y - 0.5f) * bh), ImVec2(0, 0), s.Rotation);
  };
  const ImVec2 was = stays(w, h), now = stays(nw, nh);
  const ImVec2 centre(middle.x + was.x - now.x, middle.y + was.y - now.y);
  s.Box = {centre.x - nw * 0.5f, centre.y - nh * 0.5f, centre.x + nw * 0.5f, centre.y + nh * 0.5f};
  return shapes;
}

// to, turned about from to the nearest 45 degrees.
ImVec2 DocumentView::Steadied(ImVec2 from, ImVec2 to) {
  const float length = std::hypot(to.x - from.x, to.y - from.y);
  const float step = 3.14159265f / 4.0f;
  const float angle = std::round(std::atan2(to.y - from.y, to.x - from.x) / step) * step;
  return ImVec2(from.x + std::cos(angle) * length, from.y + std::sin(angle) * length);
}

void DocumentView::FinishShapeDrag(const ShapeDrag &drag, float scale) {
  const bool moved = std::hypot(drag.Current.x - drag.Start.x, drag.Current.y - drag.Start.y) * scale >= 3.0f;
  if (drag.Type == ShapeDrag::New) {
    AddDrawnShape(drag, moved);
    return;
  }
  if (drag.Type == ShapeDrag::Band) {
    // Everything wholly inside.
    SlideShape band;
    SetEnds(band, drag.Start, drag.Current);
    std::vector<uint32_t> in;
    if (moved)
      for (const SlideShape &s : ShapesOn(drag.Page))
        if (s.Box.X0 >= band.Box.X0 && s.Box.X1 <= band.Box.X1 && s.Box.Y0 >= band.Box.Y0 && s.Box.Y1 <= band.Box.Y1)
          in.push_back(s.Index);
    ChooseShapes(drag.Page, in);
    return;
  }
  if (moved)
    PlaceShapes(DraggedShapes(drag), false);
}

// ---------------------------------------------------------------------------
// Input

// True when the mouse is the shapes' this frame, not the text's.
bool DocumentView::HandleShapeInput(const std::optional<PagePoint> &under, float scale) {
  if (!SlideShapes() || m_FlowSelecting)
    return false;
  ImGuiIO &io = ImGui::GetIO();
  if (m_ShapeDrag) {
    if (const VisiblePage *page = FindVisible(m_ShapeDrag->Page)) {
      m_ShapeDrag->Current = ImVec2((io.MousePos.x - page->Min.x) / scale, (io.MousePos.y - page->Min.y) / scale);
      if (m_ShapeDrag->Type == ShapeDrag::New && io.KeyShift) {
        // A square, a circle, a straight line.
        ImVec2 &to = m_ShapeDrag->Current;
        const ImVec2 from = m_ShapeDrag->Start;
        if (m_NewShape == "line" || m_NewShape == "arrow") {
          to = Steadied(from, to);
        } else {
          const float side = std::max(std::fabs(to.x - from.x), std::fabs(to.y - from.y));
          to = ImVec2(from.x + std::copysign(side, to.x - from.x), from.y + std::copysign(side, to.y - from.y));
        }
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      m_ShapeDrag.reset();
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      const ShapeDrag drag = *m_ShapeDrag;
      m_ShapeDrag.reset();
      FinishShapeDrag(drag, scale);
    }
    return true;
  }
  if (!under) {
    m_HoveredShape = -1;
    return false;
  }
  const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  auto drag = [&](ShapeDrag::Kind type, int handle = -1) {
    m_ShapeDrag = ShapeDrag{type, under->Page, under->Point, under->Point, handle, {}};
    if (type != ShapeDrag::New && type != ShapeDrag::Band)
      m_ShapeDrag->Shapes = ChosenShapes();
  };
  if (!m_NewShape.empty()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (clicked)
      drag(ShapeDrag::New);
    return true;
  }

  if (const int handle = ShapeHandleAt(io.MousePos, scale); handle >= 0) {
    const SlideShape s = ChosenShapes()[0];
    if (s.Type == SlideShape::Line || handle == TurnHandle) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    } else {
      // The cursor along the way it goes, turned with the shape.
      static const ImGuiMouseCursor cursors[4] = {ImGuiMouseCursor_ResizeNWSE, ImGuiMouseCursor_ResizeNS,
                                                  ImGuiMouseCursor_ResizeNESW, ImGuiMouseCursor_ResizeEW};
      ImGui::SetMouseCursor(cursors[(handle + static_cast<int>(std::round(s.Rotation / 45.0f))) % 4]);
    }
    if (clicked) {
      drag(s.Type == SlideShape::Line ? ShapeDrag::End : handle == TurnHandle ? ShapeDrag::Turn : ShapeDrag::Resize, handle);
      m_ShapeDrag->Page = m_ShapeChoice->Page;
      if (const VisiblePage *page = FindVisible(m_ShapeDrag->Page))
        m_ShapeDrag->Start = m_ShapeDrag->Current =
            ImVec2((io.MousePos.x - page->Min.x) / scale, (io.MousePos.y - page->Min.y) / scale);
    }
    return true;
  }

  const ShapeHit hit = ShapeAt(*under, scale);
  m_HoveredShape = hit.Index;
  m_HoveredShapePage = under->Page;
  const bool right = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
  const bool chosen = hit.Index >= 0 && m_ShapeChoice && m_ShapeChoice->Page == under->Page &&
                      std::count(m_ShapeChoice->Items.begin(), m_ShapeChoice->Items.end(), static_cast<uint32_t>(hit.Index));
  // On text: typing's, unless shapes are being added to those chosen.
  if (hit.OnText && !(io.KeyShift && m_ShapeChoice)) {
    if (clicked || right)
      m_ShapeChoice.reset();
    return false;
  }
  if (hit.Index < 0) {
    if (clicked || right) {
      ChooseShapes(under->Page, {});
      if (m_FlowCursor) {
        m_FlowCursor.reset();
        FlowCaretChanged();
      }
    }
    if (clicked)
      drag(ShapeDrag::Band);
    return true;
  }
  const uint32_t item = static_cast<uint32_t>(hit.Index);
  ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  if (clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ShapesOn(under->Page)[item].CanType) {
    TypeInShape(under->Page, item);
  } else if (clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
             ShapesOn(under->Page)[item].Type == SlideShape::Chart) {
    ChooseShapes(under->Page, {item});
    UpdateSlideChart();
    OpenChartEditor();
  } else if (clicked && io.KeyShift) {
    std::vector<uint32_t> items;
    if (m_ShapeChoice && m_ShapeChoice->Page == under->Page)
      items = m_ShapeChoice->Items;
    if (chosen)
      std::erase(items, item);
    else
      items.push_back(item);
    ChooseShapes(under->Page, items);
  } else if (clicked || right) {
    if (!chosen)
      ChooseShapes(under->Page, {item});
    if (right)
      ImGui::OpenPopup(ShapeMenu);
    else
      drag(ShapeDrag::Move);
  }
  return true;
}

// Keys for the chosen shapes; those for typing are the text's.
void DocumentView::HandleShapeKeys() {
  if (!SlideShapes() || m_EditorOpen || ImGui::GetIO().WantTextInput ||
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
    return;
  if (!m_NewShape.empty() && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !m_ShapeDrag) {
    m_NewShape.clear();
    return;
  }
  if (!m_ShapeChoice || m_ShapeDrag)
    return;
  ImGuiIO &io = ImGui::GetIO();
  const std::vector<SlideShape> chosen = ChosenShapes();
  if (chosen.empty())
    return;
  auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    m_ShapeChoice.reset();
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
    RemoveChosenShapes();
    return;
  }
  if (io.KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_RightBracket, false) || ImGui::IsKeyPressed(ImGuiKey_LeftBracket, false))) {
    const bool up = ImGui::IsKeyPressed(ImGuiKey_RightBracket, false);
    OrderChosenShapes(up ? (io.KeyShift ? ShapeOrder::ToFront : ShapeOrder::Forward)
                         : (io.KeyShift ? ShapeOrder::ToBack : ShapeOrder::Backward));
    return;
  }
  // Text's keys, for all the text in them.
  if (io.KeyCtrl && !io.KeyShift && ShowChosenStyle()) {
    using DocumentCore::TextFormat;
    TextFormat f;
    if (ImGui::IsKeyPressed(ImGuiKey_B, false)) {
      f.Set = TextFormat::SetBold;
      f.Bold = !m_FlowStyle.Bold;
    } else if (ImGui::IsKeyPressed(ImGuiKey_I, false)) {
      f.Set = TextFormat::SetItalic;
      f.Italic = !m_FlowStyle.Italic;
    } else if (ImGui::IsKeyPressed(ImGuiKey_U, false)) {
      f.Set = TextFormat::SetUnderline;
      f.Underline = !m_FlowStyle.Underline;
    }
    if (f.Set) {
      FlowFormat(f);
      return;
    }
  }
  // The arrows nudge: by a point with Ctrl.
  const float step = io.KeyCtrl ? 1.0f : 6.0f;
  const ImVec2 by((pressed(ImGuiKey_RightArrow) ? step : 0.0f) - (pressed(ImGuiKey_LeftArrow) ? step : 0.0f),
                  (pressed(ImGuiKey_DownArrow) ? step : 0.0f) - (pressed(ImGuiKey_UpArrow) ? step : 0.0f));
  if (by.x != 0.0f || by.y != 0.0f) {
    std::vector<SlideShape> moved = chosen;
    for (SlideShape &s : moved)
      s.Box = {s.Box.X0 + by.x, s.Box.Y0 + by.y, s.Box.X1 + by.x, s.Box.Y1 + by.y};
    PlaceShapes(moved, true);
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !io.KeyCtrl) { // The next one, or the last
    const uint32_t page = m_ShapeChoice->Page;
    const uint32_t count = static_cast<uint32_t>(m_ShapeChoice->Count);
    ChooseShapes(page, {(m_ShapeChoice->Items.back() + (io.KeyShift ? count - 1 : 1)) % count});
    return;
  }
  // Typing goes in the shape, after what's there (this frame's characters
  // too: the text's keys come next).
  if (chosen.size() == 1 && chosen[0].CanType) {
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_F2, false);
    if (enter || (!io.KeyCtrl && !io.KeyAlt && !io.InputQueueCharacters.empty() && io.InputQueueCharacters[0] >= 0x20 &&
                  io.InputQueueCharacters[0] != 0x7F))
      TypeInShape(m_ShapeChoice->Page, chosen[0].Index);
  }
}

// ---------------------------------------------------------------------------
// Drawing

void DocumentView::DrawShapeFrames(ImDrawList *drawList, float scale) {
  if (!SlideShapes())
    return;
  auto onScreen = [&](const VisiblePage &page, ImVec2 p) {
    return ImVec2(page.Min.x + p.x * scale, page.Min.y + p.y * scale);
  };
  auto frame = [&](const VisiblePage &page, const SlideShape &s, ImU32 colour, float width) {
    if (s.Type == SlideShape::Line) {
      ImVec2 a, b;
      EndsOf(s, a, b);
      drawList->AddLine(onScreen(page, a), onScreen(page, b), colour, width);
      return;
    }
    ImVec2 p[4];
    for (int k = 0; k < 4; ++k) {
      const ImVec2 share = HandleShare(k * 2);
      p[k] = onScreen(page, Turned(ImVec2(s.Box.X0 + s.Box.Width() * share.x, s.Box.Y0 + s.Box.Height() * share.y),
                                   Middle(s.Box), s.Rotation));
    }
    drawList->AddQuad(p[0], p[1], p[2], p[3], colour, width);
  };

  // The one under the mouse, and the one being typed in.
  if (m_HoveredShape >= 0 && !m_ShapeDrag && m_NewShape.empty())
    if (const VisiblePage *page = FindVisible(m_HoveredShapePage)) {
      const std::vector<SlideShape> &shapes = ShapesOn(m_HoveredShapePage);
      if (m_HoveredShape < static_cast<int>(shapes.size()))
        frame(*page, shapes[m_HoveredShape], ShapeFaint, 1.0f);
    }
  if (const int typed = TypedShape(); typed >= 0)
    if (const VisiblePage *page = FindVisible(m_FlowCaretPage))
      frame(*page, ShapesOn(m_FlowCaretPage)[typed], ShapeFaint, 1.0f);

  const std::vector<SlideShape> chosen = ChosenShapes();
  if (const VisiblePage *page = chosen.empty() ? nullptr : FindVisible(m_ShapeChoice->Page)) {
    for (const SlideShape &s : chosen)
      frame(*page, s, ShapeOutline, 1.5f);
    if (chosen.size() == 1 && !m_ShapeDrag) {
      const SlideShape &s = chosen[0];
      auto knob = [&](ImVec2 at, bool round) {
        const ImVec2 c = onScreen(*page, at);
        const float r = ShapeHandle * 0.5f;
        if (round) {
          drawList->AddCircleFilled(c, r, IM_COL32_WHITE);
          drawList->AddCircle(c, r, ShapeOutline, 0, 1.2f);
        } else {
          drawList->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), IM_COL32_WHITE);
          drawList->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ShapeOutline);
        }
      };
      if (s.Type == SlideShape::Line) {
        ImVec2 a, b;
        EndsOf(s, a, b);
        knob(a, true);
        knob(b, true);
      } else {
        const ImVec2 middle = Middle(s.Box);
        if (s.Turns) {
          const ImVec2 top = Turned(ImVec2(middle.x, s.Box.Y0), middle, s.Rotation);
          const ImVec2 turn = Turned(ImVec2(middle.x, s.Box.Y0 - TurnDistance / scale), middle, s.Rotation);
          drawList->AddLine(onScreen(*page, top), onScreen(*page, turn), ShapeOutline, 1.0f);
          knob(turn, true);
        }
        for (int k = 0; k < 8; ++k) {
          const ImVec2 share = HandleShare(k);
          knob(Turned(ImVec2(s.Box.X0 + s.Box.Width() * share.x, s.Box.Y0 + s.Box.Height() * share.y), middle, s.Rotation), false);
        }
      }
    }
  }

  // Where a drag puts them.
  if (m_ShapeDrag)
    if (const VisiblePage *page = FindVisible(m_ShapeDrag->Page)) {
      if (m_ShapeDrag->Type == ShapeDrag::New || m_ShapeDrag->Type == ShapeDrag::Band) {
        SlideShape s;
        SetEnds(s, m_ShapeDrag->Start, m_ShapeDrag->Current);
        if (m_NewShape == "line" || m_NewShape == "arrow")
          s.Type = SlideShape::Line;
        frame(*page, s, ShapeOutline, 1.5f);
        if (m_ShapeDrag->Type == ShapeDrag::Band)
          drawList->AddRectFilled(onScreen(*page, ImVec2(s.Box.X0, s.Box.Y0)), onScreen(*page, ImVec2(s.Box.X1, s.Box.Y1)),
                                  IM_COL32(40, 120, 255, 30));
      } else {
        for (const SlideShape &s : DraggedShapes(*m_ShapeDrag))
          frame(*page, s, ShapeOutline, 1.5f);
      }
    }

  if (ImGui::BeginPopup(ShapeMenu)) {
    DrawShapeMenu();
    ImGui::EndPopup();
  }
}

void DocumentView::DrawShapeMenu() {
  const std::vector<SlideShape> chosen = ChosenShapes();
  if (chosen.empty()) {
    ImGui::CloseCurrentPopup();
    return;
  }
  if (chosen.size() == 1 && chosen[0].CanType) {
    if (ImGui::MenuItem("Edit Text", "F2")) {
      TypeInShape(m_ShapeChoice->Page, chosen[0].Index);
      return;
    }
    ImGui::Separator();
  }
  if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
    DuplicateChosenShapes();
  if (ImGui::MenuItem("Delete", "Delete"))
    RemoveChosenShapes();
  ImGui::Separator();
  DrawShapeOrderItems();
  ImGui::Separator();
  const bool turns = std::any_of(chosen.begin(), chosen.end(), [](const SlideShape &s) { return s.Turns; });
  if (ImGui::MenuItem("Rotate Left", nullptr, false, turns))
    TurnChosenShapes(-90.0f);
  if (ImGui::MenuItem("Rotate Right", nullptr, false, turns))
    TurnChosenShapes(90.0f);
}

void DocumentView::DrawShapeOrderItems() {
  if (ImGui::MenuItem("Bring to Front", "Ctrl+Shift+]"))
    OrderChosenShapes(ShapeOrder::ToFront);
  if (ImGui::MenuItem("Bring Forward", "Ctrl+]"))
    OrderChosenShapes(ShapeOrder::Forward);
  if (ImGui::MenuItem("Send Backward", "Ctrl+["))
    OrderChosenShapes(ShapeOrder::Backward);
  if (ImGui::MenuItem("Send to Back", "Ctrl+Shift+["))
    OrderChosenShapes(ShapeOrder::ToBack);
}

// Insert, for slides and for sheets.
void DocumentView::DrawSlideInsertSection() {
  const bool cells = m_Grid != nullptr, ready = cells ? m_Grid->CanEdit() : SlideShapes() != nullptr;
  const std::string now = cells ? m_Grid->GetNewObject() : m_NewShape;
  if (Widgets::IconLabelButton(Icons::Type, "Text Box", cells ? "Click on the sheet, or drag, to put a text box there and type in it"
                                     : "Click on a slide, or drag, to put a text box there and type in it",
                               now == "text", ready))
    DrawNewShape("text");
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Image, "Picture", cells ? "Put a picture from a file on this sheet" : "Put a picture from a file on this slide", false, ready))
    m_PictureRequested = true;
  ImGui::SameLine();
  if (!cells) {
    if (Widgets::IconLabelButton(Icons::Table, "Table", "A table on this slide: pick how many rows and columns", false, ready))
      ImGui::OpenPopup("##table-grid");
    if (uint32_t rows = 0, columns = 0; PickTableSize(rows, columns))
      AddSlideTable(rows, columns);
    ImGui::SameLine();
  }
  if (Widgets::IconLabelButton(Icons::ChartColumn, "Chart", cells ? "A chart of the chosen cells" : "A chart on this slide, with data to change", false, ready))
    ImGui::OpenPopup("##chart-types");
  if (const std::optional<DocumentCore::ChartType> type = PickChartType()) {
    if (!cells)
      AddSlideChart(*type);
    else if (m_Grid->AddChart(*type))
      m_Section = ToolbarSection::Picture;
  }
  ImGui::SameLine();
  const bool drawing = !now.empty() && now != "text";
  if (Widgets::IconLabelButton(Icons::Shapes, "Shape",
                               drawing ? "Drag to draw it (Esc to stop)" : cells ? "Choose a shape, then drag on the sheet to draw it"
                                                                                 : "Choose a shape, then drag on a slide to draw it",
                               drawing, ready))
    ImGui::OpenPopup("##new-shape");
  ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
  if (ImGui::BeginPopup("##new-shape")) {
    static const struct {
      const char *Label, *Outline;
    } shapes[] = {{"Line", "line"},
                  {"Arrow Line", "arrow"},
                  {nullptr, nullptr},
                  {"Rectangle", "rect"},
                  {"Rounded Rectangle", "roundRect"},
                  {"Ellipse", "ellipse"},
                  {"Triangle", "triangle"},
                  {"Diamond", "diamond"},
                  {"Hexagon", "hexagon"},
                  {nullptr, nullptr},
                  {"Right Arrow", "rightArrow"},
                  {"Left Arrow", "leftArrow"},
                  {"Up Arrow", "upArrow"},
                  {"Down Arrow", "downArrow"},
                  {"Two-Way Arrow", "leftRightArrow"},
                  {"Chevron", "chevron"},
                  {nullptr, nullptr},
                  {"Star", "star5"},
                  {"Heart", "heart"},
                  {"Cloud", "cloud"},
                  {"Speech Bubble", "wedgeRoundRectCallout"}};
    for (const auto &s : shapes) {
      if (!s.Label)
        ImGui::Separator();
      else if (ImGui::MenuItem(s.Label))
        DrawNewShape(s.Outline);
    }
    ImGui::EndPopup();
  }
}

// How those chosen are painted.
void DocumentView::DrawShapeLook(const std::vector<SlideShape> &chosen) {
  using DocumentCore::LineDash;
  using DocumentCore::ShapeLook;
  using DocumentCore::TextAnchor;
  const auto first = [&](auto can) {
    const auto it = std::find_if(chosen.begin(), chosen.end(), can);
    return it == chosen.end() ? nullptr : &*it;
  };
  const SlideShape *filled = first([](const SlideShape &s) { return s.CanFill; });
  const SlideShape *outlined = first([](const SlideShape &s) { return s.CanOutline; });
  const SlideShape *line = first([](const SlideShape &s) { return s.Type == SlideShape::Line; });
  const SlideShape *typed = first([](const SlideShape &s) { return s.CanType; });
  auto look = [&](uint32_t set, auto fill) {
    ShapeLook l;
    l.Set = set;
    fill(l);
    SetShapeLook(l);
  };
  auto below = [] { // Pop-ups drop down from their button
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f), ImGuiCond_Appearing);
  };

  bool none = false;
  ImGui::BeginDisabled(!filled);
  if (Widgets::ColorButton("##shape-fill", Icons::PaintBucket, "Fill colour", m_ShapeFill, SlideColors(), "No Fill", &none,
                           "Theme"))
    look(ShapeLook::SetFill, [&](ShapeLook &l) {
      if (!none)
        l.Fill = m_ShapeFill;
    });
  ImGui::EndDisabled();
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::BeginDisabled(!outlined);
  if (Widgets::ColorButton("##shape-line", Icons::Pencil, "Outline colour", m_ShapeLine, SlideColors(), "No Outline", &none,
                           "Theme"))
    look(ShapeLook::SetLine, [&](ShapeLook &l) {
      if (!none)
        l.Line = m_ShapeLine;
    });
  ImGui::SameLine(0.0f, 4.0f);
  if (Widgets::IconButton(Icons::Slash, "Outline width, dashes and arrowheads, and how see-through the fill is"))
    ImGui::OpenPopup("##shape-line-style");
  ImGui::EndDisabled();
  below();
  if (ImGui::BeginPopup("##shape-line-style")) {
    if (outlined) {
      const ShapeLook now = outlined->Look;
      ImGui::TextDisabled("Outline");
      for (float width : {0.25f, 0.5f, 1.0f, 1.5f, 2.25f, 3.0f, 4.5f, 6.0f}) {
        char label[16];
        std::snprintf(label, sizeof label, "%g pt", width);
        if (ImGui::MenuItem(label, nullptr, now.Line && std::fabs(now.LineWidth - width) < 0.02f))
          look(ShapeLook::SetLineWidth, [&](ShapeLook &l) { l.LineWidth = width; });
      }
      ImGui::Separator();
      const struct {
        const char *Label;
        LineDash Dash;
      } dashes[] = {{"Solid", LineDash::Solid},
                    {"Dots", LineDash::Dots},
                    {"Dashes", LineDash::Dashes},
                    {"Long Dashes", LineDash::LongDashes},
                    {"Dashes and Dots", LineDash::DashDot}};
      for (const auto &d : dashes)
        if (ImGui::MenuItem(d.Label, nullptr, now.Line && now.Dash == d.Dash))
          look(ShapeLook::SetDash, [&](ShapeLook &l) { l.Dash = d.Dash; });
    }
    if (line) {
      const ShapeLook now = line->Look;
      ImGui::Separator();
      if (ImGui::MenuItem("Arrowhead at the Start", nullptr, now.ArrowStart))
        look(ShapeLook::SetArrowStart, [&](ShapeLook &l) { l.ArrowStart = !now.ArrowStart; });
      if (ImGui::MenuItem("Arrowhead at the End", nullptr, now.ArrowEnd))
        look(ShapeLook::SetArrowEnd, [&](ShapeLook &l) { l.ArrowEnd = !now.ArrowEnd; });
    }
    if (filled && filled->Look.Fill) {
      const float now = filled->Look.Opacity;
      ImGui::Separator();
      if (ImGui::BeginMenu("Fill Transparency")) {
        for (int percent : {0, 15, 30, 50, 65, 80, 95}) {
          char label[16];
          std::snprintf(label, sizeof label, "%d%%", percent);
          if (ImGui::MenuItem(label, nullptr, std::fabs(1.0f - now - percent * 0.01f) < 0.005f))
            look(ShapeLook::SetOpacity, [&](ShapeLook &l) { l.Opacity = 1.0f - percent * 0.01f; });
        }
        ImGui::EndMenu();
      }
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(!typed);
  if (Widgets::IconButton(Icons::AlignVerticalJustifyCenter, "Where the text sits: top, middle or bottom"))
    ImGui::OpenPopup("##shape-anchor");
  ImGui::EndDisabled();
  below();
  if (ImGui::BeginPopup("##shape-anchor")) {
    const struct {
      const char *Label;
      TextAnchor Anchor;
    } anchors[] = {{"Top", TextAnchor::Top}, {"Middle", TextAnchor::Middle}, {"Bottom", TextAnchor::Bottom}};
    for (const auto &a : anchors)
      if (ImGui::MenuItem(a.Label, nullptr, typed && typed->Look.Anchor == a.Anchor))
        look(ShapeLook::SetAnchor, [&](ShapeLook &l) { l.Anchor = a.Anchor; });
    ImGui::EndPopup();
  }
  Widgets::Separator();
}

// Shape: what can be done to those chosen.
void DocumentView::DrawShapeSection() {
  DrawShapeLook(ChosenShapes());
  const bool ready = m_ShapeChoice.has_value() || m_Grid;
  if (Widgets::IconLabelButton(Icons::CopyPlus, "Duplicate", "Copy the chosen shapes (Ctrl+D)", false, ready))
    DuplicateChosenShapes();
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::Trash2, "Delete", "Delete the chosen shapes (Delete)", false, ready))
    RemoveChosenShapes();
  Widgets::Separator();
  if (Widgets::IconLabelButton(Icons::BringToFront, "To Front", "In front of everything else (Ctrl+Shift+])", false, ready))
    OrderChosenShapes(ShapeOrder::ToFront);
  ImGui::SameLine();
  if (Widgets::IconLabelButton(Icons::SendToBack, "To Back", "Behind everything else (Ctrl+Shift+[)", false, ready))
    OrderChosenShapes(ShapeOrder::ToBack);
  Widgets::Separator();
  if (Widgets::IconButton(Icons::RotateCcw, "Rotate a quarter turn left", false, ready))
    TurnChosenShapes(-90.0f);
  ImGui::SameLine();
  if (Widgets::IconButton(Icons::RotateCw, "Rotate a quarter turn right", false, ready))
    TurnChosenShapes(90.0f);
}

} // namespace Sepia
