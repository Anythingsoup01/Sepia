#pragma once

#include "DOCX/Package.h"
#include "DOCX/Styles.h"
#include "DocumentCore/Grid.h"
#include "PPTX/Geometry.h"
#include "XLSX/NumberFormat.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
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
  uint32_t FormatId = 0; // Its number in the file
  Across H = Across::General;
  Down V = Down::Bottom;
  uint8_t Indent = 0;
  int16_t Turn = 0; // Degrees anticlockwise, or 255 for letters stacked
  bool Wrap = false, Shrink = false;
  bool Locked = true; // On a protected sheet
};

// What someone made of a look that's in the file.
struct LookEdit {
  std::optional<uint32_t> Format; // By its number in the file
  std::optional<bool> Wrap, Bold, Italic, Strike;
  std::optional<uint8_t> Underline, Indent;
  std::optional<int8_t> Script;
  std::optional<std::string> Family;
  std::optional<float> Size;
  std::optional<int32_t> Colour, Back; // -1: automatic, none
  std::optional<Across> H;
  bool HasFont() const { return Bold || Italic || Strike || Underline || Script || Family || Size || Colour; }
  void Apply(Font &font) const;
  friend bool operator==(const LookEdit &, const LookEdit &) = default;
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
  bool Measured = false; // Height is only what its contents came to
  bool Fixed = false;    // Someone chose it
  int32_t Look = -1; // Of its cells that aren't there, or -1
  bool Hidden = false;
  std::vector<Cell> Cells; // By column
};

struct Formula {
  std::string Text; // Without its "="
  int32_t Shared = -1; // One of a group: Text only in the first
  CellRef At;
  int32_t Group = -1;  // The group's number in the file
  bool Array = false;  // Gives a value to each cell of Fills
  bool Spills = false; // As many as it has, where there's room
  CellRange Fills;
};

struct ColumnLook {
  uint32_t First = 0, Last = 0;
  int32_t Look = -1;
};

struct HiddenColumns { // As wide as they'd be, shown
  uint32_t First = 0, Last = 0;
  float Width = 0;
};

// Where a drawing's corner is: a cell, and how far into it (EMU).
struct Corner {
  uint32_t Column = 0, Row = 0;
  int64_t X = 0, Y = 0;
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

// What a table's column is filtered by.
struct ColumnFilter {
  long Column = 0; // By its number
  enum Kind : uint8_t { None, Values, Tests, Other } Type = None; // Other: a way there's no telling here
  std::vector<std::string> Texts; // As shown, folded
  std::vector<std::pair<double, double>> Dates; // From, and before
  bool Blank = false;
  std::vector<std::pair<std::string, std::string>> Compared; // "greaterThan", what
  bool Both = false; // Or either
  bool Ours = false; // Not as in the file
  std::vector<std::string> Written; // Texts, as they're to be written
};

struct Table {
  CellRange Where;
  std::string Name, Part;
  long Id = 0;
  std::vector<std::string> Columns;
  std::vector<long> ColumnIds;
  std::string Style;
  bool Header = true, Totals = false;
  bool RowBands = false, ColumnBands = false, First = false, Last = false;
  std::vector<ColumnFilter> Filters;
};

struct Comment {
  CellRef At;
  std::string Text;
};
struct Link {
  CellRange Where;
  std::string Uri, Place; // An address, or a place in the workbook
};

// What can be put in some cells, and what's said when something else is.
struct Validation {
  std::vector<CellRange> Where;
  std::string Type, Operator; // "list", "whole", "decimal", "date", "time", "textLength", "custom"
  std::string First, Second;  // Formulas, or a list's items in quotes
  bool Blank = true, Shown = true; // Empty is fine; a list has a button
  bool Stops = false;              // What's wrong isn't let in
  std::string Title, Message;      // Then
};

// A pivot table as it was last worked out: what each of its rows and
// columns is of. (Its values are in the cells.)
struct Pivot {
  uint32_t Sheet = 0;
  CellRange Where;
  uint32_t FirstRow = 1, FirstColumn = 1; // Of its values, in Where
  struct Field {
    std::string Name;
    std::vector<std::string> Items;
  };
  std::vector<Field> Fields;
  struct Datum {
    std::string Name;
    size_t Field = 0;
  };
  std::vector<Datum> Data;
  std::vector<int> RowFields, ColumnFields; // -2 where the data fields are
  struct Line {
    std::vector<int> Items; // Of those fields, -1 for all of one
    int Data = 0;
    bool Total = false;
    char Type = 'd'; // Items', 's' a subtotal, 'g' of everything, 'b' an empty one
  };
  std::vector<Line> Rows, Columns;
  std::string Name, Part;
  // Once a slicer has filtered it: what's left out of each field (its
  // cache's items), and the lines it had in its file.
  bool Refiltered = false;
  std::map<size_t, std::set<int>> Hidden;
  std::map<size_t, std::set<int>> Idle; // Items nothing has now, of fields with slicers
  std::vector<Line> RowsWere, ColumnsWere;
  std::vector<size_t> Counts; // Its cache's items, by field
};

// What a cell stands for (a currency, a stock): its fields.
struct RichField {
  std::string Name, Text;
  double Number = 0;
  char Type = 'd'; // d, s, b, e
};

// Buttons to filter a table or a pivot table with, one for each of a
// field's values.
struct Slicer {
  std::string Caption;
  int Columns = 1;
  double RowHeight = 20.25; // Points
  struct Item {
    std::string Text;
    bool Chosen = true, Empty = false; // Empty: nothing has it now
    int Value = -1;                    // Its number in a pivot table's cache
    std::vector<double> Dates;         // A table's, that are shown so
    bool IsBlank = false;              // A table's empty cells
  };
  std::vector<Item> Items;
  bool Filtered() const {
    return std::any_of(Items.begin(), Items.end(), [](const Item &i) { return !i.Chosen; });
  }
  // What it filters: pivot tables, by their sheets' ids and names, or a
  // table's column.
  std::string Cache, Field;
  std::vector<std::pair<uint32_t, std::string>> Pivots;
  long Table = -1, Column = -1;
};

// Something over the cells: a picture, a chart, a shape.
struct Object {
  enum Kind : uint8_t { Picture, Chart, Shape, Slicer } Type = Picture;
  // Its box, in points of the sheet.
  double X = 0, Y = 0, Width = 0, Height = 0;
  uint32_t Key = 0; // The Placed it's in
  float Turn = 0;
  bool FlipH = false, FlipV = false;
  std::string Part; // The picture's or the chart's
  float Crop[4] = {0, 0, 0, 0}; // Shares cut off: left, top, right, bottom
  std::shared_ptr<XLSX::Slicer> Buttons; // A slicer's
  // A shape's.
  std::shared_ptr<PPTX::Outline> Outline;
  int32_t Fill = -1, Line = -1;
  float LineWidth = 0.75f, Opacity = 1;
  DocumentCore::LineDash Dash = DocumentCore::LineDash::Solid;
  bool HeadAtStart = false, HeadAtEnd = false; // A line's arrowheads
  bool OtherFill = false; // A gradient or a picture, which isn't drawn as one
  std::vector<std::pair<CellText, char>> Paragraphs; // And 'l', 'c' or 'r'
  char Anchor = 't';
  int32_t TextColour = 0;
};

// What can be picked up over the cells: an object, or a group of them, as
// one anchor of the sheet's drawing has it.
struct Placed {
  enum Kind : uint8_t { Picture, Chart, Shape, Line, Group, Slicer, Other } Type = Other;
  uint32_t Key = 0; // Its own, in the drawing: it stays when others go
  std::string Name;
  double X = 0, Y = 0, Width = 0, Height = 0;
  float Turn = 0;
  bool FlipH = false, FlipV = false;
  bool Locked = true; // On a protected sheet it can't be changed
  size_t First = 0, Count = 0; // Of the sheet's Objects
};

// A sheet's drawing as it is now, for a workbook that's being edited: its
// anchors' keys in order, and relationships its file hasn't got.
struct DrawingNow {
  virtual ~DrawingNow() {
    if (Doc)
      xmlFreeDoc(Doc);
  }
  xmlDoc *Doc = nullptr;
  std::vector<uint32_t> Keys;
  DOCX::Relationships More;
};

struct FilteredRows : CellRange { // Some hidden by a filter
  std::vector<uint32_t> Columns; // That it looks at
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
  uint32_t Id = 0;     // Its own, wherever it's moved to
  std::string SavedAs; // The part of one copied from Part's, else ""
  bool Hidden = false, Chart = false;
  int32_t TabColour = -1;
  bool Gridlines = true, Headings = true, Zeros = true, ShowFormulas = false;
  float Zoom = 1;
  uint32_t FrozenRows = 0, FrozenColumns = 0;
  float SplitX = 0, SplitY = 0; // Or its parts' sizes, in points
  CellRef First, Last;          // Where the first part starts, and the last
  CellRange Selected;
  float DefaultHeight = 15, DefaultWidth = 48;
  std::vector<Row> Rows;             // Those that say anything, in order
  std::vector<ColumnLook> Columns;   // In order
  std::vector<HiddenColumns> Unseen; // In order
  std::vector<std::pair<uint32_t, uint32_t>> FixedColumns; // As wide as someone made them
  std::vector<Formula> Formulas = std::vector<Formula>(1);
  std::vector<CellRange> Merged;
  std::vector<RuleSet> Rules;
  std::vector<Table> Tables;
  std::vector<Comment> Comments;
  std::vector<Link> Links;
  std::vector<Validation> Validations;
  std::vector<FilteredRows> Filtered; // Rows of these are hidden by a filter
  std::map<std::string, std::string> Names; // Its own defined names, folded
  bool Protected = false;
  bool KeepsObjects = false; // Protected, those too
  std::vector<Object> Objects;
  std::vector<Placed> Placings; // From the back to the front
  PageSetup Page;
  DocumentCore::GridAxis Down, Along; // Where its rows and columns are
  uint32_t UsedRows = 0, UsedColumns = 0;

  const Row *RowAt(uint32_t row) const;
  const XLSX::Cell *CellAt(CellRef at) const;
  // The cells an array formula there gives values to, or only its own.
  CellRange SpreadFrom(CellRef at) const;
  // Puts a cell there (its Column set to it), or takes it out.
  void Put(CellRef at, const std::optional<XLSX::Cell> &cell);
  // Which merged cell a cell is part of, or null.
  const CellRange *MergedAt(CellRef at) const;
  // Its merged cells in some rows, to go through them fast: indexes of
  // Merged, by its first row.
  std::vector<uint32_t> MergedByRow;
  uint32_t TallestMerge = 0;
  void IndexMerged(); // After Merged was changed
};

// Whether a cell stays with a filter of its column; nothing if there's no
// telling. shown: what it says, folded.
std::optional<bool> Passes(const ColumnFilter &filter, const Cell *cell, const std::string &shown);

// A text with what XML can't have in it ("_x000D_") read.
std::string Unmarked(std::string text);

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
  uint32_t SharedTexts = 0; // The first of them are the file's shared ones, in order
  std::vector<LookChange> Changes; // The styles sheet's dxfs
  // The workbook's own table styles: their parts by name ("headerRow").
  std::map<std::string, std::map<std::string, LookChange>> TableStyles;
  std::map<std::string, std::string> Names; // Defined names, workbook wide
  std::map<std::string, std::string> FoldedNames; // The same, to find
  std::vector<Pivot> Pivots;
  std::map<uint32_t, std::vector<RichField>> Rich; // Of cells, by their texts
  std::string FileName;
  uint32_t NextId = 0;       // For another sheet
  bool KeepsSheets = false;  // Protected: none are added, moved or taken out
  // Set by an editor: what a sheet's drawing is now (part is its file's, or
  // empty; null if there's none), and a chart of it, if that's other than
  // its part.
  std::function<std::unique_ptr<DrawingNow>(const Sheet &sheet, const std::string &part)> DrawingOf;
  std::function<std::optional<std::string>(const Sheet &sheet, const std::string &part)> ChartOf;
  // What's over the cells read again.
  void PlaceObjects(Sheet &sheet);
  bool Iterates = false; // Formulas going round in a circle are meant to
  float DigitWidth = 7; // Pixels at 96 to the inch, of the usual font's

  // The look of a cell that's there or not, by its row's and column's.
  uint16_t LookIdAt(const Sheet &sheet, CellRef at) const;
  const Look &LookAt(const Sheet &sheet, CellRef at, const Row *row, const Cell *cell) const;
  Shown ShownOf(const Sheet &sheet, const Cell &cell, const Look &look) const;
  // A cell's formula, with its references moved for one of a group.
  std::string FormulaOf(const Sheet &sheet, const Cell &cell) const;
  std::string InputOf(const Sheet &sheet, const Cell &cell) const;
  int32_t ThemeColour(int index) const;
  // A look like another but for what's given, added if there's none yet.
  uint16_t LookLike(uint16_t base, const LookEdit &change);
  uint16_t LookLike(uint16_t base, std::optional<uint32_t> format, bool wrap) {
    LookEdit change;
    change.Format = format;
    if (wrap)
      change.Wrap = true;
    return LookLike(base, change);
  }
  // A number format's number, given one if it has none.
  uint32_t FormatIdOf(const std::string &code);
  std::map<uint32_t, std::string> MadeFormats; // Those given
  // Those added: what they're like, and what's different.
  struct MadeLook {
    uint16_t Base = 0; // Always one of the file's
    LookEdit Is;
    friend bool operator==(const MadeLook &, const MadeLook &) = default;
  };
  std::vector<MadeLook> MadeLooks; // Looks from the file's last on
  // Where a plain text is in Texts, added if it isn't.
  uint32_t TextId(const std::string &text);
  uint32_t TextId(CellText text); // One with looks of its own, too
  // The file\'s own shared texts found by TextId too, so that what\'s typed
  // again isn\'t stored twice.
  void InternShared();
  // A row as tall as what's in it now, if it's to be. True if it changed.
  bool MeasureRow(Sheet &sheet, Row &row, const Measuring &measured);
  // A sheet's part, as UTF-8 whatever it's in.
  std::optional<std::string> SheetXml(const Sheet &sheet) const;
  // Where the rows are, from their heights; and what's used.
  void PlaceRows(Sheet &sheet);
  // All of that anew, and what's over the cells put where it is now.
  void PlaceAll(Sheet &sheet);
  void ReadSheet(Sheet &sheet, const Measuring &measured); // From its part

private:
  void ReadStyles();
  void ReadTexts();
  void ReadCells(Sheet &sheet, std::string_view xml);
  void ReadSettings(Sheet &sheet, const xmlNode *root);
  void ReadRules(Sheet &sheet, const xmlNode *root);
  void ReadFilter(Sheet &sheet, const xmlNode *filter);
  void ReadExtras(Sheet &sheet); // Tables, comments, drawings
  void ReadDrawing(Sheet &sheet, const std::string &part);
  void ReadNames(const xmlNode *names);
  void ReadRich();
  void ReadPivot(uint32_t sheet, const std::string &part);
  bool IsHistogram(const std::string &part) const;
  std::shared_ptr<Slicer> ReadSlicer(const Sheet &sheet, const std::string &name);
  void ReadValidations(Sheet &sheet, const xmlNode *root);
  void Measure(Sheet &sheet, const Measuring &measured);
  uint32_t AddText(std::string text);
  int32_t ColourOf(const xmlNode *node) const;
  Font FontOf(const xmlNode *node) const;
  CellText RichText(const xmlNode *node) const;
  LookChange ChangeOf(const xmlNode *dxf);
  uint32_t FormatOf(const std::string &code);

  std::vector<int32_t> m_Palette;
  std::map<long, std::string> m_Codes; // The file's own number formats
  std::map<std::string, uint32_t> m_FormatIds;
  std::map<std::tuple<uint32_t, uint16_t, float>, float> m_Heights; // Of texts, by look and width, while opening
  std::map<std::string, uint32_t> m_Errors; // Where each is in Texts
  std::unordered_map<std::string, uint32_t> m_Interned; // TextId's
  bool m_SharedInterned = false;
  std::vector<float> m_Lines; // A line's height, by look
  // What values stand for, by their number in the file: shown as, fields.
  std::vector<std::pair<std::string, std::vector<RichField>>> m_RichValues;
};

// A formula's references moved by some rows and columns, those with a $
// staying.
std::string Shift(const std::string &formula, int64_t rows, int64_t columns);

// Looks for some of the table styles Excel has built in.
LookChange BuiltInTablePart(const Workbook &book, const std::string &style, const std::string &part);

int32_t Tinted(int32_t colour, double tint);
// A split's sizes in a file have the headings' in them: Excel's, in points.
constexpr double SplitHeadingX = 19.5, SplitHeadingY = 15;
// Turned nearer to lying on its side than not.
inline bool IsSideways(float degrees) { return (degrees >= 45 && degrees < 135) || (degrees >= 225 && degrees < 315); }
// "2024-03-05T10:00:00" as Excel counts days.
double IsoDate(const std::string &text, bool from1904);

// XML in another encoding (Latin-1, UTF-16), in this one; any other as it is.
void MakeUtf8(std::string &xml);

} // namespace XLSX
