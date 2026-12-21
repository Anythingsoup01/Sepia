#pragma once

#include "DOCX/Styles.h"

#include <array>
#include <map>
#include <string>

// Bulleted and numbered lists. A paragraph names a list (numId) and a level
// in it; the list's definition says, for each level, how its numbers look
// ("%1.%2."), where they start, and how far items are indented. Numbers
// count up through the document as list paragraphs are read.
namespace DOCX {

struct ListLevel {
  std::string Format = "decimal"; // decimal, lowerLetter, upperRoman, bullet...
  std::string Text = "%1.";       // With %1..%9 for the levels' numbers
  int Start = 1;
  int Restart = -1;       // Restarts after this level; -1 after any higher one
  bool Legal = false;     // Every level's number shown as decimal
  std::string Suffix = "tab"; // What follows the number: tab, space, nothing
  ParaProps Para;
  RunProps Run;
  bool Defined = false;
};

class Numbering {
public:
  void Read(const Package &package, const Theme &theme);

  // The level of a list, or null if the document doesn't define it.
  const ListLevel *Level(int numId, int level) const;
  // The next item's marker in a list at a level ("3.", "b)", "•"), counting
  // it. Empty when the level shows nothing.
  std::string NextMarker(int numId, int level);

private:
  struct Abstract {
    std::array<ListLevel, 9> Levels;
  };
  struct Instance {
    int AbstractId = -1;
    std::map<int, int> StartOverride;
    std::map<int, ListLevel> LevelOverride;
  };
  // Lists sharing a definition share their numbers, unless one restarts
  // them: those count on their own.
  struct Counter {
    std::array<int, 9> Value{};
    std::array<bool, 9> Used{};
  };

  std::map<int, Abstract> m_Abstract;
  std::map<int, Instance> m_Instances;
  std::map<int, Counter> m_Counters; // By abstract id, or -numId - 1
};

// n written as a list number in a format ("upperRoman" 4 is "IV").
std::string FormatNumber(int n, const std::string &format);

} // namespace DOCX
