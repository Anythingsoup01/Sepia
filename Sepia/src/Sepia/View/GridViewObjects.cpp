#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"
#include "Sepia/View/GridView.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

// What's over a sheet's cells: charts, pictures and shapes picked up, moved,
// sized, turned, drawn and typed in, slicers scrolled, a chart's cells
// chosen; and sheets frozen or split. The document draws them all; here is
// what's chosen, and where a drag will put it.
namespace Sepia {

using DocumentCore::CellRange;
using DocumentCore::CellRef;
using DocumentCore::GridChart;
using DocumentCore::GridObject;
using DocumentCore::ShapeOrder;

static const ImU32 ObjectOutline = IM_COL32(40, 120, 255, 255);
static constexpr float HandleSize = 8.0f;   // Pixels
static constexpr float EdgeSlop = 5.0f;     // Either side of an edge
static constexpr float TurnDistance = 24.0f; // The turning handle, above
static constexpr double Smallest = 4.0;     // Points
static constexpr int TurnHandle = 8;        // After the eight round the box

using Spot = GridView::Spot;

static Spot Turned(Spot p, Spot about, double degrees) {
  const double a = degrees * 3.14159265358979 / 180.0, c = std::cos(a), s = std::sin(a);
  const double x = p.X - about.X, y = p.Y - about.Y;
  return {about.X + x * c - y * s, about.Y + x * s + y * c};
}
static Spot Middle(const GridObject &o) { return {o.X + o.Width / 2, o.Y + o.Height / 2}; }

// Handle k of a box: 0 top left, then clockwise by corners and middles;
// where it is in the box, 0 to 1.
static ImVec2 HandleShare(int k) {
  static const ImVec2 at[8] = {{0, 0}, {0.5f, 0}, {1, 0}, {1, 0.5f}, {1, 1}, {0.5f, 1}, {0, 1}, {0, 0.5f}};
  return at[k];
}
static Spot HandleOf(const GridObject &o, int k) {
  const ImVec2 share = HandleShare(k);
  return Turned({o.X + o.Width * share.x, o.Y + o.Height * share.y}, Middle(o), o.Rotation);
}

static void EndsOf(const GridObject &o, Spot &from, Spot &to) {
  from = {o.FlipH ? o.X + o.Width : o.X, o.FlipV ? o.Y + o.Height : o.Y};
  to = {o.FlipH ? o.X : o.X + o.Width, o.FlipV ? o.Y : o.Y + o.Height};
  from = Turned(from, Middle(o), o.Rotation);
  to = Turned(to, Middle(o), o.Rotation);
}
static void SetEnds(GridObject &o, Spot from, Spot to) {
  o.X = std::min(from.X, to.X), o.Y = std::min(from.Y, to.Y);
  o.Width = std::fabs(to.X - from.X), o.Height = std::fabs(to.Y - from.Y);
  o.FlipH = to.X < from.X, o.FlipV = to.Y < from.Y;
  o.Rotation = 0;
}
// to, turned about from to the nearest 45 degrees.
static Spot Steadied(Spot from, Spot to) {
  const double length = std::hypot(to.X - from.X, to.Y - from.Y), step = 3.14159265358979 / 4;
  const double angle = std::round(std::atan2(to.Y - from.Y, to.X - from.X) / step) * step;
  return {from.X + std::cos(angle) * length, from.Y + std::sin(angle) * length};
}
static double DistanceTo(Spot p, Spot a, Spot b) {
  const double dx = b.X - a.X, dy = b.Y - a.Y, length = dx * dx + dy * dy;
  const double t = length > 0 ? std::clamp(((p.X - a.X) * dx + (p.Y - a.Y) * dy) / length, 0.0, 1.0) : 0.0;
  return std::hypot(p.X - a.X - dx * t, p.Y - a.Y - dy * t);
}
static bool IsLineOutline(const std::string &outline) { return outline == "line" || outline == "arrow"; }

// ---------------------------------------------------------------------------
// What's there

void GridView::ReadObjects() {
  if (!std::exchange(m_ObjectsStale, false) || !m_Worker)
    return;
  {
    std::unique_lock pause = m_Worker->Pause();
    m_Objects = m_Grid.GetObjects(m_Sheet);
  }
  std::erase_if(m_Chosen, [&](uint32_t id) { return std::none_of(m_Objects.begin(), m_Objects.end(), [&](const GridObject &o) { return o.Id == id; }); });
  m_Chart.reset();
  m_ChartRead = false;
  if (!m_ObjectDrag)
    return;
  // One being dragged that isn't there any more.
  for (const GridObject &o : m_ObjectDrag->Objects)
    if (std::find(m_Chosen.begin(), m_Chosen.end(), o.Id) == m_Chosen.end()) {
      m_ObjectDrag.reset();
      break;
    }
}

std::vector<GridObject> GridView::GetChosenObjects() const {
  std::vector<GridObject> out;
  for (const GridObject &o : m_Objects)
    if (std::find(m_Chosen.begin(), m_Chosen.end(), o.Id) != m_Chosen.end())
      out.push_back(o);
  return out;
}

void GridView::ChooseObjects(std::vector<uint32_t> ids) {
  m_Chosen = std::move(ids);
  m_Chart.reset();
  m_ChartRead = false;
  m_Message.clear();
  m_NewObject.clear();
}

// The front one at a place of the sheet, or -1.
int GridView::ObjectAt(Spot p) const {
  const double slop = EdgeSlop / m_Scale;
  for (size_t k = m_Objects.size(); k-- > 0;) {
    const GridObject &o = m_Objects[k];
    if (o.Type == GridObject::Line) {
      Spot a, b;
      EndsOf(o, a, b);
      if (DistanceTo(p, a, b) <= slop)
        return static_cast<int>(k);
      continue;
    }
    const Spot in = Turned(p, Middle(o), -o.Rotation);
    if (in.X < o.X - slop || in.X > o.X + o.Width + slop || in.Y < o.Y - slop || in.Y > o.Y + o.Height + slop)
      continue;
    // One that's only an outline is picked up by that: the cells inside it
    // are there to be chosen.
    const bool hollow = o.Type == GridObject::Shape && !o.Look.Fill && !o.OtherFill && o.Text.empty();
    if (hollow && in.X > o.X + slop && in.X < o.X + o.Width - slop && in.Y > o.Y + slop && in.Y < o.Y + o.Height - slop)
      continue;
    return static_cast<int>(k);
  }
  return -1;
}

int GridView::ObjectHandleAt(Spot p) const {
  const std::vector<GridObject> chosen = GetChosenObjects();
  if (chosen.size() != 1)
    return -1;
  auto near = [&](Spot at) { return std::fabs(p.X - at.X) * m_Scale <= HandleSize * 0.75 && std::fabs(p.Y - at.Y) * m_Scale <= HandleSize * 0.75; };
  const GridObject &o = chosen[0];
  if (o.Type == GridObject::Line) {
    Spot a, b;
    EndsOf(o, a, b);
    return near(b) ? 1 : near(a) ? 0 : -1;
  }
  if (o.Turns && near(Turned({o.X + o.Width / 2, o.Y - TurnDistance / m_Scale}, Middle(o), o.Rotation)))
    return TurnHandle;
  for (int k : {4, 2, 6, 0, 3, 5, 1, 7})
    if (near(HandleOf(o, k)))
      return k;
  return -1;
}

// ---------------------------------------------------------------------------
// Changes

bool GridView::ScrollObjectAt(ImVec2 mouse, float wheel) {
  if (m_ObjectDrag)
    return false;
  const int at = ObjectAt(PlaceAt(mouse));
  if (at < 0 || !m_Objects[static_cast<size_t>(at)].Scrolls)
    return false;
  const GridObject &o = m_Objects[static_cast<size_t>(at)];
  bool moved = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    moved = m_Grid.ScrollObject(m_Sheet, o.Id, -wheel * 45.0);
  }
  if (moved)
    for (auto &[key, tile] : m_Tiles) {
      const auto &[sheet, scale, tx, ty] = key;
      const double size = RenderWorker::TileSize / double(scale);
      if (sheet == m_Sheet && double(tx) * size < o.X + o.Width + 2 && double(tx + 1) * size > o.X - 2 && double(ty) * size < o.Y + o.Height + 2 &&
          double(ty + 1) * size > o.Y - 2)
        tile.Stale = true;
    }
  return true; // (At its end the sheet doesn't go on instead.)
}

void GridView::PlaceObjects(const std::vector<GridObject> &objects, bool join) {
  if (!objects.empty())
    Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.PlaceObjects(m_Sheet, objects, join, why); });
}

void GridView::RemoveObjects() {
  const std::vector<uint32_t> ids = m_Chosen;
  if (!ids.empty() && Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.RemoveObjects(m_Sheet, ids, why); }))
    ChooseObjects({});
}

void GridView::DuplicateObjects(double right, double down) {
  const std::vector<uint32_t> ids = m_Chosen;
  std::vector<uint32_t> copies;
  if (!ids.empty() && Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.DuplicateObjects(m_Sheet, ids, m_Sheet, right, down, copies, why); }))
    ChooseObjects(copies);
}

void GridView::OrderObjects(ShapeOrder order) {
  const std::vector<uint32_t> ids = m_Chosen;
  if (!ids.empty())
    Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.OrderObjects(m_Sheet, ids, order, why); });
}

void GridView::TurnObjects(float degrees) {
  std::vector<GridObject> objects = GetChosenObjects();
  std::erase_if(objects, [](const GridObject &o) { return !o.Turns; });
  for (GridObject &o : objects)
    o.Rotation = std::fmod(o.Rotation + degrees + 360.0f, 360.0f);
  PlaceObjects(objects, false);
}

void GridView::SetObjectLook(const DocumentCore::ShapeLook &look) {
  const std::vector<uint32_t> ids = m_Chosen;
  if (!ids.empty())
    Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetObjectLook(m_Sheet, ids, look, why); });
}

// The text tools', for what's chosen: a fill is all of it, as a cell's is.
void GridView::FormatObjects(const DocumentCore::GridFormat &format) {
  using DocumentCore::TextFormat;
  TextFormat text = format.Text;
  if (text.Set & TextFormat::SetHighlight) {
    DocumentCore::ShapeLook look;
    look.Set = DocumentCore::ShapeLook::SetFill;
    look.Fill = text.Highlight;
    text.Set &= ~TextFormat::SetHighlight;
    SetObjectLook(look);
  }
  const std::vector<uint32_t> ids = m_Chosen;
  if (text.Set || format.Align)
    Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.FormatObjectText(m_Sheet, ids, text, format.Align, why); });
}

const DocumentCore::GridStyle &GridView::GetStyle() const {
  if (m_Chosen.empty())
    return m_Style;
  m_ObjectStyle = DocumentCore::GridStyle();
  for (const GridObject &o : m_Objects)
    if (std::find(m_Chosen.begin(), m_Chosen.end(), o.Id) != m_Chosen.end() && o.CanType) {
      m_ObjectStyle.Text = o.TextStyle;
      m_ObjectStyle.Usual = false;
      break;
    }
  return m_ObjectStyle;
}

// Ready for what comes after it: pasting where they were, or at a cell.
bool GridView::CopyObjects(bool cut) {
  std::string error;
  bool ok = false;
  {
    std::unique_lock pause = m_Worker->Pause();
    ok = m_Edit->CopyObjects(m_Sheet, m_Chosen, error);
  }
  if (!ok) {
    Say(error);
    return false;
  }
  // (Known by what the clipboard has: copied elsewhere since, that's wanted.)
  std::string text;
  m_HeldAt = {1e18, 1e18};
  for (const GridObject &o : GetChosenObjects()) {
    text += (text.empty() ? "" : "\n") + (o.Text.empty() ? o.Name : o.Text);
    m_HeldAt = {std::min(m_HeldAt.X, o.X), std::min(m_HeldAt.Y, o.Y)};
  }
  m_HeldText = text;
  m_HeldSheet = Now().Info.Id;
  m_Copied.reset();
  ImGui::SetClipboardText(text.c_str());
  if (cut)
    RemoveObjects();
  return true;
}

void GridView::PasteObjects() {
  const Sheet &s = Now();
  // Beside where they were, or where a cell has been chosen since.
  if (m_Chosen.empty())
    m_HeldAt = {s.Info.Columns.StartOf(s.Range.Column0), s.Info.Rows.StartOf(s.Range.Row0)};
  else if (m_HeldSheet == s.Info.Id)
    m_HeldAt = {m_HeldAt.X + 12, m_HeldAt.Y + 12};
  m_HeldSheet = s.Info.Id;
  std::vector<uint32_t> copies;
  if (Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.PasteObjects(m_Sheet, m_HeldAt.X, m_HeldAt.Y, copies, why); }))
    ChooseObjects(copies);
}

void GridView::DrawNewObject(const std::string &outline) {
  const std::string now = m_NewObject;
  if (m_Typing && !CommitTyping())
    return;
  ChooseObjects({});
  m_NewObject = now == outline ? std::string() : outline;
}

// The middle of what's in sight, for something of a size to go in.
GridView::Spot GridView::RoomFor(double width, double height) const {
  const Pane &p = m_Panes[0];
  const double x = (double(p.X) + std::max(0.0, (p.Max.x - p.Min.x - width * m_Scale) / 2)) / m_Scale;
  const double y = (double(p.Y) + std::max(0.0, (p.Max.y - p.Min.y - height * m_Scale) / 2)) / m_Scale;
  return {x, y};
}

void GridView::AddPicture(const std::filesystem::path &file) {
  const Sheet &s = Now();
  // At the chosen cell, as spreadsheets put them.
  const double x = s.Info.Columns.StartOf(s.Range.Column0), y = s.Info.Rows.StartOf(s.Range.Row0);
  uint32_t id = 0;
  if (Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.AddPicture(m_Sheet, x, y, file, id, why); }))
    ChooseObjects({id});
}

bool GridView::AddChart(DocumentCore::ChartType type) {
  if (!m_Edit || !m_Worker || (m_Typing && !CommitTyping()))
    return false;
  // Of the chosen cells; of the filled ones around a single one.
  CellRange cells = Now().Range;
  const CellRange *merged = MergedAt(Now().Anchor);
  GridChart chart;
  {
    std::unique_lock pause = m_Worker->Pause();
    bool headings = false;
    if ((cells.Row0 == cells.Row1 && cells.Column0 == cells.Column1) || (merged && *merged == cells))
      cells = m_Edit->GetSortRange(m_Sheet, cells, headings);
    chart = m_Edit->GuessChart(m_Sheet, cells, type, std::nullopt);
  }
  GridObject where;
  where.Width = 360, where.Height = 216; // Five inches by three, as Office's
  const Spot at = RoomFor(where.Width, where.Height);
  where.X = at.X, where.Y = at.Y;
  uint32_t id = 0;
  if (!Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.AddChart(m_Sheet, where, chart, id, why); }))
    return false;
  ChooseObjects({id});
  return true;
}

// ---------------------------------------------------------------------------
// Dragging

std::vector<GridObject> GridView::DraggedObjects() const {
  const ObjectDrag &drag = *m_ObjectDrag;
  const DocumentCore::GridSheet &info = m_Sheets[m_Sheet].Info;
  std::vector<GridObject> objects = drag.Objects;
  const ImGuiIO &io = ImGui::GetIO();
  Spot by{drag.Current.X - drag.Start.X, drag.Current.Y - drag.Start.Y};
  // With Alt, to the cells' edges.
  auto snapped = [&](const DocumentCore::GridAxis &axis, double at) {
    if (!io.KeyAlt)
      return at;
    const uint32_t i = axis.At(std::max(0.0, at));
    const double from = axis.StartOf(i), to = axis.StartOf(i + 1);
    return at - from < to - at ? from : to;
  };
  if (objects.empty())
    return objects;
  if (drag.Type == ObjectDrag::Move) {
    if (io.KeyShift) // Along one way only
      (std::fabs(by.X) > std::fabs(by.Y) ? by.Y : by.X) = 0;
    double left = objects[0].X, top = objects[0].Y;
    for (const GridObject &o : objects)
      left = std::min(left, o.X), top = std::min(top, o.Y);
    // Not off the sheet.
    by.X = std::max(snapped(info.Columns, left + by.X), 0.0) - left;
    by.Y = std::max(snapped(info.Rows, top + by.Y), 0.0) - top;
    for (GridObject &o : objects)
      o.X += by.X, o.Y += by.Y;
    return objects;
  }
  GridObject &o = objects[0];
  if (drag.Type == ObjectDrag::End) {
    Spot ends[2];
    EndsOf(o, ends[0], ends[1]);
    Spot &end = ends[drag.Handle];
    end = {end.X + by.X, end.Y + by.Y};
    end = io.KeyShift ? Steadied(ends[1 - drag.Handle], end) : Spot{snapped(info.Columns, end.X), snapped(info.Rows, end.Y)};
    end = {std::max(0.0, end.X), std::max(0.0, end.Y)};
    SetEnds(o, ends[0], ends[1]);
    return objects;
  }
  const Spot middle = Middle(o);
  if (drag.Type == ObjectDrag::Turn) {
    double degrees = std::atan2(drag.Current.Y - middle.Y, drag.Current.X - middle.X) * 180.0 / 3.14159265358979 + 90.0;
    degrees = std::fmod(degrees + 360.0, 360.0);
    // In steps with Shift, and easily back to straight.
    if (io.KeyShift)
      degrees = std::round(degrees / 15) * 15;
    else if (const double square = std::round(degrees / 90) * 90; std::fabs(degrees - square) < 2)
      degrees = square;
    o.Rotation = static_cast<float>(std::fmod(degrees, 360.0));
    return objects;
  }
  // Resize: in the object's own directions, the opposite side staying where
  // it is.
  by = Turned(by, {0, 0}, -o.Rotation);
  const ImVec2 share = HandleShare(drag.Handle);
  const double w = o.Width, h = o.Height;
  double nw = w, nh = h;
  if (share.x != 0.5f)
    nw = share.x > 0.5f ? w + by.X : w - by.X;
  if (share.y != 0.5f)
    nh = share.y > 0.5f ? h + by.Y : h - by.Y;
  if (o.Rotation == 0) {
    if (share.x != 0.5f)
      nw = share.x > 0.5f ? snapped(info.Columns, o.X + nw) - o.X : o.X + w - std::max(0.0, snapped(info.Columns, o.X + w - nw));
    if (share.y != 0.5f)
      nh = share.y > 0.5f ? snapped(info.Rows, o.Y + nh) - o.Y : o.Y + h - std::max(0.0, snapped(info.Rows, o.Y + h - nh));
  }
  nw = std::max(Smallest, nw), nh = std::max(Smallest, nh);
  if (share.x != 0.5f && share.y != 0.5f && o.KeepsRatio != io.KeyShift && w > 0 && h > 0) {
    const double grow = std::max(nw / w, nh / h);
    nw = w * grow, nh = h * grow;
  }
  auto stays = [&](double bw, double bh) { // The fixed point, from the middle
    return Turned({(0.5 - share.x) * bw, (0.5 - share.y) * bh}, {0, 0}, o.Rotation);
  };
  const Spot was = stays(w, h), now = stays(nw, nh);
  o.X = middle.X + was.X - now.X - nw / 2, o.Y = middle.Y + was.Y - now.Y - nh / 2;
  o.Width = nw, o.Height = nh;
  return objects;
}

void GridView::FinishObjectDrag() {
  const ObjectDrag drag = *m_ObjectDrag;
  const bool moved = std::hypot(drag.Current.X - drag.Start.X, drag.Current.Y - drag.Start.Y) * m_Scale >= 3;
  if (drag.Type == ObjectDrag::New) {
    const std::string outline = std::exchange(m_NewObject, std::string());
    m_ObjectDrag.reset();
    GridObject where;
    const bool line = IsLineOutline(outline), text = outline == "text";
    Spot to = drag.Current;
    if (!moved) // A click: an ordinary size from there
      to = {drag.Start.X + (text ? 144 : line ? 108 : 72), drag.Start.Y + (line ? 0 : text ? 36 : 72)};
    SetEnds(where, drag.Start, to);
    if (!line) {
      where.FlipH = where.FlipV = false;
      where.Width = std::max(Smallest, where.Width), where.Height = std::max(Smallest, where.Height);
    }
    uint32_t id = 0;
    if (!Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.AddObject(m_Sheet, where, outline, id, why); }))
      return;
    ChooseObjects({id});
    if (text) {
      ReadObjects();
      BeginObjectText(id, {});
    }
    return;
  }
  if (!moved) {
    m_ObjectDrag.reset();
    // Ctrl or Shift on one already chosen leaves it out.
    if (drag.Toggles)
      std::erase(m_Chosen, *drag.Toggles), ChooseObjects(m_Chosen);
    return;
  }
  const std::vector<GridObject> objects = DraggedObjects();
  m_ObjectDrag.reset();
  if (drag.Type == ObjectDrag::Move && ImGui::GetIO().KeyCtrl && !objects.empty())
    DuplicateObjects(objects[0].X - drag.Objects[0].X, objects[0].Y - drag.Objects[0].Y);
  else
    PlaceObjects(objects, false);
}

// True when the mouse is the objects' this frame, not the cells'.
int GridView::SlicerItemAt(const GridObject &o, Spot at) const {
  if (o.Type != GridObject::Slicer || !m_Worker)
    return -1;
  std::unique_lock pause = m_Worker->Pause();
  return m_Grid.SlicerItemAt(m_Sheet, o.Id, at.X - o.X, at.Y - o.Y);
}

// Only what's pressed; with Ctrl also that, or not that; with Shift, or
// dragged, all from the one pressed before.
bool GridView::PressSlicer(uint32_t id, Spot at) {
  const auto object = std::find_if(m_Objects.begin(), m_Objects.end(), [&](const GridObject &o) { return o.Id == id; });
  const int item = object == m_Objects.end() ? -1 : SlicerItemAt(*object, at);
  if (item == -1)
    return false;
  ImGui::SetWindowFocus();
  if (m_Typing && !CommitTyping())
    return true;
  if (!m_Edit) {
    Say("Turn on editing to filter with this slicer");
    return true;
  }
  if (item == DocumentCore::IGrid::SlicerClear) {
    ClearSlicer(id);
    return true;
  }
  const ImGuiIO &io = ImGui::GetIO();
  DocumentCore::GridSlicer slicer = SlicerOf(id);
  if (static_cast<size_t>(item) >= slicer.Items.size())
    return true;
  const std::string text = slicer.Items[static_cast<size_t>(item)].Text;
  if (io.KeyShift && m_Slicing.Object == id && m_Slicing.Sheet == m_Sheet) {
    PickSlicer(slicer, m_Slicing.From, text, false);
  } else {
    m_Slicing = {m_Sheet, id, text, text, true};
    PickSlicer(slicer, text, text, io.KeyCtrl);
  }
  return true;
}

DocumentCore::GridSlicer GridView::SlicerOf(uint32_t id) const {
  DocumentCore::GridSlicer out;
  std::unique_lock pause = m_Worker->Pause();
  m_Grid.GetSlicer(m_Sheet, id, out);
  return out;
}

// By what they say: what has nothing goes last, so their order changes.
void GridView::PickSlicer(const DocumentCore::GridSlicer &slicer, const std::string &from, const std::string &to, bool toggle) {
  std::vector<bool> chosen;
  auto place = [&](const std::string &text) {
    return std::find_if(slicer.Items.begin(), slicer.Items.end(), [&](const auto &i) { return i.Text == text; }) - slicer.Items.begin();
  };
  const auto [low, high] = std::minmax(place(from), place(to));
  const bool all = std::all_of(slicer.Items.begin(), slicer.Items.end(), [](const auto &i) { return i.Chosen; });
  for (long i = 0; i < static_cast<long>(slicer.Items.size()); ++i) {
    const bool in = i >= low && i <= high;
    // (With none left out yet, Ctrl takes out the one pressed.)
    chosen.push_back(toggle ? slicer.Items[static_cast<size_t>(i)].Chosen != in : in);
  }
  if (toggle && !all && std::find(chosen.begin(), chosen.end(), true) == chosen.end())
    chosen.assign(chosen.size(), true);
  FilterSlicer(m_Slicing.Object, chosen);
}

void GridView::FilterSlicer(uint32_t id, const std::vector<bool> &chosen) {
  Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.FilterSlicer(m_Sheet, id, chosen, why); });
}

void GridView::ClearSlicer(uint32_t id) {
  FilterSlicer(id, std::vector<bool>(SlicerOf(id).Items.size(), true));
}

bool GridView::HandleObjectMouse(ImVec2 mouse, bool overCells, bool pressed) {
  ImGuiIO &io = ImGui::GetIO();
  if (m_ObjectDrag) {
    // In the part of the sheet it began in, which goes along past its edge.
    Sheet &s = Now();
    const Pane &pane = m_Panes[m_ObjectDrag->Pane];
    auto past = [](float at, float low, float high) { return at < low ? at - low : at > high ? at - high : 0.0f; };
    if (m_ObjectDrag->Type != ObjectDrag::Turn) {
      const float rate = io.DeltaTime * 10.0f / m_Scale;
      if (!(m_ObjectDrag->Pane & 1))
        s.X = std::max(0.0, s.X + past(mouse.x, pane.Min.x, pane.Max.x) * rate);
      if (!(m_ObjectDrag->Pane & 2))
        s.Y = std::max(0.0, s.Y + past(mouse.y, pane.Min.y, pane.Max.y) * rate);
    }
    Spot &to = m_ObjectDrag->Current;
    to = {(mouse.x - pane.Min.x + double(pane.X)) / m_Scale, (mouse.y - pane.Min.y + double(pane.Y)) / m_Scale};
    if (m_ObjectDrag->Type == ObjectDrag::New) {
      to = {std::max(0.0, to.X), std::max(0.0, to.Y)};
      const Spot from = m_ObjectDrag->Start;
      if (io.KeyShift && IsLineOutline(m_NewObject)) {
        to = Steadied(from, to);
      } else if (io.KeyShift) {
        const double side = std::max(std::fabs(to.X - from.X), std::fabs(to.Y - from.Y));
        to = {from.X + std::copysign(side, to.X - from.X), from.Y + std::copysign(side, to.Y - from.Y)};
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
      m_ObjectDrag.reset();
    else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
      FinishObjectDrag();
    return true;
  }
  if (m_Slicing.Pressed) {
    // Dragged over its buttons: all from the first to there.
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || m_Slicing.Sheet != m_Sheet) {
      m_Slicing.Pressed = false;
      return false;
    }
    const auto object = std::find_if(m_Objects.begin(), m_Objects.end(), [&](const GridObject &o) { return o.Id == m_Slicing.Object; });
    if (const int item = object == m_Objects.end() ? -1 : SlicerItemAt(*object, PlaceAt(mouse)); item >= 0) {
      const DocumentCore::GridSlicer slicer = SlicerOf(m_Slicing.Object);
      if (const std::string &text = slicer.Items[static_cast<size_t>(item)].Text; text != m_Slicing.To) {
        m_Slicing.To = text;
        PickSlicer(slicer, m_Slicing.From, text, false);
      }
    }
    return true;
  }
  if (!m_Edit && overCells && !m_Dragging && !m_Sizing) {
    const int over = ObjectAt(PlaceAt(mouse));
    if (over >= 0 && SlicerItemAt(m_Objects[static_cast<size_t>(over)], PlaceAt(mouse)) != -1) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      return pressed && PressSlicer(m_Objects[static_cast<size_t>(over)].Id, PlaceAt(mouse));
    }
  }
  if (!m_Edit || !overCells || m_Dragging || m_Sizing || m_Filling || (m_Typing && CanPoint()))
    return false;
  const Spot at = PlaceAt(mouse);
  const bool right = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
  auto drag = [&](ObjectDrag::Kind type, int handle = -1) {
    ImGui::SetWindowFocus();
    m_ObjectDrag = ObjectDrag{type, handle, at, at, PaneOf(mouse), {}, {}};
    if (type != ObjectDrag::New)
      m_ObjectDrag->Objects = GetChosenObjects();
  };
  if (!m_NewObject.empty()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (pressed)
      drag(ObjectDrag::New);
    return true;
  }
  if (const int handle = m_Typing ? -1 : ObjectHandleAt(at); handle >= 0) {
    const GridObject o = GetChosenObjects()[0];
    if (o.Type == GridObject::Line || handle == TurnHandle) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    } else {
      // The cursor along the way it goes, turned with the object.
      static const ImGuiMouseCursor cursors[4] = {ImGuiMouseCursor_ResizeNWSE, ImGuiMouseCursor_ResizeNS, ImGuiMouseCursor_ResizeNESW,
                                                  ImGuiMouseCursor_ResizeEW};
      ImGui::SetMouseCursor(cursors[(handle + static_cast<int>(std::round(o.Rotation / 45.0f))) % 4]);
    }
    if (pressed)
      drag(o.Type == GridObject::Line ? ObjectDrag::End : handle == TurnHandle ? ObjectDrag::Turn : ObjectDrag::Resize, handle);
    return true;
  }
  const int hit = ObjectAt(at);
  if (hit < 0)
    return false;
  // A slicer's buttons are for pressing: it's picked up by the rest of it.
  ImGui::SetMouseCursor(SlicerItemAt(m_Objects[static_cast<size_t>(hit)], at) == -1 ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_Hand);
  if (!pressed && !right)
    return true;
  const uint32_t id = m_Objects[static_cast<size_t>(hit)].Id;
  if (pressed && PressSlicer(id, at))
    return true;
  // What's being typed goes in first; that may have changed them.
  if (m_Typing && !CommitTyping())
    return true;
  ReadObjects();
  const auto object = std::find_if(m_Objects.begin(), m_Objects.end(), [&](const GridObject &o) { return o.Id == id; });
  if (object == m_Objects.end())
    return true;
  const bool chosen = std::find(m_Chosen.begin(), m_Chosen.end(), id) != m_Chosen.end();
  if (pressed && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !io.KeyShift && !io.KeyCtrl && (object->CanType || object->Type == GridObject::Chart)) {
    ChooseObjects({id});
    if (object->Type == GridObject::Chart)
      OpenChartData();
    else
      BeginObjectText(id, {});
    return true;
  }
  if (pressed && (io.KeyShift || io.KeyCtrl)) {
    if (!chosen) {
      std::vector<uint32_t> ids = m_Chosen;
      ids.push_back(id);
      ChooseObjects(ids);
    }
    drag(ObjectDrag::Move);
    if (chosen)
      m_ObjectDrag->Toggles = id;
    return true;
  }
  if (!chosen)
    ChooseObjects({id});
  if (pressed)
    drag(ObjectDrag::Move);
  else
    ImGui::OpenPopup("##object");
  return true;
}

// Keys for the chosen objects; true if one was theirs, or isn't the cells'.
bool GridView::HandleObjectKeys() {
  ImGuiIO &io = ImGui::GetIO();
  if (!m_Edit || m_Typing || m_ObjectText || io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup))
    return m_ObjectText.has_value();
  auto pressed = [](ImGuiKey key, bool repeat = false) { return ImGui::IsKeyPressed(key, repeat); };
  if (!m_NewObject.empty() && !m_ObjectDrag && pressed(ImGuiKey_Escape)) {
    m_NewObject.clear();
    return true;
  }
  if (m_Chosen.empty())
    return false;
  if (m_ObjectDrag)
    return true;
  if (pressed(ImGuiKey_Escape)) {
    ChooseObjects({});
  } else if (pressed(ImGuiKey_Delete) || pressed(ImGuiKey_Backspace)) {
    RemoveObjects();
  } else if (io.KeyCtrl && (pressed(ImGuiKey_RightBracket) || pressed(ImGuiKey_LeftBracket))) {
    const bool up = pressed(ImGuiKey_RightBracket);
    OrderObjects(up ? (io.KeyShift ? ShapeOrder::ToFront : ShapeOrder::Forward) : (io.KeyShift ? ShapeOrder::ToBack : ShapeOrder::Backward));
  } else if (io.KeyAlt && pressed(ImGuiKey_C)) {
    for (const GridObject &o : GetChosenObjects())
      if (o.Type == GridObject::Slicer)
        ClearSlicer(o.Id);
  } else if (io.KeyCtrl && pressed(ImGuiKey_D)) {
    DuplicateObjects(12, 12);
  } else if (io.KeyCtrl && pressed(ImGuiKey_R)) {
    // (A cell's: to fill from.)
  } else if (pressed(ImGuiKey_Tab) && !io.KeyCtrl) { // The next one, or the last
    const size_t count = m_Objects.size();
    for (size_t i = 0; i < count; ++i)
      if (m_Objects[i].Id == m_Chosen.back()) {
        ChooseObjects({m_Objects[(i + (io.KeyShift ? count - 1 : 1)) % count].Id});
        break;
      }
  } else {
    // The arrows nudge: by a point with Ctrl.
    const double step = io.KeyCtrl ? 1.0 : 6.0;
    const double x = (pressed(ImGuiKey_RightArrow, true) ? step : 0) - (pressed(ImGuiKey_LeftArrow, true) ? step : 0);
    const double y = (pressed(ImGuiKey_DownArrow, true) ? step : 0) - (pressed(ImGuiKey_UpArrow, true) ? step : 0);
    std::vector<GridObject> chosen = GetChosenObjects();
    if (x != 0 || y != 0) {
      for (GridObject &o : chosen)
        o.X = std::max(0.0, o.X + x), o.Y = std::max(0.0, o.Y + y);
      PlaceObjects(chosen, true);
      return true;
    }
    if (io.KeyCtrl) // The text's, copying and pasting: with the cells'
      return false;
    if (chosen.size() != 1 || !chosen[0].CanType || io.KeyAlt)
      return true;
    std::string typed;
    for (const ImWchar c : io.InputQueueCharacters) {
      char utf8[5];
      if (c >= 32 && c != 127)
        typed.append(utf8, static_cast<size_t>(ImTextCharToUtf8(utf8, c)));
    }
    if (!typed.empty())
      io.InputQueueCharacters.resize(0);
    if (!typed.empty() || pressed(ImGuiKey_F2) || pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))
      BeginObjectText(chosen[0].Id, typed);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Typing in them

void GridView::BeginObjectText(uint32_t id, const std::string &typed) {
  for (const GridObject &o : m_Objects)
    if (o.Id == id && o.CanType) {
      m_ObjectText = ObjectText{id, o.Text + typed, o.Text, true, false};
      ++m_TypingCount;
    }
}

bool GridView::CommitObjectText() {
  if (!m_ObjectText)
    return true;
  const ObjectText typed = *std::exchange(m_ObjectText, std::nullopt);
  if (typed.Text == typed.Before)
    return true;
  return Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetObjectText(m_Sheet, typed.Id, typed.Text, why); });
}

static int GrowText(ImGuiInputTextCallbackData *data) {
  std::string &text = *static_cast<std::string *>(data->UserData);
  text.resize(static_cast<size_t>(data->BufTextLen));
  data->Buf = text.data();
  return 0;
}

int GridView::TypedInObject(ImGuiInputTextCallbackData *data) {
  ObjectText &typing = *static_cast<ObjectText *>(data->UserData);
  if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
    data->UserData = &typing.Text;
    GrowText(data);
  } else if (std::exchange(typing.Starts, false)) {
    // After what's there, none of it chosen.
    data->CursorPos = data->SelectionStart = data->SelectionEnd = data->BufTextLen;
  }
  return 0;
}

void GridView::DrawObjectText() {
  if (!m_ObjectText)
    return;
  const auto o = std::find_if(m_Objects.begin(), m_Objects.end(), [&](const GridObject &x) { return x.Id == m_ObjectText->Id; });
  if (o == m_Objects.end()) {
    m_ObjectText.reset();
    return;
  }
  const Pane &pane = m_Panes[0];
  const ImVec2 at(pane.Min.x + static_cast<float>(o->X * m_Scale - double(pane.X)), pane.Min.y + static_cast<float>(o->Y * m_Scale - double(pane.Y)));
  const float size = std::clamp((o->TextStyle.Size > 0 ? o->TextStyle.Size : 11.0f) * m_Scale, 8.0f, 200.0f);
  const ImVec2 box(std::max(static_cast<float>(o->Width * m_Scale), size * 5), std::max(static_cast<float>(o->Height * m_Scale), size * 1.8f));
  ImGui::SetCursorScreenPos(ImVec2(std::clamp(at.x, m_GridMin.x, std::max(m_GridMin.x, m_CellsMax.x - 40)), std::clamp(at.y, m_GridMin.y, std::max(m_GridMin.y, m_CellsMax.y - 20))));
  ImGui::PushFont(nullptr, size / ImGui::GetStyle().FontScaleMain / ImGui::GetStyle().FontScaleDpi);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32_WHITE);
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(20, 20, 20, 255));
  ImGui::PushStyleColor(ImGuiCol_Border, ObjectOutline);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
  ImGui::PushID(m_TypingCount);
  if (std::exchange(m_ObjectText->Focus, false))
    ImGui::SetKeyboardFocusHere();
  std::string &text = m_ObjectText->Text;
  const std::string before = text; // (Esc has the box go back to what it began with)
  ImGui::InputTextMultiline("##object-text", text.data(), text.capacity() + 1, box, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_NoHorizontalScroll,
                            TypedInObject, &*m_ObjectText);
  const bool active = ImGui::IsItemActive();
  ImGui::PopID();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(3);
  ImGui::PopFont();
  const bool leave = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  // Done with a click elsewhere, or Esc, which keeps what's typed too, as in
  // every office suite.
  if ((m_ObjectText->Active && !active) || leave) {
    if (leave)
      text = before;
    ImGui::ClearActiveID();
    CommitObjectText();
    return;
  }
  m_ObjectText->Active = active;
}

// ---------------------------------------------------------------------------
// Drawing

// Over a part of the sheet: the frames of those chosen, or being dragged.
void GridView::DrawObjectFrames(ImDrawList *draw, const Pane &pane) const {
  if (!m_Edit || (m_Chosen.empty() && !m_ObjectDrag))
    return;
  auto screen = [&](Spot p) {
    return ImVec2(pane.Min.x + static_cast<float>(std::clamp(p.X * m_Scale - double(pane.X), -1e5, 1e5)),
                  pane.Min.y + static_cast<float>(std::clamp(p.Y * m_Scale - double(pane.Y), -1e5, 1e5)));
  };
  auto frame = [&](const GridObject &o) {
    if (o.Type == GridObject::Line) {
      Spot a, b;
      EndsOf(o, a, b);
      draw->AddLine(screen(a), screen(b), ObjectOutline, 1.5f);
      return;
    }
    draw->AddQuad(screen(HandleOf(o, 0)), screen(HandleOf(o, 2)), screen(HandleOf(o, 4)), screen(HandleOf(o, 6)), ObjectOutline, 1.5f);
  };
  if (m_ObjectDrag) {
    if (m_ObjectDrag->Type == ObjectDrag::New) {
      GridObject o;
      SetEnds(o, m_ObjectDrag->Start, m_ObjectDrag->Current);
      if (IsLineOutline(m_NewObject))
        o.Type = GridObject::Line;
      frame(o);
    } else {
      for (const GridObject &o : DraggedObjects())
        frame(o);
    }
    return;
  }
  const std::vector<GridObject> chosen = GetChosenObjects();
  for (const GridObject &o : chosen)
    frame(o);
  if (chosen.size() != 1)
    return;
  auto knob = [&](Spot at, bool round) {
    const ImVec2 c = screen(at);
    const float r = HandleSize * 0.5f;
    if (round) {
      draw->AddCircleFilled(c, r, IM_COL32_WHITE);
      draw->AddCircle(c, r, ObjectOutline, 0, 1.2f);
    } else {
      draw->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), IM_COL32_WHITE);
      draw->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ObjectOutline);
    }
  };
  const GridObject &o = chosen[0];
  if (o.Type == GridObject::Line) {
    Spot a, b;
    EndsOf(o, a, b);
    knob(a, true), knob(b, true);
    return;
  }
  if (o.Turns) {
    const Spot turn = Turned({o.X + o.Width / 2, o.Y - TurnDistance / m_Scale}, Middle(o), o.Rotation);
    draw->AddLine(screen(HandleOf(o, 1)), screen(turn), ObjectOutline, 1.0f);
    knob(turn, true);
  }
  for (int k = 0; k < 8; ++k)
    knob(HandleOf(o, k), false);
}

void GridView::DrawObjectMenu() {
  if (m_Chosen.empty()) {
    ImGui::CloseCurrentPopup();
    return;
  }
  const std::vector<GridObject> chosen = GetChosenObjects();
  if (chosen.size() == 1 && chosen[0].CanType && ImGui::MenuItem("Edit Text", "F2"))
    BeginObjectText(chosen[0].Id, {});
  if (chosen.size() == 1 && chosen[0].Type == GridObject::Chart && ImGui::MenuItem("Edit Data..."))
    OpenChartData();
  if (chosen.size() == 1 && chosen[0].Type == GridObject::Slicer && ImGui::MenuItem("Clear Filter", "Alt+C"))
    ClearSlicer(chosen[0].Id);
  if (ImGui::MenuItem("Cut", "Ctrl+X"))
    CopyObjects(true);
  if (ImGui::MenuItem("Copy", "Ctrl+C"))
    CopyObjects(false);
  if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
    DuplicateObjects(12, 12);
  if (ImGui::MenuItem("Delete", "Del"))
    RemoveObjects();
  ImGui::Separator();
  if (ImGui::MenuItem("Bring to Front", "Ctrl+Shift+]"))
    OrderObjects(ShapeOrder::ToFront);
  if (ImGui::MenuItem("Bring Forward", "Ctrl+]"))
    OrderObjects(ShapeOrder::Forward);
  if (ImGui::MenuItem("Send Backward", "Ctrl+["))
    OrderObjects(ShapeOrder::Backward);
  if (ImGui::MenuItem("Send to Back", "Ctrl+Shift+["))
    OrderObjects(ShapeOrder::ToBack);
  if (std::any_of(chosen.begin(), chosen.end(), [](const GridObject &o) { return o.Turns; })) {
    ImGui::Separator();
    if (ImGui::MenuItem("Rotate Left"))
      TurnObjects(-90);
    if (ImGui::MenuItem("Rotate Right"))
      TurnObjects(90);
  }
}

// ---------------------------------------------------------------------------
// Charts

const GridChart *GridView::GetChart() {
  ReadObjects();
  if (!std::exchange(m_ChartRead, true)) {
    m_Chart.reset();
    const std::vector<GridObject> chosen = GetChosenObjects();
    if (m_Edit && m_Worker && chosen.size() == 1 && chosen[0].Type == GridObject::Chart) {
      std::unique_lock pause = m_Worker->Pause();
      GridChart chart;
      if (m_Edit->GetChart(m_Sheet, chosen[0].Id, chart))
        m_Chart = std::move(chart);
    }
  }
  return m_Chart ? &*m_Chart : nullptr;
}

void GridView::SetChart(const GridChart &chart) {
  if (m_Chosen.size() == 1) {
    const uint32_t id = m_Chosen[0];
    if (Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetChart(m_Sheet, id, chart, why); }))
      m_ChartData.Read = false; // The dialog's, if it's open
  }
}

void GridView::OpenChartData() {
  if (!GetChart())
    return;
  m_ChartData = ChartData();
  m_ChartData.Sheet = Now().Info.Id;
  m_ChartData.Object = m_Chosen[0];
  m_ChartData.Open = true;
}

// Cells as a chart's formula names them, on whichever sheet.
std::vector<std::pair<uint32_t, CellRange>> GridView::CellsOf(const std::string &formula) const {
  std::vector<std::pair<uint32_t, CellRange>> out;
  std::string one;
  bool quoted = false;
  auto take = [&] {
    uint32_t sheet = m_Sheet;
    const size_t mark = one.rfind('!');
    if (mark != std::string::npos) {
      std::string name = one.substr(0, mark);
      if (name.size() > 1 && name.front() == '\'' && name.back() == '\'') {
        name = name.substr(1, name.size() - 2);
        for (size_t i = 0; (i = name.find("''", i)) != std::string::npos; ++i)
          name.erase(i, 1);
      }
      sheet = ~0u;
      for (uint32_t i = 0; i < m_Sheets.size(); ++i)
        if (ImStricmp(m_Sheets[i].Info.Name.c_str(), name.c_str()) == 0)
          sheet = i;
      one.erase(0, mark + 1);
    }
    std::erase(one, '$');
    if (const auto range = DocumentCore::ReadCellName(one); range && sheet < m_Sheets.size())
      out.emplace_back(sheet, *range);
    one.clear();
  };
  for (const char c : formula) {
    if (c == '\'')
      quoted = !quoted;
    if (!quoted && c == ',')
      take();
    else if (quoted || (c != '(' && c != ')' && c != '=' && c != ' '))
      one += c;
  }
  take();
  return out;
}

std::string GridView::NameOfCells(uint32_t sheet, const CellRange &r) const {
  const std::string &name = m_Sheets[sheet].Info.Name;
  bool plain = !name.empty() && !std::isdigit(static_cast<unsigned char>(name[0])) && !DocumentCore::ReadCellName(name);
  std::string quoted = "'";
  for (const char c : name) {
    plain &= std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    quoted += c == '\'' ? "''" : std::string(1, c);
  }
  auto cell = [](uint32_t row, uint32_t column) { return "$" + DocumentCore::ColumnName(column) + "$" + std::to_string(row + 1); };
  const std::string first = cell(r.Row0, r.Column0), last = cell(r.Row1, r.Column1);
  return (plain ? name : quoted + "'") + "!" + (first == last ? first : first + ":" + last);
}

// The cells the chosen chart is drawn from, over them.
void GridView::DrawChartCells(ImDrawList *draw, const std::function<void(const CellRange &, ImVec2 &, ImVec2 &)> &box) {
  const GridChart *chart = m_ChartData.Open && m_ChartData.Read && m_ChartData.Sheet == Now().Info.Id ? &m_ChartData.Chart : GetChart();
  if (!chart)
    return;
  auto show = [&](const std::string &formula, ImU32 colour) {
    if (formula.empty())
      return;
    for (const auto &[sheet, range] : CellsOf(formula)) {
      if (sheet != m_Sheet)
        continue;
      ImVec2 a, b;
      box(range, a, b);
      draw->AddRectFilled(a, b, (colour & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 24));
      draw->AddRect(a, b, colour, 0, 0, 1.5f);
    }
  };
  show(chart->Categories, IM_COL32(140, 70, 190, 255));
  for (const GridChart::Series &s : chart->Data) {
    show(s.Values, IM_COL32(40, 100, 220, 255));
    show(s.X, IM_COL32(140, 70, 190, 255));
    if (s.Name.size() > 1 && s.Name[0] == '=')
      show(s.Name, IM_COL32(200, 60, 50, 255));
  }
}

static bool InputWords(const char *id, const char *hint, std::string &text, float width) {
  ImGui::SetNextItemWidth(width);
  ImGui::InputTextWithHint(id, hint, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, GrowText, &text);
  return ImGui::IsItemDeactivatedAfterEdit();
}

// A chart's cells, series and axes. Not in the way of the sheet: cells are
// chosen there, and put in here.
void GridView::DrawChartData() {
  ChartData &d = m_ChartData;
  if (!d.Open || !m_Edit || !m_Worker)
    return;
  const auto on = std::find_if(m_Sheets.begin(), m_Sheets.end(), [&](const Sheet &s) { return s.Info.Id == d.Sheet; });
  if (on == m_Sheets.end()) {
    d.Open = false;
    return;
  }
  const uint32_t sheet = static_cast<uint32_t>(on - m_Sheets.begin());
  if (!d.Read) {
    std::unique_lock pause = m_Worker->Pause();
    if (!m_Edit->GetChart(sheet, d.Object, d.Chart)) {
      d.Open = false;
      return;
    }
    d.Read = true;
    auto number = [](const std::optional<double> &v) {
      char out[40] = "";
      if (v)
        std::snprintf(out, sizeof out, "%.15g", *v);
      return std::string(out);
    };
    d.Min = number(d.Chart.Min), d.Max = number(d.Chart.Max);
  }
  const float font = ImGui::GetFontSize();
  const ImVec2 corner(m_CellsMax.x, m_CellsMax.y);
  ImGui::SetNextWindowPos(ImVec2(corner.x - font, corner.y - font), ImGuiCond_Appearing, ImVec2(1.0f, 1.0f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, font * 34.0f));
  if (!ImGui::Begin("Chart Data###chart-data", &d.Open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) {
    ImGui::End();
    return;
  }
  GridChart &c = d.Chart;
  bool changed = false;
  const bool scatter = c.Type == DocumentCore::ChartType::Scatter;
  const bool round = c.Type == DocumentCore::ChartType::Pie || c.Type == DocumentCore::ChartType::Doughnut;
  const std::string chosen = NameOfCells(m_Sheet, Now().Range);
  // All of a chart's cells, if they're one block; and which way it goes.
  std::optional<std::pair<uint32_t, CellRange>> all;
  bool block = !c.Data.empty(), rows = false;
  auto add = [&](const std::string &formula) {
    if (formula.empty())
      return;
    const auto cells = CellsOf(formula);
    block &= !cells.empty();
    for (const auto &[at, r] : cells) {
      block &= !all || all->first == at;
      if (!all)
        all = {at, r};
      else
        all->second = {std::min(all->second.Row0, r.Row0), std::min(all->second.Column0, r.Column0), std::max(all->second.Row1, r.Row1),
                       std::max(all->second.Column1, r.Column1)};
    }
  };
  add(c.Categories);
  for (const GridChart::Series &s : c.Data) {
    add(s.Values), add(s.X);
    if (!s.Name.empty() && s.Name[0] == '=')
      add(s.Name);
  }
  if (!c.Data.empty())
    if (const auto first = CellsOf(c.Data[0].Values); !first.empty())
      rows = first[0].second.Row0 == first[0].second.Row1 && first[0].second.Column0 != first[0].second.Column1;
  // The same series looks as before, whatever it's of now.
  auto draw = [&](uint32_t from, const CellRange &cells, std::optional<bool> byRows) {
    GridChart guess;
    {
      std::unique_lock pause = m_Worker->Pause();
      guess = m_Edit->GuessChart(from, cells, c.Type, byRows);
    }
    for (size_t i = 0; i < guess.Data.size() && i < c.Data.size(); ++i)
      guess.Data[i].From = c.Data[i].From, guess.Data[i].Colour = c.Data[i].Colour;
    c.Data = std::move(guess.Data);
    c.Categories = guess.Categories;
    changed = true;
  };
  ImGui::BeginDisabled(c.OfPivot);
  if (c.OfPivot)
    ImGui::TextDisabled("This chart shows a pivot table, which says what's in it.");
  if (ImGui::Button("Use Chosen Cells"))
    draw(m_Sheet, Now().Range, std::nullopt);
  ImGui::SetItemTooltip("Draw %s: its headings and series are found", chosen.c_str());
  ImGui::SameLine();
  ImGui::BeginDisabled(!block || !all);
  if (ImGui::Button("Switch Rows and Columns"))
    draw(all->first, all->second, !rows);
  ImGui::SetItemTooltip("Each %s a series", rows ? "column" : "row");
  ImGui::EndDisabled();
  ImGui::Spacing();

  const float wide = font * 13.0f;
  auto cells = [&](const char *id, const char *hint, std::string &formula, bool name) {
    ImGui::PushID(id);
    changed |= InputWords("##cells", hint, formula, wide);
    ImGui::SameLine(0.0f, 2.0f);
    if (Widgets::IconButton(Icons::SquareDashed, "The cells chosen on the sheet now")) {
      formula = (name ? "=" : "") + chosen;
      changed = true;
    }
    ImGui::PopID();
  };
  if (!scatter) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Categories");
    ImGui::SameLine(font * 7.5f);
    cells("categories", "1, 2, 3...", c.Categories, false);
  }
  int remove = -1, up = -1;
  if (ImGui::BeginTable("##series", scatter ? 5 : 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                        ImVec2(0.0f, std::min(font * 2.1f * static_cast<float>(c.Data.size() + 1), font * 17.0f)))) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("");
    ImGui::TableSetupColumn("Series");
    ImGui::TableSetupColumn("Values");
    if (scatter)
      ImGui::TableSetupColumn("Across");
    ImGui::TableSetupColumn("");
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < c.Data.size(); ++i) {
      GridChart::Series &s = c.Data[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      uint32_t colour = s.Colour.value_or(s.Now);
      bool none = false;
      ImGui::BeginDisabled(round);
      if (Widgets::ColorButton("##colour", Icons::PaintBucket, "Its colour", colour, m_ThemeColours, "Automatic", &none, "Theme")) {
        s.Colour = none ? std::nullopt : std::optional(colour);
        changed = true;
      }
      ImGui::EndDisabled();
      ImGui::TableNextColumn();
      cells("name", s.Shown.c_str(), s.Name, true);
      if (!s.Shown.empty() && s.Name != s.Shown)
        ImGui::SetItemTooltip("%s", s.Shown.c_str());
      ImGui::TableNextColumn();
      cells("values", "Cells", s.Values, false);
      if (scatter) {
        ImGui::TableNextColumn();
        cells("x", "1, 2, 3...", s.X, false);
      }
      ImGui::TableNextColumn();
      ImGui::BeginDisabled(i == 0);
      if (Widgets::IconButton(Icons::ChevronUp, "Before the one above it"))
        up = static_cast<int>(i);
      ImGui::EndDisabled();
      ImGui::SameLine(0.0f, 2.0f);
      if (Widgets::IconButton(Icons::Trash2, "Take it out", false, c.Data.size() > 1))
        remove = static_cast<int>(i);
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  if (up > 0)
    std::swap(c.Data[static_cast<size_t>(up)], c.Data[static_cast<size_t>(up) - 1]), changed = true;
  if (remove >= 0)
    c.Data.erase(c.Data.begin() + remove), changed = true;
  if (ImGui::Button("Add Series")) {
    GridChart::Series s;
    s.Values = chosen;
    if (scatter && !c.Data.empty())
      s.X = c.Data.back().X;
    c.Data.push_back(std::move(s));
    changed = true;
  }
  ImGui::SetItemTooltip("Of the chosen cells: %s", chosen.c_str());
  ImGui::EndDisabled();

  if (!round) {
    ImGui::SeparatorText("Axes");
    auto row = [&](const char *label) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(label);
      ImGui::SameLine(font * 7.5f);
    };
    const bool across = c.Type == DocumentCore::ChartType::Bar;
    row(across ? "Up" : "Across");
    changed |= InputWords("##x-title", "No title", c.XTitle, wide);
    row(across ? "Across" : "Up");
    changed |= InputWords("##y-title", "No title", c.YTitle, wide);
    row("From");
    auto number = [&](const char *id, std::string &text, std::optional<double> &to) {
      if (!InputWords(id, "Automatic", text, font * 5.5f))
        return;
      char *end = nullptr;
      const double v = std::strtod(text.c_str(), &end);
      to = end != text.c_str() && std::isfinite(v) ? std::optional(v) : std::nullopt;
      changed = true;
    };
    number("##min", d.Min, c.Min);
    ImGui::SameLine();
    ImGui::TextUnformatted("to");
    ImGui::SameLine();
    number("##max", d.Max, c.Max);
    ImGui::SameLine(0.0f, font);
    changed |= ImGui::Checkbox("Gridlines", &c.Gridlines);
  }
  if (!d.Error.empty()) {
    ImGui::PushTextWrapPos(font * 34.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", d.Error.c_str());
    ImGui::PopTextWrapPos();
  }
  ImGui::End();
  if (changed) {
    // Straight away: what can't be is said here, and left to be put right.
    d.Error.clear();
    if (m_Editor([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetChart(sheet, d.Object, c, why); }, d.Error))
      d.Read = false;
  }
}

// ---------------------------------------------------------------------------
// Panes

GridView::Spot GridView::PlaceAt(ImVec2 p) const {
  const Pane &pane = m_Panes[PaneOf(p)];
  return {(p.x - pane.Min.x + double(pane.X)) / m_Scale, (p.y - pane.Min.y + double(pane.Y)) / m_Scale};
}

void GridView::SetPanes(uint32_t rows, uint32_t columns, float splitX, float splitY) {
  if (m_Typing && !CommitTyping())
    return;
  Sheet &s = Now();
  const DocumentCore::GridSheet was = s.Info;
  if (m_Edit) {
    if (!Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.SetPanes(m_Sheet, rows, columns, splitX, splitY, why); }))
      return;
  } else {
    s.Info.FrozenRows = rows, s.Info.FrozenColumns = columns;
    s.Info.SplitX = splitX, s.Info.SplitY = splitY;
  }
  // What scrolls stays where it was; a part that's gone leaves the one that
  // was being used.
  auto keep = [](double &at, double &lead, bool &inLead, double before, double after, bool split, bool splits) {
    at += before;
    if (split && !splits && inLead)
      at = lead;
    if (!split && splits)
      lead = at;
    if (!splits)
      inLead = false;
    at = std::max(0.0, at - after);
  };
  Sheet &n = Now();
  keep(n.X, n.LeadX, n.InLeadX, was.Columns.StartOf(was.FrozenColumns), n.Info.Columns.StartOf(columns), was.SplitX > 0, splitX > 0);
  keep(n.Y, n.LeadY, n.InLeadY, was.Rows.StartOf(was.FrozenRows), n.Info.Rows.StartOf(rows), was.SplitY > 0, splitY > 0);
}

void GridView::Freeze(uint32_t rows, uint32_t columns) {
  // What wouldn't leave room to scroll the rest in.
  const DocumentCore::GridSheet &info = Now().Info;
  if (info.Rows.StartOf(rows) * m_Scale > (m_CellsMax.y - m_GridMin.y) * 0.8f || info.Columns.StartOf(columns) * m_Scale > (m_CellsMax.x - m_GridMin.x) * 0.8f) {
    Say("That's more than there's room for: choose a cell nearer the top left, or zoom out");
    return;
  }
  SetPanes(rows, columns, 0, 0);
}

// Above and to the left of the chosen cell, or down the middle.
void GridView::Split() {
  const Sheet &s = Now();
  if (s.Info.SplitX > 0 || s.Info.SplitY > 0) {
    SetPanes(0, 0, 0, 0);
    return;
  }
  const float width = m_CellsMax.x - m_GridMin.x, height = m_CellsMax.y - m_GridMin.y;
  const float x = LineAt(false, s.Range.Column0) - m_GridMin.x, y = LineAt(true, s.Range.Row0) - m_GridMin.y;
  const bool inX = x > 30 && x < width - 60, inY = y > 20 && y < height - 60;
  const float splitX = inX ? x : inY ? 0 : std::floor(width / 2), splitY = inY ? y : inX ? 0 : std::floor(height / 2);
  SetPanes(0, 0, splitX / m_Units, splitY / m_Units);
  Sheet &n = Now();
  if (splitX > 0)
    n.X = inX ? n.Info.Columns.StartOf(s.Range.Column0) : n.X + splitX / m_Scale;
  if (splitY > 0)
    n.Y = inY ? n.Info.Rows.StartOf(s.Range.Row0) : n.Y + splitY / m_Scale;
}

void GridView::DrawPanesMenu() {
  const Sheet &s = Now();
  const DocumentCore::GridSheet &info = s.Info;
  const bool frozen = info.FrozenRows || info.FrozenColumns, split = info.SplitX > 0 || info.SplitY > 0;
  const std::string at = DocumentCore::CellName({s.Range.Row0, s.Range.Column0});
  if (ImGui::MenuItem(("Freeze Above and Left of " + at).c_str(), nullptr, false, s.Range.Row0 > 0 || s.Range.Column0 > 0))
    Freeze(s.Range.Row0, s.Range.Column0);
  if (ImGui::MenuItem("Freeze the Top Row", nullptr, info.FrozenRows == 1 && !info.FrozenColumns))
    Freeze(1, 0);
  if (ImGui::MenuItem("Freeze the First Column", nullptr, info.FrozenColumns == 1 && !info.FrozenRows))
    Freeze(0, 1);
  if (ImGui::MenuItem("Unfreeze", nullptr, false, frozen))
    SetPanes(0, 0, 0, 0);
  ImGui::Separator();
  if (ImGui::MenuItem(split ? "Remove the Split" : "Split", nullptr, false))
    Split();
}

// The bars between a split sheet's parts, dragged; twice, and it's gone.
// True when the mouse is theirs.
bool GridView::HandleSplit(ImVec2 mouse, bool inside, bool pressed) {
  Sheet &s = Now();
  if (m_Splitting) {
    const bool x = *m_Splitting & 1, y = *m_Splitting & 2;
    ImGui::SetMouseCursor(x && y ? ImGuiMouseCursor_ResizeAll : x ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    // (It follows the mouse, and is one step once it's let go.)
    if (x)
      s.Info.SplitX = std::clamp(mouse.x - m_GridMin.x, 1.0f, m_CellsMax.x - m_GridMin.x) / m_Units;
    if (y)
      s.Info.SplitY = std::clamp(mouse.y - m_GridMin.y, 1.0f, m_CellsMax.y - m_GridMin.y) / m_Units;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
      return true;
    m_Splitting.reset();
    auto ends = [&](float at, float room) { return at * m_Units < 24 || at * m_Units > room - 24 ? 0.0f : at; };
    const float toX = x ? ends(s.Info.SplitX, m_CellsMax.x - m_GridMin.x) : m_SplitWas.first;
    const float toY = y ? ends(s.Info.SplitY, m_CellsMax.y - m_GridMin.y) : m_SplitWas.second;
    s.Info.SplitX = m_SplitWas.first, s.Info.SplitY = m_SplitWas.second;
    if (toX != m_SplitWas.first || toY != m_SplitWas.second)
      SetPanes(0, 0, toX, toY);
    return true;
  }
  if (!inside || m_Dragging || m_Filling || m_Sizing || m_ObjectDrag)
    return false;
  const int over = (s.Info.SplitX > 0 && mouse.x >= m_LeadMax.x - 1 && mouse.x <= m_CellsMin.x + 1 ? 1 : 0) |
                   (s.Info.SplitY > 0 && mouse.y >= m_LeadMax.y - 1 && mouse.y <= m_CellsMin.y + 1 ? 2 : 0);
  if (!over)
    return false;
  ImGui::SetMouseCursor(over == 3 ? ImGuiMouseCursor_ResizeAll : over == 1 ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
  if (pressed && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    SetPanes(0, 0, over & 1 ? 0 : s.Info.SplitX, over & 2 ? 0 : s.Info.SplitY);
  } else if (pressed) {
    ImGui::SetWindowFocus();
    m_Splitting = over;
    m_SplitWas = {s.Info.SplitX, s.Info.SplitY};
  }
  return true;
}

} // namespace Sepia
