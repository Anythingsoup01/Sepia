#include "PPTX/Drawing.h"

#include "DOCX/Xml.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PPTX {

using DOCX::Child;
using DOCX::Ns;

uint32_t Rgba::Hex() const {
  auto c = [](double v) { return static_cast<uint32_t>(std::clamp(std::lround(v * 255), 0L, 255L)); };
  return (c(R) << 16) | (c(G) << 8) | c(B);
}

std::optional<long> Long(const xmlNode *node, const char *name) {
  if (!node)
    return std::nullopt;
  return DOCX::Number(DOCX::Plain(node, name));
}

std::optional<std::string> Text(const xmlNode *node, const char *name) {
  return node ? DOCX::Plain(node, name) : std::nullopt;
}

bool Flag(const xmlNode *node, const char *name, bool fallback) {
  auto v = Text(node, name);
  return v ? DOCX::IsTrue(*v) : fallback;
}

static const char *NameOf(const xmlNode *n) { return reinterpret_cast<const char *>(n->name); }

static bool IsA(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::A, name); }

// ---------------------------------------------------------------------------
// Colours

namespace {

struct Hsl {
  double H = 0, S = 0, L = 0; // 0..1 each (H as a share of a turn)
};

Hsl ToHsl(const Rgba &c) {
  const double mx = std::max({c.R, c.G, c.B}), mn = std::min({c.R, c.G, c.B});
  Hsl out;
  out.L = (mx + mn) / 2;
  if (mx == mn)
    return out;
  const double d = mx - mn;
  out.S = out.L > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
  if (mx == c.R)
    out.H = (c.G - c.B) / d + (c.G < c.B ? 6 : 0);
  else if (mx == c.G)
    out.H = (c.B - c.R) / d + 2;
  else
    out.H = (c.R - c.G) / d + 4;
  out.H /= 6;
  return out;
}

double HueToRgb(double p, double q, double t) {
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
}

Rgba FromHsl(const Hsl &h, double alpha) {
  if (h.S <= 0)
    return {h.L, h.L, h.L, alpha};
  const double q = h.L < 0.5 ? h.L * (1 + h.S) : h.L + h.S - h.L * h.S;
  const double p = 2 * h.L - q;
  return {HueToRgb(p, q, h.H + 1.0 / 3), HueToRgb(p, q, h.H), HueToRgb(p, q, h.H - 1.0 / 3), alpha};
}

// sRGB and linear light, for tint and shade, which work in linear light.
double ToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double FromLinear(double v) {
  v = std::clamp(v, 0.0, 1.0);
  return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
}

const struct {
  const char *Name;
  uint32_t Rgb;
} Presets[] = {
    {"black", 0x000000},     {"white", 0xFFFFFF},    {"red", 0xFF0000},       {"green", 0x008000},
    {"blue", 0x0000FF},      {"yellow", 0xFFFF00},   {"cyan", 0x00FFFF},      {"magenta", 0xFF00FF},
    {"gray", 0x808080},      {"grey", 0x808080},     {"darkGray", 0xA9A9A9},  {"lightGray", 0xD3D3D3},
    {"orange", 0xFFA500},    {"purple", 0x800080},   {"navy", 0x000080},      {"maroon", 0x800000},
    {"olive", 0x808000},     {"teal", 0x008080},     {"silver", 0xC0C0C0},    {"lime", 0x00FF00},
    {"darkBlue", 0x00008B},  {"darkRed", 0x8B0000},  {"darkGreen", 0x006400}, {"gold", 0xFFD700},
    {"pink", 0xFFC0CB},      {"brown", 0xA52A2A},    {"ltGray", 0xD3D3D3},    {"dkGray", 0xA9A9A9},
};

} // namespace

std::optional<Rgba> ReadColour(const xmlNode *parent, const ColourContext &context) {
  if (!parent)
    return std::nullopt;
  for (const xmlNode *c = parent->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE || DOCX::NamespaceOf(c) != Ns::A)
      continue;
    const std::string kind = NameOf(c);
    std::optional<Rgba> base;
    if (kind == "srgbClr") {
      if (auto rgb = DOCX::Colour(Text(c, "val")))
        base = Rgba::FromHex(*rgb);
    } else if (kind == "scrgbClr") {
      base = Rgba{FromLinear(Long(c, "r").value_or(0) / 100000.0), FromLinear(Long(c, "g").value_or(0) / 100000.0),
                  FromLinear(Long(c, "b").value_or(0) / 100000.0), 1};
    } else if (kind == "sysClr") {
      auto rgb = DOCX::Colour(Text(c, "lastClr"));
      base = Rgba::FromHex(rgb ? *rgb : Text(c, "val").value_or("") == "window" ? 0xFFFFFF : 0);
    } else if (kind == "schemeClr") {
      std::string name = Text(c, "val").value_or("");
      if (name == "phClr") {
        base = context.Placeholder ? *context.Placeholder : Rgba{};
      } else {
        if (auto it = context.Map.find(name); it != context.Map.end())
          name = it->second;
        else if (name == "bg1")
          name = "lt1";
        else if (name == "tx1")
          name = "dk1";
        else if (name == "bg2")
          name = "lt2";
        else if (name == "tx2")
          name = "dk2";
        if (context.Palette)
          if (auto it = context.Palette->Colours.find(name); it != context.Palette->Colours.end())
            base = Rgba::FromHex(it->second);
        if (!base)
          base = Rgba::FromHex(name.rfind("lt", 0) == 0 ? 0xFFFFFF : name.rfind("accent", 0) == 0 ? 0x4472C4 : 0);
      }
    } else if (kind == "prstClr") {
      const std::string name = Text(c, "val").value_or("black");
      uint32_t rgb = 0;
      for (const auto &p : Presets)
        if (name == p.Name)
          rgb = p.Rgb;
      base = Rgba::FromHex(rgb);
    } else if (kind == "hslClr") {
      Hsl h{Long(c, "hue").value_or(0) / 21600000.0, Long(c, "sat").value_or(0) / 100000.0,
            Long(c, "lum").value_or(0) / 100000.0};
      base = FromHsl(h, 1);
    } else {
      continue;
    }
    if (!base)
      return std::nullopt;
    Rgba v = *base;
    // The changes, in order.
    for (const xmlNode *m = c->children; m; m = m->next) {
      if (m->type != XML_ELEMENT_NODE)
        continue;
      const std::string name = NameOf(m);
      const double amount = Long(m, "val").value_or(0) / 100000.0;
      if (name == "alpha") {
        v.A = amount;
      } else if (name == "alphaMod") {
        v.A *= amount;
      } else if (name == "alphaOff") {
        v.A = std::clamp(v.A + amount, 0.0, 1.0);
      } else if (name == "lumMod" || name == "lumOff" || name == "satMod" || name == "satOff" ||
                 name == "hueMod" || name == "hueOff" || name == "lum" || name == "sat" || name == "hue") {
        Hsl h = ToHsl(v);
        if (name == "lumMod")
          h.L *= amount;
        else if (name == "lumOff")
          h.L += amount;
        else if (name == "lum")
          h.L = amount;
        else if (name == "satMod")
          h.S *= amount;
        else if (name == "satOff")
          h.S += amount;
        else if (name == "sat")
          h.S = amount;
        else if (name == "hueMod")
          h.H *= amount;
        else if (name == "hueOff")
          h.H += Long(m, "val").value_or(0) / 21600000.0;
        else if (name == "hue")
          h.H = Long(m, "val").value_or(0) / 21600000.0;
        h.L = std::clamp(h.L, 0.0, 1.0);
        h.S = std::clamp(h.S, 0.0, 1.0);
        h.H -= std::floor(h.H);
        v = FromHsl(h, v.A);
      } else if (name == "tint") {
        auto t = [&](double x) { return FromLinear(ToLinear(x) * amount + (1 - amount)); };
        v = {t(v.R), t(v.G), t(v.B), v.A};
      } else if (name == "shade") {
        auto s = [&](double x) { return FromLinear(ToLinear(x) * amount); };
        v = {s(v.R), s(v.G), s(v.B), v.A};
      } else if (name == "comp") {
        Hsl h = ToHsl(v);
        h.H += 0.5;
        h.H -= std::floor(h.H);
        v = FromHsl(h, v.A);
      } else if (name == "inv") {
        v = {1 - v.R, 1 - v.G, 1 - v.B, v.A};
      } else if (name == "gray") {
        const double g = 0.3 * v.R + 0.59 * v.G + 0.11 * v.B;
        v = {g, g, g, v.A};
      } else if (name == "red" || name == "green" || name == "blue") {
        double &ch = name == "red" ? v.R : name == "green" ? v.G : v.B;
        ch = FromLinear(amount);
      } else if (name == "redMod" || name == "greenMod" || name == "blueMod") {
        double &ch = name == "redMod" ? v.R : name == "greenMod" ? v.G : v.B;
        ch = FromLinear(ToLinear(ch) * amount);
      } else if (name == "redOff" || name == "greenOff" || name == "blueOff") {
        double &ch = name == "redOff" ? v.R : name == "greenOff" ? v.G : v.B;
        ch = FromLinear(ToLinear(ch) + amount);
      }
    }
    v.R = std::clamp(v.R, 0.0, 1.0);
    v.G = std::clamp(v.G, 0.0, 1.0);
    v.B = std::clamp(v.B, 0.0, 1.0);
    return v;
  }
  return std::nullopt;
}

// ---------------------------------------------------------------------------
// Fills

Fill ReadFillElement(const xmlNode *f, const ColourContext &context, const DOCX::Relationships &rels) {
  Fill out;
  if (!f)
    return out;
  if (IsA(f, "noFill")) {
    out.Type = Fill::None;
  } else if (IsA(f, "solidFill")) {
    out.Type = Fill::Solid;
    out.Colour = ReadColour(f, context).value_or(Rgba{});
  } else if (IsA(f, "gradFill")) {
    out.Type = Fill::Gradient;
    for (const xmlNode *gs = Child(Child(f, Ns::A, "gsLst"), Ns::A, "gs"); gs; gs = DOCX::Next(gs, Ns::A, "gs"))
      out.Stops.push_back({Long(gs, "pos").value_or(0) / 100000.0, ReadColour(gs, context).value_or(Rgba{})});
    std::sort(out.Stops.begin(), out.Stops.end(),
              [](const GradientStop &a, const GradientStop &b) { return a.At < b.At; });
    if (const xmlNode *lin = Child(f, Ns::A, "lin"))
      out.Angle = Degrees(Long(lin, "ang").value_or(0));
    if (const xmlNode *path = Child(f, Ns::A, "path")) {
      out.Radial = true;
      if (const xmlNode *to = Child(path, Ns::A, "fillToRect")) {
        const double l = Long(to, "l").value_or(0) / 100000.0, t = Long(to, "t").value_or(0) / 100000.0;
        const double r = Long(to, "r").value_or(0) / 100000.0, b = Long(to, "b").value_or(0) / 100000.0;
        out.FocusX = (l + (1 - r)) / 2;
        out.FocusY = (t + (1 - b)) / 2;
      }
    }
    if (out.Stops.empty())
      out.Type = Fill::None;
  } else if (IsA(f, "blipFill") || DOCX::Is(f, Ns::P, "blipFill")) {
    out.Type = Fill::Picture;
    const xmlNode *blip = Child(f, Ns::A, "blip");
    if (auto id = DOCX::Attr(blip, Ns::R, "embed"))
      if (auto it = rels.find(*id); it != rels.end() && !it->second.External)
        out.PicturePart = it->second.Target;
    for (const xmlNode *m = blip ? blip->children : nullptr; m; m = m->next)
      if (IsA(m, "alphaModFix"))
        out.PictureAlpha = Long(m, "amt").value_or(100000) / 100000.0;
    if (const xmlNode *src = Child(f, Ns::A, "srcRect")) {
      out.CropL = Long(src, "l").value_or(0) / 100000.0;
      out.CropT = Long(src, "t").value_or(0) / 100000.0;
      out.CropR = Long(src, "r").value_or(0) / 100000.0;
      out.CropB = Long(src, "b").value_or(0) / 100000.0;
    }
    out.Tile = Child(f, Ns::A, "tile") != nullptr;
    if (out.PicturePart.empty())
      out.Type = Fill::None;
  } else if (IsA(f, "pattFill")) {
    out.Type = Fill::Pattern;
    out.Colour = ReadColour(Child(f, Ns::A, "fgClr"), context).value_or(Rgba{});
    out.Back = ReadColour(Child(f, Ns::A, "bgClr"), context).value_or(Rgba{1, 1, 1, 1});
  } else if (IsA(f, "grpFill")) {
    out.Type = Fill::Group;
  }
  return out;
}

Fill ReadFill(const xmlNode *props, const ColourContext &context, const DOCX::Relationships &rels) {
  if (!props)
    return {};
  for (const xmlNode *c = props->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE)
      continue;
    if (IsA(c, "noFill") || IsA(c, "solidFill") || IsA(c, "gradFill") || IsA(c, "blipFill") ||
        IsA(c, "pattFill") || IsA(c, "grpFill"))
      return ReadFillElement(c, context, rels);
  }
  return {};
}

// ---------------------------------------------------------------------------
// Lines

void ReadLine(const xmlNode *ln, const ColourContext &context, Line &line) {
  if (!ln)
    return;
  line.Has = true;
  if (auto w = Long(ln, "w"))
    line.Width = Emu(*w);
  if (auto cap = Text(ln, "cap"))
    line.Cap = *cap == "rnd" ? 'r' : *cap == "sq" ? 's' : 'f';
  static const DOCX::Relationships none;
  for (const xmlNode *c = ln->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE || DOCX::NamespaceOf(c) != Ns::A)
      continue;
    const std::string name = NameOf(c);
    if (name == "noFill" || name == "solidFill" || name == "pattFill") {
      line.Paint = ReadFillElement(c, context, none);
    } else if (name == "gradFill") {
      // A line of one colour: the gradient's first.
      Fill g = ReadFillElement(c, context, none);
      line.Paint.Type = g.Stops.empty() ? Fill::None : Fill::Solid;
      if (!g.Stops.empty())
        line.Paint.Colour = g.Stops.front().Colour;
    } else if (name == "prstDash") {
      const std::string dash = Text(c, "val").value_or("solid");
      static const struct {
        const char *Name;
        std::vector<double> Pattern;
      } dashes[] = {
          {"solid", {}},           {"dot", {1, 1}},          {"dash", {4, 3}},
          {"lgDash", {8, 3}},      {"dashDot", {4, 3, 1, 3}}, {"lgDashDot", {8, 3, 1, 3}},
          {"lgDashDotDot", {8, 3, 1, 3, 1, 3}}, {"sysDash", {3, 1}}, {"sysDot", {1, 1}},
          {"sysDashDot", {3, 1, 1, 1}}, {"sysDashDotDot", {3, 1, 1, 1, 1, 1}},
      };
      line.Dashes.clear();
      for (const auto &d : dashes)
        if (dash == d.Name)
          line.Dashes = d.Pattern;
    } else if (name == "custDash") {
      line.Dashes.clear();
      for (const xmlNode *ds = Child(c, Ns::A, "ds"); ds; ds = DOCX::Next(ds, Ns::A, "ds")) {
        line.Dashes.push_back(Long(ds, "d").value_or(100000) / 100000.0);
        line.Dashes.push_back(Long(ds, "sp").value_or(100000) / 100000.0);
      }
    } else if (name == "round") {
      line.Join = 'r';
    } else if (name == "bevel") {
      line.Join = 'b';
    } else if (name == "miter") {
      line.Join = 'm';
    } else if (name == "headEnd" || name == "tailEnd") {
      LineEnd &end = name == "headEnd" ? line.Head : line.Tail;
      end.Kind = Text(c, "type").value_or("none");
      if (end.Kind == "none")
        end.Kind.clear();
      end.Width = Text(c, "w").value_or("med")[0];
      end.Length = Text(c, "len").value_or("med")[0];
      if (end.Width == 'l' && Text(c, "w").value_or("") == "lg")
        end.Width = 'l';
    }
  }
}

// ---------------------------------------------------------------------------
// The theme's styles

static const xmlNode *Nth(const std::vector<const xmlNode *> &list, int index) {
  return index >= 1 && static_cast<size_t>(index) <= list.size() ? list[index - 1] : nullptr;
}

Fill ThemeFill(const Theme &theme, int index, const ColourContext &context, const DOCX::Relationships &rels) {
  const xmlNode *f = index >= 1001 ? Nth(theme.Backgrounds, index - 1000) : Nth(theme.Fills, index);
  if (index == 0 || index == 1000) {
    Fill none;
    none.Type = Fill::None;
    return none;
  }
  return ReadFillElement(f, context, rels);
}

Line ThemeLine(const Theme &theme, int index, const ColourContext &context) {
  Line line;
  if (const xmlNode *ln = Nth(theme.Lines, index))
    ReadLine(ln, context, line);
  else
    line.Paint.Type = Fill::None;
  return line;
}

} // namespace PPTX
