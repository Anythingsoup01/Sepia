#pragma once

#include "DOCX/Chart.h"
#include "DocumentCore/Module.h"
#include "XLSX/Calculate.h"
#include "XLSX/Workbook.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <cmath>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace XLSX {

// An Excel workbook (.xlsx). On screen its sheets are drawn a piece at a
// time (IGrid); its pages are what printing it gives.
constexpr double Pad = 1.75; // Points between a cell's edge and its text
constexpr double IndentStep = 6.75;

class XLSXDocument : public DocumentCore::IDocument, public DocumentCore::IGrid {
public:
  static std::unique_ptr<XLSXDocument> Open(const std::filesystem::path &path, DocumentCore::OpenError &error,
                                            std::string &message);
  ~XLSXDocument() override;
  XLSXDocument(const XLSXDocument &) = delete;
  XLSXDocument &operator=(const XLSXDocument &) = delete;

  uint32_t GetPageCount() const override;
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) override;
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override;
  DocumentCore::IGrid *AsGrid() override { return this; }

  uint32_t GetSheetCount() const override { return static_cast<uint32_t>(m_Book.Sheets.size()); }
  DocumentCore::GridSheet GetSheet(uint32_t sheet) override;

  // For the edit module, which changes the workbook itself and then says so.
  Workbook &Book() { return m_Book; }
  Calculator &Calc() { return m_Calc; }
  // Cells were changed: what's kept of how they look is found again.
  void CellsChanged();
  // A row as tall as what's in it asks for, unless someone chose; grown
  // only, or shrunk too. True if it changed (PlaceRows is to be called).
  bool FitRow(uint32_t sheet, uint32_t row, bool shrink);
  // A sheet that was added, read from its part.
  void ReadSheet(Sheet &sheet) { m_Book.ReadSheet(sheet, m_Measuring); }
  // How wide (in points) a column has to be to show a cell's number.
  double WidthFor(uint32_t sheet, const Cell &cell);
  // Formulas the file had no values for: worked out when it was opened.
  const std::vector<Calculator::Place> &Filled() const { return m_Filled; }
  uint32_t GetActiveSheet() const override { return m_Book.Active; }
  bool RenderArea(uint32_t sheet, int64_t x, int64_t y, uint32_t width, uint32_t height, float scale,
                  DocumentCore::PageBitmap &out) override;
  DocumentCore::GridCell GetCell(uint32_t sheet, CellRef cell) override;
  std::string GetText(uint32_t sheet, const CellRange &range) override;
  DocumentCore::GridTotals GetTotals(uint32_t sheet, const CellRange &range) override;
  CellRef GetEdge(uint32_t sheet, CellRef cell, int rows, int columns) override;
  bool Find(const std::string &text, bool matchCase, GridSearch &place,
            std::vector<DocumentCore::GridMatch> &found) override;
  std::vector<DocumentCore::GridObject> GetObjects(uint32_t sheet) override;
  bool ScrollObject(uint32_t sheet, uint32_t id, double by) override;
  bool GetSlicer(uint32_t sheet, uint32_t id, DocumentCore::GridSlicer &out) override;
  int SlicerItemAt(uint32_t sheet, uint32_t id, double x, double y) override;

  // What some cells a chart names have in them, hidden ones left out: false
  // if it's no cells.
  struct ChartPoint {
    std::string Text;
    double Number = 0; // NaN for none
    bool IsNumber = false;
    uint32_t Format = 0;
  };
  bool ReadPoints(uint32_t sheet, const std::string &formula, std::vector<ChartPoint> &out);
  std::vector<Area> CellsNamed(uint32_t sheet, const std::string &formula);

private:
  XLSXDocument();

  // Where and how some of a sheet is drawn: in pixels, the sheet's pixel
  // (X, Y) at the drawing's origin.
  struct Canvas {
    cairo_t *Cr = nullptr;
    double Scale = 1; // Pixels to a point
    int64_t X = 0, Y = 0;
    int Width = 0, Height = 0;
    CellRange Within;    // Only these cells
    bool Gridlines = true, Marks = true; // Marks: comments' corners
    std::vector<DocumentCore::TextWord> *Words = nullptr; // Collected instead
  };
  struct Box { // Pixels
    double X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    double Width() const { return X1 - X0; }
    double Height() const { return Y1 - Y0; }
  };
  // What a cell looks like in the end: its own look, its table's, and
  // what the conditional formatting that holds for it says.
  struct Seen {
    const Cell *What = nullptr;
    const Look *Own = nullptr;
    LookChange Change;
    double Bar = -1; // A data bar's share of the cell
    int32_t BarColour = 0;
    int Icon = -1, Icons = 3;
    char IconKind = 0;
    bool HideValue = false;
    int32_t Back() const { return Change.Back ? *Change.Back : Own->Back.Colour; }
  };
  struct RuleFacts { // Of the cells a rule set is for
    bool Known = false;
    std::vector<double> Sorted;
    double Mean = 0, Deviation = 0;
    std::map<std::string, uint32_t> Counts;
  };
  struct KeptChart {
    std::unique_ptr<DOCX::Chart> Drawn; // Null for one that can't be
    int32_t Back = 0xFFFFFF, Line = 0xD9D9D9; // -1 for none
  };
  struct Page {
    uint32_t Sheet = 0, Number = 1;
    CellRange Cells;
    float Scale = 1;
  };

  double PixelX(const Sheet &s, const Canvas &c, uint32_t column) const {
    return static_cast<double>(std::llround(s.Along.StartOf(column) * c.Scale) - c.X);
  }
  double PixelY(const Sheet &s, const Canvas &c, uint32_t row) const {
    return static_cast<double>(std::llround(s.Down.StartOf(row) * c.Scale) - c.Y);
  }
  Box BoxOf(const Sheet &s, const Canvas &c, const CellRange &r) const {
    return {PixelX(s, c, r.Column0), PixelY(s, c, r.Row0), PixelX(s, c, r.Column1 + 1), PixelY(s, c, r.Row1 + 1)};
  }
  void Draw(const Canvas &c, uint32_t sheet);
  void DrawFill(const Canvas &c, const Seen &seen, const Box &box);
  void DrawEdge(const Canvas &c, const Edge &edge, double x0, double y0, double x1, double y1);
  void DrawObjects(const Canvas &c, uint32_t sheet);
  void DrawPage(cairo_t *cr, const Page &page, double scale, std::vector<DocumentCore::TextWord> *words);
  void DrawHeaderFooter(cairo_t *cr, const Page &page, const std::string &code, bool footer);
  Seen See(uint32_t sheet, CellRef at, const Row *row, const Cell *cell);
  void ApplyTables(const Sheet &s, CellRef at, Seen &seen);
  void ApplyRules(uint32_t sheet, CellRef at, Seen &seen);
  // The rules for any of these cells, most important first: the ones See
  // goes through until the next call.
  void FindRules(uint32_t sheet, const CellRange &cells);
  std::optional<Value> Operand(uint32_t sheet, const RuleSet &set, const std::string &formula, CellRef at);
  void DrawText(const Canvas &c, const Sheet &s, CellRef at, const Row *row, const Seen &seen, const Box &box,
                bool merged);
  void DrawIcon(const Canvas &c, const Seen &seen, const Box &box);
  // Empty for a text to run over: neither filled nor merged.
  bool IsFree(const Sheet &s, const Row *row, CellRef at) const;
  bool Holds(uint32_t sheet, const RuleSet &set, const Rule &rule, const RuleFacts &facts, CellRef at, const Cell *cell);
  const RuleFacts &FactsOf(uint32_t sheet, size_t set);

  // The one layout, set to a text in a look.
  void Set(const std::string &text, const std::vector<TextRun> &runs, const Font &font, double size = 1);
  float HeightOf(const CellText &text, const Look &look, float width);
  float DigitWidth(const Font &font);
  void Show(const Canvas &c, double x, double y, int32_t colour); // The layout at a place, in points

  cairo_surface_t *Picture(const std::string &part);
  const KeptChart &ChartIn(uint32_t sheet, const std::string &part);
  // A chart's numbers, as its cells are now.
  void FollowCells(uint32_t sheet, DOCX::Chart &chart);
  bool ReadHistogram(uint32_t sheet, const xmlNode *root, DOCX::Chart &out);
  void DrawSlicer(const Canvas &c, uint32_t sheet, const Object &o);
  void DrawHeads(cairo_t *cr, const Object &o);
  void Paginate();
  CellRange Printed(const Sheet &s);
  void PaginateSheet(uint32_t index, const CellRange &area);

  Workbook m_Book;
  std::string m_FileName;
  std::vector<int8_t> m_FindKnown; // Find's: whether each text matches, -1 not looked at yet
  Calculator m_Calc{m_Book};
  std::map<std::pair<const Rule *, uint64_t>, bool> m_Held; // Whether rules' formulas hold for cells
  std::vector<Calculator::Place> m_Filled;
  Workbook::Measuring m_Measuring;
  bool m_PagesOld = false; // To be found again when they're asked for
  std::vector<std::pair<uint32_t, uint32_t>> m_Rules; // FindRules': sets, and rules in them
  std::vector<Page> m_Pages;
  std::vector<std::vector<RuleFacts>> m_Facts;
  std::map<std::string, KeptChart> m_Charts;
  std::map<std::pair<uint32_t, uint32_t>, double> m_Scrolled; // Slicers, by sheets' ids and their own
  std::list<std::pair<std::string, cairo_surface_t *>> m_Pictures;
  PangoFontMap *m_FontMap = nullptr;
  PangoContext *m_Context = nullptr, *m_ChartContext = nullptr;
  PangoLayout *m_Layout = nullptr;
};

// A bitmap's pixels to draw on, null if it can't be that big; and what
// Finish makes of them, as the app wants them.
cairo_surface_t *SurfaceFor(DocumentCore::PageBitmap &out, uint32_t w, uint32_t h);
void Finish(cairo_surface_t *surface, DocumentCore::PageBitmap &out, uint32_t w, uint32_t h);

class XLSXModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "Excel"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  DocumentCore::OpenResult Open(const std::filesystem::path &path, const std::string &password) override;
};

} // namespace XLSX
