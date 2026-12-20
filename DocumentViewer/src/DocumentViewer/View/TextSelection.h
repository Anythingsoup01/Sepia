#pragma once

#include "DocumentCore/Document.h"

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

} // namespace DocumentViewer::TextSelection
