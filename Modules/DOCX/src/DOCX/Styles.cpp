#include "DOCX/Styles.h"

#include "DOCX/Xml.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace DOCX {

template <typename T> static void Take(std::optional<T> &to, const std::optional<T> &from) {
  if (from)
    to = from;
}

void RunProps::Apply(const RunProps &o) {
  Take(Font, o.Font);
  Take(Size, o.Size);
  Take(Bold, o.Bold);
  Take(Italic, o.Italic);
  Take(Strike, o.Strike);
  Take(Caps, o.Caps);
  Take(SmallCaps, o.SmallCaps);
  Take(Hidden, o.Hidden);
  Take(Under, o.Under);
  Take(UnderColour, o.UnderColour);
  if (o.Colour || o.AutoColour) {
    Colour = o.Colour;
    AutoColour = o.AutoColour;
  }
  Take(Highlight, o.Highlight);
  Take(Shading, o.Shading);
  Take(VertAlign, o.VertAlign);
  Take(Position, o.Position);
  Take(Spacing, o.Spacing);
}

void BorderSet::Apply(const BorderSet &o) {
  Take(Top, o.Top);
  Take(Left, o.Left);
  Take(Bottom, o.Bottom);
  Take(Right, o.Right);
  Take(InsideH, o.InsideH);
  Take(InsideV, o.InsideV);
}

void Margins::Apply(const Margins &o) {
  Take(Top, o.Top);
  Take(Left, o.Left);
  Take(Bottom, o.Bottom);
  Take(Right, o.Right);
}

void TableFormat::Apply(const TableFormat &o) {
  Run.Apply(o.Run);
  Para.Apply(o.Para);
  Borders.Apply(o.Borders);
  Take(Shading, o.Shading);
  CellMargins.Apply(o.CellMargins);
}

void ParaProps::Apply(const ParaProps &o) {
  Borders.Apply(o.Borders);
  Take(Style, o.Style);
  Take(Alignment, o.Alignment);
  Take(Left, o.Left);
  Take(Right, o.Right);
  Take(FirstLine, o.FirstLine);
  Take(Before, o.Before);
  Take(After, o.After);
  Take(BeforeAuto, o.BeforeAuto);
  Take(AfterAuto, o.AfterAuto);
  Take(Line, o.Line);
  Take(Rule, o.Rule);
  Take(KeepNext, o.KeepNext);
  Take(KeepLines, o.KeepLines);
  Take(PageBreakBefore, o.PageBreakBefore);
  Take(WidowControl, o.WidowControl);
  Take(Contextual, o.Contextual);
  Take(NumId, o.NumId);
  Take(NumLevel, o.NumLevel);
  Take(Outline, o.Outline);
  Take(Shading, o.Shading);
  for (const TabStop &tab : o.Tabs) {
    auto same = [&](const TabStop &t) { return std::fabs(t.Position - tab.Position) < 0.5f; };
    Tabs.erase(std::remove_if(Tabs.begin(), Tabs.end(), same), Tabs.end());
    if (tab.Kind != TabKind::Clear)
      Tabs.push_back(tab);
  }
  std::sort(Tabs.begin(), Tabs.end(),
            [](const TabStop &a, const TabStop &b) { return a.Position < b.Position; });
}

std::optional<int32_t> ReadShading(const xmlNode *shd) {
  if (!shd)
    return std::nullopt;
  auto val = Attr(shd, Ns::W, "val");
  if (val && *val == "nil")
    return -1;
  // A solid pattern is all foreground colour; otherwise the fill shows.
  if (val && *val == "solid")
    if (auto c = Colour(Attr(shd, Ns::W, "color")))
      return static_cast<int32_t>(*c);
  if (auto c = Colour(Attr(shd, Ns::W, "fill")))
    return static_cast<int32_t>(*c);
  return -1;
}

static std::optional<int32_t> HighlightColour(const std::optional<std::string> &name) {
  if (!name)
    return std::nullopt;
  struct Named {
    const char *Name;
    int32_t Rgb;
  };
  static const Named named[] = {
      {"yellow", 0xFFFF00},      {"green", 0x00FF00},     {"cyan", 0x00FFFF},
      {"magenta", 0xFF00FF},     {"blue", 0x0000FF},      {"red", 0xFF0000},
      {"darkBlue", 0x000080},    {"darkCyan", 0x008080},  {"darkGreen", 0x008000},
      {"darkMagenta", 0x800080}, {"darkRed", 0x800000},   {"darkYellow", 0x808000},
      {"darkGray", 0x808080},    {"lightGray", 0xC0C0C0}, {"black", 0x000000},
      {"white", 0xFFFFFF},
  };
  for (const Named &n : named)
    if (*name == n.Name)
      return n.Rgb;
  return -1; // "none"
}

static std::optional<Underline> UnderlineOf(const std::optional<std::string> &v) {
  if (!v)
    return std::nullopt;
  const std::string &s = *v;
  if (s == "none")
    return Underline::None;
  if (s == "double")
    return Underline::Double;
  if (s == "thick")
    return Underline::Thick;
  if (s.rfind("dotted", 0) == 0 || s.rfind("dotDot", 0) == 0)
    return Underline::Dotted;
  if (s.rfind("dash", 0) == 0 || s.rfind("dotDash", 0) == 0)
    return Underline::Dashed;
  if (s.rfind("wav", 0) == 0)
    return Underline::Wavy;
  return Underline::Single; // single, words, ...
}

static std::string ThemeFont(const std::string &name, const Theme &theme) {
  return name.rfind("major", 0) == 0 ? theme.Major : theme.Minor;
}

RunProps ReadRunProps(const xmlNode *rPr, const Theme &theme) {
  RunProps p;
  if (!rPr)
    return p;
  if (const xmlNode *fonts = Child(rPr, Ns::W, "rFonts")) {
    // The font for Latin text; a theme's comes before a named one.
    if (auto t = Attr(fonts, Ns::W, "asciiTheme"))
      p.Font = ThemeFont(*t, theme);
    else if (auto f = Attr(fonts, Ns::W, "ascii"))
      p.Font = *f;
    else if (auto t2 = Attr(fonts, Ns::W, "hAnsiTheme"))
      p.Font = ThemeFont(*t2, theme);
    else if (auto f2 = Attr(fonts, Ns::W, "hAnsi"))
      p.Font = *f2;
  }
  if (auto sz = Number(ChildVal(rPr, "sz")))
    p.Size = static_cast<float>(*sz) / 2.0f;
  p.Bold = OnOff(rPr, "b");
  p.Italic = OnOff(rPr, "i");
  p.Strike = OnOff(rPr, "strike");
  if (auto d = OnOff(rPr, "dstrike"); d && *d)
    p.Strike = true;
  p.Caps = OnOff(rPr, "caps");
  p.SmallCaps = OnOff(rPr, "smallCaps");
  p.Hidden = OnOff(rPr, "vanish");
  if (const xmlNode *u = Child(rPr, Ns::W, "u")) {
    p.Under = UnderlineOf(Attr(u, Ns::W, "val"));
    if (!p.Under)
      p.Under = Underline::Single;
    p.UnderColour = Colour(Attr(u, Ns::W, "color"));
  }
  if (auto c = ChildVal(rPr, "color")) {
    if (*c == "auto")
      p.AutoColour = true;
    else if (auto rgb = Colour(c))
      p.Colour = *rgb;
  }
  p.Highlight = HighlightColour(ChildVal(rPr, "highlight"));
  p.Shading = ReadShading(Child(rPr, Ns::W, "shd"));
  if (auto v = ChildVal(rPr, "vertAlign"))
    p.VertAlign = *v == "superscript" ? 1 : *v == "subscript" ? -1 : 0;
  if (auto pos = Number(ChildVal(rPr, "position")))
    p.Position = static_cast<float>(*pos) / 2.0f;
  if (auto sp = Number(ChildVal(rPr, "spacing")))
    p.Spacing = TwipsToPoints(*sp);
  return p;
}

static std::optional<float> Twips(const xmlNode *e, const char *name) {
  if (auto n = Number(Attr(e, Ns::W, name)))
    return TwipsToPoints(*n);
  return std::nullopt;
}

ParaProps ReadParaProps(const xmlNode *pPr) {
  ParaProps p;
  if (!pPr)
    return p;
  p.Style = ChildVal(pPr, "pStyle");
  if (auto jc = ChildVal(pPr, "jc")) {
    const std::string &j = *jc;
    if (j == "center")
      p.Alignment = Align::Center;
    else if (j == "right" || j == "end")
      p.Alignment = Align::End;
    else if (j == "both" || j == "justify" || j == "thaiDistribute" ||
             j.rfind("kashida", 0) == 0)
      p.Alignment = Align::Justify;
    else if (j == "distribute")
      p.Alignment = Align::Distribute;
    else
      p.Alignment = Align::Start;
  }
  if (const xmlNode *ind = Child(pPr, Ns::W, "ind")) {
    p.Left = Twips(ind, "left");
    if (!p.Left)
      p.Left = Twips(ind, "start");
    p.Right = Twips(ind, "right");
    if (!p.Right)
      p.Right = Twips(ind, "end");
    if (auto h = Twips(ind, "hanging"))
      p.FirstLine = -*h;
    else if (auto f = Twips(ind, "firstLine"))
      p.FirstLine = *f;
  }
  if (const xmlNode *sp = Child(pPr, Ns::W, "spacing")) {
    p.Before = Twips(sp, "before");
    p.After = Twips(sp, "after");
    if (auto a = Attr(sp, Ns::W, "beforeAutospacing"))
      p.BeforeAuto = IsTrue(*a);
    if (auto a = Attr(sp, Ns::W, "afterAutospacing"))
      p.AfterAuto = IsTrue(*a);
    auto rule = Attr(sp, Ns::W, "lineRule");
    if (auto line = Number(Attr(sp, Ns::W, "line"))) {
      if (!rule || *rule == "auto") {
        p.Rule = LineRule::Auto;
        p.Line = static_cast<float>(*line) / 240.0f;
      } else {
        p.Rule = *rule == "exact" ? LineRule::Exact : LineRule::AtLeast;
        p.Line = TwipsToPoints(std::labs(*line));
      }
    }
  }
  p.KeepNext = OnOff(pPr, "keepNext");
  p.KeepLines = OnOff(pPr, "keepLines");
  p.PageBreakBefore = OnOff(pPr, "pageBreakBefore");
  p.WidowControl = OnOff(pPr, "widowControl");
  p.Contextual = OnOff(pPr, "contextualSpacing");
  if (const xmlNode *num = Child(pPr, Ns::W, "numPr")) {
    if (auto id = Number(ChildVal(num, "numId")))
      p.NumId = static_cast<int>(*id);
    if (auto lvl = Number(ChildVal(num, "ilvl")))
      p.NumLevel = static_cast<int>(*lvl);
  }
  if (auto o = Number(ChildVal(pPr, "outlineLvl")))
    p.Outline = *o >= 0 && *o < 9 ? static_cast<int>(*o) : -1;
  p.Shading = ReadShading(Child(pPr, Ns::W, "shd"));
  p.Borders = ReadBorders(Child(pPr, Ns::W, "pBdr"));
  if (const xmlNode *tabs = Child(pPr, Ns::W, "tabs"))
    for (const xmlNode *t = Child(tabs, Ns::W, "tab"); t; t = Next(t, Ns::W, "tab")) {
      auto pos = Twips(t, "pos");
      if (!pos)
        continue;
      TabStop stop;
      stop.Position = *pos;
      const std::string val = Attr(t, Ns::W, "val").value_or("left");
      stop.Kind = val == "center"                ? TabKind::Center
                  : val == "right" || val == "end" ? TabKind::Right
                  : val == "decimal"              ? TabKind::Decimal
                  : val == "bar"                  ? TabKind::Bar
                  : val == "clear"                ? TabKind::Clear
                                                  : TabKind::Left;
      const std::string leader = Attr(t, Ns::W, "leader").value_or("none");
      stop.Leader = leader == "dot" || leader == "middleDot" ? '.'
                    : leader == "hyphen"                     ? '-'
                    : leader == "underscore" || leader == "heavy" ? '_'
                                                                  : 0;
      p.Tabs.push_back(stop);
    }
  return p;
}

std::optional<Border> ReadBorder(const xmlNode *e) {
  if (!e)
    return std::nullopt;
  Border b;
  const std::string val = Attr(e, Ns::W, "val").value_or("single");
  if (val == "nil" || val == "none")
    return b; // Set, to none: it takes away a border from a lower layer
  if (val == "double" || val.find("Thin") != std::string::npos ||
      val.find("triple") != std::string::npos)
    b.Style = BorderStyle::Double;
  else if (val == "dotted")
    b.Style = BorderStyle::Dotted;
  else if (val.find("dash") != std::string::npos || val.find("Dash") != std::string::npos)
    b.Style = BorderStyle::Dashed;
  else if (val == "thick")
    b.Style = BorderStyle::Thick;
  else
    b.Style = BorderStyle::Single;
  // Eighths of a point; Word draws even the thinnest a quarter point wide.
  b.Width = std::clamp(static_cast<float>(Number(Attr(e, Ns::W, "sz")).value_or(4)) / 8.0f,
                       0.25f, 12.0f);
  if (b.Style == BorderStyle::Thick)
    b.Width = std::max(b.Width, 1.5f);
  b.Colour = Colour(Attr(e, Ns::W, "color")).value_or(0);
  b.Space = static_cast<float>(Number(Attr(e, Ns::W, "space")).value_or(0));
  return b;
}

BorderSet ReadBorders(const xmlNode *c) {
  BorderSet set;
  if (!c)
    return set;
  auto side = [&](const char *a, const char *b) {
    const xmlNode *e = Child(c, Ns::W, a);
    return ReadBorder(e ? e : (b ? Child(c, Ns::W, b) : nullptr));
  };
  set.Top = side("top", nullptr);
  set.Left = side("left", "start");
  set.Bottom = side("bottom", nullptr);
  set.Right = side("right", "end");
  set.InsideH = side("insideH", "between");
  set.InsideV = side("insideV", nullptr);
  return set;
}

Margins ReadMargins(const xmlNode *c) {
  Margins m;
  if (!c)
    return m;
  auto side = [&](const char *a, const char *b) -> std::optional<float> {
    const xmlNode *e = Child(c, Ns::W, a);
    if (!e && b)
      e = Child(c, Ns::W, b);
    if (!e)
      return std::nullopt;
    const std::string type = Attr(e, Ns::W, "type").value_or("dxa");
    if (type != "dxa")
      return 0.0f;
    return TwipsToPoints(Number(Attr(e, Ns::W, "w")).value_or(0));
  };
  m.Top = side("top", nullptr);
  m.Left = side("left", "start");
  m.Bottom = side("bottom", nullptr);
  m.Right = side("right", "end");
  return m;
}

// Colour changes DrawingML makes in HSL: luminance times lumMod plus
// lumOff.
static uint32_t ChangeLuminance(uint32_t rgb, double mod, double off) {
  double r = ((rgb >> 16) & 0xFF) / 255.0, g = ((rgb >> 8) & 0xFF) / 255.0,
         b = (rgb & 0xFF) / 255.0;
  const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
  double h = 0, sat = 0, l = (mx + mn) / 2;
  if (mx != mn) {
    const double d = mx - mn;
    sat = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == r)
      h = (g - b) / d + (g < b ? 6 : 0);
    else if (mx == g)
      h = (b - r) / d + 2;
    else
      h = (r - g) / d + 4;
    h /= 6;
  }
  l = std::clamp(l * mod + off, 0.0, 1.0);
  auto hue = [](double p, double q, double t) {
    if (t < 0)
      t += 1;
    if (t > 1)
      t -= 1;
    if (t < 1.0 / 6)
      return p + (q - p) * 6 * t;
    if (t < 0.5)
      return q;
    if (t < 2.0 / 3)
      return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
  };
  if (sat == 0) {
    r = g = b = l;
  } else {
    const double q = l < 0.5 ? l * (1 + sat) : l + sat - l * sat, p = 2 * l - q;
    r = hue(p, q, h + 1.0 / 3);
    g = hue(p, q, h);
    b = hue(p, q, h - 1.0 / 3);
  }
  auto byte = [](double v) { return static_cast<uint32_t>(std::lround(v * 255)); };
  return (byte(r) << 16) | (byte(g) << 8) | byte(b);
}

int32_t ReadColour(const xmlNode *parent, const Theme &theme) {
  if (!parent)
    return -1;
  for (const xmlNode *c = parent->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE || NamespaceOf(c) != Ns::A)
      continue;
    const std::string kind = reinterpret_cast<const char *>(c->name);
    std::optional<uint32_t> rgb;
    if (kind == "srgbClr") {
      rgb = Colour(Plain(c, "val"));
    } else if (kind == "sysClr") {
      rgb = Colour(Plain(c, "lastClr"));
      if (!rgb)
        rgb = Plain(c, "val").value_or("") == "window" ? 0xFFFFFFu : 0u;
    } else if (kind == "schemeClr") {
      std::string name = Plain(c, "val").value_or("");
      if (name == "tx1")
        name = "dk1";
      else if (name == "bg1")
        name = "lt1";
      else if (name == "tx2")
        name = "dk2";
      else if (name == "bg2")
        name = "lt2";
      auto it = theme.Colours.find(name);
      rgb = it != theme.Colours.end() ? it->second : 0x4472C4u;
    } else if (kind == "prstClr") {
      const std::string name = Plain(c, "val").value_or("black");
      rgb = name == "white" ? 0xFFFFFFu : name == "red" ? 0xFF0000u
            : name == "blue" ? 0x0000FFu : name == "green" ? 0x008000u
            : name == "yellow" ? 0xFFFF00u : name == "gray" ? 0x808080u : 0u;
    } else {
      continue;
    }
    if (!rgb)
      return -1;
    uint32_t v = *rgb;
    double mod = 1, off = 0;
    for (const xmlNode *m = c->children; m; m = m->next) {
      if (m->type != XML_ELEMENT_NODE)
        continue;
      const std::string name = reinterpret_cast<const char *>(m->name);
      const double amount = Real(Plain(m, "val")).value_or(100000) / 100000.0;
      if (name == "lumMod")
        mod = amount;
      else if (name == "lumOff")
        off = amount;
      else if (name == "tint" || name == "shade") {
        auto ch = [&](int shift) {
          const double x = ((v >> shift) & 0xFF);
          const double y = name == "tint" ? x * amount + 255 * (1 - amount) : x * amount;
          return static_cast<uint32_t>(std::clamp(std::lround(y), 0L, 255L)) << shift;
        };
        v = ch(16) | ch(8) | ch(0);
      }
    }
    if (mod != 1 || off != 0)
      v = ChangeLuminance(v, mod, off);
    return static_cast<int32_t>(v);
  }
  return -1;
}

Theme ReadTheme(const Package &package) {
  Theme theme;
  const std::string part = package.Related(package.MainPart(), "theme");
  auto bytes = part.empty() ? std::nullopt : package.Read(part);
  if (!bytes)
    return theme;
  xmlDoc *doc = Parse(*bytes);
  if (!doc)
    return theme;
  // a:theme/a:themeElements/a:fontScheme/a:majorFont/a:latin@typeface
  const xmlNode *root = xmlDocGetRootElement(doc);
  const xmlNode *scheme = Child(Child(root, Ns::A, "themeElements"), Ns::A, "fontScheme");
  auto face = [&](const char *which) -> std::optional<std::string> {
    auto f = Plain(Child(Child(scheme, Ns::A, which), Ns::A, "latin"), "typeface");
    return f && !f->empty() ? f : std::nullopt;
  };
  if (auto f = face("majorFont"))
    theme.Major = *f;
  if (auto f = face("minorFont"))
    theme.Minor = *f;
  const xmlNode *colours = Child(Child(root, Ns::A, "themeElements"), Ns::A, "clrScheme");
  for (const xmlNode *c = colours ? colours->children : nullptr; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE)
      continue;
    const int32_t rgb = ReadColour(c, theme);
    if (rgb >= 0)
      theme.Colours[reinterpret_cast<const char *>(c->name)] = static_cast<uint32_t>(rgb);
  }
  xmlFreeDoc(doc);
  return theme;
}

void Styles::Read(const Package &package, const Theme &theme) {
  // What a document with no styles at all looks like.
  m_DefaultRun.Font = "Times New Roman";
  m_DefaultRun.Size = 10.0f;
  const std::string part = package.Related(package.MainPart(), "styles");
  auto bytes = part.empty() ? std::nullopt : package.Read(part);
  if (!bytes)
    return;
  xmlDoc *doc = Parse(*bytes);
  if (!doc)
    return;
  const xmlNode *root = xmlDocGetRootElement(doc);
  if (const xmlNode *defaults = Child(root, Ns::W, "docDefaults")) {
    m_DefaultRun.Apply(ReadRunProps(
        Child(Child(defaults, Ns::W, "rPrDefault"), Ns::W, "rPr"), theme));
    m_DefaultPara.Apply(
        ReadParaProps(Child(Child(defaults, Ns::W, "pPrDefault"), Ns::W, "pPr")));
  }
  for (const xmlNode *s = Child(root, Ns::W, "style"); s; s = Next(s, Ns::W, "style")) {
    Style style;
    style.Id = Attr(s, Ns::W, "styleId").value_or("");
    if (style.Id.empty())
      continue;
    const std::string type = Attr(s, Ns::W, "type").value_or("paragraph");
    style.Type = type == "character" ? StyleType::Character
                 : type == "table"   ? StyleType::Table
                 : type == "numbering" ? StyleType::Numbering
                                       : StyleType::Paragraph;
    style.Name = ChildVal(s, "name").value_or(style.Id);
    style.BasedOn = ChildVal(s, "basedOn").value_or("");
    style.Para = ReadParaProps(Child(s, Ns::W, "pPr"));
    style.Para.Style.reset();
    style.Run = ReadRunProps(Child(s, Ns::W, "rPr"), theme);
    if (style.Type == StyleType::Table) {
      auto readFormat = [&](const xmlNode *e, TableFormat &f) {
        f.Run = ReadRunProps(Child(e, Ns::W, "rPr"), theme);
        f.Para = ReadParaProps(Child(e, Ns::W, "pPr"));
        f.Para.Style.reset();
        const xmlNode *tblPr = Child(e, Ns::W, "tblPr");
        const xmlNode *tcPr = Child(e, Ns::W, "tcPr");
        f.Borders = ReadBorders(Child(tblPr, Ns::W, "tblBorders"));
        f.Borders.Apply(ReadBorders(Child(tcPr, Ns::W, "tcBorders")));
        f.CellMargins = ReadMargins(Child(tblPr, Ns::W, "tblCellMar"));
        f.CellMargins.Apply(ReadMargins(Child(tcPr, Ns::W, "tcMar")));
        f.Shading = ReadShading(Child(tblPr, Ns::W, "shd"));
        if (auto cell = ReadShading(Child(tcPr, Ns::W, "shd")))
          f.Shading = cell;
      };
      readFormat(s, style.Table);
      const xmlNode *tblPr = Child(s, Ns::W, "tblPr");
      if (auto n = Number(ChildVal(tblPr, "tblStyleRowBandSize")); n && *n > 0)
        style.RowBand = static_cast<int>(*n);
      if (auto n = Number(ChildVal(tblPr, "tblStyleColBandSize")); n && *n > 0)
        style.ColumnBand = static_cast<int>(*n);
      for (const xmlNode *part = Child(s, Ns::W, "tblStylePr"); part;
           part = Next(part, Ns::W, "tblStylePr")) {
        TableFormat f;
        readFormat(part, f);
        style.Parts[Attr(part, Ns::W, "type").value_or("")] = f;
      }
    }
    auto isDefault = Attr(s, Ns::W, "default");
    if (style.Type == StyleType::Paragraph && isDefault && IsTrue(*isDefault))
      m_DefaultParagraph = style.Id;
    if (style.Type == StyleType::Table && isDefault && IsTrue(*isDefault))
      m_DefaultTable = style.Id;
    m_Styles[style.Id] = std::move(style);
  }
  xmlFreeDoc(doc);
}

const Style *Styles::Find(const std::string &id) const {
  auto it = m_Styles.find(id);
  return it == m_Styles.end() ? nullptr : &it->second;
}

const Styles::Resolved &Styles::Resolve(const std::string &id, int depth) const {
  auto it = m_Resolved.find(id);
  if (it != m_Resolved.end())
    return it->second;
  const Style *style = Find(id);
  // A style based on itself, through others, stops somewhere.
  if (!style || depth > 32)
    return m_Nothing;
  Resolved r;
  if (!style->BasedOn.empty() && style->BasedOn != id) {
    const Resolved &base = Resolve(style->BasedOn, depth + 1);
    r = base;
  }
  r.Para.Apply(style->Para);
  r.Run.Apply(style->Run);
  return m_Resolved[id] = std::move(r);
}

const ParaProps &Styles::ParaOf(const std::string &id) const { return Resolve(id).Para; }
const RunProps &Styles::RunOf(const std::string &id) const { return Resolve(id).Run; }

const TableStyle &Styles::TableOf(const std::string &requested) const {
  const std::string id = requested.empty() ? m_DefaultTable : requested;
  auto it = m_Tables.find(id);
  if (it != m_Tables.end())
    return it->second;
  // Built up from the style it's based on; a loop of them stops.
  std::vector<const Style *> chain;
  for (const Style *st = Find(id); st && chain.size() < 32; st = Find(st->BasedOn)) {
    if (std::find(chain.begin(), chain.end(), st) != chain.end())
      break;
    chain.push_back(st);
  }
  if (chain.empty())
    return m_NoTable;
  TableStyle t;
  for (auto c = chain.rbegin(); c != chain.rend(); ++c) {
    const Style &st = **c;
    t.Whole.Apply(st.Table);
    for (const auto &[name, format] : st.Parts)
      t.Parts[name].Apply(format);
    if (st.RowBand)
      t.RowBand = *st.RowBand;
    if (st.ColumnBand)
      t.ColumnBand = *st.ColumnBand;
  }
  return m_Tables[id] = std::move(t);
}

} // namespace DOCX
