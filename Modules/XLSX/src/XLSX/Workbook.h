#pragma once

#include "DOCX/Package.h"
#include "DOCX/Styles.h"
#include "DocumentCore/Grid.h"
#include "PPTX/Geometry.h"
#include "XLSX/NumberFormat.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

// A workbook as read from its file: sheets of cells, and what they look
// like. Cells are kept small, as there can be millions.
namespace XLSX {

using DocumentCore::CellRange;
using DocumentCore::CellRef;

// ---------------------------------------------------------------------------
// Looks

struct Font {
  std::string Family = "Calibri";
  float Size = 11;
  bool Bold = false, Italic = false, Strike = false;
  uint8_t Underline = 0; // 1 single, 2 double
  int8_t Script = 0;     // 1 superscript, -1 subscript
  int32_t Colour = -1;   // -1: automatic (black)
  friend bool operator==(const Font &, const Font &) = default;
};

enum class Line : uint8_t { None, Hair, Dotted, Dashed, Thin, Medium, Thick, Double };

struct Edge {
  Line Style = Line::None;
  int32_t Colour = -1;
};

struct Borders {
  Edge Left, Right, Top, Bottom, Diagonal;
  bool Down = false, Up = false; // Which diagonals
  bool Any() const {
    return Left.Style != Line::None || Right.Style != Line::None || Top.Style != Line::None ||
           Bottom.Style != Line::None || (Diagonal.Style != Line::None && (Down || Up));
  }
};

struct Fill {
  int32_t Colour = -1; // The cell's colour, or -1 for none
  int32_t Ink = -1;    // A pattern's lines or dots, over that
  float Density = 0;   // How much of the cell they cover
  std::vector<std::pair<float, uint32_t>> Stops; // A gradient's colours
  float Angle = 0;
};

enum class Across : uint8_t { General, Left, Center, Right, Fill, Justify, Continuous };
enum class Down : uint8_t { Bottom, Center, Top, Justify };

struct Look {
  Font Text;
  Fill Back;
  Borders Edges;
  uint32_t Format = 0; // In Workbook::Formats
  Across H = Across::General;
  Down V = Down::Bottom;
  uint8_t Indent = 0;
  int16_t Turn = 0; // Degrees anticlockwise, or 255 for letters stacked
  bool Wrap = false, Shrink = false;
};

// What's changed by a rule or a table's style: only what it says.
struct LookChange {
  std::optional<int32_t> Colour, Back;
  std::optional<bool> Bold, Italic, Strike;
  std::optional<uint8_t> Underline;
  std::optional<Edge> Left, Right, Top, Bottom, InsideH, InsideV;
  std::optional<uint32_t> Format;
};

// ---------------------------------------------------------------------------
// Cells

struct TextRun {
  uint32_t Length = 0; // Bytes
  Font Style;
};
struct CellText {
  std::string Text;
  std::vector<TextRun> Runs; // Empty for text all in the cell's font
};

enum class CellKind : uint8_t { Empty, Number, Text, Bool, Error };

struct Cell {
  double Number = 0;    // Bool: 0 or 1
  uint32_t Text = 0;    // Text and errors: in Workbook::Texts
  uint32_t Formula = 0; // In Sheet::Formulas, or 0 for none
  uint16_t Column = 0;
  uint16_t Look = 0; // In Workbook::Looks
  CellKind Kind = CellKind::Empty;
};

struct Row {
  uint32_t Index = 0;
  float Height = -1; // Points; -1 as tall as its contents
  int32_t Look = -1; // Of its cells that aren't there, or -1
  bool Hidden = false;
  std::vector<Cell> Cells; // By column
};

struct Formula {
  std::string Text; // Without its "="
  int32_t Shared = -1; // One of a group: Text only in the first
  CellRef At;
};

struct ColumnLook {
  uint32_t First = 0, Last = 0;
  int32_t Look = -1;
};

struct Rule { // Conditional formatting
  std::string Type, Operator, Text;
  std::vector<std::string> Formulas;
  int Priority = 0;
  LookChange Change;
  bool Stop = false;
  int Rank = 10, Deviations = 0;
  bool Percent = false, Bottom = false, Above = true, Equal = false;
  // Colour scales, bars and icons: where each step is.
  struct Step {
    std::string Type; // "min", "max", "num", "percent", "percentile"
    double Value = 0;
    int32_t Colour = 0;
    bool AtLeast = true; // Icons: from it on, not only past it
  };
  std::vector<Step> Steps;
  std::string Icons;
  bool ShowValue = true, Reversed = false, Gradient = true;
};
struct RuleSet {
  std::vector<CellRange> Where;
  std::vector<Rule> Rules;
};

struct Table {
  CellRange Where;
  std::string Style;
  bool Header = true, Totals = false;
  bool RowBands = false, ColumnBands = false, First = false, Last = false;
};

struct Comment {
  CellRef At;
  std::string Text;
};
struct Link {
  CellRange Where;
  std::string Uri, Place; // An address, or a place in the workbook
};

// Something over the cells: a picture, a chart, a shape.
struct Object {
  enum Kind : uint8_t { Picture, Chart, Shape } Type = Picture;
  // Its box, in points of the sheet.
  double X = 0, Y = 0, Width = 0, Height = 0;
  float Turn = 0;
  bool FlipH = false, FlipV = false;
  std::string Part; // The picture's or the chart's
  float Crop[4] = {0, 0, 0, 0}; // Shares cut off: left, top, right, bottom
  // A shape's.
  std::shared_ptr<PPTX::Outline> Outline;
  int32_t Fill = -1, Line = -1;
  float LineWidth = 0.75f;
  std::vector<std::pair<CellText, char>> Paragraphs; // And 'l', 'c' or 'r'
  char Anchor = 't';
  int32_t TextColour = 0;
};

struct PageSetup {
  float Width = 612, Height = 792; // Points, as printed
  float Left = 50.4f, Right = 50.4f, Top = 54, Bottom = 54, Header = 21.6f, Footer = 21.6f;
  float Scale = 1;
  bool Fit = false;
  int FitWide = 1, FitTall = 1; // 0 for as many as it takes
  bool Gridlines = false, Headings = false, CenterH = false, CenterV = false, AcrossFirst = false;
  std::string HeaderText, FooterText;
  std::vector<uint32_t> RowBreaks, ColumnBreaks; // A page starts at each
  std::vector<CellRange> Areas;                  // What's printed, or all
  std::optional<std::pair<uint32_t, uint32_t>> TitleRows, TitleColumns; // On every page
};

struct Sheet {
  std::string Name, Part;
  bool Hidden = false, Chart = false;
  int32_t TabColour = -1;
  bool Gridlines = true, Headings = true, Zeros = true, ShowFormulas = false;
  float Zoom = 1;
  uint32_t FrozenRows = 0, FrozenColumns = 0;
  CellRange Selected;
  float DefaultHeight = 15, DefaultWidth = 48;
  std::vector<Row> Rows;             // Those that say anything, in order
  std::vector<ColumnLook> Columns;   // In order
  std::vector<Formula> Formulas = std::vector<Formula>(1);
  std::vector<CellRange> Merged;
  std::vector<RuleSet> Rules;
  std::vector<Table> Tables;
  std::vector<Comment> Comments;
  std::vector<Link> Links;
  std::vector<Object> Objects;
  PageSetup Page;
  DocumentCore::GridAxis Down, Along; // Where its rows and columns are
  uint32_t UsedRows = 0, UsedColumns = 0;

  const Row *RowAt(uint32_t row) const;
  const XLSX::Cell *CellAt(CellRef at) const;
  // Which merged cell a cell is part of, or null.
  const CellRange *MergedAt(CellRef at) const;
  // Its merged cells in some rows, to go through them fast: indexes of
  // Merged, by its first row.
  std::vector<uint32_t> MergedByRow;
  uint32_t TallestMerge = 0;
};

class Workbook {
public:
  // measured: what needs text laid out while reading. A cell's text's
  // height in a width of points (or a line's, for 0), and a digit's width
  // in pixels at 96 to the inch.
  struct Measuring {
    std::function<float(const CellText &, const Look &, float width)> Height;
    std::function<float(const Font &)> Digit;
  };
  bool Open(const std::filesystem::path &path, const Measuring &measured, DocumentCore::OpenError &error,
            std::string &message);

  DOCX::Package Package;
  DOCX::Theme Theme;
  std::vector<Sheet> Sheets;
  uint32_t Active = 0;
  bool From1904 = false;
  std::vector<Look> Looks;
  std::vector<NumberFormat> Formats;
  std::vector<CellText> Texts;
  std::vector<LookChange> Changes; // The styles sheet's dxfs
  // The workbook's own table styles: their parts by name ("headerRow").
  std::map<std::string, std::map<std::string, LookChange>> TableStyles;
  std::map<std::string, std::string> Names; // Defined names, workbook wide
  float DigitWidth = 7; // Pixels at 96 to the inch, of the usual font's

  // The look of a cell that's there or not, by its row's and column's.
  const Look &LookAt(const Sheet &sheet, CellRef at, const Row *row, const Cell *cell) const;
  Shown ShownOf(const Sheet &sheet, const Cell &cell, const Look &look) const;
  // A cell's formula, with its references moved for one of a group.
  std::string FormulaOf(const Sheet &sheet, const Cell &cell) const;
  std::string InputOf(const Sheet &sheet, const Cell &cell) const;
  int32_t ThemeColour(int index) const;

private:
  void ReadStyles();
  void ReadTexts();
  void ReadSheet(Sheet &sheet, const Measuring &measured);
  void ReadCells(Sheet &sheet, std::string_view xml);
  void ReadSettings(Sheet &sheet, const xmlNode *root);
  void ReadRules(Sheet &sheet, const xmlNode *root);
  void ReadExtras(Sheet &sheet); // Tables, comments, drawings
  void ReadDrawing(Sheet &sheet, const std::string &part);
  void ReadNames(const xmlNode *names);
  void Measure(Sheet &sheet, const Measuring &measured);
  uint32_t AddText(std::string text);
  int32_t ColourOf(const xmlNode *node) const;
  Font FontOf(const xmlNode *node) const;
  CellText RichText(const xmlNode *node) const;
  LookChange ChangeOf(const xmlNode *dxf);
  uint32_t FormatOf(const std::string &code);

  std::vector<int32_t> m_Palette;
  std::map<std::string, uint32_t> m_FormatIds;
  std::map<std::tuple<uint32_t, uint16_t, float>, float> m_Heights; // Of texts, by look and width, while opening
  std::map<std::string, uint32_t> m_Errors; // Where each is in Texts
};

// A formula's references moved by some rows and columns, those with a $
// staying.
std::string Shift(const std::string &formula, int64_t rows, int64_t columns);

// Looks for some of the table styles Excel has built in.
LookChange BuiltInTablePart(const Workbook &book, const std::string &style, const std::string &part);

int32_t Tinted(int32_t colour, double tint);

} // namespace XLSX
