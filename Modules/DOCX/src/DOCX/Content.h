#pragma once

#include "DOCX/Numbering.h"
#include "DOCX/Package.h"
#include "DOCX/Styles.h"

#include <cstdint>
#include <string>
#include <vector>

// A Word document's body as paragraphs to lay out: their text with its
// formatting worked out (styles applied), pictures, links and bookmarks,
// and the sections that say how big the pages are.
namespace DOCX {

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
};

// A picture in the text, standing in for one character (U+FFFC).
struct Picture {
  uint32_t At = 0;     // Byte of its character
  std::string Part;    // Its part in the package; empty draws a box
  float Width = 0, Height = 0; // Points
  // Cropped: fractions taken off each side of the picture.
  float CropLeft = 0, CropTop = 0, CropRight = 0, CropBottom = 0;
  std::string Label; // What an empty box is ("Chart")
};

struct Link {
  uint32_t Start = 0, End = 0;
  std::string Target; // A web address, or "#bookmark"
};

struct Anchor {
  uint32_t At = 0;
  std::string Name; // A bookmark's name
};

struct Section {
  float Width = 612, Height = 792;           // Points
  float Top = 72, Bottom = 72, Left = 72, Right = 72; // Margins
  enum class Start : uint8_t { NextPage, Continuous, OddPage, EvenPage };
  Start Begin = Start::NextPage;
};

struct Paragraph {
  std::string Text; // UTF-8; U+2028 breaks a line; U+FFFC is a picture
  std::vector<Span> Spans;
  std::vector<Picture> Pictures;
  std::vector<Link> Links;
  std::vector<Anchor> Anchors;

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
  std::vector<TabStop> Tabs;
  uint32_t Lead = 0; // Bytes at the start that are its list marker

  // The paragraph mark's font and size: an empty paragraph is a line of
  // this height.
  std::string MarkFont;
  float MarkSize = 11.0f;
  uint32_t Section = 0; // Index into Body::Sections
};

struct Body {
  std::vector<Paragraph> Paragraphs;
  std::vector<Section> Sections; // At least one
  float DefaultTab = 36.0f;      // Points between default tab stops
};

// Reads the document's main part. False with a message if it can't be read.
bool ReadBody(const Package &package, Body &out, std::string &message);

} // namespace DOCX
