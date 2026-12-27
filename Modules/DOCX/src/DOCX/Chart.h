#pragma once

#include <libxml/tree.h>
#include <pango/pangocairo.h>

#include <cstdint>
#include <string>
#include <vector>

// Charts, as Office keeps them (a c:chartSpace part): what each plot is and
// the numbers it was last drawn from, which the file keeps beside its
// workbook (c:numCache, c:strCache). Read from there and drawn with cairo;
// Word, PowerPoint and Excel files all hold them the same way.
namespace DOCX {

struct Theme;

enum class ChartKind : uint8_t { Bar, Line, Area, Pie, Doughnut, Scatter, Radar };
enum class ChartGrouping : uint8_t { Clustered, Stacked, PercentStacked };

struct ChartSeries {
  std::string Name;
  std::string NameFrom, ValuesFrom, XFrom; // The cells they're from: "Sheet1!$B$2:$B$9"
  std::vector<double> Values;      // NaN where there's none
  std::vector<double> X;           // A scatter plot's: its X values
  int32_t Colour = -1;             // 0xRRGGBB, or -1 for the palette's
  std::vector<int32_t> PointColours; // Pie slices' own, -1 for none
  bool Markers = true;             // Lines: points marked
  bool Smooth = false;
  bool Joined = true; // By a line, not only points
};

struct ChartPlot {
  ChartKind Kind = ChartKind::Bar;
  ChartGrouping Grouping = ChartGrouping::Clustered;
  bool Horizontal = false; // Bars across (c:barDir "bar"), not up
  bool VaryColours = false;
  float GapWidth = 1.5f;   // Between groups of bars, as a share of a bar
  float Overlap = 0;       // Bars in a group overlapping, -1..1
  float FirstSlice = 0;    // Pies: degrees clockwise from the top
  float Hole = 0.5f;       // Doughnuts: the hole's share of the size
  bool ShowValues = false, ShowPercent = false; // Data labels
  std::vector<ChartSeries> Series;
};

struct Chart {
  std::string Title;
  bool HasTitle = false, TitleIsName = false; // The one series' name
  std::vector<std::string> Categories;
  std::string TitleFrom, CategoriesFrom; // Cells, as a series' are
  bool Pivot = false; // Of a pivot table: only what that was last worked out as
  std::vector<ChartPlot> Plots;
  bool Legend = false;
  char LegendAt = 'r'; // 'r', 'l', 't', 'b'
  bool Gridlines = true; // Value axis gridlines
  bool Between = true;   // Categories in the middle of their slots, not on the ticks
  std::string NumberFormat = "General"; // The value axis's
  double Min = 0, Max = 0;              // The value axis's, if Fixed*
  bool FixedMin = false, FixedMax = false;
  std::string XTitle, YTitle; // The axes': the categories' (or X), and the values'
  std::vector<uint32_t> Palette; // The theme's accents
  // Text sizes, in points: the file's, or Word's usual ones.
  float TitleSize = 14, AxisSize = 9, LegendSize = 9, LabelSize = 9;
};

// The c:chartSpace in doc read; false if it's no chart this can draw.
bool ReadChart(xmlDoc *doc, const Theme &theme, Chart &out);

// The chart drawn in the box (points).
void DrawChart(cairo_t *cr, PangoContext *context, const Chart &chart, double x, double y,
               double w, double h);

// A number as a format code shows it ("0%", "#,##0.00", "General").
std::string FormatChartNumber(double value, const std::string &format);

} // namespace DOCX
