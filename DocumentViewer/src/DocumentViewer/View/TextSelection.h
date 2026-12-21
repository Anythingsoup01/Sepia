#pragma once

#include "DocumentCore/Document.h"
#include "DocumentCore/PageItem.h"

#include <string>
#include <vector>

// Choosing words on a page from mouse positions. Words are in reading order,
// so a selection is every word from one index to another.
namespace DocumentViewer::TextSelection {

// The word at (x, y) in page points, or failing that the nearest one,
// preferring words on the same line. -1 when there are no words.
int FindWord(const std::vector<DocumentCore::TextWord> &words, float x, float y);

// One rectangle per line covering words first to last, inclusive.
std::vector<DocumentCore::Rect>
LineRects(const std::vector<DocumentCore::TextWord> &words, int first, int last);

// The text of words first to last, with spaces and line breaks between.
std::string JoinText(const std::vector<DocumentCore::TextWord> &words,
                     int first, int last);

// A block of text: lines one under another, close together and alike in
// height.
struct Paragraph {
  int First = -1, Last = -1; // Words, inclusive
  std::vector<DocumentCore::Rect> Lines;
  std::string Text; // Lines joined into one paragraph, to wrap again
  DocumentCore::TextAlign Align = DocumentCore::TextAlign::Left;
};

// The paragraph with a word at (x, y) in page points, or with wholeParagraph
// false just that line of it; false if there's no word there.
bool FindParagraph(const std::vector<DocumentCore::TextWord> &words, float x,
                   float y, Paragraph &out, bool wholeParagraph = true);

} // namespace DocumentViewer::TextSelection
