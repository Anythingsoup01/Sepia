#pragma once

#include "DOCX/Package.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

typedef struct _xmlNode xmlNode;

// Formatting: what a run of text or a paragraph looks like, and the
// document's styles, which build on each other ("Heading 1" is based on
// "Normal"). Every property is optional, so that one layer of formatting
// only changes what it says: document defaults, then the paragraph's
// style, then its character style, then what's set on the text itself.
namespace DOCX {

enum class Underline : uint8_t { None, Single, Double, Thick, Dotted, Dashed, Wavy };
enum class Align : uint8_t { Start, Center, End, Justify, Distribute };
enum class LineRule : uint8_t { Auto, Exact, AtLeast };
enum class TabKind : uint8_t { Left, Center, Right, Decimal, Bar, Clear };

enum class BorderStyle : uint8_t { None, Single, Double, Dotted, Dashed, Thick };

struct Border {
  BorderStyle Style = BorderStyle::None;
  float Width = 0.5f;   // Points
  uint32_t Colour = 0;  // 0xRRGGBB
  float Space = 0;      // Points between it and the text
  bool Shown() const { return Style != BorderStyle::None; }
};

// Borders, any of which may be unset (a lower layer's stays).
struct BorderSet {
  std::optional<Border> Top, Left, Bottom, Right;
  std::optional<Border> InsideH, InsideV; // Between rows and columns (or paragraphs)
  void Apply(const BorderSet &over);
  bool Any() const { return Top || Left || Bottom || Right || InsideH || InsideV; }
};

struct Margins {
  std::optional<float> Top, Left, Bottom, Right; // Points
  void Apply(const Margins &over);
};

struct TabStop {
  float Position = 0; // Points from the text's left margin
  TabKind Kind = TabKind::Left;
  char Leader = 0;    // '.', '-', '_' or 0 for none
};

struct RunProps {
  std::optional<std::string> Font; // A family name, themes looked up
  std::optional<float> Size;       // Points
  std::optional<bool> Bold, Italic, Strike, Caps, SmallCaps, Hidden;
  std::optional<Underline> Under;
  std::optional<uint32_t> UnderColour;
  std::optional<uint32_t> Colour; // 0xRRGGBB
  std::optional<bool> AutoColour; // "auto": black, or white on dark shading
  std::optional<int32_t> Highlight; // 0xRRGGBB, or -1 for none
  std::optional<int32_t> Shading;   // 0xRRGGBB, or -1 for none
  std::optional<int8_t> VertAlign;  // 1 superscript, -1 subscript, 0 neither
  std::optional<float> Position;    // Raised (points; negative lowers)
  std::optional<float> Spacing;     // Between letters (points)

  // over's properties replace these where it has them.
  void Apply(const RunProps &over);
};

struct ParaProps {
  std::optional<std::string> Style;
  std::optional<Align> Alignment;
  std::optional<float> Left, Right;
  std::optional<float> FirstLine; // Negative for a hanging indent
  std::optional<float> Before, After;
  std::optional<bool> BeforeAuto, AfterAuto;
  std::optional<float> Line; // Auto: a multiple of single; otherwise points
  std::optional<LineRule> Rule;
  std::optional<bool> KeepNext, KeepLines, PageBreakBefore, WidowControl;
  std::optional<bool> Contextual; // No spacing between paragraphs of a style
  std::optional<int> NumId, NumLevel;
  std::optional<int> Outline; // 0 for a top level heading
  std::optional<int32_t> Shading;
  BorderSet Borders; // InsideH is the border between paragraphs
  // Tab stops set here; a Clear one takes away one set by a lower layer.
  std::vector<TabStop> Tabs;

  void Apply(const ParaProps &over);
};

// The fonts a theme names for headings ("major") and body text ("minor"),
// and its colours by name ("accent1", "dk1"...).
struct Theme {
  std::string Major = "Calibri Light", Minor = "Calibri";
  std::map<std::string, uint32_t> Colours;
};

// A DrawingML colour element's parent (a:solidFill, a:fgClr...) as
// 0xRRGGBB, with its changes (lighter, darker) made; -1 for none.
int32_t ReadColour(const xmlNode *parent, const Theme &theme);

// Reads a w:rPr or w:pPr element; null gives nothing set. Theme fonts
// are looked up in theme.
RunProps ReadRunProps(const xmlNode *rPr, const Theme &theme);
ParaProps ReadParaProps(const xmlNode *pPr);
// A border element (w:top, w:insideH...), and an element holding them
// (w:tblBorders, w:tcBorders, w:pBdr).
std::optional<Border> ReadBorder(const xmlNode *e);
BorderSet ReadBorders(const xmlNode *container);
Margins ReadMargins(const xmlNode *container); // w:tblCellMar, w:tcMar
std::optional<int32_t> ReadShading(const xmlNode *shd);

// What a table style says about a table, or a part of it (its first row,
// every other row...).
struct TableFormat {
  RunProps Run;
  ParaProps Para;
  BorderSet Borders;
  std::optional<int32_t> Shading;
  Margins CellMargins;
  void Apply(const TableFormat &over);
};

// A table style with what it's based on applied: the whole table, and the
// parts by Word's names ("firstRow", "band1Horz", "seCell"...).
struct TableStyle {
  TableFormat Whole;
  std::map<std::string, TableFormat> Parts;
  int RowBand = 1, ColumnBand = 1;
};

enum class StyleType : uint8_t { Paragraph, Character, Table, Numbering };

struct Style {
  std::string Id, Name, BasedOn;
  StyleType Type = StyleType::Paragraph;
  ParaProps Para;
  RunProps Run;
  // Table styles: the whole table, its parts, and how many rows or
  // columns make a band.
  TableFormat Table;
  std::map<std::string, TableFormat> Parts;
  std::optional<int> RowBand, ColumnBand;
};

class Styles {
public:
  void Read(const Package &package, const Theme &theme);

  // Defaults for the whole document.
  const RunProps &DefaultRun() const { return m_DefaultRun; }
  const ParaProps &DefaultPara() const { return m_DefaultPara; }
  // The paragraph style used when a paragraph names none ("Normal").
  const std::string &DefaultParagraphStyle() const { return m_DefaultParagraph; }

  // A style with everything it's based on applied first. Unknown ids give
  // nothing set.
  const ParaProps &ParaOf(const std::string &id) const;
  const RunProps &RunOf(const std::string &id) const;
  const Style *Find(const std::string &id) const;
  // A table style, or the default table style for an empty id.
  const TableStyle &TableOf(const std::string &id) const;

private:
  struct Resolved {
    ParaProps Para;
    RunProps Run;
  };
  const Resolved &Resolve(const std::string &id, int depth = 0) const;

  std::map<std::string, Style> m_Styles;
  RunProps m_DefaultRun;
  ParaProps m_DefaultPara;
  std::string m_DefaultParagraph, m_DefaultTable;
  mutable std::map<std::string, Resolved> m_Resolved;
  mutable std::map<std::string, TableStyle> m_Tables;
  TableStyle m_NoTable;
  Resolved m_Nothing;
};

Theme ReadTheme(const Package &package);

} // namespace DOCX
