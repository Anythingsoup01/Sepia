#pragma once

#include "DocumentCore/Grid.h"
#include "Sepia/View/RenderWorker.h"

#include "Ferret/Core/Core.h"
#include "Ferret/Renderer/Texture.h"

#include <imgui.h>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace Sepia {

// A spreadsheet on screen: one sheet at a time, scrolled in any direction,
// its cells drawn in square tiles by the render worker, with their row
// numbers and column letters, the rows and columns kept in sight, the
// sheets' tabs, the cells chosen, and what's in the current one written out
// above. DocumentView shows it in place of pages.
class GridView {
public:
  // Reads the sheets; nothing else may be using the document.
  explicit GridView(DocumentCore::IGrid &grid);

  // Drawing needs a worker; without one (a tab in the background) the place
  // and what's chosen are kept.
  void Attach(RenderWorker &worker, size_t budgetBytes);
  void Detach();
  void SetBudget(size_t bytes) { m_Budget = bytes; }
  void ColoursChanged(); // Night colours switched

  // Everything between the toolbar and the status bar. zoom changes with
  // Ctrl and the wheel; scale is the pixels to a point at zoom 1.
  void Draw(float &zoom, float unitsPerPoint);
  // At the left of the status bar: what the chosen numbers come to.
  void DrawTotals();

  uint32_t GetSheet() const { return m_Sheet; }
  const std::string &GetSheetName() const { return m_Sheets[m_Sheet].Info.Name; }
  void ShowSheet(uint32_t sheet);
  void NextSheet(int direction);
  // The row at the top, to come back to.
  uint32_t GetTopRow() const;
  void SetPosition(uint32_t sheet, uint32_t row);

  std::string GetSelectedText(); // For the clipboard
  void SelectAll();
  // A cell shown and chosen; Back returns from it.
  void GoTo(uint32_t sheet, const DocumentCore::CellRange &range);
  bool CanGoBack() const { return !m_Back.empty(); }
  void GoBack();
  // The zoom at which the used columns (and rows) fit, 0 if none are used.
  float FitZoom(bool rows, float unitsPerPoint) const;

  // Find. The search runs on the worker; its first match is shown when it's
  // done.
  void Search(const std::string &text, bool matchCase);
  void NextMatch(bool backwards);
  bool IsSearching() const { return m_Search && !m_Search->Done; }
  int GetMatch() const { return m_Match; }
  size_t GetMatchCount() const { return m_Matches.size(); }

  // Whether there's more to draw without anything happening.
  bool NeedsFrame() const { return m_Dragging || IsSearching(); }

private:
  struct Sheet {
    DocumentCore::GridSheet Info;
    double X = 0, Y = 0; // Scrolled, in points past what's frozen
    DocumentCore::CellRef Anchor, Active;
    DocumentCore::CellRange Range;
  };
  using TileKey = std::tuple<uint32_t, float, int64_t, int64_t>;
  struct Tile {
    Ferret::Ref<Ferret::Texture2D> Texture;
    uint64_t LastUsed = 0;
    size_t Bytes = 0;
    bool Stale = false;
  };
  struct SearchJob {
    std::vector<DocumentCore::GridMatch> Found; // Until Done, the worker's
    DocumentCore::IGrid::GridSearch Place;
    std::atomic<bool> Done = false;
  };
  enum class Pick : uint8_t { Cells, Rows, Columns };

  Sheet &Now() { return m_Sheets[m_Sheet]; }
  void DrawBar();
  void DrawCells(float &zoom, float unitsPerPoint, float height);
  void DrawTabs();
  // One of the four parts of a sheet with frozen rows and columns: where
  // it is on screen, and the sheet's pixel at its corner.
  void DrawPart(ImDrawList *draw, ImVec2 min, ImVec2 max, int64_t x, int64_t y);
  void DrawChosen(ImDrawList *draw, ImVec2 min, ImVec2 max, int64_t x, int64_t y);
  void TakeTiles();
  void FinishTiles();
  void HandleKeys();
  void Select(DocumentCore::CellRef anchor, DocumentCore::CellRef active, bool follow = true);
  void Selected(); // Chosen cells changed: what's shown of them read again
  void Follow(DocumentCore::CellRef cell);
  DocumentCore::CellRange Grown(DocumentCore::CellRange range) const; // Over whole merged cells
  const DocumentCore::CellRange *MergedAt(DocumentCore::CellRef cell) const;
  DocumentCore::CellRef Step(DocumentCore::CellRef from, int rows, int columns) const;
  void FollowLink(const DocumentCore::GridCell &cell);
  int64_t Pixel(double points) const;

  DocumentCore::IGrid &m_Grid;
  std::vector<Sheet> m_Sheets;
  uint32_t m_Sheet = 0;

  RenderWorker *m_Worker = nullptr;
  uint32_t m_Client = 0;
  size_t m_Budget = 0, m_Bytes = 0;
  std::map<TileKey, Tile> m_Tiles;
  std::vector<RenderWorker::Job> m_Wanted, m_Soon; // On screen, and just past it
  uint64_t m_Frame = 0;

  float m_Scale = 1, m_LastScale = 0; // Pixels to a point; the one before
  ImVec2 m_CellsMin, m_CellsMax;      // What scrolls, on screen
  ImVec2 m_GridMin;                   // Its corner with what's frozen

  bool m_Dragging = false;
  Pick m_Picking = Pick::Cells;
  ImVec2 m_Press;
  std::optional<DocumentCore::CellRef> m_Hovered;
  DocumentCore::GridCell m_HoveredCell;

  DocumentCore::GridCell m_Current; // What's in the active cell
  DocumentCore::GridTotals m_Totals;
  bool m_Stale = true; // Those two, once a worker's there
  char m_Name[64] = {};
  bool m_TabFollow = true;
  std::optional<DocumentCore::CellRef> m_Follow; // To have in sight when next drawn

  std::vector<std::tuple<uint32_t, DocumentCore::CellRange, double, double>> m_Back;

  std::shared_ptr<SearchJob> m_Search;
  std::vector<DocumentCore::GridMatch> m_Matches;
  int m_Match = -1;
  // Where a search starts: the cell last chosen, not one a search went to,
  // so that typing more of a word doesn't go on past its first match.
  std::pair<uint32_t, DocumentCore::CellRef> m_SearchFrom;
};

} // namespace Sepia
