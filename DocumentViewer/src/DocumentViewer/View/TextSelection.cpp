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

// Whether the character ending (or starting) s is one written without
// spaces between words: CJK and the like.
static bool Unspaced(char32_t c) { return c >= 0x2E80 && c < 0xFF00; }

static char32_t LastChar(const std::string &s) {
  size_t i = s.size();
  while (i > 0 && (static_cast<unsigned char>(s[i - 1]) & 0xC0) == 0x80)
    --i;
  if (i == 0)
    return 0;
  unsigned char c = s[i - 1];
  if (c < 0x80)
    return c;
  int length = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
  char32_t cp = c & (0x7F >> length);
  for (size_t k = i; k < s.size(); ++k)
    cp = (cp << 6) | (static_cast<unsigned char>(s[k]) & 0x3F);
  return cp;
}

static char32_t FirstChar(const std::string &s) {
  if (s.empty())
    return 0;
  unsigned char c = s[0];
  if (c < 0x80)
    return c;
  int length = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
  char32_t cp = c & (0x7F >> length);
  for (int k = 1; k < length && k < static_cast<int>(s.size()); ++k)
    cp = (cp << 6) | (static_cast<unsigned char>(s[k]) & 0x3F);
  return cp;
}

bool FindParagraph(const std::vector<TextWord> &words, float x, float y,
                   Paragraph &out, bool wholeParagraph) {
  int hit = -1;
  for (size_t i = 0; i < words.size() && hit < 0; ++i) {
    const Rect &b = words[i].Box;
    if (x >= b.X0 - 1 && x <= b.X1 + 1 && y >= b.Y0 - 1 && y <= b.Y1 + 1)
      hit = static_cast<int>(i);
  }
  if (hit < 0)
    return false;

  // Lines: words going on to the right on one line, in reading order.
  struct Line {
    int First, Last;
    Rect Box;
  };
  std::vector<Line> lines;
  int hitLine = 0;
  for (int i = 0; i < static_cast<int>(words.size()); ++i) {
    const Rect &b = words[i].Box;
    if (!lines.empty() && SameLine(lines.back().Box, b) &&
        b.X0 >= lines.back().Box.X1 - 2.0f) {
      Line &l = lines.back();
      l.Last = i;
      l.Box = {std::min(l.Box.X0, b.X0), std::min(l.Box.Y0, b.Y0),
               std::max(l.Box.X1, b.X1), std::max(l.Box.Y1, b.Y1)};
    } else {
      lines.push_back({i, i, b});
    }
    if (i == hit)
      hitLine = static_cast<int>(lines.size()) - 1;
  }

  // A line belongs with the one before it when it's just under it, about
  // as tall, and overlapping it across.
  auto follows = [](const Rect &above, const Rect &below) {
    float h = std::max(above.Height(), 0.1f);
    float gap = below.Y0 - above.Y1;
    float ratio = below.Height() / h;
    return gap >= -h * 0.3f && gap <= h * 0.8f && ratio > 0.75f &&
           ratio < 1.33f && below.X0 < above.X1 && below.X1 > above.X0;
  };
  int first = hitLine, last = hitLine;
  while (wholeParagraph && first > 0 &&
         follows(lines[first - 1].Box, lines[first].Box))
    --first;
  while (wholeParagraph && last + 1 < static_cast<int>(lines.size()) &&
         follows(lines[last].Box, lines[last + 1].Box))
    ++last;

  out = Paragraph{};
  out.First = lines[first].First;
  out.Last = lines[last].Last;
  for (int l = first; l <= last; ++l) {
    out.Lines.push_back(lines[l].Box);
    for (int i = lines[l].First; i <= lines[l].Last; ++i) {
      out.Text += words[i].Text;
      if (i < lines[l].Last && words[i].SpaceAfter)
        out.Text += ' ';
    }
    // Lines run on: a space between them, except after a hyphen or
    // between characters written without spaces.
    if (l < last) {
      char32_t end = LastChar(out.Text);
      char32_t next = FirstChar(words[lines[l + 1].First].Text);
      if (end != '-' && !(Unspaced(end) && Unspaced(next)))
        out.Text += ' ';
    }
  }

  // Alignment, from where the lines start and end.
  if (out.Lines.size() >= 2) {
    const float tolerance = 1.5f;
    float left = out.Lines[0].X0, right = out.Lines[0].X1;
    for (const Rect &r : out.Lines)
      right = std::max(right, r.X1);
    bool lefts = true, rights = true, fullButLast = true, centres = true;
    float centre = (out.Lines[0].X0 + out.Lines[0].X1) * 0.5f;
    for (size_t i = 0; i < out.Lines.size(); ++i) {
      const Rect &r = out.Lines[i];
      lefts = lefts && std::abs(r.X0 - left) < tolerance;
      rights = rights && std::abs(r.X1 - right) < tolerance;
      centres = centres && std::abs((r.X0 + r.X1) * 0.5f - centre) < tolerance;
      if (i + 1 < out.Lines.size())
        fullButLast = fullButLast && std::abs(r.X1 - right) < tolerance;
    }
    // Justified needs a few lines to tell: with two, the first is always
    // the longest.
    if (lefts && fullButLast && out.Lines.size() >= 3)
      out.Align = DocumentCore::TextAlign::Justify;
    else if (!lefts && rights)
      out.Align = DocumentCore::TextAlign::Right;
    else if (!lefts && centres)
      out.Align = DocumentCore::TextAlign::Center;
  }
  return true;
}

} // namespace DocumentViewer::TextSelection
