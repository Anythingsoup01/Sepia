#pragma once

#include "EPUB/Book.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// A chapter of a book as blocks to lay out: paragraphs (and headings, list
// items...) with their styled runs of text, pictures, and lines across.
namespace EPUB {

enum class Family : uint8_t { Serif, Sans, Mono };
enum class Align : uint8_t { Start, Center, End, Justify };

// A run of text in one style.
struct Span {
  uint32_t Start = 0, End = 0; // Bytes into the block's text
  float Scale = 1.0f;          // Of the book's text size
  Family Face = Family::Serif;
  bool Bold = false, Italic = false, Underline = false, Strike = false;
  bool SmallCaps = false, Link = false;
  int8_t Shift = 0; // 1 raised (superscript), -1 lowered
};

struct Link {
  uint32_t Start = 0, End = 0;
  std::string Target; // A path in the book, with a fragment, or a web address
};

// An id that links can go to, and where it is.
struct Anchor {
  uint32_t At = 0;
  std::string Id;
};

enum class BlockKind : uint8_t { Text, Image, Rule };

// Where a block's text came from in its chapter's XHTML, for editing it
// there. Valid only while the chapter's document is.
struct TextPiece {
  uint32_t Start = 0, End = 0; // Bytes of the block's text
  // A text node, a <br> element (for a '\n'), or null for text made up
  // here (a list marker, the gap between table cells).
  xmlNode *Node = nullptr;
};
struct BlockSource {
  // The element the block is: a paragraph, a heading, a picture... When
  // Whole is false, the block is only some of its element's content (text
  // beside other blocks in it), its children First to Last.
  xmlNode *Element = nullptr;
  xmlNode *First = nullptr, *Last = nullptr;
  bool Whole = false;
};

struct Block {
  BlockKind Kind = BlockKind::Text;
  std::string Text; // UTF-8; '\n' breaks a line; list markers are in tabs
  std::vector<Span> Spans;
  std::vector<Link> Links;
  std::vector<Anchor> Anchors;

  // All in points.
  float Scale = 1.0f; // Of the book's text size, for line spacing
  Align TextAlign = Align::Start;
  float Indent = 0;      // The first line's; negative hangs into the margin
  float Tab = 0;         // A list item's marker's width ("\tI.\t"), or 0
  float Left = 0, Right = 0;
  float SpaceBefore = 0; // Left out at the top of a page
  bool KeepWithNext = false; // A heading: not alone at the bottom of a page
  bool BreakBefore = false;  // Starts a new page

  // Pictures: the file, its size in pixels, and how wide it's asked to be
  // (points; 0 for its own size; negative for that fraction of the width).
  std::string Image;
  uint32_t ImageWidth = 0, ImageHeight = 0;
  float Width = 0;

  // For editing: where it came from, and how much of its text at the
  // start is made up here (a list marker) rather than the book's.
  BlockSource From;
  std::vector<TextPiece> Pieces;
  uint32_t Lead = 0;
  uint32_t Trailing = 0; // Spaces after Text in the book: a caret can be after them
};

struct Chapter {
  std::string Path;
  std::vector<Block> Blocks;
};

struct Metrics {
  float TextSize = 11.0f;     // Points
  float ContentWidth = 340.0f; // Points, between the margins
};

// Reads one of the book's XHTML files, or a picture in the spine.
Chapter ReadChapter(const Book &book, const SpineItem &item,
                    const Metrics &metrics);

// For editing: reads a chapter from its parsed document, which it keeps
// pointing into (BlockSource, TextPiece). Empty paragraphs are kept, and a
// space at the end of one, so typing has somewhere to go. Files (its
// stylesheets) come from readFile.
using FileReader = std::function<std::optional<std::string>(const std::string &)>;
Chapter ReadChapterFrom(xmlDoc *doc, const Book &book, const std::string &path,
                        const Metrics &metrics, const FileReader &readFile);
// Elements that are paragraphs, as far as editing goes.
bool IsParagraphTag(const std::string &tag);

// A picture's size in pixels from its bytes: PNG, JPEG, GIF, BMP or SVG.
bool PictureSize(const std::string &bytes, uint32_t &width, uint32_t &height);
bool IsSvg(const std::string &bytes);

} // namespace EPUB
