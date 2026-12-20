#include "DocumentViewer/View/TextSelection.h"

#include <algorithm>
#include <limits>

namespace DocumentViewer::TextSelection {

using DocumentCore::Rect;
using DocumentCore::TextWord;

// Two boxes are on one line when they overlap vertically by at least half
// the shorter one's height.
static bool SameLine(const Rect &a, const Rect &b) {
  float overlap = std::min(a.Y1, b.Y1) - std::max(a.Y0, b.Y0);
  float shorter = std::min(a.Height(), b.Height());
  return shorter > 0.0f && overlap >= shorter * 0.5f;
}

// How far v is outside [low, high]; 0 inside.
static float DistanceOutside(float v, float low, float high) {
  return v < low ? low - v : (v > high ? v - high : 0.0f);
}

int FindWord(const std::vector<TextWord> &words, float x, float y) {
  int best = -1;
  float bestScore = std::numeric_limits<float>::max();
  for (size_t i = 0; i < words.size(); ++i) {
    const Rect &box = words[i].Box;
    float dx = DistanceOutside(x, box.X0, box.X1);
    float dy = DistanceOutside(y, box.Y0, box.Y1);
    if (dx == 0.0f && dy == 0.0f)
      return static_cast<int>(i);
    // Being off by a line counts for much more than being off to the side,
    // so pointing past the end of a line picks that line's last word.
    float score = dy * 8.0f + dx;
    if (score < bestScore) {
      bestScore = score;
      best = static_cast<int>(i);
    }
  }
  return best;
}

std::vector<Rect> LineRects(const std::vector<TextWord> &words, int first,
                            int last) {
  std::vector<Rect> rects;
  if (first < 0 || last < first || last >= static_cast<int>(words.size()))
    return rects;

  Rect line = words[first].Box;
  for (int i = first + 1; i <= last; ++i) {
    const Rect &box = words[i].Box;
    // Text that goes on to the right on the same line widens the rectangle;
    // anything else (a new line, a jump back to another column) starts one.
    if (SameLine(line, box) && box.X0 >= line.X0) {
      line.X0 = std::min(line.X0, box.X0);
      line.Y0 = std::min(line.Y0, box.Y0);
      line.X1 = std::max(line.X1, box.X1);
      line.Y1 = std::max(line.Y1, box.Y1);
    } else {
      rects.push_back(line);
      line = box;
    }
  }
  rects.push_back(line);
  return rects;
}

std::string JoinText(const std::vector<TextWord> &words, int first, int last) {
  std::string text;
  if (first < 0 || last < first || last >= static_cast<int>(words.size()))
    return text;

  for (int i = first; i <= last; ++i) {
    text += words[i].Text;
    if (i == last)
      break;
    if (!SameLine(words[i].Box, words[i + 1].Box))
      text += '\n';
    else if (words[i].SpaceAfter)
      text += ' ';
  }
  return text;
}

} // namespace DocumentViewer::TextSelection
