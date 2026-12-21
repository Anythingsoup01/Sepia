#include "PDF/PDFAnnotations.h"
#include "PDF/PDFGeometry.h"

#include "DocumentCore/AnnotationShapes.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QUtil.hh>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace PDF::Annotations {

using DocumentCore::Annotation;
using DocumentCore::AnnotationType;

// A note's icon on the page, in points, as most PDF software makes them.
static constexpr double NoteSize = 20.0;
// Annotation flags (PDF 32000, 12.5.3).
static constexpr int FlagPrint = 4, FlagNoZoom = 8, FlagNoRotate = 16;

// Keys of an annotation read from a PDF that are kept as they were. The rest
// are written fresh (position, colour, text, appearance) or dropped (links
// to its page, popup and replies, which are made anew or not kept).
static const char *const KeptKeys[] = {
    "/T",     "/M",  "/NM",   "/CreationDate", "/Subj",
    "/F",     "/CA", "/Name", "/StructParent", "/Open",
};

// ---------------------------------------------------------------------------
// Colours

static uint32_t ReadColor(QPDFObjectHandle c) {
  auto channel = [](double v) {
    return static_cast<uint32_t>(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5);
  };
  std::vector<double> v;
  if (c.isArray())
    for (QPDFObjectHandle item : c.aitems())
      if (item.isNumber())
        v.push_back(item.getNumericValue());
  double r = 1.0, g = 0.88, b = 0.4; // Yellow, if there's none
  if (v.size() == 1)
    r = g = b = v[0];
  else if (v.size() == 3)
    r = v[0], g = v[1], b = v[2];
  else if (v.size() == 4) // CMYK
    r = (1 - v[0]) * (1 - v[3]), g = (1 - v[1]) * (1 - v[3]),
    b = (1 - v[2]) * (1 - v[3]);
  return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

static void ColorComponents(uint32_t rgb, double out[3]) {
  out[0] = ((rgb >> 16) & 0xFF) / 255.0;
  out[1] = ((rgb >> 8) & 0xFF) / 255.0;
  out[2] = (rgb & 0xFF) / 255.0;
}

static std::string Number(double v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.3f", v);
  // Trim trailing zeros: 12.500 -> 12.5, 3.000 -> 3
  std::string s = buffer;
  s.erase(s.find_last_not_of('0') + 1);
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  return s == "-0" ? "0" : s;
}

// ---------------------------------------------------------------------------
// Reading

static std::string Subtype(QPDFObjectHandle annotation) {
  QPDFObjectHandle subtype = annotation.getKey("/Subtype");
  return subtype.isName() ? subtype.getName() : std::string();
}

// Each quadrilateral (8 numbers) of a text mark is a line; the viewer keeps
// the rectangle around each, as shown.
static bool ReadQuads(QPDFObjectHandle dict, const Geometry &g,
                      std::vector<DocumentCore::Rect> &out) {
  std::vector<double> q;
  QPDFObjectHandle quads = dict.getKey("/QuadPoints");
  if (quads.isArray())
    for (QPDFObjectHandle item : quads.aitems())
      if (item.isNumber())
        q.push_back(item.getNumericValue());
  if (q.size() < 8) {
    QPDFObjectHandle rect = dict.getKey("/Rect");
    if (!rect.isRectangle())
      return false;
    auto r = rect.getArrayAsRectangle();
    q = {r.llx, r.ury, r.urx, r.ury, r.llx, r.lly, r.urx, r.lly};
  }
  for (size_t i = 0; i + 8 <= q.size(); i += 8) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (size_t k = 0; k < 8; k += 2) {
      auto [x, y] = ToView(g, q[i + k], q[i + k + 1]);
      x0 = std::min(x0, x), y0 = std::min(y0, y);
      x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
    if (x1 > x0 && y1 > y0)
      out.push_back({x0, y0, x1, y1});
  }
  return !out.empty();
}

// A shape's line width: /BS /W, else the old /Border array, else 1.
static float ReadWidth(QPDFObjectHandle dict) {
  QPDFObjectHandle bs = dict.getKey("/BS");
  if (bs.isDictionary() && bs.getKey("/W").isNumber())
    return float(bs.getKey("/W").getNumericValue());
  QPDFObjectHandle border = dict.getKey("/Border");
  if (border.isArray() && border.getArrayNItems() >= 3 &&
      border.getArrayItem(2).isNumber())
    return float(border.getArrayItem(2).getNumericValue());
  return 1.0f;
}

static std::vector<double> Numbers(QPDFObjectHandle array) {
  std::vector<double> v;
  if (array.isArray())
    for (QPDFObjectHandle item : array.aitems())
      if (item.isNumber())
        v.push_back(item.getNumericValue());
  return v;
}

// A shape the viewer can draw as it looks: outlined in one solid line, not
// filled, dashed or cloudy. Others stay in the page, drawn by the renderer.
static bool IsPlainShape(QPDFObjectHandle dict) {
  QPDFObjectHandle fill = dict.getKey("/IC");
  if (fill.isArray() && fill.getArrayNItems() > 0)
    return false;
  QPDFObjectHandle bs = dict.getKey("/BS");
  if (bs.isDictionary() && bs.getKey("/S").isName() &&
      bs.getKey("/S").getName() != "/S")
    return false;
  QPDFObjectHandle effect = dict.getKey("/BE");
  if (effect.isDictionary() && effect.getKey("/S").isName() &&
      effect.getKey("/S").getName() == "/C")
    return false;
  return true;
}

static bool IsArrowEnd(QPDFObjectHandle name) {
  if (!name.isName())
    return false;
  const std::string n = name.getName();
  return n == "/OpenArrow" || n == "/ClosedArrow" || n == "/ROpenArrow" ||
         n == "/RClosedArrow";
}

// Reads one annotation of a kind the viewer draws; false if it isn't one, or
// makes no sense.
static bool Read(QPDFObjectHandle dict, uint32_t page, const Geometry &g,
                 Annotation &out) {
  std::string subtype = Subtype(dict);
  out = Annotation{};
  out.Page = page;
  out.Color = ReadColor(dict.getKey("/C"));
  QPDFObjectHandle contents = dict.getKey("/Contents");
  if (contents.isString())
    out.Text = contents.getUTF8Value();

  static const std::pair<const char *, AnnotationType> marks[] = {
      {"/Highlight", AnnotationType::Highlight},
      {"/Underline", AnnotationType::Underline},
      {"/StrikeOut", AnnotationType::StrikeOut},
      {"/Squiggly", AnnotationType::Squiggly},
      {"/Redact", AnnotationType::Redact},
  };
  for (auto [name, type] : marks)
    if (subtype == name) {
      out.Type = type;
      return ReadQuads(dict, g, out.Rects);
    }

  if (subtype == "/Text") {
    out.Type = AnnotationType::Note;
    QPDFObjectHandle rect = dict.getKey("/Rect");
    if (!rect.isRectangle())
      return false;
    auto r = rect.getArrayAsRectangle();
    // The viewer places a note by its icon's top left corner as shown.
    auto [ax, ay] = ToView(g, r.llx, r.lly);
    auto [bx, by] = ToView(g, r.urx, r.ury);
    out.X = std::min(ax, bx);
    out.Y = std::min(ay, by);
    return true;
  }

  if ((subtype == "/Square" || subtype == "/Circle" || subtype == "/Line" ||
       subtype == "/Ink") &&
      !IsPlainShape(dict))
    return false;

  if (subtype == "/Square" || subtype == "/Circle") {
    out.Type = subtype == "/Square" ? AnnotationType::Rectangle
                                    : AnnotationType::Ellipse;
    out.Width = ReadWidth(dict);
    QPDFObjectHandle rect = dict.getKey("/Rect");
    if (!rect.isRectangle())
      return false;
    auto r = rect.getArrayAsRectangle();
    double llx = std::min(r.llx, r.urx), urx = std::max(r.llx, r.urx);
    double lly = std::min(r.lly, r.ury), ury = std::max(r.lly, r.ury);
    // The shape's line runs inside /Rect: by /RD where given, else by half
    // its width.
    std::vector<double> rd = Numbers(dict.getKey("/RD"));
    if (rd.size() != 4)
      rd.assign(4, out.Width * 0.5);
    llx += rd[0], ury -= rd[1], urx -= rd[2], lly += rd[3];
    if (urx <= llx || ury <= lly)
      return false;
    auto [ax, ay] = ToView(g, llx, lly);
    auto [bx, by] = ToView(g, urx, ury);
    out.Rects.push_back({std::min(ax, bx), std::min(ay, by), std::max(ax, bx),
                         std::max(ay, by)});
    return true;
  }

  if (subtype == "/Line") {
    out.Type = AnnotationType::Line;
    out.Width = ReadWidth(dict);
    std::vector<double> l = Numbers(dict.getKey("/L"));
    if (l.size() != 4)
      return false;
    auto [ax, ay] = ToView(g, l[0], l[1]);
    auto [bx, by] = ToView(g, l[2], l[3]);
    std::vector<DocumentCore::Point> stroke = {{ax, ay}, {bx, by}};
    QPDFObjectHandle ends = dict.getKey("/LE");
    if (ends.isArray() && ends.getArrayNItems() == 2) {
      // The viewer's arrow is at the end; one only at the start turns round.
      bool start = IsArrowEnd(ends.getArrayItem(0));
      bool end = IsArrowEnd(ends.getArrayItem(1));
      out.Arrow = start || end;
      if (start && !end)
        std::swap(stroke[0], stroke[1]);
    }
    out.Strokes.push_back(std::move(stroke));
    return true;
  }

  if (subtype == "/Ink") {
    out.Type = AnnotationType::Ink;
    out.Width = ReadWidth(dict);
    QPDFObjectHandle list = dict.getKey("/InkList");
    if (!list.isArray())
      return false;
    for (QPDFObjectHandle path : list.aitems()) {
      std::vector<double> v = Numbers(path);
      std::vector<DocumentCore::Point> stroke;
      for (size_t i = 0; i + 1 < v.size(); i += 2) {
        auto [x, y] = ToView(g, v[i], v[i + 1]);
        stroke.push_back({x, y});
      }
      if (stroke.size() == 1)
        stroke.push_back(stroke.front()); // A dot
      if (!stroke.empty())
        out.Strokes.push_back(std::move(stroke));
    }
    return !out.Strokes.empty();
  }
  return false;
}

size_t Extract(QPDF &pdf, std::vector<Annotation> &out,
               std::vector<Source> &sources) {
  size_t extracted = 0;
  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();

  for (uint32_t index = 0; index < pages.size(); ++index) {
    QPDFObjectHandle page = pages[index].getObjectHandle();
    QPDFObjectHandle annots = page.getKey("/Annots");
    if (!annots.isArray())
      continue;
    Geometry g = GetGeometry(pages[index]);

    // Taken annotations, and the popups that belong to them.
    size_t onPage = 0;
    std::set<QPDFObjGen> taken;
    std::vector<QPDFObjectHandle> kept;
    std::vector<QPDFObjectHandle> items;
    for (QPDFObjectHandle item : annots.aitems())
      items.push_back(item);

    for (QPDFObjectHandle item : items) {
      Annotation annotation;
      if (!item.isDictionary() || !Read(item, index, g, annotation))
        continue;
      Source source;
      for (const char *key : KeptKeys) {
        QPDFObjectHandle value = item.getKey(key);
        // Only plain values, which can be written back as they read.
        if (!value.isNull() && !value.isIndirect() &&
            (value.isScalar() || value.isArray()))
          source.Keys[key] = value.unparse();
      }
      sources.push_back(std::move(source));
      annotation.SourceKey = sources.size();
      out.push_back(std::move(annotation));
      if (item.isIndirect())
        taken.insert(item.getObjGen());
      QPDFObjectHandle popup = item.getKey("/Popup");
      if (popup.isIndirect())
        taken.insert(popup.getObjGen());
      ++onPage;
    }
    if (onPage == 0)
      continue;
    extracted += onPage;

    for (QPDFObjectHandle item : items) {
      bool remove = false;
      if (item.isIndirect() && taken.count(item.getObjGen()))
        remove = true;
      else if (item.isDictionary()) {
        // A direct highlight or note was read too; so was a popup whose
        // parent was taken.
        Annotation unused;
        if (!item.isIndirect() && Read(item, index, g, unused))
          remove = true;
        QPDFObjectHandle parent = item.getKey("/Parent");
        if (Subtype(item) == "/Popup" && parent.isIndirect() &&
            taken.count(parent.getObjGen()))
          remove = true;
      }
      if (!remove)
        kept.push_back(item);
    }
    // A new array on this page only: /Annots may be shared.
    if (kept.empty())
      page.removeKey("/Annots");
    else
      page.replaceKey("/Annots", QPDFObjectHandle::newArray(kept));
  }
  return extracted;
}

// ---------------------------------------------------------------------------
// Writing

static QPDFObjectHandle MakeAppearance(QPDF &pdf, const std::string &content,
                                       QPDFObjectHandle::Rectangle bbox,
                                       QPDFObjectHandle resources) {
  QPDFObjectHandle stream = QPDFObjectHandle::newStream(&pdf, content);
  QPDFObjectHandle dict = stream.getDict();
  dict.replaceKey("/Type", QPDFObjectHandle::newName("/XObject"));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Form"));
  dict.replaceKey("/BBox", QPDFObjectHandle::newArray(bbox));
  if (!resources.isNull())
    dict.replaceKey("/Resources", resources);
  QPDFObjectHandle ap = QPDFObjectHandle::newDictionary();
  ap.replaceKey("/N", stream);
  return ap;
}

// A path drawn in the viewer's space, written in the page's, that keeps
// track of the box around it.
namespace {
struct Path {
  const Geometry &G;
  std::string Content;
  double X0 = 1e18, Y0 = 1e18, X1 = -1e18, Y1 = -1e18;

  std::string At(float x, float y) {
    auto [px, py] = ToPage(G, x, y);
    X0 = std::min(X0, px), Y0 = std::min(Y0, py);
    X1 = std::max(X1, px), Y1 = std::max(Y1, py);
    return Number(px) + " " + Number(py);
  }
  void Move(DocumentCore::Point p) { Content += At(p.X, p.Y) + " m\n"; }
  void Line(DocumentCore::Point p) { Content += At(p.X, p.Y) + " l\n"; }
  void Curve(DocumentCore::Point a, DocumentCore::Point b,
             DocumentCore::Point c) {
    Content += At(a.X, a.Y) + " " + At(b.X, b.Y) + " " + At(c.X, c.Y) + " c\n";
  }
  void Polyline(const std::vector<DocumentCore::Point> &points) {
    for (size_t i = 0; i < points.size(); ++i)
      i == 0 ? Move(points[i]) : Line(points[i]);
  }
  // The box, grown by margin on every side (for a line's width).
  QPDFObjectHandle::Rectangle Box(double margin) const {
    return {X0 - margin, Y0 - margin, X1 + margin, Y1 + margin};
  }
};
} // namespace

static std::string StrokeColor(uint32_t rgb) {
  double c[3];
  ColorComponents(rgb, c);
  return Number(c[0]) + " " + Number(c[1]) + " " + Number(c[2]) + " RG\n";
}

static QPDFObjectHandle QuadPoints(const Annotation &a, const Geometry &g,
                                   QPDFObjectHandle::Rectangle &rect) {
  // One quadrilateral per line, corners in the order PDF software expects:
  // top left, top right, bottom left, bottom right, as shown.
  std::vector<QPDFObjectHandle> quads;
  double llx = 1e18, lly = 1e18, urx = -1e18, ury = -1e18;
  for (const DocumentCore::Rect &r : a.Rects) {
    std::pair<double, double> corners[4] = {
        ToPage(g, r.X0, r.Y0), ToPage(g, r.X1, r.Y0), ToPage(g, r.X0, r.Y1),
        ToPage(g, r.X1, r.Y1)};
    for (auto [x, y] : corners) {
      quads.push_back(QPDFObjectHandle::newReal(x, 3));
      quads.push_back(QPDFObjectHandle::newReal(y, 3));
      llx = std::min(llx, x), lly = std::min(lly, y);
      urx = std::max(urx, x), ury = std::max(ury, y);
    }
  }
  rect = QPDFObjectHandle::Rectangle(llx, lly, urx, ury);
  return QPDFObjectHandle::newArray(quads);
}

// Underline, strike out and squiggly: a line across each line of words.
static void WriteMark(QPDF &pdf, QPDFObjectHandle dict, const Annotation &a,
                      const Geometry &g) {
  namespace Shapes = DocumentCore::AnnotationShapes;
  static const std::pair<AnnotationType, const char *> names[] = {
      {AnnotationType::Underline, "/Underline"},
      {AnnotationType::StrikeOut, "/StrikeOut"},
      {AnnotationType::Squiggly, "/Squiggly"},
  };
  for (auto [type, name] : names)
    if (a.Type == type)
      dict.replaceKey("/Subtype", QPDFObjectHandle::newName(name));
  QPDFObjectHandle::Rectangle rect;
  dict.replaceKey("/QuadPoints", QuadPoints(a, g, rect));

  std::string content = StrokeColor(a.Color) + "1 J 1 j\n";
  Path path{g};
  for (const DocumentCore::Rect &r : a.Rects) {
    const Shapes::MarkLine line = Shapes::GetMarkLine(a.Type, r);
    Path one{g};
    if (a.Type == AnnotationType::Squiggly)
      one.Polyline(Shapes::SquigglyPoints(r));
    else
      one.Polyline({{r.X0, line.Y}, {r.X1, line.Y}});
    content += Number(line.Thickness) + " w\n" + one.Content + "S\n";
    path.X0 = std::min(path.X0, one.X0), path.Y0 = std::min(path.Y0, one.Y0);
    path.X1 = std::max(path.X1, one.X1), path.Y1 = std::max(path.Y1, one.Y1);
  }
  // The box holds the words and the line, which may dip below them.
  rect = QPDFObjectHandle::Rectangle(std::min(rect.llx, path.X0 - 2),
                                     std::min(rect.lly, path.Y0 - 2),
                                     std::max(rect.urx, path.X1 + 2),
                                     std::max(rect.ury, path.Y1 + 2));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(rect));
  dict.replaceKey("/AP", MakeAppearance(pdf, content, rect,
                                        QPDFObjectHandle::newNull()));
}

// Marked for redaction, not yet applied: an outline round each area, with a
// faint fill, as PDF software shows them.
static void WriteRedact(QPDF &pdf, QPDFObjectHandle dict, const Annotation &a,
                        const Geometry &g) {
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Redact"));
  QPDFObjectHandle::Rectangle rect;
  dict.replaceKey("/QuadPoints", QuadPoints(a, g, rect));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(rect));
  // What the area is filled with once applied: black.
  dict.replaceKey("/IC", QPDFObjectHandle::parse("[0 0 0]"));
  double c[3];
  ColorComponents(a.Color, c);
  const std::string color =
      Number(c[0]) + " " + Number(c[1]) + " " + Number(c[2]);
  std::string content = "/G0 gs " + color + " rg " + color + " RG 1 w\n";
  for (const DocumentCore::Rect &r : a.Rects) {
    auto [x0, y0] = ToPage(g, r.X0, r.Y0);
    auto [x1, y1] = ToPage(g, r.X1, r.Y1);
    const std::string box = Number(std::min(x0, x1)) + " " +
                            Number(std::min(y0, y1)) + " " +
                            Number(std::abs(x1 - x0)) + " " +
                            Number(std::abs(y1 - y0)) + " re ";
    content += box + "f\n" + "/G1 gs " + box + "S /G0 gs\n";
  }
  QPDFObjectHandle resources = QPDFObjectHandle::parse(
      "<< /ExtGState << /G0 << /Type /ExtGState /ca 0.15 >> "
      "/G1 << /Type /ExtGState /CA 1 >> >> >>");
  dict.replaceKey("/AP", MakeAppearance(pdf, content, rect, resources));
}

// Rectangles, ellipses, lines and ink: outlines in their colour.
static void WriteShape(QPDF &pdf, QPDFObjectHandle dict, const Annotation &a,
                       const Geometry &g) {
  namespace Shapes = DocumentCore::AnnotationShapes;
  const float width = a.Width > 0.0f ? a.Width : Shapes::DefaultWidth;
  QPDFObjectHandle bs = QPDFObjectHandle::newDictionary();
  bs.replaceKey("/W", QPDFObjectHandle::newReal(width, 3));
  bs.replaceKey("/S", QPDFObjectHandle::newName("/S"));
  dict.replaceKey("/BS", bs);
  dict.removeKey("/Border");

  Path path{g};
  double margin = width * 0.5 + 1.0;
  if (a.Type == AnnotationType::Rectangle || a.Type == AnnotationType::Ellipse) {
    const DocumentCore::Rect &r = a.Rects.front();
    if (a.Type == AnnotationType::Rectangle) {
      path.Polyline({{r.X0, r.Y0}, {r.X1, r.Y0}, {r.X1, r.Y1}, {r.X0, r.Y1}});
    } else {
      std::vector<DocumentCore::Point> c = Shapes::EllipseCurves(r);
      path.Move(c[0]);
      for (size_t i = 1; i + 2 < c.size(); i += 3)
        path.Curve(c[i], c[i + 1], c[i + 2]);
    }
    path.Content += "s\n";
    dict.replaceKey("/Subtype",
                    QPDFObjectHandle::newName(a.Type == AnnotationType::Rectangle
                                                  ? "/Square"
                                                  : "/Circle"));
    // /Rect holds the line's width; /RD says by how much.
    const double half = width * 0.5;
    dict.replaceKey("/RD", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                               QPDFObjectHandle::newReal(half, 3),
                               QPDFObjectHandle::newReal(half, 3),
                               QPDFObjectHandle::newReal(half, 3),
                               QPDFObjectHandle::newReal(half, 3)}));
    margin = half;
  } else if (a.Type == AnnotationType::Line) {
    const std::vector<DocumentCore::Point> &s = a.Strokes.front();
    path.Polyline({s.front(), s.back()});
    path.Content += "S\n";
    if (a.Arrow) {
      auto [left, right] = Shapes::ArrowWings(s.front(), s.back(), width);
      path.Polyline({left, s.back(), right});
      path.Content += "S\n";
    }
    dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Line"));
    auto [x0, y0] = ToPage(g, s.front().X, s.front().Y);
    auto [x1, y1] = ToPage(g, s.back().X, s.back().Y);
    dict.replaceKey("/L", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                              QPDFObjectHandle::newReal(x0, 3),
                              QPDFObjectHandle::newReal(y0, 3),
                              QPDFObjectHandle::newReal(x1, 3),
                              QPDFObjectHandle::newReal(y1, 3)}));
    dict.replaceKey("/LE", QPDFObjectHandle::parse(a.Arrow ? "[/None /OpenArrow]"
                                                           : "[/None /None]"));
  } else {
    std::vector<QPDFObjectHandle> list;
    for (const std::vector<DocumentCore::Point> &stroke : a.Strokes) {
      std::vector<QPDFObjectHandle> numbers;
      for (const DocumentCore::Point &p : stroke) {
        auto [x, y] = ToPage(g, p.X, p.Y);
        numbers.push_back(QPDFObjectHandle::newReal(x, 3));
        numbers.push_back(QPDFObjectHandle::newReal(y, 3));
      }
      list.push_back(QPDFObjectHandle::newArray(numbers));
      path.Polyline(stroke);
      path.Content += "S\n";
    }
    dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Ink"));
    dict.replaceKey("/InkList", QPDFObjectHandle::newArray(list));
  }

  QPDFObjectHandle::Rectangle rect = path.Box(margin);
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(rect));
  std::string content =
      StrokeColor(a.Color) + Number(width) + " w 1 J 1 j\n" + path.Content;
  dict.replaceKey("/AP", MakeAppearance(pdf, content, rect,
                                        QPDFObjectHandle::newNull()));
}

static void WriteHighlight(QPDF &pdf, QPDFObjectHandle dict,
                           const Annotation &a, const Geometry &g) {
  // One quadrilateral per line, corners in the order PDF software expects:
  // top left, top right, bottom left, bottom right, as shown.
  std::vector<QPDFObjectHandle> quads;
  std::string path;
  double llx = 1e18, lly = 1e18, urx = -1e18, ury = -1e18;
  for (const DocumentCore::Rect &r : a.Rects) {
    std::pair<double, double> corners[4] = {
        ToPage(g, r.X0, r.Y0), ToPage(g, r.X1, r.Y0), ToPage(g, r.X0, r.Y1),
        ToPage(g, r.X1, r.Y1)};
    for (auto [x, y] : corners) {
      quads.push_back(QPDFObjectHandle::newReal(x, 3));
      quads.push_back(QPDFObjectHandle::newReal(y, 3));
      llx = std::min(llx, x), lly = std::min(lly, y);
      urx = std::max(urx, x), ury = std::max(ury, y);
    }
    // Around the quadrilateral: top left, top right, bottom right, bottom left.
    auto p = [&](int i) {
      return Number(corners[i].first) + " " + Number(corners[i].second);
    };
    path += p(0) + " m " + p(1) + " l " + p(3) + " l " + p(2) + " l h f\n";
  }
  QPDFObjectHandle::Rectangle rect(llx, lly, urx, ury);
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Highlight"));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(rect));
  dict.replaceKey("/QuadPoints", QPDFObjectHandle::newArray(quads));

  // Drawn multiplied with the page, so the text under it stays readable.
  double c[3];
  ColorComponents(a.Color, c);
  std::string content = "/G0 gs " + Number(c[0]) + " " + Number(c[1]) + " " +
                        Number(c[2]) + " rg\n" + path;
  QPDFObjectHandle resources = QPDFObjectHandle::parse(
      "<< /ExtGState << /G0 << /Type /ExtGState /BM /Multiply >> >> >>");
  // The appearance is drawn in page space: its box is the annotation's.
  dict.replaceKey("/AP", MakeAppearance(pdf, content, rect, resources));
}

static void WriteNote(QPDF &pdf, QPDFObjectHandle dict, const Annotation &a,
                      const Geometry &g) {
  // The icon's corner as shown, and the page space square it starts.
  auto [x0, y0] = ToPage(g, a.X, a.Y);
  auto [x1, y1] = ToPage(g, a.X + float(NoteSize), a.Y + float(NoteSize));
  QPDFObjectHandle::Rectangle rect(std::min(x0, x1), std::min(y0, y1),
                                   std::max(x0, x1), std::max(y0, y1));
  dict.replaceKey("/Subtype", QPDFObjectHandle::newName("/Text"));
  dict.replaceKey("/Rect", QPDFObjectHandle::newArray(rect));
  if (!dict.hasKey("/Name"))
    dict.replaceKey("/Name", QPDFObjectHandle::newName("/Comment"));

  // A sheet with a folded corner and lines of "text", like the viewer's.
  double c[3];
  ColorComponents(a.Color, c);
  const std::string fill =
      Number(c[0]) + " " + Number(c[1]) + " " + Number(c[2]) + " rg\n";
  const std::string edge = Number(c[0] * 0.55) + " " + Number(c[1] * 0.55) +
                           " " + Number(c[2] * 0.55) + " RG\n";
  std::string content = fill + edge +
                        "0.8 w 1 1 m 13 1 l 19 7 l 19 19 l 1 19 l h B\n" +
                        "13 1 m 13 7 l 19 7 l S\n"
                        "4 14 m 16 14 l S 4 10.5 m 16 10.5 l S\n";
  // Notes keep their icon upright and the same size at any zoom, as in
  // other viewers, so the appearance is in the icon's own 20 point space.
  dict.replaceKey("/AP",
                  MakeAppearance(pdf, content,
                                 QPDFObjectHandle::Rectangle(0, 0, NoteSize,
                                                             NoteSize),
                                 QPDFObjectHandle::newNull()));
}

void Write(QPDF &pdf, const std::vector<Annotation> &annotations,
           const std::vector<Source> &sources) {
  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  // Each page's /Annots, copied once, so a shared array isn't changed for
  // the other pages using it.
  std::map<uint32_t, QPDFObjectHandle> arrays;
  const std::string now = QUtil::qpdf_time_to_pdf_time(QUtil::get_current_qpdf_time());

  for (const Annotation &a : annotations) {
    if (a.Page >= pages.size())
      continue;
    // Nothing to draw, from a damaged file or a slip.
    if ((DocumentCore::IsTextMarkup(a.Type) ||
         a.Type == AnnotationType::Rectangle ||
         a.Type == AnnotationType::Ellipse) &&
        a.Rects.empty())
      continue;
    if ((a.Type == AnnotationType::Line || a.Type == AnnotationType::Ink) &&
        a.Strokes.empty())
      continue;
    QPDFPageObjectHelper &page = pages[a.Page];
    Geometry g = GetGeometry(page);

    QPDFObjectHandle dict = QPDFObjectHandle::newDictionary();
    bool fromPdf = a.SourceKey > 0 && a.SourceKey <= sources.size();
    if (fromPdf)
      for (const auto &[key, value] : sources[a.SourceKey - 1].Keys)
        dict.replaceKey(key, QPDFObjectHandle::parse(value));
    else {
      dict.replaceKey("/CreationDate", QPDFObjectHandle::newString(now));
      dict.replaceKey("/F", QPDFObjectHandle::newInteger(
                                a.Type == AnnotationType::Note
                                    ? FlagPrint | FlagNoZoom | FlagNoRotate
                                    : FlagPrint));
    }
    dict.replaceKey("/Type", QPDFObjectHandle::newName("/Annot"));
    dict.replaceKey("/P", page.getObjectHandle());
    dict.replaceKey("/M", QPDFObjectHandle::newString(now));
    double c[3];
    ColorComponents(a.Color, c);
    dict.replaceKey("/C", QPDFObjectHandle::newArray(std::vector<QPDFObjectHandle>{
                              QPDFObjectHandle::newReal(c[0], 3),
                              QPDFObjectHandle::newReal(c[1], 3),
                              QPDFObjectHandle::newReal(c[2], 3)}));
    if (!a.Text.empty())
      dict.replaceKey("/Contents", QPDFObjectHandle::newUnicodeString(a.Text));

    if (a.Type == AnnotationType::Highlight)
      WriteHighlight(pdf, dict, a, g);
    else if (a.Type == AnnotationType::Redact)
      WriteRedact(pdf, dict, a, g);
    else if (a.Type == AnnotationType::Note)
      WriteNote(pdf, dict, a, g);
    else if (DocumentCore::IsTextMarkup(a.Type))
      WriteMark(pdf, dict, a, g);
    else
      WriteShape(pdf, dict, a, g);

    auto it = arrays.find(a.Page);
    if (it == arrays.end()) {
      QPDFObjectHandle existing = page.getObjectHandle().getKey("/Annots");
      QPDFObjectHandle array = existing.isArray() ? existing.shallowCopy()
                                                  : QPDFObjectHandle::newArray();
      it = arrays.emplace(a.Page, array).first;
    }
    it->second.appendItem(pdf.makeIndirectObject(dict));
  }

  for (auto &[index, array] : arrays)
    pages[index].getObjectHandle().replaceKey("/Annots", array);
}

} // namespace PDF::Annotations
