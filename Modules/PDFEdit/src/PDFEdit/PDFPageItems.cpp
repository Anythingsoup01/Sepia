#include "PDFEdit/PDFPageItems.h"
#include "PDF/PDFGeometry.h"
#include "PDFEdit/PDFText.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QUtil.hh>

#define STB_IMAGE_IMPLEMENTATION
// Private to this module: the app has its own copy, in Ferret.
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb/stb_image.h"

#include "DocumentCore/Fonts.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <stdexcept>

namespace PDFEdit::PageItems {

using namespace PDF; // Geometry

using DocumentCore::PageItem;
using DocumentCore::PageItemType;

static constexpr int FlagPrint = 4;
static constexpr int AnnotHidden = 1 << 1, AnnotNoView = 1 << 5;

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
// Text styles

using DocumentCore::TextAlign;
using DocumentCore::TextStyle;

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

static const char *AlignName(TextAlign align) {
  switch (align) {
  case TextAlign::Center: return "center";
  case TextAlign::Right: return "right";
  case TextAlign::Justify: return "justify";
  default: return "left";
  }
}

static std::string ToLower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// The style as CSS, for /DS, which other PDF readers use to redraw the box.
static std::string DefaultStyle(const TextStyle &style) {
  char color[8];
  std::snprintf(color, sizeof(color), "#%06X", style.Color & 0xFFFFFF);
  std::string family = style.Font;
  family.erase(std::remove(family.begin(), family.end(), '\''), family.end());
  std::string css = "font: ";
  if (style.Bold)
    css += "bold ";
  if (style.Italic)
    css += "italic ";
  css += Number(style.Size) + "pt '" + family + "'; text-align: " +
         AlignName(style.Align) + "; color: " + color;
  if (style.Underline || style.Strikethrough) {
    css += "; text-decoration:";
    if (style.Underline)
      css += " underline";
    if (style.Strikethrough)
      css += " line-through";
  }
  return css;
}

// What can be read from another program's /DS: family, styles, alignment.
static void ReadDefaultStyle(const std::string &css, TextStyle &style) {
  const std::string lower = ToLower(css);
  auto quoted = [&](size_t from) -> std::string {
    size_t open = css.find_first_of("'\"", from);
    if (open == std::string::npos)
      return {};
    size_t close = css.find(css[open], open + 1);
    return close == std::string::npos ? std::string()
                                      : css.substr(open + 1, close - open - 1);
  };
  size_t at = lower.find("font-family:");
  if (at != std::string::npos) {
    std::string family = quoted(at);
    if (family.empty()) {
      size_t start = at + 12, end = lower.find_first_of(";,", start);
      family = css.substr(start, end == std::string::npos ? end : end - start);
      family.erase(0, family.find_first_not_of(' '));
      family.erase(family.find_last_not_of(' ') + 1);
    }
    style.Font = family;
  } else if ((at = lower.find("font:")) != std::string::npos) {
    style.Font = quoted(at);
  }
  style.Bold = lower.find("bold") != std::string::npos;
  style.Italic = lower.find("italic") != std::string::npos ||
                 lower.find("oblique") != std::string::npos;
  style.Underline = lower.find("underline") != std::string::npos;
  style.Strikethrough = lower.find("line-through") != std::string::npos;
  if (lower.find("text-align:center") != std::string::npos ||
      lower.find("text-align: center") != std::string::npos)
    style.Align = TextAlign::Center;
  else if (lower.find("text-align:right") != std::string::npos ||
           lower.find("text-align: right") != std::string::npos)
    style.Align = TextAlign::Right;
  else if (lower.find("text-align:justify") != std::string::npos ||
           lower.find("text-align: justify") != std::string::npos)
    style.Align = TextAlign::Justify;
}

// The style exactly, in keys of this program's own.
static QPDFObjectHandle StyleDictionary(const TextStyle &style) {
  QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
  dict.replaceKey("/Font", QPDFObjectHandle::newUnicodeString(style.Font));
  dict.replaceKey("/Bold", QPDFObjectHandle::newBool(style.Bold));
  dict.replaceKey("/Italic", QPDFObjectHandle::newBool(style.Italic));
  dict.replaceKey("/Underline", QPDFObjectHandle::newBool(style.Underline));
  dict.replaceKey("/Strikethrough",
                  QPDFObjectHandle::newBool(style.Strikethrough));
  dict.replaceKey("/Align", QPDFObjectHandle::newInteger(
                                static_cast<int>(style.Align)));
  return dict;
}

static void ReadStyleDictionary(QPDFObjectHandle dict, TextStyle &style) {
  auto flag = [&](const char *key) {
    QPDFObjectHandle v = dict.getKey(key);
    return v.isBool() && v.getBoolValue();
  };
  QPDFObjectHandle font = dict.getKey("/Font");
  if (font.isString())
    style.Font = font.getUTF8Value();
  style.Bold = flag("/Bold");
  style.Italic = flag("/Italic");
  style.Underline = flag("/Underline");
  style.Strikethrough = flag("/Strikethrough");
  QPDFObjectHandle align = dict.getKey("/Align");
  if (align.isInteger() && align.getIntValue() >= 0 && align.getIntValue() <= 3)
    style.Align = static_cast<TextAlign>(align.getIntValue());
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
  TextStyle &style = item.Style;
  style.Size = std::clamp(style.Size, 1.0f, 500.0f);
  if (style.Font.empty())
    style.Font = DocumentCore::Fonts::DefaultFamily();
  const double width = std::max(item.Box.X1 - item.Box.X0, 4.0f);
  Text::Layout layout = Text::Lay(pdf, item.Text, style, width,
                                  item.Box.Y1 - item.Box.Y0, TextPadding);
  item.Box.X1 = item.Box.X0 + static_cast<float>(width);
  item.Box.Y1 = item.Box.Y0 + static_cast<float>(layout.Height);

  QPDFObjectHandle resources = QPDFObjectHandle::newDictionary();
  resources.replaceKey("/Font", layout.Fonts);

  dict.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/FreeText"));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(PageRect(g, item.Box)));
  dict.replaceKey("/Contents", QPDFObjectHandle::newUnicodeString(item.Text));
  dict.replaceKey("/DA", QPDFObjectHandle::newString(
                             layout.FontName + " " + Number(style.Size) +
                             " Tf " + ColorOperator(style.Color, "rg")));
  dict.replaceKey("/DS", QPDFObjectHandle::newUnicodeString(DefaultStyle(style)));
  dict.replaceKey("/DVText", StyleDictionary(style));
  dict.replaceKey("/Q", QPDFObjectHandle::newInteger(
                            style.Align == TextAlign::Center  ? 1
                            : style.Align == TextAlign::Right ? 2
                                                              : 0));
  // No border, and no rich text: the plain text is what's drawn now.
  dict.replaceKey("/BS", QPDFObjectHandle::parse("<< /W 0 >>"));
  dict.removeKey("/RC");
  dict.replaceKey("/M", QPDFObjectHandle::newString(QUtil::qpdf_time_to_pdf_time(
                            QUtil::get_current_qpdf_time())));
  QPDFObjectHandle ap = QPDFObjectHandle::newDictionary();
  ap.replaceKey("/N", MakeForm(pdf, layout.Content, width, layout.Height,
                               g.Rotate, resources));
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
        ReadDefaultAppearance(da.getUTF8Value(), item.Style.Size,
                              item.Style.Color);
      // Ours, exactly; else what another program's CSS says; else the font
      // the PDF standard's FreeText boxes mostly use.
      QPDFObjectHandle ds = entry.Annotation.getKey("/DS");
      QPDFObjectHandle own = entry.Annotation.getKey("/DVText");
      if (own.isDictionary())
        ReadStyleDictionary(own, item.Style);
      else if (ds.isString())
        ReadDefaultStyle(ds.getUTF8Value(), item.Style);
      if (item.Style.Font.empty())
        item.Style.Font = "Helvetica";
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
              const std::string &file, float width) {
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
  double fit = width > 0.0f
                   ? std::min({width / w, shownWidth / w, shownHeight / h})
                   : std::min({1.0, shownWidth * 0.5 / w, shownHeight * 0.5 / h});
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

void AddColorBlock(QPDF &pdf, uint32_t pageIndex,
                   const DocumentCore::Rect &box, uint32_t rgb) {
  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  if (pageIndex >= pages.size())
    throw std::runtime_error("That page no longer exists.");
  // One pixel of the colour, which the picture's box stretches.
  std::string pixel = {static_cast<char>((rgb >> 16) & 0xFF),
                       static_cast<char>((rgb >> 8) & 0xFF),
                       static_cast<char>(rgb & 0xFF)};
  QPDFObjectHandle image = QPDFObjectHandle::newStream(&pdf, pixel);
  QPDFObjectHandle dict = image.getDict();
  dict.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Image"));
  dict.replaceKey("/Width", QPDFObjectHandle::newInteger(1));
  dict.replaceKey("/Height", QPDFObjectHandle::newInteger(1));
  dict.replaceKey("/ColorSpace", QPDFObjectHandle::newName("/DeviceRGB"));
  dict.replaceKey("/BitsPerComponent", QPDFObjectHandle::newInteger(8));

  Geometry g = GetGeometry(pages[pageIndex]);
  QPDFObjectHandle annotation = QPDFObjectHandle::newDictionary();
  annotation.replaceKey("/F", QPDFObjectHandle::newInteger(FlagPrint));
  WriteImage(pdf, annotation, image, box, g);
  Append(pdf, pages[pageIndex], annotation);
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

} // namespace PDFEdit::PageItems
