#pragma once

#include "DocumentCore/Geometry.h"
#include "DocumentCore/PageItem.h"

#include <cstdint>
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

// How the text at a place looks.
struct FlowStyle {
  ParagraphKind Kind = ParagraphKind::Body;
  TextAlign Align = TextAlign::Left;
  bool Bold = false, Italic = false;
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

  // How many undo steps edits have made so far: compared before and after
  // an edit, it says whether that edit made one (one that changed nothing,
  // or typing that joined the step before, didn't).
  virtual uint64_t GetStepCount() const = 0;
};

} // namespace DocumentCore
