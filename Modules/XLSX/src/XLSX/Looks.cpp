// What cells look like: the workbook's fonts, fills, borders and formats,
// and the table styles built into Excel.
#include "XLSX/Nodes.h"
#include "XLSX/Workbook.h"

#include <algorithm>
#include <cmath>

namespace XLSX {

// The colours old files name by number, from 8 on (0 to 7 are the same).
static constexpr int32_t OldPalette[64] = {
    0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x000000, 0xFFFFFF, 0xFF0000,
    0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080,
    0xC0C0C0, 0x808080, 0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF, 0x000080,
    0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF, 0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99,
    0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99, 0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699,
    0x969696, 0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};

// Lighter (above 0) or darker, by its lightness.
int32_t Tinted(int32_t colour, double tint) {
  if (colour < 0 || tint == 0)
    return colour;
  const double r = ((colour >> 16) & 255) / 255.0, g = ((colour >> 8) & 255) / 255.0, b = (colour & 255) / 255.0;
  const double high = std::max({r, g, b}), low = std::min({r, g, b}), range = high - low;
  double l = (high + low) / 2, s = 0, h = 0;
  if (range > 0) {
    s = l > 0.5 ? range / (2 - high - low) : range / (high + low);
    h = high == r ? (g - b) / range + (g < b ? 6 : 0) : high == g ? (b - r) / range + 2 : (r - g) / range + 4;
  }
  tint = std::clamp(tint, -1.0, 1.0);
  l = tint < 0 ? l * (1 + tint) : l * (1 - tint) + tint;
  const double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
  auto channel = [&](double t) {
    t = std::fmod(t + 6, 6.0);
    const double v = t < 1 ? p + (q - p) * t : t < 3 ? q : t < 4 ? p + (q - p) * (4 - t) : p;
    return static_cast<int32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255));
  };
  return channel(h + 2) << 16 | channel(h) << 8 | channel(h - 2);
}

int32_t Workbook::ThemeColour(int index) const {
  // The first four are swapped in pairs from the theme's order.
  static const char *names[] = {"lt1",     "dk1",     "lt2",     "dk2",     "accent1", "accent2",
                                "accent3", "accent4", "accent5", "accent6", "hlink",   "folHlink"};
  static constexpr int32_t usual[] = {0xFFFFFF, 0x000000, 0xE7E6E6, 0x44546A, 0x4472C4, 0xED7D31,
                                      0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47, 0x0563C1, 0x954F72};
  if (index < 0 || index > 11)
    return 0;
  const auto it = Theme.Colours.find(names[index]);
  return it == Theme.Colours.end() ? usual[index] : static_cast<int32_t>(it->second);
}

int32_t Workbook::ColourOf(const xmlNode *node) const {
  if (!node)
    return -1;
  int32_t colour = -1;
  if (const auto rgb = Text(node, "rgb"); rgb && rgb->size() >= 6) {
    colour = static_cast<int32_t>(std::strtoul(rgb->substr(rgb->size() - 6).c_str(), nullptr, 16));
  } else if (const auto theme = Whole(node, "theme")) {
    colour = ThemeColour(static_cast<int>(*theme));
  } else if (const auto index = Whole(node, "indexed")) {
    if (*index >= 0 && static_cast<size_t>(*index) < m_Palette.size())
      colour = m_Palette[static_cast<size_t>(*index)];
  }
  return Tinted(colour, Real(node, "tint").value_or(0));
}

static bool On(const xmlNode *n, const char *name) {
  const xmlNode *c = Sub(n, name);
  return c && Flag(c, "val", true);
}

static uint8_t UnderlineOf(const xmlNode *n) {
  const xmlNode *u = Sub(n, "u");
  const std::string kind = u ? Text(u, "val").value_or("single") : "none";
  return kind == "none" ? 0 : kind.rfind("double", 0) == 0 ? 2 : 1;
}

Font Workbook::FontOf(const xmlNode *n) const {
  Font f;
  const xmlNode *name = Sub(n, "name");
  if (!name)
    name = Sub(n, "rFont");
  f.Family = Text(name, "val").value_or("Calibri");
  // A theme's font is whatever the theme says now.
  if (const auto scheme = Text(Sub(n, "scheme"), "val"); scheme == "minor")
    f.Family = Theme.Minor;
  else if (scheme == "major")
    f.Family = Theme.Major;
  f.Size = static_cast<float>(std::clamp(Real(Sub(n, "sz"), "val").value_or(11), 1.0, 409.0));
  f.Bold = On(n, "b");
  f.Italic = On(n, "i");
  f.Strike = On(n, "strike");
  f.Underline = UnderlineOf(n);
  const std::string script = Text(Sub(n, "vertAlign"), "val").value_or("");
  f.Script = script == "superscript" ? 1 : script == "subscript" ? -1 : 0;
  f.Colour = ColourOf(Sub(n, "color"));
  return f;
}

void LookEdit::Apply(Font &f) const {
  f.Bold = Bold.value_or(f.Bold);
  f.Italic = Italic.value_or(f.Italic);
  f.Strike = Strike.value_or(f.Strike);
  f.Underline = Underline.value_or(f.Underline);
  f.Script = Script.value_or(f.Script);
  f.Family = Family.value_or(f.Family);
  f.Size = Size.value_or(f.Size);
  f.Colour = Colour.value_or(f.Colour);
}

uint16_t Workbook::LookLike(uint16_t base, const LookEdit &change) {
  const size_t own = Looks.size() - MadeLooks.size();
  MadeLook wanted{base, change};
  if (base >= own) {
    // What was made of the same one, and this.
    wanted = MadeLooks[base - own];
    LookEdit &is = wanted.Is;
    auto take = [](auto &to, const auto &from) {
      if (from)
        to = from;
    };
    take(is.Format, change.Format), take(is.Wrap, change.Wrap), take(is.Bold, change.Bold), take(is.Italic, change.Italic);
    take(is.Strike, change.Strike), take(is.Underline, change.Underline), take(is.Indent, change.Indent), take(is.Script, change.Script);
    take(is.Family, change.Family), take(is.Size, change.Size), take(is.Colour, change.Colour), take(is.Back, change.Back), take(is.H, change.H);
  }
  // (What it is already isn't a change.)
  const Look &from = Looks[wanted.Base];
  LookEdit &is = wanted.Is;
  auto drop = [](auto &to, const auto &was) {
    if (to && *to == was)
      to.reset();
  };
  drop(is.Format, from.FormatId), drop(is.Wrap, from.Wrap), drop(is.Bold, from.Text.Bold), drop(is.Italic, from.Text.Italic);
  drop(is.Strike, from.Text.Strike), drop(is.Underline, from.Text.Underline), drop(is.Indent, from.Indent), drop(is.Script, from.Text.Script);
  drop(is.Family, from.Text.Family), drop(is.Size, from.Text.Size), drop(is.Colour, from.Text.Colour), drop(is.H, from.H);
  if (from.Back.Density == 0 && from.Back.Stops.empty())
    drop(is.Back, from.Back.Colour);
  if (is == LookEdit())
    return wanted.Base;
  for (size_t i = 0; i < MadeLooks.size(); ++i)
    if (MadeLooks[i] == wanted)
      return static_cast<uint16_t>(own + i);
  if (Looks.size() >= 65000)
    return base;
  Look look = from;
  if (is.Format) {
    const auto code = m_Codes.find(*is.Format);
    look.Format = FormatOf(code != m_Codes.end() ? code->second : NumberFormat::BuiltIn(*is.Format));
    look.FormatId = *is.Format;
  }
  look.Wrap = is.Wrap.value_or(look.Wrap);
  is.Apply(look.Text);
  if (is.Back)
    look.Back = Fill{*is.Back, -1, 0, {}, 0};
  look.H = is.H.value_or(look.H);
  look.Indent = is.Indent.value_or(look.Indent);
  Looks.push_back(std::move(look));
  MadeLooks.push_back(std::move(wanted));
  return static_cast<uint16_t>(Looks.size() - 1);
}

uint32_t Workbook::FormatIdOf(const std::string &code) {
  if (code == "General")
    return 0;
  for (const auto &[id, is] : m_Codes)
    if (is == code)
      return static_cast<uint32_t>(id);
  for (uint32_t id = 1; id < 50; ++id)
    if (!m_Codes.count(id) && NumberFormat::BuiltIn(id) == code)
      return id;
  const uint32_t id = static_cast<uint32_t>(std::max(163l, m_Codes.empty() ? 0l : m_Codes.rbegin()->first)) + 1;
  m_Codes[id] = code;
  MadeFormats[id] = code;
  return id;
}

uint32_t Workbook::FormatOf(const std::string &code) {
  const auto [it, isNew] = m_FormatIds.emplace(code, static_cast<uint32_t>(Formats.size()));
  if (isNew)
    Formats.emplace_back(code);
  return it->second;
}

static Line LineOf(const std::string &style) {
  if (style == "thin")
    return Line::Thin;
  if (style == "medium" || style == "mediumDashed" || style == "mediumDashDot" || style == "mediumDashDotDot")
    return Line::Medium;
  if (style == "thick")
    return Line::Thick;
  if (style == "double")
    return Line::Double;
  if (style == "hair")
    return Line::Hair;
  if (style == "dotted")
    return Line::Dotted;
  return style.empty() || style == "none" ? Line::None : Line::Dashed;
}

LookChange Workbook::ChangeOf(const xmlNode *dxf) {
  LookChange c;
  if (const xmlNode *f = Sub(dxf, "font")) {
    if (const int32_t colour = ColourOf(Sub(f, "color")); colour >= 0)
      c.Colour = colour;
    if (Sub(f, "b"))
      c.Bold = On(f, "b");
    if (Sub(f, "i"))
      c.Italic = On(f, "i");
    if (Sub(f, "strike"))
      c.Strike = On(f, "strike");
    if (Sub(f, "u"))
      c.Underline = UnderlineOf(f);
  }
  if (const xmlNode *p = Sub(Sub(dxf, "fill"), "patternFill")) {
    // Here a solid fill's colour is the background's, not the other's.
    int32_t back = ColourOf(Sub(p, "bgColor"));
    if (back < 0)
      back = ColourOf(Sub(p, "fgColor"));
    if (back >= 0 && Text(p, "patternType").value_or("solid") != "none")
      c.Back = back;
  }
  if (const xmlNode *b = Sub(dxf, "border")) {
    auto edge = [&](const char *name, std::optional<Edge> &to) {
      const xmlNode *e = Sub(b, name);
      if (const Line line = LineOf(Text(e, "style").value_or("")); line != Line::None)
        to = Edge{line, ColourOf(Sub(e, "color"))};
    };
    edge("left", c.Left);
    edge("right", c.Right);
    edge("top", c.Top);
    edge("bottom", c.Bottom);
    edge("vertical", c.InsideV);
    edge("horizontal", c.InsideH);
  }
  if (const auto code = Text(Sub(dxf, "numFmt"), "formatCode"))
    c.Format = FormatOf(*code);
  return c;
}

void Workbook::ReadStyles() {
  m_Palette.assign(std::begin(OldPalette), std::end(OldPalette));
  m_Palette.resize(66, -1); // 64 and 65 are automatic
  FormatOf("General");
  const DOCX::ParsedPart parsed(Package, Package.Related(Package.MainPart(), "styles"));
  const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
  if (!root) {
    Looks.emplace_back();
    return;
  }
  size_t at = 0;
  for (const xmlNode *c = Sub(Sub(Sub(root, "colors"), "indexedColors"), "rgbColor"); c && at < 64;
       c = After(c, "rgbColor"), ++at)
    m_Palette[at] = ColourOf(c);

  for (const xmlNode *f = Sub(Sub(root, "numFmts"), "numFmt"); f; f = After(f, "numFmt"))
    if (const auto id = Whole(f, "numFmtId"))
      m_Codes[*id] = Text(f, "formatCode").value_or("General");
  std::vector<Font> fonts;
  for (const xmlNode *f = Sub(Sub(root, "fonts"), "font"); f; f = After(f, "font"))
    fonts.push_back(FontOf(f));
  std::vector<Fill> fills;
  for (const xmlNode *f = Sub(Sub(root, "fills"), "fill"); f; f = After(f, "fill")) {
    Fill fill;
    if (const xmlNode *p = Sub(f, "patternFill")) {
      const std::string kind = Text(p, "patternType").value_or("none");
      const int32_t front = ColourOf(Sub(p, "fgColor")), back = ColourOf(Sub(p, "bgColor"));
      if (kind == "solid") {
        fill.Colour = front >= 0 ? front : 0;
      } else if (kind != "none") {
        static const std::pair<const char *, float> densities[] = {
            {"gray0625", 0.0625f}, {"gray125", 0.125f}, {"lightGray", 0.25f}, {"mediumGray", 0.5f}, {"darkGray", 0.75f}};
        fill.Colour = back;
        fill.Ink = front >= 0 ? front : 0;
        fill.Density = kind.rfind("light", 0) == 0 ? 0.25f : 0.5f;
        for (const auto &[name, density] : densities)
          if (kind == name)
            fill.Density = density;
      }
    } else if (const xmlNode *g = Sub(f, "gradientFill")) {
      fill.Angle = static_cast<float>(Real(g, "degree").value_or(0));
      for (const xmlNode *s = Sub(g, "stop"); s; s = After(s, "stop"))
        fill.Stops.emplace_back(static_cast<float>(Real(s, "position").value_or(0)),
                                static_cast<uint32_t>(std::max(0, ColourOf(Sub(s, "color")))));
      if (!fill.Stops.empty())
        fill.Colour = static_cast<int32_t>(fill.Stops[0].second);
    }
    fills.push_back(std::move(fill));
  }
  std::vector<Borders> borders;
  for (const xmlNode *b = Sub(Sub(root, "borders"), "border"); b; b = After(b, "border")) {
    Borders e;
    auto edge = [&](const char *name, const char *strict, Edge &to) {
      const xmlNode *n = Sub(b, name);
      if (!n)
        n = Sub(b, strict);
      to = {LineOf(Text(n, "style").value_or("")), ColourOf(Sub(n, "color"))};
    };
    edge("left", "start", e.Left);
    edge("right", "end", e.Right);
    edge("top", "top", e.Top);
    edge("bottom", "bottom", e.Bottom);
    edge("diagonal", "diagonal", e.Diagonal);
    e.Down = Flag(b, "diagonalDown", false);
    e.Up = Flag(b, "diagonalUp", false);
    borders.push_back(e);
  }
  for (const xmlNode *x = Sub(Sub(root, "cellXfs"), "xf"); x && Looks.size() < 65535; x = After(x, "xf")) {
    Look look;
    auto pick = [&](const auto &list, const char *name, auto &to) {
      const long i = Whole(x, name).value_or(0);
      if (i >= 0 && static_cast<size_t>(i) < list.size())
        to = list[static_cast<size_t>(i)];
    };
    pick(fonts, "fontId", look.Text);
    pick(fills, "fillId", look.Back);
    pick(borders, "borderId", look.Edges);
    const long id = Whole(x, "numFmtId").value_or(0);
    const auto code = m_Codes.find(id);
    look.Format = FormatOf(code != m_Codes.end() ? code->second : NumberFormat::BuiltIn(static_cast<uint32_t>(id)));
    if (const xmlNode *a = Sub(x, "alignment")) {
      const std::string h = Text(a, "horizontal").value_or(""), v = Text(a, "vertical").value_or("");
      look.H = h == "left"               ? Across::Left
               : h == "center"           ? Across::Center
               : h == "right"            ? Across::Right
               : h == "fill"             ? Across::Fill
               : h == "centerContinuous" ? Across::Continuous
               : h == "justify" || h == "distributed" ? Across::Justify
                                                      : Across::General;
      look.V = v == "top"      ? Down::Top
               : v == "center" ? Down::Center
               : v == "justify" || v == "distributed" ? Down::Justify
                                                      : Down::Bottom;
      look.Indent = static_cast<uint8_t>(std::clamp<long>(Whole(a, "indent").value_or(0), 0, 250));
      look.Wrap = Flag(a, "wrapText", false) || look.H == Across::Justify || look.V == Down::Justify;
      look.Shrink = Flag(a, "shrinkToFit", false);
      const long turn = Whole(a, "textRotation").value_or(0);
      look.Turn = static_cast<int16_t>(turn == 255 ? 255 : turn > 90 ? 90 - turn : turn);
    }
    look.FormatId = static_cast<uint32_t>(std::max(0l, id));
    look.Locked = Flag(Sub(x, "protection"), "locked", true);
    Looks.push_back(std::move(look));
  }
  if (Looks.empty())
    Looks.emplace_back();
  for (const xmlNode *d = Sub(Sub(root, "dxfs"), "dxf"); d; d = After(d, "dxf"))
    Changes.push_back(ChangeOf(d));
  for (const xmlNode *t = Sub(Sub(root, "tableStyles"), "tableStyle"); t; t = After(t, "tableStyle"))
    for (const xmlNode *e = Sub(t, "tableStyleElement"); e; e = After(e, "tableStyleElement"))
      if (const auto id = Whole(e, "dxfId"); id && *id >= 0 && static_cast<size_t>(*id) < Changes.size())
        TableStyles[Text(t, "name").value_or("")][Text(e, "type").value_or("")] = Changes[static_cast<size_t>(*id)];
}

// Excel's 60 table styles come in sevens: a plain one, then one in each of
// the theme's six accents.
LookChange BuiltInTablePart(const Workbook &book, const std::string &style, const std::string &part) {
  LookChange c;
  const char *kind = nullptr;
  int n = 0;
  for (const char *k : {"TableStyleLight", "TableStyleMedium", "TableStyleDark"})
    if (style.rfind(k, 0) == 0)
      kind = k + 10, n = std::atoi(style.c_str() + std::strlen(k));
  if (!kind || n < 1)
    return c;
  const int accent = (n - 1) % 7, group = (n - 1) / 7;
  const int32_t black = book.ThemeColour(1), white = book.ThemeColour(0);
  const int32_t main = accent ? book.ThemeColour(3 + accent) : black;
  // A plain style's greys are the background's, darkened.
  auto pale = [&](double tint) { return accent ? Tinted(main, tint) : Tinted(white, tint > 0.7 ? -0.15 : -0.35); };
  const Edge thin{Line::Thin, main}, medium{Line::Medium, main}, whiteLine{Line::Thin, white};
  const bool header = part == "headerRow", total = part == "totalRow", whole = part == "wholeTable";
  const bool stripe = part == "firstRowStripe" || part == "firstColumnStripe";
  const bool side = part == "firstColumn" || part == "lastColumn";
  if (header || total || side)
    c.Bold = true;
  if (kind[0] == 'L') {
    if (group == 0) {
      if (whole)
        c.Top = c.Bottom = thin, c.Colour = accent ? std::optional(Tinted(main, -0.25)) : std::nullopt;
      if (header)
        c.Bottom = thin;
      if (total)
        c.Top = thin;
      if (stripe)
        c.Back = pale(0.8);
    } else if (group == 1) {
      if (whole)
        c.Left = c.Right = c.Top = c.Bottom = c.InsideH = thin;
      if (header)
        c.Back = main, c.Colour = white;
      if (total)
        c.Top = Edge{Line::Double, main};
    } else {
      if (whole)
        c.Left = c.Right = c.Top = c.Bottom = c.InsideH = c.InsideV = thin;
      if (header)
        c.Bottom = medium;
      if (total)
        c.Top = Edge{Line::Double, main};
      if (stripe)
        c.Back = pale(0.8);
    }
  } else if (kind[0] == 'M') {
    const Edge soft{Line::Thin, accent ? Tinted(main, 0.4) : black};
    if (group == 0) {
      if (whole)
        c.Left = c.Right = c.Top = c.Bottom = c.InsideH = soft;
      if (header)
        c.Back = main, c.Colour = white;
      if (total)
        c.Top = Edge{Line::Double, main};
      if (stripe)
        c.Back = pale(0.8);
    } else if (group == 1) {
      if (whole)
        c.InsideH = c.InsideV = whiteLine, c.Back = pale(0.8);
      if (header)
        c.Back = main, c.Colour = white, c.Bottom = Edge{Line::Thick, white};
      if (total)
        c.Back = main, c.Colour = white, c.Top = Edge{Line::Thick, white};
      if (side)
        c.Back = main, c.Colour = white;
      if (stripe)
        c.Back = pale(0.6);
    } else if (group == 2) {
      if (whole)
        c.Top = c.Bottom = Edge{Line::Medium, black};
      if (header)
        c.Back = main, c.Colour = white, c.Bottom = Edge{Line::Medium, black};
      if (side)
        c.Back = main, c.Colour = white;
      if (total)
        c.Top = Edge{Line::Double, black};
      if (stripe)
        c.Back = Tinted(white, -0.15);
    } else {
      if (whole)
        c.Left = c.Right = c.Top = c.Bottom = c.InsideH = c.InsideV = soft, c.Back = pale(0.8);
      if (total)
        c.Top = medium;
      if (stripe)
        c.Back = pale(0.6);
    }
  } else if (n <= 7) {
    const int32_t dark = accent ? main : Tinted(black, 0.45);
    if (whole)
      c.Back = dark, c.Colour = white;
    if (header)
      c.Back = black, c.Bottom = Edge{Line::Medium, white};
    if (total)
      c.Back = Tinted(dark, -0.5), c.Top = Edge{Line::Medium, white};
    if (side)
      c.Back = Tinted(dark, -0.25);
    if (stripe)
      c.Back = Tinted(dark, -0.25);
  } else {
    // 8 is plain; 9, 10 and 11 are in the accents by twos.
    const int32_t first = n == 8 ? -1 : book.ThemeColour(4 + (n - 9) * 2);
    const int32_t second = n == 8 ? black : book.ThemeColour(5 + (n - 9) * 2);
    if (whole)
      c.Back = first < 0 ? Tinted(white, -0.15) : Tinted(first, 0.8);
    if (header)
      c.Back = second, c.Colour = white;
    if (total)
      c.Top = Edge{Line::Double, black};
    if (stripe)
      c.Back = first < 0 ? Tinted(white, -0.35) : Tinted(first, 0.6);
  }
  return c;
}

} // namespace XLSX
