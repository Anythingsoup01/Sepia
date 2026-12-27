#include "Sepia/View/GridView.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/OpenUri.h"
#include "Sepia/UI/Widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace Sepia {

using DocumentCore::CellRange;
using DocumentCore::CellRef;
using DocumentCore::GridAxis;

static constexpr int64_t TileSize = RenderWorker::TileSize;
static constexpr size_t UploadsPerFrame = 6;
static constexpr float ZoomStep = 1.1f;
static constexpr float SplitBar = 6.0f; // Between a split sheet's parts

static const ImU32 HeadingBack = IM_COL32(48, 48, 53, 255);
static const ImU32 HeadingChosen = IM_COL32(66, 82, 74, 255);
static const ImU32 HeadingLine = IM_COL32(78, 78, 84, 255);
static const ImU32 HeadingText = IM_COL32(200, 200, 205, 255);
static const ImU32 HeadingTextChosen = IM_COL32(160, 230, 190, 255);
static const ImU32 ChosenEdge = IM_COL32(33, 135, 80, 255);
static const ImU32 ChosenFill = IM_COL32(33, 135, 80, 38);
static const ImU32 MatchFill = IM_COL32(255, 170, 0, 80);
static const ImU32 MatchNowFill = IM_COL32(255, 120, 0, 130);

GridView::GridView(DocumentCore::IGrid &grid) : m_Grid(grid) {
  for (uint32_t i = 0; i < grid.GetSheetCount(); ++i) {
    Sheet sheet;
    sheet.Info = grid.GetSheet(i);
    sheet.Range = sheet.Info.Selected;
    sheet.Anchor = sheet.Active = {sheet.Range.Row0, sheet.Range.Column0};
    // Scrolled as it was left.
    const DocumentCore::GridSheet &info = sheet.Info;
    const bool parted = info.SplitX > 0 || info.SplitY > 0 || info.FrozenRows || info.FrozenColumns;
    const CellRef last = parted ? info.SplitCorner : info.Corner;
    sheet.LeadX = info.Columns.StartOf(info.Corner.Column), sheet.LeadY = info.Rows.StartOf(info.Corner.Row);
    sheet.X = std::max(0.0, info.Columns.StartOf(info.SplitX > 0 || info.FrozenColumns ? last.Column : info.Corner.Column) - info.Columns.StartOf(info.FrozenColumns));
    sheet.Y = std::max(0.0, info.Rows.StartOf(info.SplitY > 0 || info.FrozenRows ? last.Row : info.Corner.Row) - info.Rows.StartOf(info.FrozenRows));
    m_Sheets.push_back(std::move(sheet));
  }
  if (m_Sheets.empty())
    m_Sheets.emplace_back();
  m_Sheet = std::min<uint32_t>(grid.GetActiveSheet(), static_cast<uint32_t>(m_Sheets.size() - 1));
  m_SearchFrom = {m_Sheet, Now().Active};
}

void GridView::Attach(RenderWorker &worker, size_t budgetBytes) {
  m_Worker = &worker;
  m_Client = worker.AddClient();
  m_Budget = budgetBytes;
  m_Stale = m_ObjectsStale = true;
}

void GridView::Detach() {
  // The worker's about to go, and with it a search it hasn't got to.
  if (IsSearching())
    m_Search.reset();
  m_Worker = nullptr;
  m_Tiles.clear();
  m_Bytes = 0;
  m_Hovered.reset();
  m_Dragging = false;
  m_Typing.reset();
  m_ObjectDrag.reset();
  m_ObjectText.reset();
  m_Splitting.reset();
  m_Sizing.reset();
  m_Filling.reset();
  m_Naming.reset();
  m_DraggedTab.reset();
  m_Message.clear();
}

void GridView::ColoursChanged() {
  for (auto &[key, tile] : m_Tiles)
    tile.Stale = true;
}

// ---------------------------------------------------------------------------
// Places

int64_t GridView::Pixel(double points) const { return std::llround(points * m_Scale); }

const CellRange *GridView::MergedAt(CellRef cell) const {
  for (const CellRange &m : m_Sheets[m_Sheet].Info.Merged)
    if (m.Contains(cell))
      return &m;
  return nullptr;
}

CellRange GridView::Grown(CellRange r) const {
  // Again and again: one it grows over may bring in another. Whole rows
  // and columns stay as they are.
  const Sheet &s = m_Sheets[m_Sheet];
  if (r.Row1 - r.Row0 + 1 >= s.Info.Rows.GetCount() || r.Column1 - r.Column0 + 1 >= s.Info.Columns.GetCount())
    return r;
  for (bool grew = true; grew;) {
    grew = false;
    for (const CellRange &m : s.Info.Merged) {
      if (!m.Meets(r))
        continue;
      const CellRange all{std::min(r.Row0, m.Row0), std::min(r.Column0, m.Column0), std::max(r.Row1, m.Row1),
                          std::max(r.Column1, m.Column1)};
      grew |= !(all == r);
      r = all;
    }
  }
  return r;
}

void GridView::Select(CellRef anchor, CellRef active, bool follow) {
  Sheet &s = Now();
  s.Anchor = anchor;
  s.Active = active;
  s.Range = Grown({std::min(anchor.Row, active.Row), std::min(anchor.Column, active.Column),
                   std::max(anchor.Row, active.Row), std::max(anchor.Column, active.Column)});
  m_SearchFrom = {m_Sheet, active};
  m_Chosen.clear();
  m_ChartRead = false;
  m_Message.clear();
  if (follow)
    m_Follow = active;
  Selected();
}

void GridView::Selected() {
  m_Stale = !m_Worker;
  if (!m_Worker)
    return;
  const Sheet &s = Now();
  std::unique_lock pause = m_Worker->Pause();
  m_Current = m_Grid.GetCell(m_Sheet, s.Anchor);
  const CellRange *merged = MergedAt(s.Anchor);
  const bool one = s.Range.Row0 == s.Range.Row1 && s.Range.Column0 == s.Range.Column1;
  m_Choices.clear();
  m_HasList = false;
  if (m_Edit)
    m_Choices = m_Edit->GetChoices(m_Sheet, s.Anchor, m_HasList), m_Style = m_Edit->GetStyle(m_Sheet, s.Anchor);
  m_Totals = one || (merged && *merged == s.Range) ? DocumentCore::GridTotals{} : m_Grid.GetTotals(m_Sheet, s.Range);
}

std::pair<float, float> GridView::Room(bool rows) const {
  const Sheet &s = m_Sheets[m_Sheet];
  if (IsSplit(rows) && (rows ? s.InLeadY : s.InLeadX))
    return rows ? std::pair(m_GridMin.y, m_LeadMax.y) : std::pair(m_GridMin.x, m_LeadMax.x);
  return rows ? std::pair(m_CellsMin.y, m_CellsMax.y) : std::pair(m_CellsMin.x, m_CellsMax.x);
}

// Scrolls no more than it takes to have a cell in sight.
void GridView::Follow(CellRef cell) {
  Sheet &s = Now();
  auto along = [&](const GridAxis &axis, uint32_t index, uint32_t frozen, float room, double &at) {
    if (index < frozen)
      return;
    const double origin = axis.StartOf(frozen);
    const double from = axis.StartOf(index) - origin, to = axis.StartOf(index + 1) - origin;
    const double view = std::max(1.0f, room) / m_Scale;
    if (from < at || to - from > view)
      at = from;
    else if (to > at + view)
      at = to - view;
  };
  const auto [left, right] = Room(false);
  const auto [top, bottom] = Room(true);
  along(s.Info.Columns, cell.Column, s.Info.FrozenColumns, right - left, Scrolled(false));
  along(s.Info.Rows, cell.Row, s.Info.FrozenRows, bottom - top, Scrolled(true));
}

// The next cell that way that isn't hidden, out of a merged one it's in.
CellRef GridView::Step(CellRef from, int rows, int columns) const {
  const DocumentCore::GridSheet &info = m_Sheets[m_Sheet].Info;
  auto along = [](const GridAxis &axis, int64_t at, int by) {
    const int64_t count = axis.GetCount();
    int64_t to = at;
    while (by != 0) {
      const int64_t next = to + (by > 0 ? 1 : -1);
      if (next < 0 || next >= count)
        break;
      to = next;
      if (axis.SizeOf(static_cast<uint32_t>(to)) > 0) {
        at = to;
        by += by > 0 ? -1 : 1;
      } else if (by > 0) {
        // Over many hidden ones at once.
        to = std::max<int64_t>(to, int64_t(axis.At(axis.StartOf(static_cast<uint32_t>(to)) + 1e-6)) - 1);
      }
    }
    return static_cast<uint32_t>(at);
  };
  if (const CellRange *m = MergedAt(from)) {
    if (rows)
      from.Row = rows > 0 ? m->Row1 : m->Row0;
    if (columns)
      from.Column = columns > 0 ? m->Column1 : m->Column0;
  }
  if (rows)
    from.Row = along(info.Rows, from.Row, rows);
  if (columns)
    from.Column = along(info.Columns, from.Column, columns);
  if (const CellRange *m = MergedAt(from))
    from = {m->Row0, m->Column0};
  return from;
}

void GridView::ShowSheet(uint32_t sheet) {
  if (sheet >= m_Sheets.size() || sheet == m_Sheet)
    return;
  CommitObjectText();
  m_Chosen.clear();
  m_ObjectDrag.reset();
  m_ObjectsStale = true;
  m_Sheet = sheet;
  m_Dragging = false;
  m_Hovered.reset();
  m_TabFollow = true;
  m_SearchFrom = {sheet, Now().Active};
  Selected();
}

void GridView::NextSheet(int direction) {
  for (int64_t i = int64_t(m_Sheet) + direction; i >= 0 && i < int64_t(m_Sheets.size()); i += direction)
    if (!m_Sheets[static_cast<size_t>(i)].Info.Hidden) {
      ShowSheet(static_cast<uint32_t>(i));
      return;
    }
}

uint32_t GridView::GetTopRow() const {
  const Sheet &s = m_Sheets[m_Sheet];
  return s.Info.Rows.At(s.Info.Rows.StartOf(s.Info.FrozenRows) + s.Y + 0.01);
}

void GridView::SetPosition(uint32_t sheet, uint32_t row) {
  if (sheet >= m_Sheets.size() || m_Sheets[sheet].Info.Hidden)
    return;
  ShowSheet(sheet);
  Sheet &s = Now();
  row = std::min(row, std::max(s.Info.UsedRows, 1u) - 1);
  s.Y = std::max(0.0, s.Info.Rows.StartOf(row) - s.Info.Rows.StartOf(s.Info.FrozenRows));
}

void GridView::GoTo(uint32_t sheet, const CellRange &range) {
  if (sheet >= m_Sheets.size())
    return;
  const Sheet &from = Now();
  m_Back.emplace_back(m_Sheet, from.Range, from.X, from.Y);
  if (m_Back.size() > 100)
    m_Back.erase(m_Back.begin());
  ShowSheet(sheet);
  Sheet &s = Now();
  const CellRef first{std::min(range.Row0, s.Info.Rows.GetCount() - 1), std::min(range.Column0, s.Info.Columns.GetCount() - 1)};
  const CellRef last{std::min(range.Row1, s.Info.Rows.GetCount() - 1), std::min(range.Column1, s.Info.Columns.GetCount() - 1)};
  Select(first, last, false);
  m_Follow = first;
}

void GridView::GoBack() {
  if (m_Back.empty())
    return;
  const auto [sheet, range, x, y] = m_Back.back();
  m_Back.pop_back();
  ShowSheet(sheet);
  Select({range.Row0, range.Column0}, {range.Row1, range.Column1}, false);
  Now().X = x;
  Now().Y = y;
  m_Follow.reset();
}

std::string GridView::GetSelectedText() {
  if (!m_Worker)
    return {};
  std::unique_lock pause = m_Worker->Pause();
  return m_Grid.GetText(m_Sheet, Now().Range);
}

void GridView::SelectAll() {
  const DocumentCore::GridSheet &info = Now().Info;
  Now().Anchor = Now().Active = {0, 0};
  Now().Range = {0, 0, info.Rows.GetCount() - 1, info.Columns.GetCount() - 1};
  m_Chosen.clear();
  m_ChartRead = false;
  Selected();
}

float GridView::FitZoom(bool rows, float unitsPerPoint) const {
  const Sheet &s = m_Sheets[m_Sheet];
  const double w = s.Info.Columns.StartOf(s.Info.UsedColumns), h = s.Info.Rows.StartOf(s.Info.UsedRows);
  if (w <= 0 || h <= 0)
    return 0;
  float zoom = static_cast<float>((m_CellsMax.x - m_GridMin.x - 2) / (w * unitsPerPoint));
  if (rows)
    zoom = std::min(zoom, static_cast<float>((m_CellsMax.y - m_GridMin.y - 2) / (h * unitsPerPoint)));
  return zoom;
}

// ---------------------------------------------------------------------------
// Find

void GridView::Search(const std::string &text, bool matchCase) {
  m_Matches.clear();
  m_Match = -1;
  m_Search.reset();
  if (text.empty() || !m_Worker) {
    if (m_Worker)
      m_Worker->SetTask({});
    return;
  }
  m_Search = std::make_shared<SearchJob>();
  // (It may finish after it's no longer wanted, so it keeps its own.)
  m_Worker->SetTask([job = m_Search, grid = &m_Grid, text, matchCase] {
    if (grid->Find(text, matchCase, job->Place, job->Found))
      return true;
    job->Done = true;
    return false;
  });
}

void GridView::NextMatch(bool backwards) {
  const int count = static_cast<int>(m_Matches.size());
  if (!count)
    return;
  m_Match = m_Match < 0 ? 0 : (m_Match + (backwards ? count - 1 : 1)) % count;
  const DocumentCore::GridMatch &match = m_Matches[static_cast<size_t>(m_Match)];
  const auto from = m_SearchFrom;
  ShowSheet(match.Sheet);
  Select(match.Cell, match.Cell);
  m_SearchFrom = from;
}

// ---------------------------------------------------------------------------
// Tiles

void GridView::TakeTiles() {
  ++m_Frame;
  std::vector<RenderWorker::Result> finished;
  m_Worker->TakeResults(m_Client, UploadsPerFrame, finished);
  for (RenderWorker::Result &result : finished) {
    const RenderWorker::Job &job = result.Request;
    if (result.Ok && result.Bitmap.IsValid() && result.Night == m_Worker->IsNight() &&
        job.Scale == m_Scale) {
      Tile &tile = m_Tiles[{job.Page, job.Scale, job.X, job.Y}];
      const DocumentCore::PageBitmap &b = result.Bitmap;
      if (tile.Texture)
        tile.Texture->SetData(b.Pixels.data(), b.Width, b.Height);
      else
        tile.Texture = Ferret::Texture2D::Create(b.Pixels.data(), b.Width, b.Height);
      m_Bytes += b.Pixels.size() - tile.Bytes;
      tile.Bytes = b.Pixels.size();
      tile.Stale = false;
      tile.LastUsed = m_Frame;
    }
    m_Worker->Recycle(std::move(result.Bitmap));
  }
}

void GridView::FinishTiles() {
  // What's on screen first, then what scrolling a little would show.
  m_Wanted.insert(m_Wanted.end(), m_Soon.begin(), m_Soon.end());
  m_Worker->SetQueue(m_Client, m_Wanted);
  m_Wanted.clear();
  m_Soon.clear();
  if (m_Bytes <= m_Budget)
    return;
  std::vector<std::pair<uint64_t, TileKey>> old;
  for (const auto &[key, tile] : m_Tiles)
    if (tile.LastUsed < m_Frame)
      old.emplace_back(tile.LastUsed, key);
  std::sort(old.begin(), old.end());
  for (const auto &[used, key] : old) {
    if (m_Bytes <= m_Budget)
      break;
    auto it = m_Tiles.find(key);
    m_Bytes -= it->second.Bytes;
    m_Tiles.erase(it);
  }
}

void GridView::DrawPart(ImDrawList *draw, ImVec2 min, ImVec2 max, int64_t x, int64_t y) {
  if (max.x <= min.x || max.y <= min.y)
    return;
  const Sheet &s = Now();
  const int64_t wide = Pixel(s.Info.Columns.GetLength()), tall = Pixel(s.Info.Rows.GetLength());
  const int64_t x1 = std::min<int64_t>(wide, x + static_cast<int64_t>(max.x - min.x));
  const int64_t y1 = std::min<int64_t>(tall, y + static_cast<int64_t>(max.y - min.y));
  draw->PushClipRect(min, ImVec2(min.x + float(x1 - x), min.y + float(y1 - y)), true);
  draw->AddRectFilled(min, max, m_Worker->IsNight() ? IM_COL32(28, 28, 28, 255) : IM_COL32_WHITE);
  auto screen = [&](int64_t px, int64_t py) { return ImVec2(min.x + float(px - x), min.y + float(py - y)); };
  for (int64_t ty = y / TileSize; ty * TileSize < y1; ++ty)
    for (int64_t tx = x / TileSize; tx * TileSize < x1; ++tx) {
      const ImVec2 a = screen(tx * TileSize, ty * TileSize), b = screen((tx + 1) * TileSize, (ty + 1) * TileSize);
      const auto it = m_Tiles.find({m_Sheet, m_Scale, tx, ty});
      const bool have = it != m_Tiles.end() && it->second.Texture;
      if (!have || it->second.Stale)
        m_Wanted.push_back({m_Sheet, m_Scale, true, tx, ty});
      if (have) {
        it->second.LastUsed = m_Frame;
        draw->AddImage(it->second.Texture->GetImGuiTextureID(), a, b);
        continue;
      }
      // Until it's drawn: what there is of the zoom before, stretched.
      if (m_LastScale <= 0)
        continue;
      const double k = double(m_LastScale) / m_Scale, size = double(TileSize) / k;
      draw->PushClipRect(a, b, true);
      for (int64_t oy = int64_t(double(ty * TileSize) * k) / TileSize; double(oy) * size < double((ty + 1) * TileSize); ++oy)
        for (int64_t ox = int64_t(double(tx * TileSize) * k) / TileSize; double(ox) * size < double((tx + 1) * TileSize); ++ox) {
          const auto before = m_Tiles.find({m_Sheet, m_LastScale, ox, oy});
          if (before == m_Tiles.end() || !before->second.Texture)
            continue;
          before->second.LastUsed = m_Frame;
          draw->AddImage(before->second.Texture->GetImGuiTextureID(),
                         ImVec2(min.x + float(double(ox) * size - double(x)), min.y + float(double(oy) * size - double(y))),
                         ImVec2(min.x + float(double(ox + 1) * size - double(x)), min.y + float(double(oy + 1) * size - double(y))));
        }
      draw->PopClipRect();
    }
  // The row of tiles below and above what's on screen, ready for scrolling.
  if (max.y == m_CellsMax.y && max.x == m_CellsMax.x)
    for (int64_t ty : {(y1 - 1) / TileSize + 1, y / TileSize - 1})
      for (int64_t tx = x / TileSize; ty >= 0 && ty * TileSize < tall && tx * TileSize < x1; ++tx)
        if (const auto it = m_Tiles.find({m_Sheet, m_Scale, tx, ty}); it == m_Tiles.end() || it->second.Stale)
          m_Soon.push_back({m_Sheet, m_Scale, true, tx, ty});
        else
          it->second.LastUsed = m_Frame;
  DrawChosen(draw, min, max, x, y);
  DrawObjectFrames(draw, {min, max, x, y});
  draw->PopClipRect();
}

// The chosen cells and find's matches, over the part.
void GridView::DrawChosen(ImDrawList *draw, ImVec2 min, ImVec2 max, int64_t x, int64_t y) {
  const Sheet &s = Now();
  // Kept near the part: farther than this, floats lose pixels.
  auto box = [&](const CellRange &r, ImVec2 &a, ImVec2 &b) {
    auto clamp = [](int64_t v) { return float(std::clamp<int64_t>(v, -100000, 100000)); };
    a = ImVec2(min.x + clamp(Pixel(s.Info.Columns.StartOf(r.Column0)) - x), min.y + clamp(Pixel(s.Info.Rows.StartOf(r.Row0)) - y));
    b = ImVec2(min.x + clamp(Pixel(s.Info.Columns.StartOf(r.Column1 + 1)) - x),
               min.y + clamp(Pixel(s.Info.Rows.StartOf(r.Row1 + 1)) - y));
  };
  ImVec2 a, b;
  if (!m_Matches.empty()) {
    const uint32_t row0 = s.Info.Rows.At(double(y) / m_Scale), row1 = s.Info.Rows.At((double(y) + max.y - min.y) / m_Scale);
    auto it = std::lower_bound(m_Matches.begin(), m_Matches.end(), std::pair{m_Sheet, row0},
                               [](const DocumentCore::GridMatch &m, const std::pair<uint32_t, uint32_t> &at) {
                                 return std::pair{m.Sheet, m.Cell.Row} < at;
                               });
    for (; it != m_Matches.end() && it->Sheet == m_Sheet && it->Cell.Row <= row1; ++it) {
      const CellRange *merged = MergedAt(it->Cell);
      box(merged ? *merged : CellRange{it->Cell.Row, it->Cell.Column, it->Cell.Row, it->Cell.Column}, a, b);
      if (b.x > min.x && a.x < max.x)
        draw->AddRectFilled(a, ImVec2(b.x - 1, b.y - 1), it - m_Matches.begin() == m_Match ? MatchNowFill : MatchFill);
    }
  }
  if (m_Typing)
    DrawReferences(draw, box);
  else if (m_ChartData.Open || !m_Chosen.empty())
    DrawChartCells(draw, box);
  if (!m_Chosen.empty())
    return; // Something over the cells is, instead of them
  box(s.Range, a, b);
  const CellRange *merged = MergedAt(s.Anchor);
  const CellRange anchor = merged ? *merged : CellRange{s.Anchor.Row, s.Anchor.Column, s.Anchor.Row, s.Anchor.Column};
  if (!(anchor == s.Range)) {
    // Shaded, all but the cell the choosing began at.
    ImVec2 c, d;
    box(anchor, c, d);
    draw->AddRectFilled(a, ImVec2(b.x, c.y), ChosenFill);
    draw->AddRectFilled(ImVec2(a.x, d.y), b, ChosenFill);
    draw->AddRectFilled(ImVec2(a.x, c.y), ImVec2(c.x, d.y), ChosenFill);
    draw->AddRectFilled(ImVec2(d.x, c.y), ImVec2(b.x, d.y), ChosenFill);
  }
  if (m_Copied && m_Copied->Sheet == s.Info.Id) {
    ImVec2 c, d;
    box(m_Copied->Range, c, d);
    DrawDashed(draw, c, d, IM_COL32(60, 120, 215, 255));
  }
  if (m_Filling) {
    ImVec2 c, d;
    box(*m_Filling, c, d);
    draw->AddRect(c, d, IM_COL32(33, 135, 80, 170), 0, 0, 2.0f);
  }
  // Inside the edge where the part begins, so it isn't cut off there.
  draw->AddRect(ImVec2(std::max(a.x - 1, min.x), std::max(a.y - 1, min.y)), b, ChosenEdge, 0, 0, 2.0f);
  // To fill others from them: a square at their corner.
  if (m_Edit && !m_Typing && m_Chosen.empty() && s.Range.Row1 + 1 < s.Info.Rows.GetCount() && s.Range.Column1 + 1 < s.Info.Columns.GetCount()) {
    draw->AddRectFilled(ImVec2(b.x - 5, b.y - 5), ImVec2(b.x + 3, b.y + 3), IM_COL32_WHITE);
    draw->AddRectFilled(ImVec2(b.x - 4, b.y - 4), ImVec2(b.x + 2, b.y + 2), ChosenEdge);
  }
}

// ---------------------------------------------------------------------------
// The view

void GridView::Draw(float &zoom, float unitsPerPoint) {
  if (!m_Worker)
    return;
  if (m_Search && m_Search->Done) {
    m_Matches = std::move(m_Search->Found);
    m_Search.reset();
    // The first from here on.
    const auto [sheet, at] = m_SearchFrom;
    const auto it = std::lower_bound(m_Matches.begin(), m_Matches.end(), std::tuple{sheet, at.Row, at.Column},
                                     [](const DocumentCore::GridMatch &m, const std::tuple<uint32_t, uint32_t, uint32_t> &to) {
                                       return std::tuple{m.Sheet, m.Cell.Row, m.Cell.Column} < to;
                                     });
    m_Match = static_cast<int>(it - m_Matches.begin()) - 1;
    if (it == m_Matches.end())
      m_Match = -1;
    NextMatch(false);
  }
  if (m_Stale)
    Selected();
  ReadObjects();
  HandleTyping();
  DrawBar();
  const float tabs = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
  DrawCells(zoom, unitsPerPoint, ImGui::GetContentRegionAvail().y - tabs);
  DrawTabs();
  DrawSort();
  DrawChartData();
}

// Which cell it is, to type another in, and what's in it.
void GridView::DrawBar() {
  const float font = ImGui::GetFontSize();
  const Sheet &s = Now();
  const CellRange *merged = MergedAt(s.Anchor);
  const bool one = (s.Range.Row0 == s.Range.Row1 && s.Range.Column0 == s.Range.Column1) || (merged && *merged == s.Range);
  std::string name = DocumentCore::CellName(m_Typing ? m_Typing->At : s.Anchor);
  if (!one && m_Dragging && !m_Typing)
    name = std::to_string(s.Range.Row1 - s.Range.Row0 + 1) + "R x " +
           std::to_string(s.Range.Column1 - s.Range.Column0 + 1) + "C";
  ImGui::SetNextItemWidth(font * 7.0f);
  const ImGuiID id = ImGui::GetID("##cell");
  if (ImGui::GetActiveID() != id)
    std::snprintf(m_Name, sizeof(m_Name), "%s", name.c_str());
  if (ImGui::InputText("##cell", m_Name, sizeof(m_Name),
                       ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
    std::string wanted = m_Name;
    std::erase(wanted, ' ');
    uint32_t sheet = m_Sheet;
    if (const size_t mark = wanted.rfind('!'); mark != std::string::npos) {
      std::string to = std::string(m_Name).substr(0, std::string(m_Name).rfind('!'));
      std::erase(to, '\'');
      for (uint32_t i = 0; i < m_Sheets.size(); ++i)
        if (ImStricmp(m_Sheets[i].Info.Name.c_str(), to.c_str()) == 0 && !m_Sheets[i].Info.Hidden)
          sheet = i;
      wanted = wanted.substr(mark + 1);
    }
    if (const auto range = DocumentCore::ReadCellName(wanted))
      GoTo(sheet, *range);
    ImGui::ClearActiveID();
  }
  ImGui::SetItemTooltip("Type a cell to go to, such as B12 or A1:D8");
  ImGui::SameLine();
  if (m_Edit) {
    // To leave what's typed, to put it in, and to look for a function.
    const bool typing = m_Typing.has_value();
    if (Widgets::IconButton(Icons::X, "Leave the cell as it was (Esc)", false, typing))
      CancelTyping();
    ImGui::SameLine(0.0f, 0.0f);
    if (Widgets::IconButton(Icons::Check, "Put it in the cell (Enter)", false, typing))
      CommitTyping();
    ImGui::SameLine(0.0f, 0.0f);
    if (Widgets::IconButton(Icons::SquareFunction, "Look for a function, and put it in"))
      OpenFunctions();
    DrawFunctions(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f));
    ImGui::SameLine();
    // To type in as well as the cell. On a line of its own, one that has
    // more than one is typed in its cell.
    const bool here = m_Typing && (m_Typing->InBar || m_Typing->Sheet != m_Sheet);
    if (!here)
      m_BarText = m_Typing ? m_Typing->Text : m_Current.Input;
    const bool lines = m_BarText.find('\n') != std::string::npos;
    if (!here)
      std::replace(m_BarText.begin(), m_BarText.end(), '\n', ' ');
    ImGui::SetNextItemWidth(-Widgets::EdgePadding);
    if (DrawTyping("##typing", here ? m_Typing->Text : m_BarText, false, ImVec2(0.0f, 0.0f)) && !here) {
      if (lines) {
        ImGui::ClearActiveID();
        if (!m_Typing)
          BeginTyping(m_Current.Input, true);
      } else if (m_Typing) {
        m_Typing->InBar = true;
        m_Typing->Focus = false;
      } else if (BeginTyping(m_Current.Input, true, true)) {
        m_Typing->Focus = false; // It has it
      } else {
        ImGui::ClearActiveID();
      }
    }
    if (here && m_Typing)
      DrawHints(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + 2.0f));
    return;
  }
  // On one line; the whole of it when the mouse is over.
  std::string line = m_Current.Input;
  std::replace(line.begin(), line.end(), '\n', ' ');
  ImGui::SetNextItemWidth(-Widgets::EdgePadding);
  ImGui::InputText("##content", line.data(), line.size() + 1, ImGuiInputTextFlags_ReadOnly);
  if (!m_Current.Input.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) &&
      (line != m_Current.Input || ImGui::CalcTextSize(line.c_str()).x > ImGui::GetItemRectSize().x)) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(font * 40.0f);
    // (Not all of one that's thousands of lines.)
    const std::string shown = m_Current.Input.size() > 4000 ? m_Current.Input.substr(0, 4000) : m_Current.Input;
    ImGui::TextUnformatted(shown.c_str(), shown.c_str() + shown.size());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

void GridView::DrawCells(float &zoom, float unitsPerPoint, float height) {
  ImGuiIO &io = ImGui::GetIO();
  Sheet &s = Now();
  const DocumentCore::GridSheet &info = s.Info;
  ImGui::BeginChild("##grid", ImVec2(0.0f, std::max(height, 40.0f)), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const ImVec2 min = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
  const float bar = ImGui::GetStyle().ScrollbarSize;
  const bool hovered = ImGui::IsWindowHovered();

  // A new zoom keeps the place under the mouse, or at the corner.
  const float wantedScale = zoom * unitsPerPoint;
  if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f)
    zoom = std::clamp(zoom * std::pow(ZoomStep, io.MouseWheel), 0.1f, 5.0f);
  const float scale = hovered && io.KeyCtrl && io.MouseWheel != 0.0f ? zoom * unitsPerPoint : wantedScale;
  if (scale != m_Scale) {
    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f && io.MousePos.x > m_CellsMin.x && io.MousePos.y > m_CellsMin.y) {
      const double dx = io.MousePos.x - m_CellsMin.x, dy = io.MousePos.y - m_CellsMin.y;
      s.X += dx / m_Scale - dx / scale;
      s.Y += dy / m_Scale - dy / scale;
    }
    m_Units = unitsPerPoint;
    // Only one other zoom is kept, the last with something drawn at it.
    const bool drawn = std::any_of(m_Tiles.begin(), m_Tiles.end(), [&](const auto &t) {
      return std::get<0>(t.first) == m_Sheet && std::get<1>(t.first) == m_Scale;
    });
    if (drawn)
      m_LastScale = m_Scale;
    m_Scale = scale;
    for (auto it = m_Tiles.begin(); it != m_Tiles.end();)
      if (std::get<1>(it->first) != m_Scale && std::get<1>(it->first) != m_LastScale) {
        m_Bytes -= it->second.Bytes;
        it = m_Tiles.erase(it);
      } else {
        ++it;
      }
  }
  TakeTiles();

  // Headings as wide as the numbers they'll have.
  const float headingHeight = info.Headings ? std::floor(ImGui::GetTextLineHeight() + 6.0f) : 0.0f;
  const uint32_t lastRow = info.Rows.At(info.Rows.StartOf(info.FrozenRows) + s.Y + size.y / m_Scale) + 1;
  const std::string widest(std::max<size_t>(3, std::to_string(lastRow).size()), '0');
  const float headingWidth = info.Headings ? std::floor(ImGui::CalcTextSize(widest.c_str()).x + 14.0f) : 0.0f;
  m_GridMin = ImVec2(min.x + headingWidth, min.y + headingHeight);
  // (What's frozen can't take the whole window.)
  m_Units = unitsPerPoint;
  const bool splitX = info.SplitX > 0, splitY = info.SplitY > 0;
  auto lead = [&](float split, const GridAxis &axis, uint32_t frozen, float room) {
    return split > 0 ? std::clamp(std::floor(split * unitsPerPoint), 1.0f, std::max(1.0f, room - bar - SplitBar))
                     : std::floor(std::min(float(Pixel(axis.StartOf(frozen))), room * 0.8f));
  };
  m_LeadMax = ImVec2(m_GridMin.x + lead(info.SplitX, info.Columns, info.FrozenColumns, size.x - headingWidth),
                     m_GridMin.y + lead(info.SplitY, info.Rows, info.FrozenRows, size.y - headingHeight));
  m_CellsMin = ImVec2(m_LeadMax.x + (splitX ? SplitBar : 0), m_LeadMax.y + (splitY ? SplitBar : 0));
  m_CellsMax = ImVec2(min.x + size.x - bar, min.y + size.y - bar);
  const float viewWidth = std::max(1.0f, m_CellsMax.x - m_CellsMin.x), viewHeight = std::max(1.0f, m_CellsMax.y - m_CellsMin.y);

  if (hovered && !io.KeyCtrl) {
    const float line = ImGui::GetFontSize() * 4.5f;
    float across = io.MouseWheelH, down = io.MouseWheel;
    if (io.KeyShift && across == 0.0f)
      std::swap(across, down);
    // The part under the mouse; or the slicer there.
    if ((across == 0.0f && down == 0.0f) || !ScrollObjectAt(io.MousePos, down)) {
      (splitX && io.MousePos.x < m_CellsMin.x ? s.LeadX : s.X) -= across * line / m_Scale;
      (splitY && io.MousePos.y < m_CellsMin.y ? s.LeadY : s.Y) -= down * line / m_Scale;
    }
  }
  // (Not until where the cells are is known: another sheet has other rows
  // and columns frozen.)
  if (!HandleObjectKeys()) {
    if (m_Chosen.empty())
      HandleKeys();
    HandleEditKeys();
  }
  if (m_Follow)
    Follow(*std::exchange(m_Follow, std::nullopt));
  // The scrollbars go as far as there's anything, and a screen more; past
  // that, the keys do.
  const double originX = info.Columns.StartOf(info.FrozenColumns), originY = info.Rows.StartOf(info.FrozenRows);
  auto limit = [&](double &at, const GridAxis &axis, double origin, uint32_t used, float room) {
    at = std::clamp(at, 0.0, std::max(0.0, axis.GetLength() - origin - room / m_Scale + 20 / m_Scale));
    const double most = std::max(axis.StartOf(used) - origin + room * 0.5 / m_Scale, at + room / m_Scale);
    return static_cast<ImS64>(std::ceil(std::min(most, axis.GetLength() - origin + 20 / m_Scale) * m_Scale));
  };
  ImS64 contentWidth = limit(s.X, info.Columns, originX, info.UsedColumns, viewWidth);
  ImS64 contentHeight = limit(s.Y, info.Rows, originY, info.UsedRows, viewHeight);
  auto scroll = [&](const char *id, ImGuiAxis axis, const ImRect &box, double &at, float room, ImS64 content) {
    ImS64 px = std::llround(at * m_Scale);
    const ImS64 before = px;
    ImGui::ScrollbarEx(box, ImGui::GetID(id), axis, &px, static_cast<ImS64>(room), content, ImDrawFlags_None);
    if (px != before)
      at = double(px) / m_Scale;
  };
  scroll("##down", ImGuiAxis_Y, ImRect(m_CellsMax.x, splitY ? m_CellsMin.y : m_GridMin.y, min.x + size.x, m_CellsMax.y), s.Y, viewHeight, contentHeight);
  scroll("##across", ImGuiAxis_X, ImRect(splitX ? m_CellsMin.x : m_GridMin.x, m_CellsMax.y, m_CellsMax.x, min.y + size.y), s.X, viewWidth, contentWidth);
  if (splitX) {
    const float room = std::max(1.0f, m_LeadMax.x - m_GridMin.x);
    const ImS64 content = limit(s.LeadX, info.Columns, 0, info.UsedColumns, room);
    scroll("##across-lead", ImGuiAxis_X, ImRect(m_GridMin.x, m_CellsMax.y, m_LeadMax.x, min.y + size.y), s.LeadX, room, content);
  }
  if (splitY) {
    const float room = std::max(1.0f, m_LeadMax.y - m_GridMin.y);
    const ImS64 content = limit(s.LeadY, info.Rows, 0, info.UsedRows, room);
    scroll("##down-lead", ImGuiAxis_Y, ImRect(m_CellsMax.x, m_GridMin.y, min.x + size.x, m_LeadMax.y), s.LeadY, room, content);
  }
  bool onBar = false;
  for (const char *id : {"##down", "##across", "##down-lead", "##across-lead"})
    onBar |= ImGui::GetActiveID() == ImGui::GetID(id);

  const int64_t frozenX = Pixel(originX), frozenY = Pixel(originY);
  const int64_t x = frozenX + std::llround(s.X * m_Scale), y = frozenY + std::llround(s.Y * m_Scale);

  const int64_t leadX = splitX ? std::llround(s.LeadX * m_Scale) : 0, leadY = splitY ? std::llround(s.LeadY * m_Scale) : 0;
  m_Panes[0] = {m_CellsMin, m_CellsMax, x, y};
  m_Panes[1] = {ImVec2(m_GridMin.x, m_CellsMin.y), ImVec2(m_LeadMax.x, m_CellsMax.y), leadX, y};
  m_Panes[2] = {ImVec2(m_CellsMin.x, m_GridMin.y), ImVec2(m_CellsMax.x, m_LeadMax.y), x, leadY};
  m_Panes[3] = {m_GridMin, m_LeadMax, leadX, leadY};

  // Which cell a place on screen is over, the nearest if outside.
  auto cellAt = [&](ImVec2 p) {
    const double px = p.x < m_CellsMin.x ? std::max(0.0f, p.x - m_GridMin.x) + (m_Dragging && p.x < m_GridMin.x && !info.FrozenColumns ? double(x) : 0)
                                         : double(p.x - m_CellsMin.x) + double(x);
    const double py = p.y < m_CellsMin.y ? std::max(0.0f, p.y - m_GridMin.y) + (m_Dragging && p.y < m_GridMin.y && !info.FrozenRows ? double(y) : 0)
                                         : double(p.y - m_CellsMin.y) + double(y);
    // A split's parts are each a sheet of their own: a drag stays in its.
    auto parted = [&](float at, bool inLead, float cells, float grid, int64_t main, int64_t first) {
      const bool in = m_Dragging || m_Filling ? inLead : at < cells;
      return std::max(0.0, double(at - (in ? grid : cells)) + double(in ? first : main));
    };
    if (splitX || splitY)
      return CellRef{info.Rows.At(((splitY ? parted(p.y, s.InLeadY, m_CellsMin.y, m_GridMin.y, y, leadY) : py) + 0.5) / m_Scale),
                     info.Columns.At(((splitX ? parted(p.x, s.InLeadX, m_CellsMin.x, m_GridMin.x, x, leadX) : px) + 0.5) / m_Scale)};
    return CellRef{info.Rows.At((py + 0.5) / m_Scale), info.Columns.At((px + 0.5) / m_Scale)};
  };
  const ImVec2 mouse = io.MousePos;
  const bool inside = hovered && mouse.x >= min.x && mouse.x < m_CellsMax.x && mouse.y >= min.y && mouse.y < m_CellsMax.y && !onBar;
  bool overColumns = inside && mouse.y < m_GridMin.y, overRows = inside && mouse.x < m_GridMin.x;
  bool overCells = inside && !overColumns && !overRows;
  const uint32_t lastR = info.Rows.GetCount() - 1, lastC = info.Columns.GetCount() - 1;

  // The button for a cell's list is over the cells beside it.
  ImVec2 cellMin, cellMax;
  CellBox(s.Anchor, cellMin, cellMax);
  const float button = std::floor(ImGui::GetFontSize() * 1.2f);
  const bool overButton = m_HasList && !m_Typing && overCells && mouse.x >= cellMax.x && mouse.x < cellMax.x + button &&
                          mouse.y >= cellMax.y - button - 1 && mouse.y < cellMax.y;
  bool pressed = inside && !overButton && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  // (Those that take the mouse leave none of it to the cells.)
  bool taken = HandleSplit(mouse, inside, pressed);
  if (!taken && !overButton)
    taken = HandleObjectMouse(mouse, overCells, pressed);
  if (taken)
    pressed = overColumns = overRows = overCells = false;
  // The one the chosen cells are used in now.
  if (pressed) {
    if (splitX && !overRows)
      s.InLeadX = mouse.x < m_CellsMin.x;
    if (splitY && !overColumns)
      s.InLeadY = mouse.y < m_CellsMin.y;
  }
  // A heading's edge sizes its row or column: twice, to what's in it.
  if (m_Edit && !m_Typing && !m_Dragging && !m_Filling && !m_Sizing && overColumns != overRows) {
    const CellRef at = cellAt(mouse);
    if (const auto edge = EdgeUnder(overRows, mouse, overRows ? at.Row : at.Column)) {
      ImGui::SetMouseCursor(overRows ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeEW);
      if (std::exchange(pressed, false)) {
        ImGui::SetWindowFocus();
        const GridAxis &axis = overRows ? info.Rows : info.Columns;
        const bool first = overRows ? mouse.y < m_CellsMin.y : mouse.x < m_CellsMin.x;
        m_Sizing = Sizing{overRows, *edge, (overRows ? mouse.y : mouse.x) - LineAt(overRows, *edge + 1, first), axis.SizeOf(*edge), first};
        m_Press = mouse;
      }
    }
  }
  // All of those chosen, if it's one of several whole ones that are.
  auto sized = [&](bool rows, uint32_t index) {
    const bool whole = rows ? s.Range.Column0 == 0 && s.Range.Column1 == lastC : s.Range.Row0 == 0 && s.Range.Row1 == lastR;
    const uint32_t first = rows ? s.Range.Row0 : s.Range.Column0, last = rows ? s.Range.Row1 : s.Range.Column1;
    return whole && index >= first && index <= last ? std::pair(first, last) : std::pair(index, index);
  };
  if (m_Sizing) {
    Sizing &z = *m_Sizing;
    ImGui::SetMouseCursor(z.Rows ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeEW);
    const float at = (z.Rows ? mouse.y : mouse.x) - z.Grab, moved = z.Rows ? mouse.y - m_Press.y : mouse.x - m_Press.x;
    if (std::fabs(moved) >= 2)
      z.Size = std::max(0.0f, (at - LineAt(z.Rows, z.Index, z.Lead)) / m_Scale);
    const Sizing now = z;
    const auto [first, last] = sized(now.Rows, now.Index);
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      m_Sizing.reset();
      SizeLines(now.Rows, first, last, 0);
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      m_Sizing.reset();
      const float before = (now.Rows ? info.Rows : info.Columns).SizeOf(now.Index);
      if (now.Size < 1 && before >= 1)
        Make([&](DocumentCore::IGridEdit &edit, std::string &why) { return edit.ShowLines(m_Sheet, now.Rows, first, last, false, why); });
      else if (std::fabs(now.Size - before) * m_Scale >= 1)
        SizeLines(now.Rows, first, last, now.Size);
    }
  }
  // The square at the chosen cells' corner fills others from them.
  const ImVec2 corner(LineAt(false, s.Range.Column1 + 1), LineAt(true, s.Range.Row1 + 1));
  const bool overHandle = m_Edit && !m_Typing && m_Chosen.empty() && !m_Dragging && !m_Sizing && !overButton && overCells && s.Range.Row1 < lastR && s.Range.Column1 < lastC &&
                          std::fabs(mouse.x - corner.x + 1) <= 5 && std::fabs(mouse.y - corner.y + 1) <= 5;
  if (overHandle || m_Filling)
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
  if (overHandle && pressed) {
    pressed = false;
    ImGui::SetWindowFocus();
    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
      FillDown();
    else
      m_Filling = s.Range, m_Press = mouse;
  }
  if (m_Filling) {
    auto past = [](float at, float low, float high) { return at < low ? at - low : at > high ? at - high : 0.0f; };
    for (const bool rows : {false, true}) {
      const auto [low, high] = Room(rows);
      const float began = rows ? m_Press.y : m_Press.x;
      Scrolled(rows) = std::max(0.0, Scrolled(rows) + past(rows ? mouse.y : mouse.x, began >= low ? low : -1e9f, high) * io.DeltaTime * 10.0f / m_Scale);
    }
    const CellRef at = cellAt(ImVec2(std::min(mouse.x, m_CellsMax.x - 1), std::min(mouse.y, m_CellsMax.y - 1)));
    // One way only: the one it's been dragged farther.
    const CellRange &from = s.Range;
    const float down = at.Row > from.Row1 ? mouse.y - corner.y : at.Row < from.Row0 ? LineAt(true, from.Row0) - mouse.y : 0.0f;
    const float along = at.Column > from.Column1 ? mouse.x - corner.x : at.Column < from.Column0 ? LineAt(false, from.Column0) - mouse.x : 0.0f;
    CellRange to = from;
    if (down > 0 && down >= along)
      to.Row0 = std::min(to.Row0, at.Row), to.Row1 = std::max(to.Row1, at.Row);
    else if (along > 0)
      to.Column0 = std::min(to.Column0, at.Column), to.Column1 = std::max(to.Column1, at.Column);
    m_Filling = to;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      m_Filling.reset();
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      m_Filling.reset();
      FillTo(to, !io.KeyCtrl); // (Ctrl: only copies)
    }
  }
  if (inside && overButton && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    m_OpenList = true;
  const bool pointing = pressed && m_Typing && CanPoint();
  if (pressed && m_Typing && !pointing) {
    // In its own cell the box takes the mouse; anywhere else ends it.
    const uint32_t clicked = m_Sheet;
    pressed = CommitTyping();
    // (It goes back to the sheet it was typed on, but this one's chosen.)
    if (pressed)
      ShowSheet(clicked);
  }
  if (pressed) {
    ImGui::SetWindowFocus();
    m_Press = mouse;
    m_TabColumn.reset();
    const CellRef at = cellAt(mouse);
    if (pointing) {
      m_Dragging = m_Pointing = true;
      m_Picking = overColumns ? Pick::Columns : overRows ? Pick::Rows : Pick::Cells;
      const CellRef from = io.KeyShift && m_Typing->Pointed ? m_Typing->PointAnchor : at;
      if (m_Picking == Pick::Cells)
        Point(from, at);
      else if (m_Picking == Pick::Columns)
        Point({0, from.Column}, {lastR, at.Column});
      else
        Point({from.Row, 0}, {at.Row, lastC});
    } else if (m_Edit && overCells && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !io.KeyShift && !io.KeyCtrl) {
      BeginTyping(m_Current.Input, true);
    } else if (overColumns && overRows) {
      SelectAll();
    } else {
      m_Dragging = true;
      m_Picking = overColumns ? Pick::Columns : overRows ? Pick::Rows : Pick::Cells;
      const CellRef from = io.KeyShift ? s.Anchor : at;
      if (m_Picking == Pick::Cells)
        Select(from, at, false);
      else if (m_Picking == Pick::Columns)
        Select({0, from.Column}, {lastR, at.Column}, false);
      else
        Select({from.Row, 0}, {at.Row, lastC}, false);
    }
  }
  if (m_Dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    m_Dragging = false;
    // A click on a link, not a drag from it.
    if (std::exchange(m_Pointing, false)) {
    } else if (m_Picking == Pick::Cells && std::abs(mouse.x - m_Press.x) < 4 && std::abs(mouse.y - m_Press.y) < 4 && !io.KeyShift &&
        (!m_Current.Uri.empty() || m_Current.Target))
      FollowLink(m_Current);
  } else if (m_Dragging && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || mouse.x > m_CellsMax.x || mouse.y > m_CellsMax.y ||
                            mouse.x < m_CellsMin.x || mouse.y < m_CellsMin.y || splitX || splitY)) {
    // Past an edge the sheet scrolls along, faster the farther.
    auto past = [](float at, float low, float high) { return at < low ? at - low : at > high ? at - high : 0.0f; };
    const bool moved = std::abs(mouse.x - m_Press.x) >= 4 || std::abs(mouse.y - m_Press.y) >= 4;
    const auto [left, right] = Room(false);
    const auto [top, bottom] = Room(true);
    if (moved && m_Picking != Pick::Rows && (m_Press.x >= left || mouse.x > right))
      Scrolled(false) = std::max(0.0, Scrolled(false) + past(mouse.x, left, right) * io.DeltaTime * 10.0f / m_Scale);
    if (moved && m_Picking != Pick::Columns && (m_Press.y >= top || mouse.y > bottom))
      Scrolled(true) = std::max(0.0, Scrolled(true) + past(mouse.y, top, bottom) * io.DeltaTime * 10.0f / m_Scale);
    CellRef at = cellAt(ImVec2(std::min(mouse.x, m_CellsMax.x - 1), std::min(mouse.y, m_CellsMax.y - 1)));
    if (m_Picking == Pick::Columns)
      at.Row = lastR;
    else if (m_Picking == Pick::Rows)
      at.Column = lastC;
    if (m_Pointing) {
      if (moved && m_Typing && !(at == m_Typing->PointActive))
        Point(m_Typing->PointAnchor, at);
    } else if (moved && !(at == s.Active)) {
      Select(s.Anchor, at, false);
    }
  }

  // Four parts: what's frozen both ways, one way, and what scrolls.
  for (const Pane &p : m_Panes)
    DrawPart(draw, p.Min, p.Max, p.X, p.Y);
  const ImU32 split = IM_COL32(120, 120, 125, 255);
  // As far as the sheet goes.
  const float endX = std::min(double(m_CellsMax.x), m_CellsMin.x + double(Pixel(info.Columns.GetLength()) - x));
  const float endY = std::min(double(m_CellsMax.y), m_CellsMin.y + double(Pixel(info.Rows.GetLength()) - y));
  if (info.FrozenColumns)
    draw->AddLine(ImVec2(m_CellsMin.x - 0.5f, m_GridMin.y), ImVec2(m_CellsMin.x - 0.5f, endY), split);
  if (info.FrozenRows)
    draw->AddLine(ImVec2(m_GridMin.x, m_CellsMin.y - 0.5f), ImVec2(endX, m_CellsMin.y - 0.5f), split);

  for (const bool rows : {false, true})
    if (rows ? splitY : splitX) {
      const ImVec2 a = rows ? ImVec2(m_GridMin.x, m_LeadMax.y) : ImVec2(m_LeadMax.x, m_GridMin.y);
      const ImVec2 b = rows ? ImVec2(m_CellsMax.x, m_CellsMin.y) : ImVec2(m_CellsMin.x, m_CellsMax.y);
      draw->AddRectFilled(a, b, HeadingBack);
      draw->AddRectFilled(rows ? ImVec2(a.x, a.y + 2) : ImVec2(a.x + 2, a.y), rows ? ImVec2(b.x, b.y - 2) : ImVec2(b.x - 2, b.y), split);
    }

  if (info.Headings) {
    draw->AddRectFilled(min, ImVec2(m_CellsMax.x, m_GridMin.y), HeadingBack);
    draw->AddRectFilled(min, ImVec2(m_GridMin.x, m_CellsMax.y), HeadingBack);
    auto headings = [&](const GridAxis &axis, bool across, float from, float to, int64_t first, uint32_t chosen0, uint32_t chosen1) {
      if (to <= from)
        return;
      const ImVec2 a = across ? ImVec2(from, min.y) : ImVec2(min.x, from);
      const ImVec2 b = across ? ImVec2(to, m_GridMin.y) : ImVec2(m_GridMin.x, to);
      draw->PushClipRect(a, b, true);
      float written = -1e9f; // Where the last name ended, when they're tiny
      for (uint32_t i = axis.At(double(first) / m_Scale); i < axis.GetCount();) {
        const float p0 = from + float(Pixel(axis.StartOf(i)) - first), p1 = from + float(Pixel(axis.StartOf(i + 1)) - first);
        if (p0 >= to || axis.SizeOf(i) <= 0)
          break;
        const bool chosen = i >= chosen0 && i <= chosen1;
        const std::string name = across ? DocumentCore::ColumnName(i) : std::to_string(i + 1);
        const ImVec2 text = ImGui::CalcTextSize(name.c_str());
        if (across) {
          if (chosen)
            draw->AddRectFilled(ImVec2(p0, min.y), ImVec2(p1, m_GridMin.y), HeadingChosen);
          draw->AddLine(ImVec2(p1 - 0.5f, min.y), ImVec2(p1 - 0.5f, m_GridMin.y), HeadingLine);
          const float at = std::floor((p0 + p1 - text.x) / 2);
          if (at > written + 4 && (text.x <= p1 - p0 + 2 || p1 - p0 < 12)) {
            draw->AddText(ImVec2(at, min.y + 3), chosen ? HeadingTextChosen : HeadingText, name.c_str());
            written = at + text.x;
          }
        } else {
          if (chosen)
            draw->AddRectFilled(ImVec2(min.x, p0), ImVec2(m_GridMin.x, p1), HeadingChosen);
          draw->AddLine(ImVec2(min.x, p1 - 0.5f), ImVec2(m_GridMin.x, p1 - 0.5f), HeadingLine);
          const float at = std::floor((p0 + p1 - text.y) / 2);
          if (at > written - 2) {
            draw->AddText(ImVec2(std::floor((min.x + m_GridMin.x - text.x) / 2), at), chosen ? HeadingTextChosen : HeadingText,
                          name.c_str());
            written = at + text.y;
          }
        }
        // Hidden ones aren't gone through one by one.
        const uint32_t next = axis.At(axis.StartOf(i + 1) + 1e-6);
        if (next <= i)
          break;
        i = next;
      }
      draw->PopClipRect();
    };
    headings(info.Columns, true, m_GridMin.x, m_LeadMax.x, leadX, s.Range.Column0, s.Range.Column1);
    headings(info.Columns, true, m_CellsMin.x, m_CellsMax.x, x, s.Range.Column0, s.Range.Column1);
    headings(info.Rows, false, m_GridMin.y, m_LeadMax.y, leadY, s.Range.Row0, s.Range.Row1);
    headings(info.Rows, false, m_CellsMin.y, m_CellsMax.y, y, s.Range.Row0, s.Range.Row1);
    draw->AddRectFilled(min, m_GridMin, HeadingBack);
    draw->AddLine(ImVec2(min.x, m_GridMin.y - 0.5f), ImVec2(m_CellsMax.x, m_GridMin.y - 0.5f), HeadingLine);
    draw->AddLine(ImVec2(m_GridMin.x - 0.5f, min.y), ImVec2(m_GridMin.x - 0.5f, m_CellsMax.y), HeadingLine);
  }
  if (m_Sizing) {
    // Where the edge would be, and how far that is.
    const float at = std::floor(LineAt(m_Sizing->Rows, m_Sizing->Index, m_Sizing->Lead) + m_Sizing->Size * m_Scale) - 0.5f;
    const ImU32 colour = IM_COL32(33, 135, 80, 255);
    if (m_Sizing->Rows)
      draw->AddLine(ImVec2(min.x, at), ImVec2(m_CellsMax.x, at), colour, 1.5f);
    else
      draw->AddLine(ImVec2(at, min.y), ImVec2(at, m_CellsMax.y), colour, 1.5f);
    ImGui::SetTooltip("%s: %.0f pixels", m_Sizing->Rows ? "Height" : "Width", m_Sizing->Size / 0.75f);
  }
  FinishTiles();
  if (m_Typing && m_Typing->Sheet == m_Sheet)
    DrawTypingInCell(m_GridMin, m_CellsMax);
  else if (!m_Typing && m_Chosen.empty())
    DrawChoices(m_GridMin, m_CellsMax);
  DrawObjectText();

  // A comment, or where a link goes, beside the cell.
  if (overCells && !m_Dragging && !m_Typing && !overButton && !m_Filling && !m_Sizing && !overHandle) {
    const CellRef at = cellAt(mouse);
    if (!m_Hovered || !(*m_Hovered == at)) {
      m_Hovered = at;
      std::unique_lock pause = m_Worker->Pause();
      m_HoveredCell = m_Grid.GetCell(m_Sheet, at);
    }
    const bool link = !m_HoveredCell.Uri.empty() || m_HoveredCell.Target;
    if (link)
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (link || !m_HoveredCell.Comment.empty()) {
      ImGui::BeginTooltip();
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
      if (!m_HoveredCell.Comment.empty())
        ImGui::TextUnformatted(m_HoveredCell.Comment.c_str());
      if (link && !m_HoveredCell.Comment.empty())
        ImGui::Separator();
      if (!m_HoveredCell.Uri.empty())
        ImGui::TextDisabled("%s", m_HoveredCell.Uri.c_str());
      else if (m_HoveredCell.Target)
        ImGui::TextDisabled("Go to %s, %s", m_Sheets[m_HoveredCell.Target->first].Info.Name.c_str(),
                            DocumentCore::CellName(m_HoveredCell.Target->second).c_str());
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
    }
  } else {
    m_Hovered.reset();
  }

  if (inside && !taken && !m_Typing && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    const CellRef at = cellAt(mouse);
    if (overCells) {
      if (!s.Range.Contains(at))
        Select(at, at, false);
      ImGui::OpenPopup("##cells");
    } else if (overColumns != overRows) {
      if (overRows && !(s.Range.Column0 == 0 && s.Range.Column1 == lastC && at.Row >= s.Range.Row0 && at.Row <= s.Range.Row1))
        Select({at.Row, 0}, {at.Row, lastC}, false);
      else if (overColumns && !(s.Range.Row0 == 0 && s.Range.Row1 == lastR && at.Column >= s.Range.Column0 && at.Column <= s.Range.Column1))
        Select({0, at.Column}, {lastR, at.Column}, false);
      m_MenuRows = overRows;
      ImGui::OpenPopup("##lines");
    }
  }
  if (ImGui::BeginPopup("##object")) {
    DrawObjectMenu();
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("##lines")) {
    DrawCellMenu(m_MenuRows);
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("##cells")) {
    DrawCellMenu(std::nullopt);
    if (!m_Current.Uri.empty() || m_Current.Target) {
      ImGui::Separator();
      if (ImGui::MenuItem("Open Link"))
        FollowLink(m_Current);
    }
    if (ImGui::MenuItem("Back", "Alt+Left", false, CanGoBack()))
      GoBack();
    ImGui::EndPopup();
  }
  ImGui::EndChild();
}

void GridView::FollowLink(const DocumentCore::GridCell &cell) {
  if (!cell.Uri.empty()) {
    OpenUri(cell.Uri);
  } else if (cell.Target) {
    const CellRef to = cell.Target->second;
    GoTo(cell.Target->first, {to.Row, to.Column, to.Row, to.Column});
  }
}

void GridView::HandleKeys() {
  ImGuiIO &io = ImGui::GetIO();
  if (m_Typing || (io.WantTextInput && !m_TypingEnded) || io.KeyAlt || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup))
    return;
  Sheet &s = Now();
  const DocumentCore::GridSheet &info = s.Info;
  auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); };
  std::optional<CellRef> to;
  auto go = [&](int rows, int columns) {
    if (io.KeyCtrl) {
      std::unique_lock pause = m_Worker->Pause();
      CellRef edge = m_Grid.GetEdge(m_Sheet, s.Active, rows, columns);
      to = edge;
    } else {
      to = Step(s.Active, rows, columns);
    }
  };
  if (pressed(ImGuiKey_DownArrow))
    go(1, 0);
  else if (pressed(ImGuiKey_UpArrow))
    go(-1, 0);
  else if (pressed(ImGuiKey_RightArrow))
    go(0, 1);
  else if (pressed(ImGuiKey_LeftArrow))
    go(0, -1);
  else if ((pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) && !io.KeyCtrl) {
    CellRef next = Step(s.Anchor, io.KeyShift ? -1 : 1, 0);
    if (const auto column = std::exchange(m_TabColumn, std::nullopt); column && !io.KeyShift)
      next.Column = *column;
    Select(next, next);
  } else if (pressed(ImGuiKey_Tab) && !io.KeyCtrl) {
    if (!m_TabColumn)
      m_TabColumn = s.Anchor.Column;
    const CellRef next = Step(s.Anchor, 0, io.KeyShift ? -1 : 1);
    Select(next, next);
  } else if (pressed(ImGuiKey_Home)) {
    to = io.KeyCtrl ? CellRef{info.FrozenRows, info.FrozenColumns} : CellRef{s.Active.Row, 0};
  } else if (pressed(ImGuiKey_End)) {
    const uint32_t row = std::max(info.UsedRows, 1u) - 1, column = std::max(info.UsedColumns, 1u) - 1;
    to = io.KeyCtrl ? CellRef{row, column} : CellRef{s.Active.Row, column};
  } else if ((pressed(ImGuiKey_PageDown) || pressed(ImGuiKey_PageUp)) && !io.KeyCtrl) {
    const bool down = pressed(ImGuiKey_PageDown);
    const auto [top, bottom] = Room(true);
    const double room = std::max(10.0f, bottom - top) / m_Scale, by = down ? room : -room;
    const double at = info.Rows.StartOf(s.Active.Row) + by;
    Scrolled(true) = std::max(0.0, Scrolled(true) + by);
    to = CellRef{info.Rows.At(std::max(0.0, at + 0.01)), s.Active.Column};
  } else if (pressed(ImGuiKey_Space) && io.KeyCtrl) {
    Select({0, s.Range.Column0}, {info.Rows.GetCount() - 1, s.Range.Column1}, false);
  } else if (pressed(ImGuiKey_Space) && io.KeyShift) {
    Select({s.Range.Row0, 0}, {s.Range.Row1, info.Columns.GetCount() - 1}, false);
  }
  if (to) {
    m_TabColumn.reset();
    Select(io.KeyShift ? s.Anchor : *to, *to);
  }
}


void GridView::DrawTotals() {
  ImGui::AlignTextToFramePadding();
  if (m_Totals.Filled == 0) {
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));
    return;
  }
  if (m_Totals.Numbers > 0)
    ImGui::Text("Sum %s    Average %s    Min %s    Max %s    Count %llu", m_Totals.SumText.c_str(),
                m_Totals.AverageText.c_str(), m_Totals.MinText.c_str(), m_Totals.MaxText.c_str(),
                static_cast<unsigned long long>(m_Totals.Filled));
  else
    ImGui::Text("Count %llu", static_cast<unsigned long long>(m_Totals.Filled));
}

} // namespace Sepia
