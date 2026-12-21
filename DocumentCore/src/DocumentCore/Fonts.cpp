#include "DocumentCore/Fonts.h"

#include <fontconfig/fontconfig.h>

#include <algorithm>
#include <cctype>
#include <mutex>
#include <set>

namespace DocumentCore::Fonts {

static std::mutex s_Mutex;

static FcConfig *Config() {
  static FcConfig *config = [] {
    FcInit();
    return FcConfigGetCurrent();
  }();
  return config;
}

const std::vector<std::string> &ListFamilies() {
  static std::vector<std::string> families = [] {
    std::lock_guard lock(s_Mutex);
    std::set<std::string> names;
    FcPattern *pattern = FcPatternCreate();
    FcPatternAddBool(pattern, FC_SCALABLE, FcTrue);
    FcObjectSet *objects = FcObjectSetBuild(FC_FAMILY, FC_FONTFORMAT, nullptr);
    if (FcFontSet *set = FcFontList(Config(), pattern, objects)) {
      for (int i = 0; i < set->nfont; ++i) {
        FcChar8 *family = nullptr, *format = nullptr;
        if (FcPatternGetString(set->fonts[i], FC_FAMILY, 0, &family) !=
            FcResultMatch)
          continue;
        // Only formats a PDF can embed.
        if (FcPatternGetString(set->fonts[i], FC_FONTFORMAT, 0, &format) ==
                FcResultMatch) {
          std::string f = reinterpret_cast<const char *>(format);
          if (f != "TrueType" && f != "CFF")
            continue;
        }
        std::string name = reinterpret_cast<const char *>(family);
        if (!name.empty() && name[0] != '.')
          names.insert(name);
      }
      FcFontSetDestroy(set);
    }
    FcObjectSetDestroy(objects);
    FcPatternDestroy(pattern);
    std::vector<std::string> sorted(names.begin(), names.end());
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string &a, const std::string &b) {
                return std::lexicographical_compare(
                    a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
                      return std::tolower(static_cast<unsigned char>(x)) <
                             std::tolower(static_cast<unsigned char>(y));
                    });
              });
    return sorted;
  }();
  return families;
}

// Fills out from a matched pattern.
static bool Read(FcPattern *match, FontFile &out) {
  FcChar8 *file = nullptr, *family = nullptr;
  if (FcPatternGetString(match, FC_FILE, 0, &file) != FcResultMatch)
    return false;
  out.Path = reinterpret_cast<const char *>(file);
  int index = 0, weight = FC_WEIGHT_REGULAR, slant = FC_SLANT_ROMAN;
  FcPatternGetInteger(match, FC_INDEX, 0, &index);
  FcPatternGetInteger(match, FC_WEIGHT, 0, &weight);
  FcPatternGetInteger(match, FC_SLANT, 0, &slant);
  out.Index = index;
  // A match carries fontconfig's synthetic styles (a regular face asked for
  // italic says it's oblique): the face's own are in its listing.
  FcPattern *own = FcPatternBuild(nullptr, FC_FILE, FcTypeString, file,
                                  FC_INDEX, FcTypeInteger, index, nullptr);
  FcObjectSet *objects = FcObjectSetBuild(FC_WEIGHT, FC_SLANT, nullptr);
  if (FcFontSet *set = FcFontList(Config(), own, objects)) {
    if (set->nfont > 0) {
      FcPatternGetInteger(set->fonts[0], FC_WEIGHT, 0, &weight);
      FcPatternGetInteger(set->fonts[0], FC_SLANT, 0, &slant);
    }
    FcFontSetDestroy(set);
  }
  FcObjectSetDestroy(objects);
  FcPatternDestroy(own);
  out.Bold = weight >= FC_WEIGHT_DEMIBOLD;
  out.Italic = slant != FC_SLANT_ROMAN;
  if (FcPatternGetString(match, FC_FAMILY, 0, &family) == FcResultMatch)
    out.Family = reinterpret_cast<const char *>(family);
  return true;
}

static FcPattern *Styled(FcPattern *pattern, bool bold, bool italic) {
  FcPatternAddInteger(pattern, FC_WEIGHT,
                      bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
  FcPatternAddInteger(pattern, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
  FcPatternAddBool(pattern, FC_SCALABLE, FcTrue);
  FcConfigSubstitute(Config(), pattern, FcMatchPattern);
  FcDefaultSubstitute(pattern);
  return pattern;
}

bool Find(const std::string &family, bool bold, bool italic, FontFile &out) {
  std::lock_guard lock(s_Mutex);
  FcPattern *pattern = FcPatternCreate();
  FcPatternAddString(pattern, FC_FAMILY,
                     reinterpret_cast<const FcChar8 *>(
                         family.empty() ? "sans-serif" : family.c_str()));
  Styled(pattern, bold, italic);
  FcResult result;
  FcPattern *match = FcFontMatch(Config(), pattern, &result);
  bool ok = match && Read(match, out);
  if (match)
    FcPatternDestroy(match);
  FcPatternDestroy(pattern);
  return ok;
}

bool FindFor(char32_t character, bool bold, bool italic, FontFile &out) {
  std::lock_guard lock(s_Mutex);
  FcPattern *pattern = FcPatternCreate();
  FcCharSet *charset = FcCharSetCreate();
  FcCharSetAddChar(charset, character);
  FcPatternAddCharSet(pattern, FC_CHARSET, charset);
  Styled(pattern, bold, italic);
  FcResult result;
  FcPattern *match = FcFontMatch(Config(), pattern, &result);
  bool ok = false;
  if (match) {
    // The best match may still lack it: check.
    FcCharSet *has = nullptr;
    if (FcPatternGetCharSet(match, FC_CHARSET, 0, &has) == FcResultMatch &&
        FcCharSetHasChar(has, character))
      ok = Read(match, out);
    FcPatternDestroy(match);
  }
  FcCharSetDestroy(charset);
  FcPatternDestroy(pattern);
  return ok;
}

const std::string &DefaultFamily() {
  static std::string family = [] {
    FontFile file;
    return Find("", false, false, file) ? file.Family : std::string("Sans");
  }();
  return family;
}

} // namespace DocumentCore::Fonts
