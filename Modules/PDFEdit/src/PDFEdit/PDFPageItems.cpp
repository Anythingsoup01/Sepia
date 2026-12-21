#include "PDFEdit/PDFPageItems.h"
#include "PDFEdit/PDFGeometry.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAnnotationObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QUtil.hh>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb/stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <stdexcept>

namespace PDFEdit::PageItems {

using DocumentCore::PageItem;
using DocumentCore::PageItemType;

static constexpr int FlagPrint = 4;
static constexpr int AnnotHidden = 1 << 1, AnnotNoView = 1 << 5;
// Space between a text box's edge and its text, in points.
static constexpr double TextPadding = 2.0;
static constexpr double LineSpacing = 1.2; // Times the font size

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
// Finding items

struct Entry {
  uint32_t Page = 0;
  QPDFObjectHandle Annotation;
  PageItemType Type = PageItemType::Text;
};

static std::string NameOf(QPDFObjectHandle dict, const char *key) {
  QPDFObjectHandle value = dict.getKey(key);
  return value.isName() ? value.getName() : std::string();
}

static bool IsItem(QPDFObjectHandle a, PageItemType &type) {
  if (!a.isDictionary())
    return false;
  QPDFObjectHandle flags = a.getKey("/F");
  if (flags.isInteger() && (flags.getIntValue() & (AnnotHidden | AnnotNoView)))
    return false;
  std::string subtype = NameOf(a, "/Subtype");
  if (subtype == "/FreeText" && !a.hasKey("/CL") &&
      NameOf(a, "/IT") != "/FreeTextCallout") {
    type = PageItemType::Text;
    return true;
  }
  QPDFObjectHandle mark = a.getKey("/DVImage");
  if (subtype == "/Stamp" && mark.isBool() && mark.getBoolValue()) {
    type = PageItemType::Image;
    return true;
  }
  return false;
}

static std::vector<Entry> Collect(QPDF &pdf,
                                  std::vector<QPDFPageObjectHelper> &pages) {
  std::vector<Entry> entries;
  pages = QPDFPageDocumentHelper(pdf).getAllPages();
  for (uint32_t i = 0; i < pages.size(); ++i) {
    QPDFObjectHandle annots = pages[i].getObjectHandle().getKey("/Annots");
    if (!annots.isArray())
      continue;
    for (QPDFObjectHandle a : annots.aitems()) {
      PageItemType type;
      if (IsItem(a, type))
        entries.push_back({i, a, type});
    }
  }
  return entries;
}

static Entry Find(QPDF &pdf, uint32_t index,
                  std::vector<QPDFPageObjectHelper> &pages) {
  std::vector<Entry> entries = Collect(pdf, pages);
  if (index >= entries.size())
    throw std::runtime_error("That item no longer exists.");
  return entries[index];
}

// ---------------------------------------------------------------------------
// Text: Helvetica, which every PDF reader has, in WinAnsi encoding

// Helvetica's widths, in 1/1000 of the size, for WinAnsi codes 32 to 126.
static const short AsciiWidths[95] = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333,
    278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278,
    584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278,
    500, 667, 556, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944,
    667, 667, 611, 278, 278, 278, 469, 556, 333, 556, 556, 500, 556, 556,
    278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500,
    278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};

static int CharWidth(unsigned char c) {
  if (c >= 32 && c <= 126)
    return AsciiWidths[c - 32];
  switch (c) {
  case 0x85: case 0x97: case 0x89: return 1000; // … — ‰
  case 0x91: case 0x92: case 0x82: return 222;  // Single quotes
  case 0x93: case 0x94: case 0x84: return 333;  // Double quotes
  case 0x95: return 350;                        // •
  case 0xA0: return 278;                        // No-break space
  case 0xC6: return 1000;                       // Æ
  case 0xE6: return 889;                        // æ
  case 0xD7: case 0xF7: return 584;             // × ÷
  default: break;
  }
  if (c >= 0xC0 && c <= 0xC5) return 667; // À-Å
  if (c == 0xC7) return 722;
  if (c >= 0xC8 && c <= 0xCB) return 667;
  if (c >= 0xCC && c <= 0xCF) return 278;
  if (c == 0xD0 || c == 0xD1) return 722;
  if ((c >= 0xD2 && c <= 0xD6) || c == 0xD8) return 778;
  if (c >= 0xD9 && c <= 0xDC) return 722;
  if (c == 0xDD || c == 0xDE) return 667;
  if (c == 0xDF) return 611;
  if (c == 0xE7) return 500;
  if ((c >= 0xEC && c <= 0xEF)) return 278;
  if (c == 0xF8) return 611;
  if (c == 0xFD || c == 0xFF) return 500;
  return 556;
}

// UTF-8 to WinAnsi. Characters it hasn't got become '?': that's the cost of
// a font every reader has built in.
static std::string ToWinAnsi(const std::string &utf8) {
  static const std::pair<uint32_t, unsigned char> extra[] = {
      {0x20AC, 0x80}, {0x201A, 0x82}, {0x0192, 0x83}, {0x201E, 0x84},
      {0x2026, 0x85}, {0x2020, 0x86}, {0x2021, 0x87}, {0x02C6, 0x88},
      {0x2030, 0x89}, {0x0160, 0x8A}, {0x2039, 0x8B}, {0x0152, 0x8C},
      {0x017D, 0x8E}, {0x2018, 0x91}, {0x2019, 0x92}, {0x201C, 0x93},
      {0x201D, 0x94}, {0x2022, 0x95}, {0x2013, 0x96}, {0x2014, 0x97},
      {0x02DC, 0x98}, {0x2122, 0x99}, {0x0161, 0x9A}, {0x203A, 0x9B},
      {0x0153, 0x9C}, {0x017E, 0x9E}, {0x0178, 0x9F}};
  std::string out;
  for (size_t i = 0; i < utf8.size();) {
    unsigned char c = utf8[i];
    uint32_t cp = c;
    int length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3
                                : (c >> 3) == 30 ? 4 : 1;
    if (length > 1 && i + length <= utf8.size()) {
      cp = c & (0x7F >> length);
      for (int k = 1; k < length; ++k)
        cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
    }
    i += length;
    if (cp == '\n' || (cp >= 32 && cp < 127) || (cp >= 0xA0 && cp <= 0xFF)) {
      out += static_cast<char>(cp);
    } else if (cp == '\t') {
      out += ' ';
    } else {
      auto it = std::find_if(std::begin(extra), std::end(extra),
                             [cp](auto &e) { return e.first == cp; });
      if (it != std::end(extra))
        out += static_cast<char>(it->second);
      else if (cp >= 32)
        out += '?';
    }
  }
  return out;
}

static double TextWidth(const std::string &s, double size) {
  double units = 0;
  for (unsigned char c : s)
    units += CharWidth(c);
  return units * size / 1000.0;
}

// Splits text into lines no wider than width: at spaces, or inside a word
// too long for a line by itself.
static std::vector<std::string> Wrap(const std::string &text, double size,
                                     double width) {
  std::vector<std::string> lines;
  std::stringstream paragraphs(text);
  std::string paragraph;
  while (std::getline(paragraphs, paragraph)) {
    std::string line;
    size_t i = 0;
    while (i <= paragraph.size()) {
      size_t space = paragraph.find(' ', i);
      if (space == std::string::npos)
        space = paragraph.size();
      std::string word = paragraph.substr(i, space - i);
      std::string candidate = line.empty() ? word : line + " " + word;
      if (TextWidth(candidate, size) <= width || line.empty()) {
        line = candidate;
        // Still too wide alone: cut it where it fits.
        while (TextWidth(line, size) > width && line.size() > 1) {
          size_t cut = line.size() - 1;
          while (cut > 1 && TextWidth(line.substr(0, cut), size) > width)
            --cut;
          lines.push_back(line.substr(0, cut));
          line = line.substr(cut);
        }
      } else {
        lines.push_back(line);
        line = word;
      }
      i = space + 1;
    }
    lines.push_back(line);
  }
  if (lines.empty())
    lines.emplace_back();
  return lines;
}

static std::string Escape(const std::string &s) {
  std::string out;
  for (char c : s) {
    if (c == '(' || c == ')' || c == '\\')
      out += '\\';
    out += c;
  }
  return out;
}

static std::string ColorOperator(uint32_t rgb, const char *op) {
  return Number(((rgb >> 16) & 0xFF) / 255.0) + " " +
         Number(((rgb >> 8) & 0xFF) / 255.0) + " " +
         Number((rgb & 0xFF) / 255.0) + " " + op;
}

// Reads a /DA string: "/Helv 12 Tf 0 0 1 rg".
static void ReadDefaultAppearance(const std::string &da, float &size,
                                  uint32_t &color) {
  std::vector<std::string> tokens;
  std::stringstream in(da);
  for (std::string token; in >> token;)
    tokens.push_back(token);
  auto number = [&](size_t i) {
    try {
      return std::stod(tokens.at(i));
    } catch (...) {
      return 0.0;
    }
  };
  auto channel = [](double v) {
    return static_cast<uint32_t>(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5);
  };
  for (size_t i = 0; i < tokens.size(); ++i) {
    if (tokens[i] == "Tf" && i >= 1 && number(i - 1) > 0)
      size = static_cast<float>(number(i - 1));
    else if (tokens[i] == "rg" && i >= 3)
      color = (channel(number(i - 3)) << 16) | (channel(number(i - 2)) << 8) |
              channel(number(i - 1));
    else if (tokens[i] == "g" && i >= 1) {
      uint32_t v = channel(number(i - 1));
      color = (v << 16) | (v << 8) | v;
    }
  }
}

// ---------------------------------------------------------------------------
// Appearances

// Turns an appearance drawn as the page is shown into the page's own space,
// so it stays upright on a rotated page.
static QPDFObjectHandle UprightMatrix(int rotate) {
  double m[6] = {1, 0, 0, 1, 0, 0};
  if (rotate == 90)
    m[0] = 0, m[1] = 1, m[2] = -1, m[3] = 0;
  else if (rotate == 180)
    m[0] = -1, m[3] = -1;
  else if (rotate == 270)
    m[0] = 0, m[1] = -1, m[2] = 1, m[3] = 0;
  std::vector<QPDFObjectHandle> items;
  for (double v : m)
    items.push_back(QPDFObjectHandle::newReal(v, 3));
  return QPDFObjectHandle::newArray(items);
}

static QPDFObjectHandle MakeForm(QPDF &pdf, const std::string &content,
                                 double width, double height, int rotate,
                                 QPDFObjectHandle resources) {
  QPDFObjectHandle form = QPDFObjectHandle::newStream(&pdf, content);
  QPDFObjectHandle dict = form.getDict();
  dict.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Form"));
  dict.replaceKey("/BBox", QPDFObjectHandle::newArray(
                               QPDFObjectHandle::Rectangle(0, 0, width, height)));
  dict.replaceKey("/Matrix", UprightMatrix(rotate));
  dict.replaceKey("/Resources", resources);
  return form;
}

// Where a shown box is in page space.
static QPDFObjectHandle::Rectangle PageRect(const Geometry &g,
                                            const DocumentCore::Rect &box) {
  auto [x0, y0] = ToPage(g, box.X0, box.Y0);
  auto [x1, y1] = ToPage(g, box.X1, box.Y1);
  return {std::min(x0, x1), std::min(y0, y1), std::max(x0, x1),
          std::max(y0, y1)};
}

// Writes a text box's keys and appearance into dict. The box grows down to
// fit its text, so none is cut off.
static void WriteText(QPDF &pdf, QPDFObjectHandle dict, PageItem item,
                      const Geometry &g) {
  const double size = std::clamp<double>(item.FontSize, 1.0, 500.0);
  const double width = std::max(item.Box.X1 - item.Box.X0, 4.0f);
  const std::string text = ToWinAnsi(item.Text);
  std::vector<std::string> lines =
      Wrap(text, size, std::max(width - TextPadding * 2.0, size));
  const double leading = size * LineSpacing;
  const double needed = TextPadding * 2.0 + leading * lines.size();
  item.Box.X1 = item.Box.X0 + static_cast<float>(width);
  item.Box.Y1 = std::max(item.Box.Y1, item.Box.Y0 + static_cast<float>(needed));
  const double height = item.Box.Y1 - item.Box.Y0;

  std::string content = "q 0 0 " + Number(width) + " " + Number(height) +
                        " re W n\nBT /Helv " + Number(size) + " Tf " +
                        ColorOperator(item.Color, "rg") + "\n";
  // The first baseline sits a font's ascent below the top.
  double y = height - TextPadding - size * 0.8;
  for (const std::string &line : lines) {
    content += "1 0 0 1 " + Number(TextPadding) + " " + Number(y) + " Tm (" +
               Escape(line) + ") Tj\n";
    y -= leading;
  }
  content += "ET Q\n";

  QPDFObjectHandle font = QPDFObjectHandle::parse(
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
      "/Encoding /WinAnsiEncoding >>");
  QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();
  QPDFObjectHandle fonts = QPDFObjectHandle::newDictionary();
  fonts.replaceKey("/Helv", font);
  resources.replaceKey("/Font", fonts);

  dict.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/FreeText"));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(PageRect(g, item.Box)));
  dict.replaceKey("/Contents", QPDFObjectHandle::newUnicodeString(item.Text));
  dict.replaceKey("/DA", QPDFObjectHandle::newString(
                             "/Helv " + Number(size) + " Tf " +
                             ColorOperator(item.Color, "rg")));
  // No border, and no rich text: the plain text is what's drawn now.
  dict.replaceKey("/BS", QPDFObjectHandle::parse("<< /W 0 >>"));
  dict.removeKey("/RC");
  dict.removeKey("/DS");
  dict.replaceKey("/M", QPDFObjectHandle::newString(QUtil::qpdf_time_to_pdf_time(
                            QUtil::get_current_qpdf_time())));
  QPDFObjectHandle ap = QPDFObjectHandle::newDictionary();
  ap.replaceKey("/N", MakeForm(pdf, content, width, height, g.Rotate,
                               resources));
  dict.replaceKey("/AP", ap);
}

// A picture's appearance: the image, stretched over the box.
static void WriteImage(QPDF &pdf, QPDFObjectHandle dict, QPDFObjectHandle image,
                       const DocumentCore::Rect &box, const Geometry &g) {
  double width = std::max(box.X1 - box.X0, 1.0f);
  double height = std::max(box.Y1 - box.Y0, 1.0f);
  QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();
  QPDFObjectHandle xobjects = QPDFObjectHandle::newDictionary();
  xobjects.replaceKey("/Im0", image);
  resources.replaceKey("/XObject", xobjects);
  std::string content = "q " + Number(width) + " 0 0 " + Number(height) +
                        " 0 0 cm /Im0 Do Q\n";

  dict.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Stamp"));
  dict.replaceKey("/DVImage", QPDFObjectHandle::newBool(true));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(PageRect(g, box)));
  dict.replaceKey("/M", QPDFObjectHandle::newString(QUtil::qpdf_time_to_pdf_time(
                            QUtil::get_current_qpdf_time())));
  QPDFObjectHandle ap = QPDFObjectHandle::newDictionary();
  ap.replaceKey("/N", MakeForm(pdf, content, width, height, g.Rotate,
                               resources));
  dict.replaceKey("/AP", ap);
}

static QPDFObjectHandle ImageOf(QPDFObjectHandle annotation) {
  QPDFObjectHandle normal = annotation.getKey("/AP").getKey("/N");
  if (!normal.isStream())
    return QPDFObjectHandle::newNull();
  return normal.getDict().getKey("/Resources").getKey("/XObject").getKey(
      "/Im0");
}

// Adds an annotation to a page, in an /Annots array of its own, as that
// array may be shared with other pages.
static void Append(QPDF &pdf, QPDFPageObjectHelper &page,
                   QPDFObjectHandle dict) {
  QPDFObjectHandle object = page.getObjectHandle();
  QPDFObjectHandle existing = object.getKey("/Annots");
  QPDFObjectHandle annots =
      existing.isArray() ? existing.shallowCopy() : QPDFObjectHandle::newArray();
  dict.replaceKey("/P", object);
  annots.appendItem(pdf.makeIndirectObject(dict));
  object.replaceKey("/Annots", annots);
}

static void Unlink(QPDFPageObjectHelper &page, QPDFObjectHandle annotation) {
  QPDFObjectHandle object = page.getObjectHandle();
  std::vector<QPDFObjectHandle> kept;
  for (QPDFObjectHandle a : object.getKey("/Annots").aitems())
    if (!(a.isIndirect() && annotation.isIndirect() &&
          a.getObjGen() == annotation.getObjGen()))
      kept.push_back(a);
  if (kept.empty())
    object.removeKey("/Annots");
  else
    object.replaceKey("/Annots", QPDFObjectHandle::newArray(kept));
}

// ---------------------------------------------------------------------------

void List(QPDF &pdf, std::vector<PageItem> &items) {
  items.clear();
  std::vector<QPDFPageObjectHelper> pages;
  for (const Entry &entry : Collect(pdf, pages)) {
    PageItem item;
    item.Type = entry.Type;
    item.Page = entry.Page;
    Geometry g = GetGeometry(pages[entry.Page]);
    QPDFObjectHandle rect = entry.Annotation.getKey("/Rect");
    if (rect.isRectangle())
      item.Box = ToView(g, rect.getArrayAsRectangle());
    if (item.Type == PageItemType::Text) {
      QPDFObjectHandle contents = entry.Annotation.getKey("/Contents");
      if (contents.isString())
        item.Text = contents.getUTF8Value();
      QPDFObjectHandle da = entry.Annotation.getKey("/DA");
      if (da.isString())
        ReadDefaultAppearance(da.getUTF8Value(), item.FontSize, item.Color);
    }
    items.push_back(std::move(item));
  }
}

void AddText(QPDF &pdf, const PageItem &item) {
  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  if (item.Page >= pages.size())
    throw std::runtime_error("That page no longer exists.");
  QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
  dict.replaceKey("/F", QPDFObjectHandle::newInteger(FlagPrint));
  dict.replaceKey("/CreationDate",
                  QPDFObjectHandle::newString(QUtil::qpdf_time_to_pdf_time(
                      QUtil::get_current_qpdf_time())));
  WriteText(pdf, dict, item, GetGeometry(pages[item.Page]));
  Append(pdf, pages[item.Page], dict);
}

// A JPEG goes in as it is (PDF reads them natively); anything else is
// decoded, and goes in as pixels, with its transparency as a soft mask.
static QPDFObjectHandle MakeImage(QPDF &pdf, const std::string &file,
                                  int &width, int &height) {
  const auto *bytes = reinterpret_cast<const stbi_uc *>(file.data());
  const int size = static_cast<int>(file.size());
  int channels = 0;
  if (!stbi_info_from_memory(bytes, size, &width, &height, &channels))
    throw std::runtime_error(
        std::string("Couldn't read the picture: it isn't a PNG or JPEG (") +
        stbi_failure_reason() + ").");

  QPDFObjectHandle image = QPDFObjectHandle::newStream(&pdf);
  auto describe = [&](QPDFObjectHandle dict, int w, int h, const char *space) {
    dict.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
    dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Image"));
    dict.replaceKey("/Width", QPDFObjectHandle::newInteger(w));
    dict.replaceKey("/Height", QPDFObjectHandle::newInteger(h));
    dict.replaceKey("/ColorSpace", QPDFObjectHandle::newName(space));
    dict.replaceKey("/BitsPerComponent", QPDFObjectHandle::newInteger(8));
  };

  bool jpeg = size > 2 && bytes[0] == 0xFF && bytes[1] == 0xD8;
  if (jpeg && (channels == 1 || channels == 3)) {
    image.replaceStreamData(file, QPDFObjectHandle::newName("/DCTDecode"),
                            QPDFObjectHandle::newNull());
    describe(image.getDict(), width, height,
             channels == 1 ? "/DeviceGray" : "/DeviceRGB");
    return image;
  }

  int w = 0, h = 0;
  stbi_uc *pixels = stbi_load_from_memory(bytes, size, &w, &h, &channels, 4);
  if (!pixels)
    throw std::runtime_error(std::string("Couldn't decode the picture (") +
                             stbi_failure_reason() + ").");
  std::string rgb, alpha;
  rgb.reserve(size_t(w) * h * 3);
  alpha.reserve(size_t(w) * h);
  bool transparent = false;
  for (size_t i = 0; i < size_t(w) * h; ++i) {
    rgb.append(reinterpret_cast<const char *>(pixels + i * 4), 3);
    alpha += static_cast<char>(pixels[i * 4 + 3]);
    transparent = transparent || pixels[i * 4 + 3] != 255;
  }
  stbi_image_free(pixels);

  // Left unfiltered here: qpdf compresses streams when it writes.
  image.replaceStreamData(rgb, QPDFObjectHandle::newNull(),
                          QPDFObjectHandle::newNull());
  describe(image.getDict(), w, h, "/DeviceRGB");
  if (transparent) {
    QPDFObjectHandle mask = QPDFObjectHandle::newStream(&pdf, alpha);
    describe(mask.getDict(), w, h, "/DeviceGray");
    image.getDict().replaceKey("/SMask", mask);
  }
  width = w;
  height = h;
  return image;
}

void AddImage(QPDF &pdf, uint32_t pageIndex, float x, float y,
              const std::string &file) {
  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  if (pageIndex >= pages.size())
    throw std::runtime_error("That page no longer exists.");
  int pixelsWide = 0, pixelsHigh = 0;
  QPDFObjectHandle image = MakeImage(pdf, file, pixelsWide, pixelsHigh);

  // Its size on a 96 DPI screen, made smaller to fit half the page.
  Geometry g = GetGeometry(pages[pageIndex]);
  double shownWidth = (g.Rotate % 180) ? g.Height() : g.Width();
  double shownHeight = (g.Rotate % 180) ? g.Width() : g.Height();
  double w = pixelsWide * 0.75, h = pixelsHigh * 0.75;
  double fit = std::min({1.0, shownWidth * 0.5 / w, shownHeight * 0.5 / h});
  w *= fit, h *= fit;
  double left = std::clamp(x - w / 2, 0.0, std::max(0.0, shownWidth - w));
  double top = std::clamp(y - h / 2, 0.0, std::max(0.0, shownHeight - h));
  DocumentCore::Rect box{float(left), float(top), float(left + w),
                         float(top + h)};

  QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
  dict.replaceKey("/F", QPDFObjectHandle::newInteger(FlagPrint));
  dict.replaceKey("/CreationDate",
                  QPDFObjectHandle::newString(QUtil::qpdf_time_to_pdf_time(
                      QUtil::get_current_qpdf_time())));
  WriteImage(pdf, dict, pdf.makeIndirectObject(image), box, g);
  Append(pdf, pages[pageIndex], dict);
}

void Update(QPDF &pdf, uint32_t index, const PageItem &item) {
  std::vector<QPDFPageObjectHelper> pages;
  Entry entry = Find(pdf, index, pages);
  Geometry g = GetGeometry(pages[entry.Page]);
  if (entry.Type == PageItemType::Text) {
    WriteText(pdf, entry.Annotation, item, g);
  } else {
    QPDFObjectHandle image = ImageOf(entry.Annotation);
    if (image.isNull())
      throw std::runtime_error("This picture's image is missing.");
    WriteImage(pdf, entry.Annotation, image, item.Box, g);
  }
}

void Remove(QPDF &pdf, uint32_t index) {
  std::vector<QPDFPageObjectHelper> pages;
  Entry entry = Find(pdf, index, pages);
  Unlink(pages[entry.Page], entry.Annotation);
}

void Flatten(QPDF &pdf, uint32_t index) {
  std::vector<QPDFPageObjectHelper> pages;
  Entry entry = Find(pdf, index, pages);
  QPDFPageObjectHelper &page = pages[entry.Page];
  QPDFAnnotationObjectHelper annotation(entry.Annotation);
  QPDFObjectHandle appearance = annotation.getAppearanceStream("/N");
  if (!appearance.isStream())
    throw std::runtime_error("This item has nothing drawn to flatten.");

  // The appearance becomes a form on the page, drawn after what's there.
  QPDFObjectHandle object = page.getObjectHandle();
  QPDFObjectHandle resources = page.getAttribute("/Resources", true);
  if (!resources.isDictionary()) {
    resources = QPDFObjectHandle::newDictionary();
    object.replaceKey("/Resources", resources);
  }
  QPDFObjectHandle xobjects = resources.getKey("/XObject");
  if (!xobjects.isDictionary()) {
    xobjects = QPDFObjectHandle::newDictionary();
    resources.replaceKey("/XObject", xobjects);
  }
  int suffix = 0;
  std::string name = resources.getUniqueResourceName("/DVFlat", suffix);
  xobjects.replaceKey(name, appearance);

  // qpdf works out where it goes from the annotation's box and matrix.
  std::string content = annotation.getPageContentForAppearance(
      name, GetGeometry(page).Rotate, 0, 0);
  if (content.empty())
    throw std::runtime_error("This item has nothing drawn to flatten.");
  // The page's own drawing is wrapped, so a state it leaves set (a colour,
  // a transformation) doesn't move or tint what's added.
  page.addPageContents(QPDFObjectHandle::newStream(&pdf, "q\n"), true);
  page.addPageContents(QPDFObjectHandle::newStream(&pdf, "\nQ\n" + content),
                       false);
  Unlink(page, entry.Annotation);
}

} // namespace PDFEdit::PageItems
