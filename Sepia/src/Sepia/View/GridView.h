#pragma once

#include "DocumentCore/Grid.h"
#include "Sepia/View/RenderWorker.h"

#include "Ferret/Core/Core.h"
#include "Ferret/Renderer/Texture.h"

#include <imgui.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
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

  // Lets cells be typed in. Changes are made by what's given, which has the
  // document to itself while it does, and calls Refresh after.
  using Change = std::function<bool(DocumentCore::IGridEdit &, std::string &error)>;
  using Editor = std::function<bool(const Change &, std::string &error)>;
  void SetEditor(DocumentCore::IGridEdit *edit, Editor editor);
  bool CanEdit() const { return m_Edit != nullptr; }
  void Refresh(); // Cells changed: read and drawn again
  void ShowChange(const DocumentCore::GridChange &change); // One undone, say

  // What's being typed: put in its cell, or left. Putting it in fails for a
  // formula with a mistake in it, which stays open and says so.
  bool IsTyping() const { return m_Typing.has_value(); }
  bool HasTyped() const { return m_Typing && m_Typing->Text != m_Typing->Before; }
  bool CommitTyping(bool wholeRange = false);
  void CancelTyping();
  bool TakeSaveRequest() { return std::exchange(m_SaveRequested, false); }
  void ClearCells();
  void Paste(const std::string &text);
  void InsertSum();
  void InsertFunction(const std::string &name);
  void OpenFunctions(); // To look for one, from the bar

  // The chosen cells, rows and columns (GridViewArrange.cpp).
  const DocumentCore::GridStyle &GetStyle() const; // Of what's over them, if that's chosen
  void Format(const DocumentCore::GridFormat &format);
  void Copy(bool cut);
  void PasteHeld(DocumentCore::GridPaste what = DocumentCore::GridPaste::All); // Of what was copied
  void Fill(bool down); // From their first row, or column
  void Sort(bool descending);
  void OpenSort(); // By several columns
  void DrawLinesMenu(bool rows);

  // What's over the cells, chosen in place of some (GridViewObjects.cpp).
  struct Spot {
    double X = 0, Y = 0; // In points of the sheet
  };
  std::vector<DocumentCore::GridObject> GetChosenObjects() const;
  bool HasChosenObjects() const { return !m_Chosen.empty(); }
  // The next drag draws one: an outline as IGridEdit::AddObject has them.
  void DrawNewObject(const std::string &outline);
  const std::string &GetNewObject() const { return m_NewObject; }
  void AddPicture(const std::filesystem::path &file);
  bool AddChart(DocumentCore::ChartType type); // Of the chosen cells
  void RemoveObjects();
  void DuplicateObjects(double right = 12, double down = 12);
  void OrderObjects(DocumentCore::ShapeOrder order);
  void TurnObjects(float degrees);
  void SetObjectLook(const DocumentCore::ShapeLook &look);
  const DocumentCore::GridChart *GetChart(); // The one chosen, or null
  void SetChart(const DocumentCore::GridChart &chart);
  void OpenChartData();
  const std::vector<uint32_t> &GetThemeColours() const { return m_ThemeColours; }
  void DrawPanesMenu(); // Frozen rows and columns, and splitting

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
  bool NeedsFrame() const;

private:
  struct Sheet {
    DocumentCore::GridSheet Info;
    double X = 0, Y = 0; // Scrolled, in points past what's frozen
    // Split, the first part's are its own, and the chosen cells are used in
    // that one or the other.
    double LeadX = 0, LeadY = 0;
    bool InLeadX = false, InLeadY = false;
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

  // A cell being typed in, in place or in the bar above.
  struct Typing {
    uint32_t Sheet = 0;
    DocumentCore::CellRef At;
    std::string Text, Before;
    bool InBar = false;
    bool Arrows = false; // The arrows go through the text, not the cells
    bool Focus = true;   // Its box is to be given the keyboard
    bool Active = false; // It had it when last drawn
    // Set from here rather than typed: put in the box when it's next drawn.
    bool Replaced = false;
    int Caret = 0;
    // The reference last put in by choosing cells, in Text; and the cells.
    std::optional<std::pair<int, int>> Pointed;
    uint32_t PointedSheet = 0;
    DocumentCore::CellRef PointAnchor, PointActive;
    int Hint = 0; // Of the functions offered
    bool Browsing = false; // Going through all of them, from only "="
    bool NoHints = false;
  };

  // One of the four parts of a sheet that's frozen or split: where it is on
  // screen, and the sheet's pixel at its corner.
  struct Pane {
    ImVec2 Min, Max;
    int64_t X = 0, Y = 0;
  };
  struct ObjectDrag {
    enum Kind : uint8_t { Move, Resize, Turn, End, New } Type = Move;
    int Handle = -1;
    Spot Start, Current;
    int Pane = 0; // It began in
    std::vector<DocumentCore::GridObject> Objects; // As they were
    std::optional<uint32_t> Toggles; // Left out, if it's only a click
  };
  struct ObjectText {
    uint32_t Id = 0;
    std::string Text, Before;
    bool Focus = true, Active = false, Starts = true;
  };
  static int TypedInObject(ImGuiInputTextCallbackData *data);
  struct ChartData { // The window it's changed in
    bool Open = false, Read = false;
    uint32_t Sheet = 0, Object = 0; // Their ids
    DocumentCore::GridChart Chart;
    std::string Min, Max, Error;
  };
  void ReadObjects();
  void ChooseObjects(std::vector<uint32_t> ids);
  int ObjectAt(Spot p) const;
  int ObjectHandleAt(Spot p) const;
  bool ScrollObjectAt(ImVec2 mouse, float wheel);
  int SlicerItemAt(const DocumentCore::GridObject &object, Spot at) const; // IGrid's
  bool PressSlicer(uint32_t id, Spot at); // False if it isn't one of its buttons
  DocumentCore::GridSlicer SlicerOf(uint32_t id) const;
  void PickSlicer(const DocumentCore::GridSlicer &slicer, const std::string &from, const std::string &to, bool toggle);
  void FilterSlicer(uint32_t id, const std::vector<bool> &chosen);
  void ClearSlicer(uint32_t id);
  void PlaceObjects(const std::vector<DocumentCore::GridObject> &objects, bool join);
  void FormatObjects(const DocumentCore::GridFormat &format);
  bool CopyObjects(bool cut);
  void PasteObjects();
  Spot RoomFor(double width, double height) const;
  std::vector<DocumentCore::GridObject> DraggedObjects() const;
  void FinishObjectDrag();
  bool HandleObjectMouse(ImVec2 mouse, bool overCells, bool pressed);
  bool HandleObjectKeys();
  void BeginObjectText(uint32_t id, const std::string &typed);
  bool CommitObjectText();
  void DrawObjectText();
  void DrawObjectFrames(ImDrawList *draw, const Pane &pane) const;
  void DrawObjectMenu();
  std::vector<std::pair<uint32_t, DocumentCore::CellRange>> CellsOf(const std::string &formula) const;
  std::string NameOfCells(uint32_t sheet, const DocumentCore::CellRange &range) const;
  void DrawChartCells(ImDrawList *draw, const std::function<void(const DocumentCore::CellRange &, ImVec2 &, ImVec2 &)> &box);
  void DrawChartData();

  // Which part a place on screen is in: 1 for the left ones, 2 for the top.
  int PaneOf(ImVec2 p) const { return (p.x < m_CellsMin.x ? 1 : 0) | (p.y < m_CellsMin.y ? 2 : 0); }
  Spot PlaceAt(ImVec2 p) const;
  bool IsSplit(bool rows) const { return (rows ? m_Sheets[m_Sheet].Info.SplitY : m_Sheets[m_Sheet].Info.SplitX) > 0; }
  // What a split's rows, or columns, are scrolled by in the part in use.
  double &Scrolled(bool rows) {
    Sheet &s = Now();
    return rows ? (IsSplit(true) && s.InLeadY ? s.LeadY : s.Y) : (IsSplit(false) && s.InLeadX ? s.LeadX : s.X);
  }
  std::pair<float, float> Room(bool rows) const; // Of that part, on screen
  void SetPanes(uint32_t rows, uint32_t columns, float splitX, float splitY);
  void Freeze(uint32_t rows, uint32_t columns);
  void Split();
  bool HandleSplit(ImVec2 mouse, bool inside, bool pressed);

  Sheet &Now() { return m_Sheets[m_Sheet]; }
  bool BeginTyping(const std::string &text, bool arrows, bool inBar = false);
  void SetText(std::string text, int caret);
  void HandleTyping(); // Its keys, before its box is drawn
  bool DrawTyping(const char *id, std::string &text, bool multiline, ImVec2 size, ImGuiInputTextFlags flags = 0);
  void DrawTypingInCell(ImVec2 min, ImVec2 max);
  bool HintsAll() const; // Nothing but "=" is there yet: they're all offered
  void TakeHint(const DocumentCore::GridFunction &function, int from);
  void DrawHints(ImVec2 below); // Under the box: functions, how one's used
  void DrawReferences(ImDrawList *draw, const std::function<void(const DocumentCore::CellRange &, ImVec2 &, ImVec2 &)> &box);
  bool CanPoint() const; // Whether choosing cells now would name them
  void Point(DocumentCore::CellRef anchor, DocumentCore::CellRef active);
  void TurnReference(); // "A1" to "$A$1", and on
  std::vector<const DocumentCore::GridFunction *> Hints(int &from) const;
  void HandleEditKeys();
  void DrawChoices(ImVec2 min, ImVec2 max); // The active cell's list
  void Say(const std::string &message);
  void DrawMessage(ImVec2 below);
  // A cell's place on screen, the whole of one that's merged.
  void CellBox(DocumentCore::CellRef cell, ImVec2 &min, ImVec2 &max) const;
  // A change made, once what's being typed is in: false if it couldn't be,
  // and says why. show goes to where it was.
  bool Make(const Change &change, bool show = false);
  static void DrawDashed(ImDrawList *draw, ImVec2 a, ImVec2 b, ImU32 colour);
  void FillTo(const DocumentCore::CellRange &to, bool series);
  void FillDown();
  void DrawSort();
  void InsertLines(bool rows, bool after);
  void DeleteLines(bool rows);
  void ShowLines(bool rows, bool shown);
  void SizeLines(bool rows, uint32_t first, uint32_t last, float size); // 0 fits
  void DrawCellMenu(std::optional<bool> lines); // Of cells, or of whole rows or columns
  // lead: in a split's first part, rather than the one in use.
  float LineAt(bool rows, uint32_t index, std::optional<bool> lead = {}) const;
  std::optional<uint32_t> EdgeUnder(bool rows, ImVec2 mouse, uint32_t under) const;
  bool NameSheet(uint32_t sheet, const std::string &name);
  void StartNaming(uint32_t sheet);
  void DrawFunctions(ImVec2 below);
  void DrawBar();
  void DrawCells(float &zoom, float unitsPerPoint, float height);
  void DrawTabs();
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
  ImVec2 m_LeadMax;                   // Where that, or a split's first part, ends
  Pane m_Panes[4];                    // By PaneOf
  float m_Units = 1;                  // Pixels to a point at zoom 1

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

  DocumentCore::IGridEdit *m_Edit = nullptr; // Null when only viewing
  Editor m_Editor;
  std::vector<DocumentCore::GridFunction> m_Functions;
  std::optional<Typing> m_Typing;
  int m_TypingCount = 0;       // Each has boxes of its own
  bool m_TypingEnded = false;  // The keyboard is about to be the cells' again
  std::optional<uint32_t> m_TabColumn; // Where Enter goes back to after Tabs
  bool m_SaveRequested = false; // With Ctrl+S, while typing
  bool m_Pointing = false;     // Dragging over cells for a formula
  std::string m_BarText;
  std::vector<std::string> m_Choices; // Of the active cell's list
  bool m_HasList = false, m_OpenList = false;
  char m_ChoiceFilter[128] = {};
  std::string m_Message; // Why a change wasn't made
  double m_MessageUntil = 0;

  DocumentCore::GridStyle m_Style; // The active cell's
  struct Copied {
    std::string Text; // As the clipboard has it
    uint32_t Sheet = 0; // Its id
    DocumentCore::CellRange Range;
    bool Cut = false;
  };
  std::optional<Copied> m_Copied;
  struct Sizing { // The edge of a row's or column's heading, being dragged
    bool Rows = false;
    uint32_t Index = 0;
    float Grab = 0; // From the edge to the mouse
    float Size = 0; // Now, in points
    std::optional<bool> Lead = {}; // The part of a split it's in
  };
  std::optional<Sizing> m_Sizing;
  std::optional<DocumentCore::CellRange> m_Filling; // What the handle's been dragged over
  std::vector<DocumentCore::GridObject> m_Objects; // The sheet's
  bool m_ObjectsStale = true;
  std::vector<uint32_t> m_Chosen; // Their ids
  struct { // A slicer's buttons, pressed last
    uint32_t Sheet = 0, Object = 0;
    std::string From, To; // What they say
    bool Pressed = false;
  } m_Slicing;
  std::optional<ObjectDrag> m_ObjectDrag;
  std::optional<ObjectText> m_ObjectText;
  std::string m_NewObject; // The outline to be drawn
  std::string m_HeldText;  // The clipboard's, when it was some of them
  Spot m_HeldAt;
  uint32_t m_HeldSheet = 0; // Its id
  std::optional<DocumentCore::GridChart> m_Chart; // The one chosen
  bool m_ChartRead = false;
  ChartData m_ChartData;
  std::vector<uint32_t> m_ThemeColours;
  mutable DocumentCore::GridStyle m_ObjectStyle;
  std::optional<int> m_Splitting; // The bars being dragged: 1 across, 2 down
  std::pair<float, float> m_SplitWas;
  bool m_CanPaste = false; // While the cells' menu is open
  bool m_MenuRows = false; // Which headings' menu is open
  struct SortDialog {
    DocumentCore::CellRange Range;
    bool Headings = false;
    std::vector<std::string> Names; // Of its columns, in its first row
    std::pair<int, bool> Keys[3] = {{-1, false}, {-1, false}, {-1, false}}; // And whether it's from Z to A
  } m_Sort;
  bool m_OpenSort = false;
  std::optional<uint32_t> m_Naming, m_DraggedTab; // Sheets' ids
  bool m_NamingStarts = false;
  char m_SheetName[128] = {};
  bool m_OpenFunctions = false;
  char m_FunctionFilter[64] = {};
  std::string m_FunctionGroup;
  int m_FunctionAt = 0;
  int m_HintShown = -1; // The one last scrolled to

  std::shared_ptr<SearchJob> m_Search;
  std::vector<DocumentCore::GridMatch> m_Matches;
  int m_Match = -1;
  // Where a search starts: the cell last chosen, not one a search went to,
  // so that typing more of a word doesn't go on past its first match.
  std::pair<uint32_t, DocumentCore::CellRef> m_SearchFrom;
};

} // namespace Sepia
