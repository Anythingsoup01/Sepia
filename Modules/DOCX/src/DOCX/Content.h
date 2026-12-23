#pragma once

#include "DOCX/Chart.h"

#include "DOCX/Numbering.h"
#include "DOCX/Package.h"
#include "DOCX/Styles.h"

#include <cstdint>
#include <string>
#include <vector>

// A Word document as things to lay out. Text is in "stories": the main
// one, each header and footer, each footnote, each text box. A story is a
// list of blocks, paragraphs and tables, and a table's cells hold blocks of
// their own. Every paragraph and table of every story is kept in one list
// (Body::Paragraphs, Body::Tables) and blocks point into them.
typedef struct _xmlNode xmlNode;

namespace DOCX {

// Where a piece of a paragraph's text came from, for an editor (recorded
// only when reading for one): the element in the part's XML.
enum class SourceKind : uint8_t {
  Text,   // A w:t: its text, byte for byte
  Tab,    // A w:tab
  Break,  // A w:br or w:cr
  Object, // Anything else that's one thing: a picture, a symbol, a note's mark
};
struct Source {
  uint32_t Start = 0, End = 0; // In the paragraph's text
  xmlNode *Node = nullptr;
  SourceKind Kind = SourceKind::Text;
};

// A run of text in one look, with every property decided.
struct Span {
  uint32_t Start = 0, End = 0; // Bytes into the paragraph's text
  std::string Font;
  float Size = 11.0f; // Points
  bool Bold = false, Italic = false, Strike = false, SmallCaps = false, Caps = false;
  Underline Under = Underline::None;
  uint32_t Colour = 0;          // 0xRRGGBB
  int32_t Background = -1;      // Highlight or shading, or -1
  int32_t UnderColour = -1;     // -1: the text's colour
  float Rise = 0;               // Points up
  float Spacing = 0;            // Extra between letters, points
  float Scale = 1.0f;           // Superscript and subscript are smaller
  // For an editor, as the document says it, not as it's drawn.
  int8_t VertAlign = 0;         // 1 superscript, -1 subscript
  bool AutoColour = true;       // The colour is Word's "automatic"
  // A tracked change: 1 inserted, -1 deleted (shown in the author's
  // colour, underlined or struck through).
  int8_t Change = 0;
  uint8_t ChangeAuthor = 0; // Into Body::Authors
};

// Something in the text standing in for one character (U+FFFC): a picture,
// or a drawing (a shape, a group, a text box) that is laid out in line.
struct Picture {
  uint32_t At = 0;     // Byte of its character
  std::string Part;    // Its part in the package; empty draws a box
  float Width = 0, Height = 0; // Points
  // Cropped: fractions taken off each side of the picture.
  float CropLeft = 0, CropTop = 0, CropRight = 0, CropBottom = 0;
  std::string Label;   // What an empty box is ("Chart")
  int32_t Drawing = -1; // A drawing (Body::Floats) shown here instead
};

struct Link {
  uint32_t Start = 0, End = 0;
  std::string Target; // A web address, or "#bookmark"
};

struct Anchor {
  uint32_t At = 0;
  std::string Name; // A bookmark's name
};

// A footnote or endnote's mark in the text, and its story.
struct NoteRef {
  uint32_t At = 0;
  uint32_t Story = 0;
  bool Endnote = false;
};

// A field whose text depends on the page it's on: Word's saved text is in
// the paragraph, and it's put in again for each page drawn.
enum class FieldKind : uint8_t { Page, NumPages, SectionPages };
struct PageField {
  uint32_t Start = 0, End = 0;
  FieldKind Kind = FieldKind::Page;
};

// A tracked change in a paragraph: text inserted or deleted, formatting
// changed, or the paragraph's mark (where it ends) inserted or deleted.
enum class RevisionKind : uint8_t { Inserted, Deleted, Formatted, MarkInserted, MarkDeleted, ParagraphFormatted };
struct Revision {
  uint32_t Start = 0, End = 0;
  RevisionKind Kind = RevisionKind::Inserted;
  uint32_t Author = 0; // Into Body::Authors
  std::string Date;
  xmlNode *Node = nullptr; // For an editor: the w:ins, w:del or w:*Change
};

// Text a comment is on (Body::Comments).
struct CommentRange {
  uint32_t Start = 0, End = 0;
  uint32_t Comment = 0;
};

struct Paragraph {
  std::string Text; // UTF-8; U+2028 breaks a line; U+FFFC is a picture
  std::vector<Span> Spans;
  std::vector<Picture> Pictures;
  std::vector<Link> Links;
  std::vector<Anchor> Anchors;
  std::vector<NoteRef> Notes;
  std::vector<PageField> Fields;
  std::vector<uint32_t> Floats; // Drawings anchored here (Body::Floats)
  std::vector<Revision> Changes;
  std::vector<CommentRange> Comments;

  std::string Style; // Its paragraph style's id
  Align Alignment = Align::Start;
  float Left = 0, Right = 0, FirstLine = 0; // Points; negative FirstLine hangs
  float Before = 0, After = 0;
  LineRule Rule = LineRule::Auto;
  float Line = 1.0f; // Auto: times single spacing; otherwise points
  bool KeepNext = false, KeepLines = false, WidowControl = true, Contextual = false;
  bool PageBreakBefore = false;
  // The rest of a paragraph after a page break in it: it carries on the
  // same paragraph (no space before, no first line indent).
  bool Continued = false;
  int Outline = -1; // A heading's level, 0 the highest; -1 for body text
  int32_t Shading = -1;
  BorderSet Borders; // Only those that are shown
  std::vector<TabStop> Tabs;
  uint32_t Lead = 0; // Bytes at the start that are its list marker

  // The paragraph mark's font and size: an empty paragraph is a line of
  // this height.
  std::string MarkFont;
  float MarkSize = 11.0f;
  uint32_t Section = 0; // The main story's section it's in

  // For an editor: its w:p (shared by the paragraphs a page break split
  // one into), the w:br that split it before this one, and where its text
  // came from. Text no source covers (a list's number) was made up.
  xmlNode *Element = nullptr;
  xmlNode *BreakBefore = nullptr;
  std::vector<Source> Sources;
};

enum class BlockKind : uint8_t { Paragraph, Table };
struct Block {
  BlockKind Kind = BlockKind::Paragraph;
  uint32_t Index = 0; // Into Body::Paragraphs or Body::Tables
};
using Blocks = std::vector<Block>;

enum class VAlign : uint8_t { Top, Center, Bottom };

struct Cell {
  Blocks Content;
  uint32_t Column = 0; // The first grid column it covers
  uint32_t Span = 1;   // How many it covers
  // Merged with the cells below: the first holds the text, the rest are
  // carried on from it.
  enum class Merge : uint8_t { None, Start, Continue };
  Merge Vertical = Merge::None;
  Border Top, Left, Bottom, Right; // Worked out from the table and its style
  int32_t Shading = -1;
  float MarginTop = 0, MarginBottom = 0, MarginLeft = 5.4f, MarginRight = 5.4f;
  VAlign Valign = VAlign::Top;
};

struct Row {
  std::vector<Cell> Cells;
  float Height = 0;   // Points; 0 for as tall as its text
  bool Exact = false; // Height is exact, not at least
  bool Header = false;    // Repeated at the top of each page the table is on
  bool CantSplit = false; // Kept on one page
};

struct Table {
  std::vector<float> Grid; // Column widths, points
  std::vector<Row> Rows;
  float Indent = 0; // From the margin
  Align Alignment = Align::Start;
  uint32_t Section = 0;
};

// A drawing anchored to a paragraph and placed on the page by its own
// position (floating), or one laid out in the text.
enum class FloatKind : uint8_t { Picture, Shape, Group, Box };
enum class Wrap : uint8_t { None, TopBottom, Square };
enum class HRelative : uint8_t { Page, Margin, Column, Character, LeftMargin, RightMargin };
enum class VRelative : uint8_t { Page, Margin, Paragraph, Line, TopMargin, BottomMargin };
enum class Geometry : uint8_t {
  Rect,
  RoundRect,
  Ellipse,
  Line,
  Triangle,
  Diamond,
  RightArrow,
  LeftArrow,
  UpArrow,
  DownArrow,
};

struct Float {
  FloatKind Kind = FloatKind::Picture;
  uint32_t Para = 0; // The paragraph it's anchored to

  // Where: from what, by how much, or aligned in it (-1 not aligned; 0 left
  // or top, 1 centre, 2 right or bottom).
  HRelative RelH = HRelative::Column;
  VRelative RelV = VRelative::Paragraph;
  float X = 0, Y = 0;
  int8_t AlignH = -1, AlignV = -1;
  float Width = 0, Height = 0;
  Wrap Wrapping = Wrap::None;
  float DistLeft = 9, DistRight = 9, DistTop = 0, DistBottom = 0;
  bool Behind = false; // Behind the text, not in front

  // A picture.
  std::string Part;
  float CropLeft = 0, CropTop = 0, CropRight = 0, CropBottom = 0;
  std::string Label; // A box: what it stands for ("Chart")
  int32_t Chart = -1; // A chart (Body::Charts) drawn in the box

  // A shape: its outline, fill and line (-1 for none), turned and flipped.
  Geometry Shape = Geometry::Rect;
  int32_t Fill = -1, Line = -1;
  float LineWidth = 0.75f;
  float Rotation = 0; // Degrees clockwise
  bool FlipH = false, FlipV = false;
  // Its text (a text box): a story, inset from the edges, at the top,
  // middle or bottom.
  int32_t Story = -1;
  float InsetLeft = 7.2f, InsetTop = 3.6f, InsetRight = 7.2f, InsetBottom = 3.6f;
  VAlign TextAnchor = VAlign::Top;

  // A group's drawings: X, Y, Width and Height in the group's box.
  std::vector<Float> Children;
};

struct Story {
  Blocks Content;
};

struct Section {
  float Width = 612, Height = 792;           // Points
  float Top = 72, Bottom = 72, Left = 72, Right = 72; // Margins
  float HeaderDistance = 36, FooterDistance = 36;     // From the page's edges
  enum class Start : uint8_t { NextPage, Continuous, OddPage, EvenPage };
  Start Begin = Start::NextPage;
  // Stories (Body::Stories) for every page, the first, and even pages; -1
  // carries on the previous section's.
  int32_t Header[3] = {-1, -1, -1}, Footer[3] = {-1, -1, -1};
  bool TitlePage = false; // The first page has its own header and footer
  int PageStart = -1;     // Page numbers start again here; -1 carries on
  std::string PageFormat = "decimal";
  BorderSet PageBorders;
  bool BordersFromText = false; // Measured from the text, not the page's edge
};

enum HeaderKind { DefaultHeader = 0, FirstHeader = 1, EvenHeader = 2 };

struct Comment {
  std::string Id, Author, Initials, Date;
  std::string Text; // Its paragraphs, a line each
  // Where it is: from a paragraph (Body::Paragraphs) and offset, to one.
  uint32_t FromPara = 0, FromOffset = 0, ToPara = 0, ToOffset = 0;
  bool Placed = false;     // It's in the text read
  xmlNode *Node = nullptr; // For an editor: its w:comment
};

struct Body {
  Blocks Main;
  std::vector<Paragraph> Paragraphs;
  std::vector<Table> Tables;
  std::vector<Float> Floats;
  std::vector<Story> Stories;
  std::vector<struct Chart> Charts;
  std::vector<Section> Sections; // At least one
  std::vector<uint32_t> Endnotes; // Their stories, in the order they're referred to
  float DefaultTab = 36.0f;      // Points between default tab stops
  bool EvenHeaders = false;      // Even pages have their own headers
  int Compatibility = 15;        // Word's version the layout follows (15 is 2013+)
  std::vector<std::string> Authors; // Of tracked changes and comments
  std::vector<Comment> Comments;
  bool TrackChanges = false;     // Changes made are tracked (settings)
};

// The colour tracked changes and comments by an author are shown in.
uint32_t AuthorColour(uint32_t author);
// The same, as a light background for text a comment is on.
uint32_t AuthorTint(uint32_t author);

// Reads the document's main part and what it uses. False with a message if
// it can't be read. sources: paragraphs say which elements their text came
// from (for an editor, whose package keeps its parts parsed).
bool ReadBody(const Package &package, Body &out, std::string &message, bool sources = false);

} // namespace DOCX
