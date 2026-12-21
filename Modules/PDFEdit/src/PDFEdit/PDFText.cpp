#include "PDFEdit/PDFText.h"

#include "DocumentCore/Fonts.h"

#include <harfbuzz/hb-ot.h>
#include <harfbuzz/hb-subset.h>
#include <harfbuzz/hb.h>
#include <qpdf/QPDF.hh>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace PDFEdit::Text {

namespace Fonts = DocumentCore::Fonts;
using DocumentCore::TextAlign;
using DocumentCore::TextStyle;

static constexpr double FakeItalicSkew = 0.2;    // About 11 degrees
static constexpr double FakeBoldStroke = 0.03;   // Times the size
static constexpr double DefaultLineSpacing = 1.2; // When a font has none

static std::string Number(double v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.3f", v);
  std::string s = buffer;
  s.erase(s.find_last_not_of('0') + 1);
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  return s == "-0" ? "0" : s;
}

// ---------------------------------------------------------------------------
// Faces

// A font file, loaded for shaping and embedding. Kept for the module's
// life: the files are memory mapped, and the same few are used again and
// again.
struct Face {
  hb_face_t *HbFace = nullptr;
  hb_font_t *HbFont = nullptr;
  double Upem = 1000;
  bool TrueType = false; // glyf outlines; else CFF
  unsigned Instance = 0; // A variable font's named instance + 1, or 0
  std::string PostScriptName;
  // In font units.
  double Ascender = 0, Descender = 0, LineGap = 0;
  double UnderlinePosition = 0, UnderlineThickness = 0;
  double StrikePosition = 0, StrikeThickness = 0;
  double CapHeight = 0;
  double ItalicAngle = 0;
  int BBox[4] = {0, 0, 0, 0};

  bool Has(char32_t c) const {
    hb_codepoint_t glyph;
    return hb_font_get_nominal_glyph(HbFont, c, &glyph);
  }
};

static std::mutex s_Mutex; // Guards the caches below
static std::map<std::string, std::unique_ptr<Face>> s_Faces; // Null: unusable
static std::map<std::tuple<char32_t, bool, bool>, Face *> s_Fallbacks;

static bool HasTable(hb_face_t *face, hb_tag_t tag) {
  hb_blob_t *blob = hb_face_reference_table(face, tag);
  bool has = hb_blob_get_length(blob) > 0;
  hb_blob_destroy(blob);
  return has;
}

static std::string NameString(hb_face_t *face, hb_ot_name_id_t id) {
  char buffer[256];
  unsigned length = sizeof(buffer);
  hb_ot_name_get_utf8(face, id, HB_LANGUAGE_INVALID, &length, buffer);
  return std::string(buffer, std::min<size_t>(length, sizeof(buffer) - 1));
}

// A PDF name may hold little more than letters and digits.
static std::string SafeName(const std::string &name) {
  std::string out;
  for (char c : name)
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_')
      out += c;
  if (out.size() > 60)
    out.resize(60);
  return out.empty() ? "Font" : out;
}

static double Metric(hb_font_t *font, hb_ot_metrics_tag_t tag, double fallback) {
  hb_position_t value = 0;
  return hb_ot_metrics_get_position(font, tag, &value) && value != 0
             ? static_cast<double>(value)
             : fallback;
}

// Caller holds s_Mutex.
static Face *LoadLocked(const Fonts::FontFile &file) {
  const std::string key = file.Path.string() + "#" + std::to_string(file.Index);
  auto found = s_Faces.find(key);
  if (found != s_Faces.end())
    return found->second.get();

  std::unique_ptr<Face> face;
  if (hb_blob_t *blob = hb_blob_create_from_file_or_fail(file.Path.c_str())) {
    hb_face_t *hbFace = hb_face_create(blob, file.Index & 0xFFFF);
    hb_blob_destroy(blob);
    const bool glyf = HasTable(hbFace, HB_TAG('g', 'l', 'y', 'f'));
    const bool cff = HasTable(hbFace, HB_TAG('C', 'F', 'F', ' '));
    // Only outlines a PDF can embed: not CFF2, nor colour bitmaps.
    if (hb_face_get_glyph_count(hbFace) > 0 && (glyf || cff)) {
      face = std::make_unique<Face>();
      face->HbFace = hbFace;
      face->HbFont = hb_font_create(hbFace);
      face->TrueType = glyf;
      face->Upem = hb_face_get_upem(hbFace);
      face->Instance = static_cast<unsigned>(file.Index) >> 16;
      face->PostScriptName = NameString(hbFace, HB_OT_NAME_ID_POSTSCRIPT_NAME);
      if (face->Instance) {
        hb_font_set_var_named_instance(face->HbFont, face->Instance - 1);
        hb_ot_name_id_t id = hb_ot_var_named_instance_get_postscript_name_id(
            hbFace, face->Instance - 1);
        if (id != HB_OT_NAME_ID_INVALID)
          face->PostScriptName = NameString(hbFace, id);
      }
      face->PostScriptName = SafeName(face->PostScriptName);

      const double em = face->Upem;
      hb_font_extents_t extents{};
      hb_font_get_h_extents(face->HbFont, &extents);
      face->Ascender = extents.ascender > 0 ? extents.ascender : em * 0.8;
      face->Descender = extents.descender < 0 ? extents.descender : -em * 0.2;
      face->LineGap = std::max<double>(extents.line_gap, 0.0);
      hb_font_t *f = face->HbFont;
      face->UnderlinePosition =
          Metric(f, HB_OT_METRICS_TAG_UNDERLINE_OFFSET, -em * 0.1);
      face->UnderlineThickness =
          Metric(f, HB_OT_METRICS_TAG_UNDERLINE_SIZE, em * 0.05);
      double xHeight = Metric(f, HB_OT_METRICS_TAG_X_HEIGHT, em * 0.5);
      face->StrikePosition =
          Metric(f, HB_OT_METRICS_TAG_STRIKEOUT_OFFSET, xHeight * 0.5);
      face->StrikeThickness =
          Metric(f, HB_OT_METRICS_TAG_STRIKEOUT_SIZE, face->UnderlineThickness);
      face->CapHeight =
          Metric(f, HB_OT_METRICS_TAG_CAP_HEIGHT, face->Ascender * 0.9);
      face->ItalicAngle = hb_style_get_value(f, HB_STYLE_TAG_SLANT_ANGLE);

      hb_blob_t *head = hb_face_reference_table(hbFace, HB_TAG('h', 'e', 'a', 'd'));
      unsigned length = 0;
      const auto *bytes =
          reinterpret_cast<const unsigned char *>(hb_blob_get_data(head, &length));
      if (length >= 44)
        for (int i = 0; i < 4; ++i)
          face->BBox[i] =
              static_cast<int16_t>((bytes[36 + i * 2] << 8) | bytes[37 + i * 2]);
      hb_blob_destroy(head);
    } else {
      hb_face_destroy(hbFace);
    }
  }
  Face *raw = face.get();
  s_Faces[key] = std::move(face);
  return raw;
}

struct Choice {
  Face *Main = nullptr;
  bool FakeBold = false, FakeItalic = false;
};

static Choice Choose(const TextStyle &style) {
  std::lock_guard lock(s_Mutex);
  Fonts::FontFile file;
  Choice choice;
  if (Fonts::Find(style.Font, style.Bold, style.Italic, file))
    choice.Main = LoadLocked(file);
  if (!choice.Main && Fonts::Find("", style.Bold, style.Italic, file))
    choice.Main = LoadLocked(file); // That one's file can't be embedded
  if (!choice.Main)
    throw std::runtime_error("No font that can be embedded in a PDF was found. "
                             "Install a TrueType or OpenType font.");
  choice.FakeBold = style.Bold && !file.Bold;
  choice.FakeItalic = style.Italic && !file.Italic;
  return choice;
}

// Another font with the character, or null.
static Face *FallbackFor(char32_t c, const TextStyle &style) {
  std::lock_guard lock(s_Mutex);
  auto key = std::make_tuple(c, style.Bold, style.Italic);
  auto found = s_Fallbacks.find(key);
  if (found != s_Fallbacks.end())
    return found->second;
  Fonts::FontFile file;
  Face *face = nullptr;
  if (Fonts::FindFor(c, style.Bold, style.Italic, file)) {
    face = LoadLocked(file);
    if (face && !face->Has(c))
      face = nullptr;
  }
  s_Fallbacks[key] = face;
  return face;
}

// ---------------------------------------------------------------------------
// Shaping and wrapping

struct Glyph {
  int Font = 0; // Index into the fonts used
  hb_codepoint_t Id = 0;
  double Advance = 0, XOffset = 0, YOffset = 0; // Points
  bool Space = false;
  std::string Text; // The characters it stands for, on a cluster's first
                    // glyph, for copying text out
};

struct Line {
  std::vector<Glyph> Glyphs; // Without trailing spaces
  double Width = 0;
  int Spaces = 0;
  bool Last = false; // Of its paragraph: not stretched when justified
};

// Decodes one UTF-8 character at i; bad bytes are U+FFFD.
static char32_t Decode(const std::string &s, size_t i, size_t &length) {
  unsigned char c = s[i];
  length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3
                        : (c >> 3) == 30 ? 4 : 0;
  if (length == 0 || i + length > s.size()) {
    length = 1;
    return 0xFFFD;
  }
  if (length == 1)
    return c;
  char32_t cp = c & (0x7F >> length);
  for (size_t k = 1; k < length; ++k) {
    unsigned char next = s[i + k];
    if ((next & 0xC0) != 0x80) {
      length = 1;
      return 0xFFFD;
    }
    cp = (cp << 6) | (next & 0x3F);
  }
  return cp;
}

static bool Joins(char32_t c) {
  hb_unicode_general_category_t category =
      hb_unicode_general_category(hb_unicode_funcs_get_default(), c);
  return category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK ||
         category == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
         category == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK ||
         c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F) ||
         (c >= 0xE0100 && c <= 0xE01EF);
}

class Shaper {
public:
  Shaper(const TextStyle &style, Face *main) : m_Style(style) {
    m_Faces.push_back(main);
  }

  const std::vector<Face *> &Faces() const { return m_Faces; }

  std::vector<Glyph> Shape(const std::string &paragraph) {
    // Which font each character is drawn in: the chosen one if it has it,
    // marks with what they sit on, else whichever font has it.
    std::vector<std::pair<size_t, int>> runs; // Byte where each starts, font
    int previous = 0;
    for (size_t i = 0, length = 0; i < paragraph.size(); i += length) {
      char32_t c = Decode(paragraph, i, length);
      int font = 0;
      if (c == ' ' || c < 0x20) {
        // In the chosen font's width, between words in any font.
        font = m_Faces[0]->Has(c) ? 0 : previous;
      } else if (Joins(c) && (i == 0 || m_Faces[previous]->Has(c))) {
        font = previous;
      } else if (!m_Faces[0]->Has(c)) {
        if (Face *other = FallbackFor(c, m_Style))
          font = IndexOf(other);
      }
      if (runs.empty() || runs.back().second != font)
        runs.push_back({i, font});
      previous = font;
    }

    std::vector<Glyph> glyphs;
    hb_buffer_t *buffer = hb_buffer_create();
    for (size_t r = 0; r < runs.size(); ++r) {
      const size_t start = runs[r].first;
      const size_t end = r + 1 < runs.size() ? runs[r + 1].first : paragraph.size();
      Face *face = m_Faces[runs[r].second];
      hb_buffer_clear_contents(buffer);
      // The whole paragraph is context, for joining scripts.
      hb_buffer_add_utf8(buffer, paragraph.data(),
                         static_cast<int>(paragraph.size()),
                         static_cast<unsigned>(start),
                         static_cast<int>(end - start));
      hb_buffer_guess_segment_properties(buffer);
      hb_shape(face->HbFont, buffer, nullptr, 0);
      unsigned count = 0;
      hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buffer, &count);
      hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buffer, &count);

      // Each cluster's text runs to the next cluster after it.
      std::vector<uint32_t> clusters;
      for (unsigned i = 0; i < count; ++i)
        clusters.push_back(infos[i].cluster);
      std::sort(clusters.begin(), clusters.end());
      clusters.erase(std::unique(clusters.begin(), clusters.end()), clusters.end());
      const double scale = m_Style.Size / face->Upem;
      uint32_t lastCluster = UINT32_MAX;
      for (unsigned i = 0; i < count; ++i) {
        Glyph glyph;
        glyph.Font = runs[r].second;
        glyph.Id = infos[i].codepoint;
        glyph.Advance = positions[i].x_advance * scale;
        glyph.XOffset = positions[i].x_offset * scale;
        glyph.YOffset = positions[i].y_offset * scale;
        const uint32_t cluster = infos[i].cluster;
        glyph.Space = cluster < paragraph.size() && paragraph[cluster] == ' ';
        if (cluster != lastCluster) {
          auto next = std::upper_bound(clusters.begin(), clusters.end(), cluster);
          size_t stop = next == clusters.end() ? end : *next;
          glyph.Text = paragraph.substr(cluster, stop - cluster);
        }
        lastCluster = cluster;
        glyphs.push_back(std::move(glyph));
      }
    }
    hb_buffer_destroy(buffer);
    return glyphs;
  }

private:
  int IndexOf(Face *face) {
    auto it = std::find(m_Faces.begin(), m_Faces.end(), face);
    if (it != m_Faces.end())
      return static_cast<int>(it - m_Faces.begin());
    m_Faces.push_back(face);
    return static_cast<int>(m_Faces.size() - 1);
  }

  const TextStyle &m_Style;
  std::vector<Face *> m_Faces; // The chosen font first
};

static Line MakeLine(const std::vector<Glyph> &glyphs, size_t start,
                     size_t end, bool last) {
  Line line;
  line.Last = last;
  while (end > start && glyphs[end - 1].Space)
    --end;
  line.Glyphs.assign(glyphs.begin() + start, glyphs.begin() + end);
  for (const Glyph &g : line.Glyphs) {
    line.Width += g.Advance;
    line.Spaces += g.Space ? 1 : 0;
  }
  return line;
}

// Breaks a paragraph into lines no wider than width: after spaces, or
// inside a word too long for a line by itself.
static void Wrap(const std::vector<Glyph> &glyphs, double width,
                 std::vector<Line> &lines) {
  if (glyphs.empty()) {
    lines.push_back(Line{{}, 0, 0, true});
    return;
  }
  size_t start = 0;
  while (start < glyphs.size()) {
    double used = 0;
    size_t breakAt = 0; // After the last space that fits; 0: none
    size_t i = start;
    for (; i < glyphs.size(); ++i) {
      if (glyphs[i].Space) {
        // Spaces may hang past the edge.
        used += glyphs[i].Advance;
        breakAt = i + 1;
        continue;
      }
      if (used + glyphs[i].Advance > width && i > start)
        break;
      used += glyphs[i].Advance;
    }
    size_t end = glyphs.size();
    if (i < glyphs.size())
      end = breakAt > start ? breakAt : i;
    lines.push_back(MakeLine(glyphs, start, end, end >= glyphs.size()));
    start = end;
  }
}

// ---------------------------------------------------------------------------
// Embedding

static std::string Hex4(unsigned v) {
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "%04X", v & 0xFFFF);
  return buffer;
}

static std::string Utf16Hex(const std::string &utf8) {
  std::string out;
  for (size_t i = 0, length = 0; i < utf8.size(); i += length) {
    char32_t c = Decode(utf8, i, length);
    if (c >= 0x10000) {
      c -= 0x10000;
      out += Hex4(0xD800 + (c >> 10)) + Hex4(0xDC00 + (c & 0x3FF));
    } else {
      out += Hex4(c);
    }
  }
  return out;
}

struct Usage {
  std::map<hb_codepoint_t, double> Widths;       // In 1/1000 of the size
  std::map<hb_codepoint_t, std::string> Unicode; // For ToUnicode
};

static std::string ToUnicodeCMap(const std::map<hb_codepoint_t, std::string> &map) {
  std::string cmap =
      "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
      "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> "
      "def\n/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
      "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
  std::vector<std::pair<hb_codepoint_t, std::string>> entries;
  for (const auto &[glyph, text] : map)
    if (!text.empty())
      entries.push_back({glyph, Utf16Hex(text)});
  for (size_t i = 0; i < entries.size(); i += 100) {
    size_t n = std::min<size_t>(100, entries.size() - i);
    cmap += std::to_string(n) + " beginbfchar\n";
    for (size_t k = i; k < i + n; ++k)
      cmap += "<" + Hex4(entries[k].first) + "> <" + entries[k].second + ">\n";
    cmap += "endbfchar\n";
  }
  cmap += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";
  return cmap;
}

// The font program with only the glyphs used, at their own glyph ids, and
// a variable font fixed at its instance.
static std::string Subset(const Face &face, const Usage &usage) {
  hb_subset_input_t *input = hb_subset_input_create_or_fail();
  if (!input)
    throw std::runtime_error("Out of memory embedding a font.");
  hb_set_t *glyphs = hb_subset_input_glyph_set(input);
  hb_set_add(glyphs, 0);
  for (const auto &entry : usage.Widths)
    hb_set_add(glyphs, entry.first);
  hb_subset_input_set_flags(input, HB_SUBSET_FLAGS_RETAIN_GIDS |
                                       HB_SUBSET_FLAGS_NO_HINTING);
  // Shaping is done: a PDF only draws glyphs.
  hb_set_t *drop = hb_subset_input_set(input, HB_SUBSET_SETS_DROP_TABLE_TAG);
  for (hb_tag_t tag :
       {HB_TAG('G', 'S', 'U', 'B'), HB_TAG('G', 'P', 'O', 'S'),
        HB_TAG('G', 'D', 'E', 'F'), HB_TAG('B', 'A', 'S', 'E'),
        HB_TAG('J', 'S', 'T', 'F'), HB_TAG('M', 'A', 'T', 'H'),
        HB_TAG('k', 'e', 'r', 'n'), HB_TAG('m', 'o', 'r', 'x'),
        HB_TAG('k', 'e', 'r', 'x'), HB_TAG('D', 'S', 'I', 'G'),
        HB_TAG('S', 'V', 'G', ' '), HB_TAG('C', 'O', 'L', 'R'),
        HB_TAG('C', 'P', 'A', 'L')})
    hb_set_add(drop, tag);

  if (hb_ot_var_has_data(face.HbFace)) {
    if (face.Instance) {
      unsigned axisCount = hb_ot_var_get_axis_count(face.HbFace);
      std::vector<hb_ot_var_axis_info_t> axes(axisCount);
      std::vector<float> coords(axisCount);
      hb_ot_var_get_axis_infos(face.HbFace, 0, &axisCount, axes.data());
      unsigned coordCount = axisCount;
      hb_ot_var_named_instance_get_design_coords(face.HbFace, face.Instance - 1,
                                                 &coordCount, coords.data());
      for (unsigned i = 0; i < std::min(axisCount, coordCount); ++i)
        hb_subset_input_pin_axis_location(input, face.HbFace, axes[i].tag,
                                          coords[i]);
    } else {
      hb_subset_input_pin_all_axes_to_default(input, face.HbFace);
    }
  }

  hb_face_t *subset = hb_subset_or_fail(face.HbFace, input);
  hb_subset_input_destroy(input);
  if (!subset)
    throw std::runtime_error("Couldn't embed the font " + face.PostScriptName +
                             ".");
  hb_blob_t *blob = hb_face_reference_blob(subset);
  unsigned length = 0;
  const char *data = hb_blob_get_data(blob, &length);
  std::string program(data, length);
  hb_blob_destroy(blob);
  hb_face_destroy(subset);
  if (program.empty())
    throw std::runtime_error("Couldn't embed the font " + face.PostScriptName +
                             ".");
  return program;
}

// A subset's name starts with six capital letters of its own.
static std::string SubsetTag(const Face &face, const Usage &usage) {
  uint64_t hash = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { hash = (hash ^ v) * 1099511628211ull; };
  for (char c : face.PostScriptName)
    mix(static_cast<unsigned char>(c));
  for (const auto &entry : usage.Widths)
    mix(entry.first);
  std::string tag;
  for (int i = 0; i < 6; ++i, hash /= 26)
    tag += static_cast<char>('A' + hash % 26);
  return tag;
}

static QPDFObjectHandle Embed(QPDF &pdf, const Face &face, const Usage &usage) {
  const std::string program = Subset(face, usage);
  const std::string name = SubsetTag(face, usage) + "+" + face.PostScriptName;
  const double toThousandths = 1000.0 / face.Upem;

  QPDFObjectHandle file = QPDFObjectHandle::newStream(&pdf, program);
  if (face.TrueType)
    file.getDict().replaceKey("/Length1", QPDFObjectHandle::newInteger(
                                              static_cast<long long>(program.size())));
  else
    file.getDict().replaceKey("/Subtype", QPDFObjectHandle::newName("/OpenType"));

  QPDFObjectHandle descriptor = QPDFObjectHandle::newDictionary();
  descriptor.replaceKey("/Type", QPDFObjectHandle::newName("/FontDescriptor"));
  descriptor.replaceKey("/FontName", QPDFObjectHandle::newName("/" + name));
  int flags = 4; // Symbolic: glyphs are picked by id, not by name
  if (face.ItalicAngle != 0)
    flags |= 64;
  descriptor.replaceKey("/Flags", QPDFObjectHandle::newInteger(flags));
  descriptor.replaceKey(
      "/FontBBox",
      QPDFObjectHandle::newArray(QPDFObjectHandle::Rectangle(
          face.BBox[0] * toThousandths, face.BBox[1] * toThousandths,
          face.BBox[2] * toThousandths, face.BBox[3] * toThousandths)));
  descriptor.replaceKey("/ItalicAngle",
                        QPDFObjectHandle::newReal(face.ItalicAngle, 2));
  descriptor.replaceKey("/Ascent", QPDFObjectHandle::newReal(
                                       face.Ascender * toThousandths, 1));
  descriptor.replaceKey("/Descent", QPDFObjectHandle::newReal(
                                        face.Descender * toThousandths, 1));
  descriptor.replaceKey("/CapHeight", QPDFObjectHandle::newReal(
                                          face.CapHeight * toThousandths, 1));
  descriptor.replaceKey("/StemV", QPDFObjectHandle::newInteger(80));
  descriptor.replaceKey(face.TrueType ? "/FontFile2" : "/FontFile3",
                        pdf.makeIndirectObject(file));

  std::vector<QPDFObjectHandle> widths;
  for (const auto &[glyph, width] : usage.Widths) {
    widths.push_back(QPDFObjectHandle::newInteger(glyph));
    widths.push_back(QPDFObjectHandle::newArray(
        std::vector<QPDFObjectHandle>{QPDFObjectHandle::newReal(width, 2)}));
  }

  QPDFObjectHandle cidFont = QPDFObjectHandle::newDictionary();
  cidFont.replaceKey("/Type", QPDFObjectHandle::newName("/Font"));
  cidFont.replaceKey("/Subtype", QPDFObjectHandle::newName(
                                     face.TrueType ? "/CIDFontType2" : "/CIDFontType0"));
  cidFont.replaceKey("/BaseFont", QPDFObjectHandle::newName("/" + name));
  cidFont.replaceKey("/CIDSystemInfo",
                     QPDFObjectHandle::parse("<< /Registry (Adobe) /Ordering "
                                             "(Identity) /Supplement 0 >>"));
  cidFont.replaceKey("/FontDescriptor", pdf.makeIndirectObject(descriptor));
  cidFont.replaceKey("/W", QPDFObjectHandle::newArray(widths));
  if (face.TrueType)
    cidFont.replaceKey("/CIDToGIDMap", QPDFObjectHandle::newName("/Identity"));

  QPDFObjectHandle font = QPDFObjectHandle::newDictionary();
  font.replaceKey("/Type", QPDFObjectHandle::newName("/Font"));
  font.replaceKey("/Subtype", QPDFObjectHandle::newName("/Type0"));
  font.replaceKey("/BaseFont", QPDFObjectHandle::newName("/" + name));
  font.replaceKey("/Encoding", QPDFObjectHandle::newName("/Identity-H"));
  font.replaceKey("/DescendantFonts",
                  QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                      pdf.makeIndirectObject(cidFont)}));
  font.replaceKey("/ToUnicode", pdf.makeIndirectObject(QPDFObjectHandle::newStream(
                                    &pdf, ToUnicodeCMap(usage.Unicode))));
  return pdf.makeIndirectObject(font);
}

// ---------------------------------------------------------------------------

static std::string ColorOperator(uint32_t rgb, const char *op) {
  return Number(((rgb >> 16) & 0xFF) / 255.0) + " " +
         Number(((rgb >> 8) & 0xFF) / 255.0) + " " +
         Number((rgb & 0xFF) / 255.0) + " " + op;
}

Layout Lay(QPDF &pdf, const std::string &text, const TextStyle &style,
           double width, double minHeight, double padding) {
  const double size = std::clamp<double>(style.Size, 1.0, 500.0);
  TextStyle sized = style;
  sized.Size = static_cast<float>(size);
  const Choice choice = Choose(sized);
  const Face &main = *choice.Main;
  const double available = std::max(width - padding * 2.0, size);

  // Paragraphs, shaped and wrapped. Tabs become spaces.
  Shaper shaper(sized, choice.Main);
  std::vector<Line> lines;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos)
      end = text.size();
    std::string paragraph = text.substr(start, end - start);
    paragraph.erase(std::remove(paragraph.begin(), paragraph.end(), '\r'),
                    paragraph.end());
    std::replace(paragraph.begin(), paragraph.end(), '\t', ' ');
    Wrap(shaper.Shape(paragraph), available, lines);
    start = end + 1;
  }

  const double scale = size / main.Upem;
  double lineHeight = (main.Ascender - main.Descender + main.LineGap) * scale;
  if (lineHeight <= 0)
    lineHeight = size * DefaultLineSpacing;
  Layout layout;
  layout.Height = std::max(minHeight, padding * 2.0 + lineHeight * lines.size());

  // Glyph widths as the PDF will have them.
  const std::vector<Face *> &faces = shaper.Faces();
  std::vector<Usage> usage(faces.size());
  for (const Line &line : lines)
    for (const Glyph &g : line.Glyphs) {
      Usage &u = usage[g.Font];
      if (!u.Widths.count(g.Id))
        u.Widths[g.Id] = hb_font_get_glyph_h_advance(faces[g.Font]->HbFont, g.Id) *
                         1000.0 / faces[g.Font]->Upem;
      if (!g.Text.empty() && !u.Unicode.count(g.Id))
        u.Unicode[g.Id] = g.Text;
    }

  std::string &c = layout.Content;
  c = "q 0 0 " + Number(width) + " " + Number(layout.Height) + " re W n\n" +
      ColorOperator(style.Color, "rg") + "\n";
  if (choice.FakeBold)
    c += ColorOperator(style.Color, "RG") + " " +
         Number(size * FakeBoldStroke) + " w 2 Tr\n";
  c += "BT\n";
  std::string decorations;
  const double skew = choice.FakeItalic ? FakeItalicSkew : 0.0;
  double y = layout.Height - padding - main.Ascender * scale;
  int font = -1;
  for (const Line &line : lines) {
    double extra = 0; // Per space, when justified
    double x = padding;
    switch (style.Align) {
    case TextAlign::Center: x += (available - line.Width) * 0.5; break;
    case TextAlign::Right: x += available - line.Width; break;
    case TextAlign::Justify:
      if (!line.Last && line.Spaces > 0)
        extra = (available - line.Width) / line.Spaces;
      break;
    default: break;
    }
    if (!line.Glyphs.empty()) {
      c += "1 0 " + Number(skew) + " 1 " + Number(x) + " " + Number(y) + " Tm\n";
      double rise = 0;
      bool open = false;
      double pending = 0; // Movement before the next glyph, in TJ units
      auto close = [&] {
        if (open && std::abs(pending) > 0.001)
          c += Number(pending);
        if (open)
          c += "] TJ\n";
        open = false;
        pending = 0;
      };
      for (const Glyph &g : line.Glyphs) {
        if (g.Font != font || g.YOffset != rise) {
          close();
          if (g.Font != font) {
            font = g.Font;
            c += "/F" + std::to_string(font) + " " + Number(size) + " Tf\n";
          }
          if (g.YOffset != rise) {
            rise = g.YOffset;
            c += Number(rise) + " Ts\n";
          }
        }
        if (!open) {
          c += "[";
          open = true;
        }
        pending += -g.XOffset * 1000.0 / size;
        if (std::abs(pending) > 0.001)
          c += Number(pending) + " ";
        c += "<" + Hex4(g.Id) + "> ";
        const double shown = usage[g.Font].Widths[g.Id] * size / 1000.0;
        const double wanted = g.Advance + (g.Space ? extra : 0.0);
        pending = -(wanted - shown - g.XOffset) * 1000.0 / size;
      }
      close();
      if (rise != 0)
        c += "0 Ts\n";
    }
    const double drawn = line.Width + extra * line.Spaces;
    if (drawn > 0) {
      auto bar = [&](double position, double thickness) {
        double t = std::max(thickness * scale, 0.5);
        decorations += Number(x) + " " + Number(y + position * scale - t * 0.5) +
                       " " + Number(drawn) + " " + Number(t) + " re f\n";
      };
      if (style.Underline)
        bar(main.UnderlinePosition, main.UnderlineThickness);
      if (style.Strikethrough)
        bar(main.StrikePosition, main.StrikeThickness);
    }
    y -= lineHeight;
  }
  c += "ET\n" + decorations + "Q\n";

  // The fonts, each with only the glyphs drawn.
  layout.Fonts = QPDFObjectHandle::newDictionary();
  for (size_t i = 0; i < faces.size(); ++i)
    if (!usage[i].Widths.empty()) {
      layout.Fonts.replaceKey("/F" + std::to_string(i),
                              Embed(pdf, *faces[i], usage[i]));
      if (layout.FontName.empty())
        layout.FontName = "/F" + std::to_string(i);
    }
  if (layout.FontName.empty()) {
    // Nothing drawn: /DA still names a font.
    layout.FontName = "/Helv";
    layout.Fonts.replaceKey("/Helv", QPDFObjectHandle::parse(
                                         "<< /Type /Font /Subtype /Type1 "
                                         "/BaseFont /Helvetica /Encoding "
                                         "/WinAnsiEncoding >>"));
  }
  return layout;
}

double Ascent(const TextStyle &style) {
  const Choice choice = Choose(style);
  return choice.Main->Ascender * std::clamp<double>(style.Size, 1.0, 500.0) /
         choice.Main->Upem;
}

double AdvanceOf(const std::string &family, bool bold, bool italic,
                 char32_t character) {
  Face *face = nullptr;
  {
    std::lock_guard lock(s_Mutex);
    Fonts::FontFile file;
    if (Fonts::Find(family, bold, italic, file))
      face = LoadLocked(file);
  }
  hb_codepoint_t glyph;
  if (!face || !hb_font_get_nominal_glyph(face->HbFont, character, &glyph))
    return 500.0;
  return hb_font_get_glyph_h_advance(face->HbFont, glyph) * 1000.0 / face->Upem;
}

} // namespace PDFEdit::Text
