#include "PPTX/Geometry.h"

#include "DOCX/Xml.h"

#include <cairo.h>
#include <libxml/parser.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>

namespace PPTX {

namespace {

#include "PPTX/PresetShapes.inc"

const char *NameOf(const xmlNode *n) { return reinterpret_cast<const char *>(n->name); }

bool Named(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && std::strcmp(NameOf(n), name) == 0;
}

const xmlNode *FirstNamed(const xmlNode *n, const char *name) {
  for (const xmlNode *c = n ? n->children : nullptr; c; c = c->next)
    if (Named(c, name))
      return c;
  return nullptr;
}

std::string Attribute(const xmlNode *n, const char *name) {
  xmlChar *v = xmlGetProp(n, reinterpret_cast<const xmlChar *>(name));
  if (!v)
    return {};
  std::string out = reinterpret_cast<const char *>(v);
  xmlFree(v);
  return out;
}

// The presets, parsed once, by name.
const std::map<std::string, const xmlNode *> &Presets() {
  static std::map<std::string, const xmlNode *> presets;
  // Their document, freed when the library is unloaded.
  static std::unique_ptr<xmlDoc, void (*)(xmlDoc *)> kept(nullptr, xmlFreeDoc);
  static std::once_flag once;
  std::call_once(once, [] {
    std::string xml;
    for (const char *piece : PresetShapeXml)
      xml += piece;
    xmlDoc *doc = xmlReadMemory(xml.data(), static_cast<int>(xml.size()), "presets.xml", nullptr,
                                XML_PARSE_NONET | XML_PARSE_NOBLANKS);
    if (!doc)
      return;
    kept.reset(doc); // The shapes point into it
    for (const xmlNode *c = xmlDocGetRootElement(doc)->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        presets[NameOf(c)] = c;
  });
  return presets;
}

constexpr double Pi = 3.14159265358979323846;
// DrawingML angles are 60000ths of a degree.
double ToRadians(double angle) { return angle / 60000.0 * Pi / 180.0; }
double FromRadians(double r) { return r * 180.0 / Pi * 60000.0; }

// Guides: named values worked out in order from the box's size, the
// adjustments and the guides before them.
class Guides {
public:
  Guides(double w, double h) {
    const double ss = std::min(w, h), ls = std::max(w, h);
    m_Values = {{"l", 0},       {"t", 0},       {"r", w},          {"b", h},          {"w", w},
                {"h", h},       {"hc", w / 2},  {"vc", h / 2},     {"ss", ss},        {"ls", ls},
                {"cd2", 10800000}, {"cd4", 5400000}, {"cd8", 2700000}, {"3cd4", 16200000},
                {"3cd8", 8100000}, {"5cd8", 13500000}, {"7cd8", 18900000}};
    for (int n : {2, 3, 4, 5, 6, 8, 10, 12, 16, 32}) {
      m_Values["wd" + std::to_string(n)] = w / n;
      m_Values["hd" + std::to_string(n)] = h / n;
      m_Values["ssd" + std::to_string(n)] = ss / n;
    }
  }

  double Get(const std::string &token) const {
    if (auto it = m_Values.find(token); it != m_Values.end())
      return it->second;
    char *end = nullptr;
    const double v = std::strtod(token.c_str(), &end);
    return end && *end == '\0' ? v : 0.0;
  }

  void Set(const std::string &name, double value) { m_Values[name] = value; }
  bool Has(const std::string &name) const { return m_Values.count(name) != 0; }

  double Evaluate(const std::string &formula) const {
    std::vector<std::string> t;
    size_t i = 0;
    while (i < formula.size()) {
      while (i < formula.size() && formula[i] == ' ')
        ++i;
      size_t j = i;
      while (j < formula.size() && formula[j] != ' ')
        ++j;
      if (j > i)
        t.push_back(formula.substr(i, j - i));
      i = j;
    }
    if (t.empty())
      return 0;
    auto a = [&](size_t k) { return k < t.size() ? Get(t[k]) : 0.0; };
    const std::string &op = t[0];
    const double x = a(1), y = a(2), z = a(3);
    if (op == "val")
      return x;
    if (op == "*/")
      return z == 0 ? 0 : x * y / z;
    if (op == "+-")
      return x + y - z;
    if (op == "+/")
      return z == 0 ? 0 : (x + y) / z;
    if (op == "?:")
      return x > 0 ? y : z;
    if (op == "abs")
      return std::fabs(x);
    if (op == "at2")
      return FromRadians(std::atan2(y, x));
    if (op == "cat2")
      return x * std::cos(std::atan2(z, y));
    if (op == "sat2")
      return x * std::sin(std::atan2(z, y));
    if (op == "cos")
      return x * std::cos(ToRadians(y));
    if (op == "sin")
      return x * std::sin(ToRadians(y));
    if (op == "tan")
      return x * std::tan(ToRadians(y));
    if (op == "max")
      return std::max(x, y);
    if (op == "min")
      return std::min(x, y);
    if (op == "mod")
      return std::sqrt(x * x + y * y + z * z);
    if (op == "pin")
      return y < x ? x : y > z ? z : y;
    if (op == "sqrt")
      return x < 0 ? 0 : std::sqrt(x);
    return 0;
  }

  // An a:avLst or a:gdLst: each a:gd's value set in order.
  void Read(const xmlNode *list, bool onlyNew) {
    for (const xmlNode *gd = list ? list->children : nullptr; gd; gd = gd->next) {
      if (!Named(gd, "gd"))
        continue;
      const std::string name = Attribute(gd, "name");
      if (name.empty() || (onlyNew && Has(name)))
        continue;
      Set(name, Evaluate(Attribute(gd, "fmla")));
    }
  }

private:
  std::map<std::string, double> m_Values;
};

// The arc from the current point: on an ellipse of radii wr, hr, from
// angle start through sweep (DrawingML angles), as curves.
void Arc(Outline::Path &path, double &x, double &y, double wr, double hr, double start, double sweep) {
  if (wr <= 0 || hr <= 0) {
    return;
  }
  // DrawingML's angles are where the point is seen from the centre; on an
  // ellipse that's a different angle of its parameter.
  auto param = [&](double a) {
    const double r = ToRadians(a);
    return std::atan2(wr * std::sin(r), hr * std::cos(r));
  };
  const double t1 = param(start);
  double delta;
  if (std::fabs(sweep) >= 21600000) {
    delta = sweep > 0 ? 2 * Pi : -2 * Pi;
  } else {
    delta = param(start + sweep) - t1;
    // Normalise into the way of the sweep, wrapping round once at most.
    while (sweep > 0 && delta < 0)
      delta += 2 * Pi;
    while (sweep < 0 && delta > 0)
      delta -= 2 * Pi;
    if (sweep > 0 && delta > 2 * Pi)
      delta -= 2 * Pi;
    if (sweep < 0 && delta < -2 * Pi)
      delta += 2 * Pi;
  }
  const double cx = x - wr * std::cos(t1), cy = y - hr * std::sin(t1);
  const int pieces = std::max(1, static_cast<int>(std::ceil(std::fabs(delta) / (Pi / 2) - 1e-9)));
  const double step = delta / pieces;
  double a = t1;
  for (int i = 0; i < pieces; ++i) {
    const double b = a + step;
    const double k = 4.0 / 3.0 * std::tan((b - a) / 4);
    Outline::Segment s;
    s.Type = Outline::Segment::Curve;
    s.X[0] = cx + wr * (std::cos(a) - k * std::sin(a));
    s.Y[0] = cy + hr * (std::sin(a) + k * std::cos(a));
    s.X[1] = cx + wr * (std::cos(b) + k * std::sin(b));
    s.Y[1] = cy + hr * (std::sin(b) - k * std::cos(b));
    s.X[2] = cx + wr * std::cos(b);
    s.Y[2] = cy + hr * std::sin(b);
    path.Segments.push_back(s);
    a = b;
  }
  x = cx + wr * std::cos(t1 + delta);
  y = cy + hr * std::sin(t1 + delta);
}

// A geometry (a preset's definition, or an a:custGeom) worked out.
void Build(const xmlNode *geometry, const xmlNode *adjustments, double w, double h, Outline &out) {
  Guides guides(w, h);
  // The shape's own adjustments first, then the definition's for those it
  // doesn't set, then the guides.
  guides.Read(adjustments, false);
  guides.Read(FirstNamed(geometry, "avLst"), true);
  guides.Read(FirstNamed(geometry, "gdLst"), false);

  if (const xmlNode *rect = FirstNamed(geometry, "rect")) {
    out.TextL = guides.Get(Attribute(rect, "l"));
    out.TextT = guides.Get(Attribute(rect, "t"));
    out.TextR = guides.Get(Attribute(rect, "r"));
    out.TextB = guides.Get(Attribute(rect, "b"));
  } else {
    out.TextL = 0, out.TextT = 0, out.TextR = w, out.TextB = h;
  }

  const xmlNode *list = FirstNamed(geometry, "pathLst");
  for (const xmlNode *p = list ? list->children : nullptr; p; p = p->next) {
    if (!Named(p, "path"))
      continue;
    Outline::Path path;
    const std::string fill = Attribute(p, "fill");
    path.Fill = fill == "none"          ? Outline::Path::None
                : fill == "lighten"     ? Outline::Path::Lighten
                : fill == "lightenLess" ? Outline::Path::LightenLess
                : fill == "darken"      ? Outline::Path::Darken
                : fill == "darkenLess"  ? Outline::Path::DarkenLess
                                        : Outline::Path::Normal;
    const std::string stroke = Attribute(p, "stroke");
    path.Stroke = !(stroke == "0" || stroke == "false");
    const double pw = std::atof(Attribute(p, "w").c_str()), ph = std::atof(Attribute(p, "h").c_str());
    const double sx = pw > 0 ? w / pw : 1, sy = ph > 0 ? h / ph : 1;
    auto point = [&](const xmlNode *pt, double &px, double &py) {
      px = guides.Get(Attribute(pt, "x")) * sx;
      py = guides.Get(Attribute(pt, "y")) * sy;
    };
    double x = 0, y = 0;
    bool closed = false;
    for (const xmlNode *c = p->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE)
        continue;
      Outline::Segment s;
      if (Named(c, "moveTo") || Named(c, "lnTo")) {
        s.Type = Named(c, "moveTo") ? Outline::Segment::Move : Outline::Segment::Line;
        point(FirstNamed(c, "pt"), s.X[0], s.Y[0]);
        x = s.X[0], y = s.Y[0];
        path.Segments.push_back(s);
      } else if (Named(c, "cubicBezTo") || Named(c, "quadBezTo")) {
        std::vector<const xmlNode *> pts;
        for (const xmlNode *pt = c->children; pt; pt = pt->next)
          if (Named(pt, "pt"))
            pts.push_back(pt);
        s.Type = Outline::Segment::Curve;
        if (Named(c, "cubicBezTo") && pts.size() >= 3) {
          for (int k = 0; k < 3; ++k)
            point(pts[k], s.X[k], s.Y[k]);
        } else if (pts.size() >= 2) {
          // A quadratic as a cubic: control points two thirds of the way.
          double qx, qy, ex, ey;
          point(pts[0], qx, qy);
          point(pts[1], ex, ey);
          s.X[0] = x + 2.0 / 3 * (qx - x), s.Y[0] = y + 2.0 / 3 * (qy - y);
          s.X[1] = ex + 2.0 / 3 * (qx - ex), s.Y[1] = ey + 2.0 / 3 * (qy - ey);
          s.X[2] = ex, s.Y[2] = ey;
        } else {
          continue;
        }
        x = s.X[2], y = s.Y[2];
        path.Segments.push_back(s);
      } else if (Named(c, "arcTo")) {
        Arc(path, x, y, guides.Get(Attribute(c, "wR")) * sx, guides.Get(Attribute(c, "hR")) * sy,
            guides.Get(Attribute(c, "stAng")), guides.Get(Attribute(c, "swAng")));
      } else if (Named(c, "close")) {
        s.Type = Outline::Segment::Close;
        path.Segments.push_back(s);
        closed = true;
      }
    }
    if (!closed && path.Stroke)
      out.Open = true;
    out.Paths.push_back(std::move(path));
  }
}

} // namespace

bool PresetOutline(const std::string &name, const xmlNode *adjustments, double w, double h, Outline &out) {
  out = {};
  const auto &presets = Presets();
  auto it = presets.find(name);
  if (it == presets.end())
    return false;
  Build(it->second, adjustments, w, h, out);
  return !out.Paths.empty();
}

bool CustomOutline(const xmlNode *custGeom, double w, double h, Outline &out) {
  out = {};
  if (!custGeom)
    return false;
  Build(custGeom, nullptr, w, h, out);
  return !out.Paths.empty();
}

void RectOutline(double w, double h, Outline &out) {
  out = {};
  Outline::Path p;
  auto add = [&](Outline::Segment::Kind k, double x, double y) {
    Outline::Segment s;
    s.Type = k;
    s.X[0] = x, s.Y[0] = y;
    p.Segments.push_back(s);
  };
  add(Outline::Segment::Move, 0, 0);
  add(Outline::Segment::Line, w, 0);
  add(Outline::Segment::Line, w, h);
  add(Outline::Segment::Line, 0, h);
  add(Outline::Segment::Close, 0, 0);
  out.Paths.push_back(std::move(p));
  out.TextL = 0, out.TextT = 0, out.TextR = w, out.TextB = h;
}

void AddPath(cairo_t *cr, const Outline::Path &path) {
  for (const Outline::Segment &s : path.Segments) {
    switch (s.Type) {
    case Outline::Segment::Move:
      cairo_move_to(cr, s.X[0], s.Y[0]);
      break;
    case Outline::Segment::Line:
      if (!cairo_has_current_point(cr))
        cairo_move_to(cr, s.X[0], s.Y[0]);
      else
        cairo_line_to(cr, s.X[0], s.Y[0]);
      break;
    case Outline::Segment::Curve:
      if (!cairo_has_current_point(cr))
        cairo_move_to(cr, s.X[0], s.Y[0]);
      cairo_curve_to(cr, s.X[0], s.Y[0], s.X[1], s.Y[1], s.X[2], s.Y[2]);
      break;
    case Outline::Segment::Close:
      cairo_close_path(cr);
      break;
    }
  }
}

} // namespace PPTX
