#include "PDFEdit/PDFTextLayer.h"
#include "PDF/PDFGeometry.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <stdexcept>

namespace PDFEdit::TextLayer {

using namespace PDF; // Geometry

// Every glyph is this wide, in thousandths of the size; words are stretched
// to their width with Tz.
static constexpr double GlyphWidth = 500.0;

static std::string Number(double v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.3f", v);
  std::string s = buffer;
  s.erase(s.find_last_not_of('0') + 1);
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  return s == "-0" ? "0" : s;
}

// UTF-8 to code points; bad bytes are skipped.
static std::vector<char32_t> Decode(const std::string &text) {
  std::vector<char32_t> out;
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    int length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3
                                : (c >> 3) == 30                   ? 4
                                                                   : 0;
    if (length == 0 || i + length > text.size()) {
      ++i;
      continue;
    }
    char32_t cp = length == 1 ? c : c & (0x7F >> length);
    for (int k = 1; k < length; ++k)
      cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
    out.push_back(cp);
    i += length;
  }
  return out;
}

static std::string Hex4(uint32_t v) {
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "%04X", v & 0xFFFF);
  return buffer;
}

// A character as UTF-16, in hex, for ToUnicode.
static std::string Utf16(char32_t cp) {
  if (cp < 0x10000)
    return Hex4(cp);
  cp -= 0x10000;
  return Hex4(0xD800 + (cp >> 10)) + Hex4(0xDC00 + (cp & 0x3FF));
}

// The font: Identity-H codes (CIDs) given out per character, each glyph
// GlyphWidth wide and empty, with a ToUnicode map back to the characters.
static QPDFObjectHandle MakeFont(QPDF &pdf,
                                 const std::map<char32_t, uint16_t> &codes) {
  std::string cmap =
      "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
      "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
      "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
      "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n";
  std::vector<std::pair<uint16_t, char32_t>> entries;
  for (const auto &[cp, cid] : codes)
    entries.push_back({cid, cp});
  for (size_t i = 0; i < entries.size(); i += 100) {
    const size_t n = std::min<size_t>(100, entries.size() - i);
    cmap += std::to_string(n) + " beginbfchar\n";
    for (size_t k = i; k < i + n; ++k)
      cmap += "<" + Hex4(entries[k].first) + "> <" + Utf16(entries[k].second) +
              ">\n";
    cmap += "endbfchar\n";
  }
  cmap += "endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n";

  QPDFObjectHandle descriptor = pdf.makeIndirectObject(QPDFObjectHandle::parse(
      "<< /Type /FontDescriptor /FontName /GlyphLessFont /Flags 5 "
      "/FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000 /Descent 0 "
      "/CapHeight 1000 /StemV 80 >>"));
  QPDFObjectHandle cidFont = QPDFObjectHandle::parse(
      "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /GlyphLessFont "
      "/CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 "
      ">> /DW " +
      Number(GlyphWidth) + " /CIDToGIDMap /Identity >>");
  cidFont.replaceKey("/FontDescriptor", descriptor);
  QPDFObjectHandle font = QPDFObjectHandle::parse(
      "<< /Type /Font /Subtype /Type0 /BaseFont /GlyphLessFont "
      "/Encoding /Identity-H >>");
  font.replaceKey("/DescendantFonts", QPDFObjectHandle::newArray(
                                          std::vector<QPDFObjectHandle>{
                                              pdf.makeIndirectObject(cidFont)}));
  font.replaceKey("/ToUnicode", QPDFObjectHandle::newStream(&pdf, cmap));
  return pdf.makeIndirectObject(font);
}

void Add(QPDF &pdf, const std::vector<DocumentCore::PageWords> &pages) {
  std::vector<QPDFPageObjectHelper> all =
      QPDFPageDocumentHelper(pdf).getAllPages();
  // Codes for every character used, shared by every page's text.
  std::map<char32_t, uint16_t> codes;
  for (const DocumentCore::PageWords &page : pages) {
    if (page.Page >= all.size())
      throw std::runtime_error("That page no longer exists.");
    for (const DocumentCore::TextWord &word : page.Words)
      for (char32_t cp : Decode(word.Text))
        if (!codes.count(cp) && codes.size() < 0xFFFE)
          codes.emplace(cp, static_cast<uint16_t>(codes.size() + 1));
  }
  if (codes.empty())
    return; // No text found: nothing to add
  QPDFObjectHandle font = MakeFont(pdf, codes);

  for (const DocumentCore::PageWords &page : pages) {
    if (page.Words.empty())
      continue;
    QPDFPageObjectHelper &target = all[page.Page];
    const Geometry g = GetGeometry(target);

    // A name for the font that the page's resources don't use yet.
    QPDFObjectHandle resources = target.getAttribute("/Resources", true);
    if (!resources.isDictionary()) {
      resources = QPDFObjectHandle::newDictionary();
      target.getObjectHandle().replaceKey("/Resources", resources);
    }
    QPDFObjectHandle existing = resources.getKey("/Font");
    QPDFObjectHandle fonts = existing.isDictionary()
                                 ? existing.shallowCopy()
                                 : QPDFObjectHandle::newDictionary();
    std::string name = "/DVOcr";
    for (int i = 1; fonts.hasKey(name); ++i)
      name = "/DVOcr" + std::to_string(i);
    fonts.replaceKey(name, font);
    resources.replaceKey("/Font", fonts);

    std::string content = "q BT 3 Tr\n";
    for (const DocumentCore::TextWord &word : page.Words) {
      std::vector<char32_t> text = Decode(word.Text);
      const DocumentCore::Rect &box = word.Box;
      const double height = box.Y1 - box.Y0, width = box.X1 - box.X0;
      if (text.empty() || height <= 0 || width <= 0)
        continue;
      // Along the word, and up, as shown, in page space: rotated pages
      // turn the text with them.
      auto [ox, oy] = ToPage(g, box.X0, box.Y1 - height * 0.2f);
      auto [ax, ay] = ToPage(g, box.X0 + 1.0f, box.Y1 - height * 0.2f);
      auto [ux, uy] = ToPage(g, box.X0, box.Y1 - height * 0.2f - 1.0f);
      const double size = height;
      const double natural = text.size() * GlyphWidth / 1000.0 * size;
      const double scale = natural > 0 ? width / natural * 100.0 : 100.0;
      std::string glyphs;
      for (char32_t cp : text)
        if (auto it = codes.find(cp); it != codes.end())
          glyphs += Hex4(it->second);
      content += Number(ax - ox) + " " + Number(ay - oy) + " " +
                 Number(ux - ox) + " " + Number(uy - oy) + " " + Number(ox) +
                 " " + Number(oy) + " Tm " + name + " " + Number(size) +
                 " Tf " + Number(scale) + " Tz <" + glyphs + "> Tj\n";
    }
    content += "ET Q\n";
    // The page's own content kept apart in q ... Q, so what it leaves set
    // can't move the text.
    target.addPageContents(QPDFObjectHandle::newStream(&pdf, "q\n"), true);
    target.addPageContents(QPDFObjectHandle::newStream(&pdf, "Q\n" + content),
                           false);
  }
}

} // namespace PDFEdit::TextLayer
