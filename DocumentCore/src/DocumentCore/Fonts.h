#pragma once

#include <filesystem>
#include <string>
#include <vector>

// The system's fonts, through fontconfig: what the font menu lists, and
// the file behind a family and style. Thread safe.
namespace DocumentCore::Fonts {

// Families of the scalable (TrueType or OpenType) fonts installed, sorted,
// each once.
const std::vector<std::string> &ListFamilies();

// The family fontconfig gives for "sans-serif": the default for new text.
const std::string &DefaultFamily();

struct FontFile {
  std::filesystem::path Path;
  int Index = 0; // Face in a collection; above 0xFFFF, a variable font's
                 // named instance (fontconfig's encoding)
  std::string Family; // What was found, which may not be what was asked
  bool Bold = false;  // The face itself is bold or italic: if one was asked
  bool Italic = false; // for and it isn't, it has to be faked
};

// The closest installed face to family (empty: the default) in a style.
// False if there are no fonts at all.
bool Find(const std::string &family, bool bold, bool italic, FontFile &out);

// A face that has the character, in a style like family's, for text the
// chosen font can't show. False if none has it.
bool FindFor(char32_t character, bool bold, bool italic, FontFile &out);

} // namespace DocumentCore::Fonts
