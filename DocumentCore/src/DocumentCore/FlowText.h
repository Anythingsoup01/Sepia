#pragma once

#include "DocumentCore/Geometry.h"
#include "DocumentCore/PageItem.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace DocumentCore {

// A place in text that flows from page to page (an e-book): a paragraph,
// counted through the whole document, and a byte offset into its text
// (UTF-8). Pictures and lines across are paragraphs with no text.
struct TextPosition {
  uint32_t Paragraph = 0;
  uint32_t Offset = 0;

  bool operator==(const TextPosition &o) const {
    return Paragraph == o.Paragraph && Offset == o.Offset;
  }
  bool operator!=(const TextPosition &o) const { return !(*this == o); }
  bool operator<(const TextPosition &o) const {
    return Paragraph != o.Paragraph ? Paragraph < o.Paragraph : Offset < o.Offset;
  }
};

// A rectangle on a page.
struct PageRect {
  uint32_t Page = 0;
  Rect Box;
};

// A text box with nothing in it yet, and what to say there ("Click to add
// title"). Only the view shows it.
struct FlowPrompt {
  uint32_t Page = 0;
  Rect Box;
  std::string Text;
};

// What a paragraph is.
enum class ParagraphKind : uint8_t {
  Body,
  Heading1,
  Heading2,
  Heading3,
  Quote,
  Bullet,   // An item of a bulleted list
  Numbered, // An item of a numbered list
  Other,    // Something else (a smaller heading, a table row...)
};

enum class TextScript : uint8_t { Normal, Superscript, Subscript };

// How the text at a place looks. Past Kind, Align, Bold and Italic, only a
// document with EditFeature_RichText fills it in.
struct FlowStyle {
  ParagraphKind Kind = ParagraphKind::Body;
  TextAlign Align = TextAlign::Left;
  bool Bold = false, Italic = false;

  bool Underline = false, Strike = false;
  TextScript Script = TextScript::Normal;
  std::string Font; // The typeface ("Calibri")
  float Size = 0;   // Points
  std::optional<uint32_t> Color;     // 0xRRGGBB; none is automatic
  std::optional<uint32_t> Highlight; // 0xRRGGBB; none is no highlight
  // The paragraph: its style, as the document names it ("Heading 1"), its
  // line spacing (a multiple of single; 0 for an exact height), the space
  // before and after it (points) and its list level (-1 if it's in none).
  std::string Style;
  float LineSpacing = 1.0f;
  float SpaceBefore = 0, SpaceAfter = 0;
  int ListLevel = -1;
};

// A change to how text looks (EditFeature_RichText): only what Set names.
struct TextFormat {
  enum Field : uint32_t {
    SetUnderline = 1 << 0,
    SetStrike = 1 << 1,
    SetScript = 1 << 2,
    SetFont = 1 << 3,
    SetSize = 1 << 4,
    SetColor = 1 << 5,
    SetHighlight = 1 << 6,
    SetBold = 1 << 7,
    SetItalic = 1 << 8,
  };
  uint32_t Set = 0;
  bool Bold = false, Italic = false, Underline = false, Strike = false;
  TextScript Script = TextScript::Normal;
  std::string Font;
  float Size = 0;
  std::optional<uint32_t> Color;     // None: automatic
  std::optional<uint32_t> Highlight; // None: no highlight
};

// A change to paragraphs (EditFeature_RichText): only what Set names.
struct ParagraphFormat {
  enum Field : uint32_t {
    SetLineSpacing = 1 << 0,
    SetSpaceBefore = 1 << 1,
    SetSpaceAfter = 1 << 2,
  };
  uint32_t Set = 0;
  float LineSpacing = 1.0f; // A multiple of single
  float SpaceBefore = 0, SpaceAfter = 0; // Points
};

// Where text is in a table (EditFeature_Tables).
struct TableCell {
  uint32_t Row = 0, Column = 0;   // The cell's, from 0; columns of the table's grid
  uint32_t Rows = 0, Columns = 0; // The table's
  uint32_t Span = 1;              // Grid columns the cell covers
};

enum class TableEdit : uint8_t {
  RowAbove,      // A row above the caret's (or the selection's first)
  RowBelow,      // ... below its last
  ColumnLeft,
  ColumnRight,
  DeleteRows,    // The rows the selection touches
  DeleteColumns, // ... its columns
  DeleteTable,
  MergeCells,    // The cells the selection covers, one cell
  SplitCells,    // Merged cells it touches, as they were (slides only)
};

// A field put in the text: what Word works out as the document is laid out.
enum class FlowField : uint8_t {
  PageNumber, // The page it's on
  PageCount,  // How many pages there are
};

// A break put in the text in place of what's selected.
enum class FlowBreak : uint8_t {
  Line, // A new line in the same paragraph
  Page, // What follows starts a page
  // What follows is a new section (EditFeature_PageSetup), with a page
  // setup, headers and footers of its own: on a new page, or the same one.
  SectionNextPage,
  SectionContinuous,
};

// A chart's kind, as a word processor offers them.
enum class ChartType : uint8_t { Column, Bar, Line, Pie, Area, Scatter, Doughnut, Other };

// What a chart shows: its numbers, Values[series][category] (NaN for
// none), and its look.
struct ChartData {
  ChartType Type = ChartType::Column;
  bool Stacked = false; // Bars, columns and areas on each other
  std::string Title;    // Empty for none
  bool Legend = true;
  std::vector<std::string> Categories;
  std::vector<std::string> Series;
  std::vector<std::vector<double>> Values;
};

// A tracked change: text inserted or deleted, its formatting changed, or
// a paragraph made or joined.
enum class ChangeKind : uint8_t { Insertion, Deletion, Formatting, Paragraph };
struct FlowChange {
  TextPosition From, To;
  ChangeKind Kind = ChangeKind::Insertion;
  std::string Author;
  std::string Date; // ISO 8601, or empty
};

// A comment on text (From..To; the same for one on a point).
struct FlowComment {
  uint32_t Index = 0; // To change it by
  std::string Author, Initials;
  std::string Date; // ISO 8601, or empty
  std::string Text; // A line for each of its paragraphs
  TextPosition From, To;
};

// Where a document's page numbers are, how they read, and how they count.
enum class PageNumberPlace : uint8_t { None, Header, Footer };
enum class PageNumberText : uint8_t { Number, PageNumber, PageOfPages }; // "3", "Page 3", "Page 3 of 9"
enum class PageNumberFormat : uint8_t { Decimal, LowerRoman, UpperRoman, LowerLetter, UpperLetter };

// A section's pages: their size and margins, in points; and the document's
// headers, footers and page numbers.
struct PageSetup {
  float Width = 612, Height = 792;
  float Top = 72, Bottom = 72, Left = 72, Right = 72;
  bool FirstPageDifferent = false; // Its first page has its own header and footer
  float HeaderDistance = 36, FooterDistance = 36; // From the page's top, and bottom
  PageNumberFormat NumberFormat = PageNumberFormat::Decimal;
  int NumberStart = 0; // Its pages are numbered from this; 0 carries on the count

  // For the whole document: headers and footers on or off (off deletes
  // them), and even pages' their own.
  bool Header = false, Footer = false;
  bool EvenOddDifferent = false;
  // Page numbers, in every header (or footer): a paragraph of their own,
  // made again when these change (one that's only a number is taken out).
  PageNumberPlace Numbers = PageNumberPlace::None;
  TextAlign NumbersAlign = TextAlign::Center;
  PageNumberText NumbersText = PageNumberText::Number;
  bool NumbersOnFirstPage = true; // Off: the first page has its own header, without
};

// Moving the caret.
enum class CaretMove : uint8_t {
  Left, Right,         // A character
  WordLeft, WordRight, // To the start of a word
  LineStart, LineEnd,
  Up, Down,            // A line, keeping to x
  ParagraphStart, ParagraphEnd,
  Start, End,          // Of the document
};

// A book's details.
struct BookInfo {
  std::string Title;
  std::string Author;
  std::string Language; // A language tag: "en", "fr-CA"
};

// Fixes for a whole book.
enum class Cleanup : uint8_t {
  // Paragraphs and lines broken in the middle of a sentence joined up.
  JoinBrokenLines,
  // The book's own typefaces, and text sizes for body text, taken out, so
  // the reader's are used.
  PlainFonts,
  // The table of contents made again from the headings.
  RebuildContents,
};

// The editing side of a document whose text flows from page to page,
// edited as text rather than as things on pages. Its edits change the pages
// (and how many there are); each is a step for IEditableDocument's Undo.
class IFlowText {
public:
  virtual ~IFlowText() = default;

  // Where a point on a page is in the text: the nearest place a caret can
  // go. False if there's no text anywhere near.
  virtual bool PositionAt(uint32_t page, Point point, TextPosition &out) = 0;
  // The caret at a position: its page and a thin rectangle the height of
  // its line.
  virtual bool CaretAt(TextPosition at, uint32_t &page, Rect &caret) = 0;
  // Where the caret goes. x (page points) is the column Up and Down keep
  // to; the others ignore it.
  virtual TextPosition Move(TextPosition from, CaretMove move, float x) = 0;
  // Rectangles covering the text from..to, one for each line on a page.
  virtual void RangeRects(TextPosition from, TextPosition to,
                          std::vector<PageRect> &out) = 0;
  // The text from..to, with '\n' between paragraphs.
  virtual std::string GetText(TextPosition from, TextPosition to) = 0;
  virtual FlowStyle StyleAt(TextPosition at) = 0;

  // Edits. Each is one undo step, except that typing (typing true: a
  // character typed or deleted) joins the step before when that was typing
  // just before it; newStep says whether it made a step of its own.
  //
  // Replaces from..to with text, in which '\n' starts a paragraph. caret is
  // where the caret goes afterwards: the end of what was put in.
  virtual bool Replace(TextPosition from, TextPosition to,
                       const std::string &text, bool typing,
                       TextPosition &caret, bool &newStep,
                       std::string &error) = 0;
  // The paragraphs from..to touch.
  virtual bool SetParagraphKind(TextPosition from, TextPosition to,
                                ParagraphKind kind, std::string &error) = 0;
  virtual bool SetAlignment(TextPosition from, TextPosition to,
                            TextAlign align, std::string &error) = 0;
  // The text from..to.
  virtual bool SetBold(TextPosition from, TextPosition to, bool bold,
                       std::string &error) = 0;
  virtual bool SetItalic(TextPosition from, TextPosition to, bool italic,
                         std::string &error) = 0;
  // A new chapter starting at the paragraph at: from there on, a file of
  // its own in the book. The paragraph is split if at is inside it.
  virtual bool StartChapter(TextPosition at, std::string &error) = 0;

  // Fixes for the whole book: changed says how many things it fixed (none
  // is not an error, and makes no undo step).
  virtual bool Clean(Cleanup what, size_t &changed, std::string &error) = 0;
  virtual BookInfo GetInfo() = 0;
  virtual bool SetInfo(const BookInfo &info, std::string &error) = 0;

  // Documents with EditFeature_RichText (a Word document): how text and
  // paragraphs look, beyond the above. The others say they can't.
  //
  // How the text from..to looks. With nothing selected (from == to) it's
  // how what's typed there next looks, until the caret goes elsewhere.
  virtual bool SetTextFormat(TextPosition from, TextPosition to,
                             const TextFormat &format, std::string &error) {
    (void)from, (void)to, (void)format;
    return RichTextOnly(error);
  }
  // The text from..to looks as its paragraph's style says.
  virtual bool ClearFormatting(TextPosition from, TextPosition to,
                               std::string &error) {
    (void)from, (void)to;
    return RichTextOnly(error);
  }
  // The document's paragraph styles, by name, in the order to offer them.
  virtual std::vector<std::string> GetParagraphStyles() { return {}; }
  virtual bool SetParagraphStyle(TextPosition from, TextPosition to,
                                 const std::string &style, std::string &error) {
    (void)from, (void)to, (void)style;
    return RichTextOnly(error);
  }
  virtual bool SetParagraphFormat(TextPosition from, TextPosition to,
                                  const ParagraphFormat &format,
                                  std::string &error) {
    (void)from, (void)to, (void)format;
    return RichTextOnly(error);
  }
  // Indents the paragraphs from..to touch by steps (negative: outdents);
  // a list item goes a level deeper or back up instead.
  virtual bool ChangeIndent(TextPosition from, TextPosition to, int steps,
                            std::string &error) {
    (void)from, (void)to, (void)steps;
    return RichTextOnly(error);
  }
  // Replaces from..to with a break; caret is where the caret goes after it.
  virtual bool InsertBreak(TextPosition from, TextPosition to, FlowBreak what,
                           TextPosition &caret, std::string &error) {
    (void)from, (void)to, (void)what, (void)caret;
    return RichTextOnly(error);
  }

  // Documents with EditFeature_Tables. A table is made, changed and taken
  // apart here; its cells' text is edited as any other.
  //
  // The cell at is in (the innermost, in a table in a table). False outside
  // tables.
  virtual bool TableAt(TextPosition at, TableCell &out) {
    (void)at, (void)out;
    return false;
  }
  // The text of the cell step cells on from at's, in reading order (row by
  // row): where it starts and ends. False past the table's first or last.
  virtual bool CellText(TextPosition at, int step, TextPosition &start, TextPosition &end) {
    (void)at, (void)step, (void)start, (void)end;
    return false;
  }
  // A table of empty cells at the caret, as wide as the text; the caret
  // goes in its first cell.
  virtual bool InsertTable(TextPosition at, uint32_t rows, uint32_t columns,
                           TextPosition &caret, std::string &error) {
    (void)at, (void)rows, (void)columns, (void)caret;
    return TablesOnly(error);
  }
  // A change to the table from..to is in; caret is where the caret goes.
  virtual bool EditTable(TextPosition from, TextPosition to, TableEdit what,
                         TextPosition &caret, std::string &error) {
    (void)from, (void)to, (void)what, (void)caret;
    return TablesOnly(error);
  }
  // The background of the cells from..to touch; none: no colour.
  virtual bool SetCellShading(TextPosition from, TextPosition to,
                              std::optional<uint32_t> color, std::string &error) {
    (void)from, (void)to, (void)color;
    return TablesOnly(error);
  }

  // Documents with EditFeature_Pictures. A picture is a character of the
  // text (deleted, cut and moved as one).
  //
  // A picture from a file (PNG, JPEG, GIF or BMP) in place of from..to, at
  // its own size but no wider than the text; caret goes after it.
  virtual bool InsertPicture(TextPosition from, TextPosition to, const std::string &path,
                             TextPosition &caret, std::string &error) {
    (void)from, (void)to, (void)path, (void)caret;
    return PicturesOnly(error);
  }
  // The picture that is the character at at: its size, in points. False if
  // that character isn't one.
  virtual bool PictureAt(TextPosition at, float &width, float &height) {
    (void)at, (void)width, (void)height;
    return false;
  }
  virtual bool SetPictureSize(TextPosition at, float width, float height, std::string &error) {
    (void)at, (void)width, (void)height;
    return PicturesOnly(error);
  }

  // Documents with EditFeature_Stories: notes, headers and footers, whose
  // text is edited as the rest (positions count on past the body's
  // paragraphs into theirs; moving the caret stays in one).
  //
  // A footnote (or endnote) referred to at the caret; caret goes into its
  // text.
  virtual bool InsertNote(TextPosition at, bool endnote, TextPosition &caret,
                          std::string &error) {
    (void)at, (void)endnote, (void)caret;
    return StoriesOnly(error);
  }
  // Deletes the note whose mark is at the caret, or whose text the caret
  // is in, with its mark (struck out, while changes are tracked); caret is
  // where the mark was. onlyEmpty: only a note the caret's in with no text
  // but its mark (Backspace there); false and no error if it isn't one.
  virtual bool DeleteNote(TextPosition at, bool onlyEmpty, TextPosition &caret,
                          std::string &error) {
    (void)at, (void)onlyEmpty, (void)caret;
    return StoriesOnly(error);
  }
  // Where the header (or footer) of at's part of the document starts: one
  // made, empty, if it has none.
  virtual bool GoToHeader(TextPosition at, bool footer, TextPosition &caret,
                          std::string &error) {
    (void)at, (void)footer, (void)caret;
    return StoriesOnly(error);
  }
  virtual bool InsertField(TextPosition from, TextPosition to, FlowField what,
                           TextPosition &caret, std::string &error) {
    (void)from, (void)to, (void)what, (void)caret;
    return StoriesOnly(error);
  }

  // Every match of find (in one paragraph; case ignored but for ASCII
  // letters unless matchCase) replaced with with: count says how many. As
  // one undo step where the document can.
  virtual bool ReplaceAll(const std::string &find, const std::string &with, bool matchCase,
                          uint32_t &count, std::string &error) {
    count = 0;
    if (find.empty())
      return true;
    auto lower = [](std::string s) {
      for (char &c : s)
        if (c >= 'A' && c <= 'Z')
          c = static_cast<char>(c - 'A' + 'a');
      return s;
    };
    const std::string needle = matchCase ? find : lower(find);
    const uint32_t last = Move({~0u >> 1, 0}, CaretMove::End, 0.0f).Paragraph;
    for (uint32_t k = last + 1; k-- > 0;) {
      // From where its text starts (after a list's number).
      const uint32_t base = Move({k, 0}, CaretMove::ParagraphStart, 0.0f).Offset;
      const std::string text = GetText({k, base}, {k, ~0u >> 1});
      const std::string hay = matchCase ? text : lower(text);
      std::vector<size_t> found;
      for (size_t at = hay.find(needle); at != std::string::npos;
           at = hay.find(needle, at + needle.size()))
        found.push_back(at);
      for (auto it = found.rbegin(); it != found.rend(); ++it) {
        TextPosition caret;
        bool newStep = false;
        const uint32_t at = base + static_cast<uint32_t>(*it);
        if (!Replace({k, at}, {k, at + static_cast<uint32_t>(find.size())}, with, false, caret,
                     newStep, error))
          return count > 0;
        ++count;
      }
    }
    return true;
  }

  // Documents with EditFeature_Links: the link at a position (its target,
  // a web address or "#bookmark", and where it starts and ends), and
  // making from..to a link (an empty target takes links away).
  virtual bool LinkAt(TextPosition at, std::string &target, TextPosition &start,
                      TextPosition &end) {
    (void)at, (void)target, (void)start, (void)end;
    return false;
  }
  virtual bool SetLink(TextPosition from, TextPosition to, const std::string &target,
                       std::string &error) {
    (void)from, (void)to, (void)target;
    error = "This kind of document can't have links added";
    return false;
  }

  // Documents with EditFeature_Charts: a chart put in at the caret (one
  // made up, to change), the chart that's the character at a position, and
  // what it shows changed.
  virtual bool InsertChart(TextPosition from, TextPosition to, ChartType type,
                           TextPosition &caret, std::string &error) {
    (void)from, (void)to, (void)type, (void)caret;
    error = "This kind of document can't have charts added";
    return false;
  }
  virtual bool ChartAt(TextPosition at, ChartData &out) {
    (void)at, (void)out;
    return false;
  }
  virtual bool SetChartData(TextPosition at, const ChartData &data, std::string &error) {
    (void)at, (void)data;
    error = "This kind of document can't have charts changed";
    return false;
  }

  // Documents with EditFeature_PageSetup: the page setup of the section
  // at a position, and setting it for the sections from..to (or all); the
  // document-wide settings change only where they differ from at's.
  virtual bool GetPageSetup(TextPosition at, PageSetup &out) {
    (void)at, (void)out;
    return false;
  }
  // Page and section breaks drawn where they are (a dashed line saying
  // which), for the view only: not in the document, printed or saved.
  virtual void SetShowBreaks(bool on) { (void)on; }
  virtual bool SetPageSetup(TextPosition from, TextPosition to, bool everywhere,
                            const PageSetup &setup, std::string &error) {
    (void)from, (void)to, (void)everywhere, (void)setup;
    error = "This kind of document has no page setup to change";
    return false;
  }

  // Tracked changes (EditFeature_Review): every change in document order;
  // whether edits are tracked now (by author, who's named in them).
  virtual bool GetChanges(std::vector<FlowChange> &out) {
    (void)out;
    return false;
  }
  virtual bool IsTrackingChanges() { return false; }
  virtual bool SetTrackChanges(bool on, const std::string &author, std::string &error) {
    (void)on, (void)author;
    return ReviewOnly(error);
  }
  // Accepts (or rejects) the changes from..to touches (the one at the
  // caret, if they're the same), or all of them; count says how many.
  virtual bool ResolveChanges(TextPosition from, TextPosition to, bool accept, bool all,
                              uint32_t &count, std::string &error) {
    (void)from, (void)to, (void)accept, (void)all;
    count = 0;
    return ReviewOnly(error);
  }
  // Comments, in document order; one put on from..to; its text changed;
  // taken away.
  virtual bool GetComments(std::vector<FlowComment> &out) {
    (void)out;
    return false;
  }
  virtual bool AddComment(TextPosition from, TextPosition to, const std::string &text,
                          const std::string &author, std::string &error) {
    (void)from, (void)to, (void)text, (void)author;
    return ReviewOnly(error);
  }
  virtual bool SetCommentText(uint32_t index, const std::string &text, std::string &error) {
    (void)index, (void)text;
    return ReviewOnly(error);
  }
  virtual bool DeleteComment(uint32_t index, std::string &error) {
    (void)index;
    return ReviewOnly(error);
  }

  // A table of contents (EditFeature_Contents) put in at at, made from the
  // headings and the pages they're on; every one there is made again.
  virtual bool InsertContents(TextPosition at, TextPosition &caret, std::string &error) {
    (void)at, (void)caret;
    error = "This kind of document can't have a table of contents";
    return false;
  }
  virtual bool UpdateContents(uint32_t &count, std::string &error) {
    count = 0;
    error = "This kind of document has no table of contents to update";
    return false;
  }

  // Documents with EditFeature_Slides: a page's empty placeholders.
  virtual void GetPrompts(uint32_t page, std::vector<FlowPrompt> &out) {
    (void)page;
    out.clear();
  }

  // How many undo steps edits have made so far: compared before and after
  // an edit, it says whether that edit made one (one that changed nothing,
  // or typing that joined the step before, didn't).
  virtual uint64_t GetStepCount() const = 0;

protected:
  static bool ReviewOnly(std::string &error) {
    error = "This kind of document has no comments or tracked changes";
    return false;
  }
  static bool StoriesOnly(std::string &error) {
    error = "This kind of document has no notes, headers or footers to edit";
    return false;
  }
  static bool PicturesOnly(std::string &error) {
    error = "This kind of document can't have pictures put in its text";
    return false;
  }
  static bool TablesOnly(std::string &error) {
    error = "This kind of document can't have tables";
    return false;
  }
  static bool RichTextOnly(std::string &error) {
    error = "This kind of document's text can't be formatted that way";
    return false;
  }
};

} // namespace DocumentCore
