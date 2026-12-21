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

void ParaProps::Apply(const ParaProps &o) {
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

static std::optional<int32_t> ReadShading(const xmlNode *shd) {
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
    auto isDefault = Attr(s, Ns::W, "default");
    if (style.Type == StyleType::Paragraph && isDefault && IsTrue(*isDefault))
      m_DefaultParagraph = style.Id;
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

} // namespace DOCX
