#include "PDFEdit/PDFAnnotations.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFObjectHandle.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QUtil.hh>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

namespace PDFEdit::Annotations {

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
// Page geometry

// What the viewer's coordinates are measured against: the crop box and the
// page's clockwise rotation.
struct Geometry {
  double X0 = 0, Y0 = 0, X1 = 0, Y1 = 0; // Crop box
  int Rotate = 0;                        // 0, 90, 180 or 270
  double Width() const { return X1 - X0; }
  double Height() const { return Y1 - Y0; }
};

static Geometry GetGeometry(QPDFPageObjectHelper &page) {
  Geometry g;
  QPDFObjectHandle box = page.getCropBox(false, false);
  if (box.isRectangle()) {
    QPDFObjectHandle::Rectangle r = box.getArrayAsRectangle();
    g.X0 = std::min(r.llx, r.urx);
    g.Y0 = std::min(r.lly, r.ury);
    g.X1 = std::max(r.llx, r.urx);
    g.Y1 = std::max(r.lly, r.ury);
  }
  QPDFObjectHandle rotate = page.getAttribute("/Rotate", false);
  if (rotate.isInteger())
    g.Rotate = ((static_cast<int>(rotate.getIntValue()) % 360) + 360) % 360;
  if (g.Rotate % 90 != 0)
    g.Rotate = 0;
  return g;
}

// Page space to the viewer's: from the crop box's top left as shown.
static std::pair<float, float> ToView(const Geometry &g, double x, double y) {
  // As if unrotated: from the top left, y down.
  double u = x - g.X0, v = g.Y1 - y;
  double w = g.Width(), h = g.Height();
  switch (g.Rotate) {
  case 90:
    return {float(h - v), float(u)};
  case 180:
    return {float(w - u), float(h - v)};
  case 270:
    return {float(v), float(w - u)};
  default:
    return {float(u), float(v)};
  }
}

// The viewer's space back to the page's.
static std::pair<double, double> ToPage(const Geometry &g, float x, float y) {
  double w = g.Width(), h = g.Height();
  double u = x, v = y;
  switch (g.Rotate) {
  case 90:
    u = y, v = h - x;
    break;
  case 180:
    u = w - x, v = h - y;
    break;
  case 270:
    u = w - y, v = x;
    break;
  default:
    break;
  }
  return {g.X0 + u, g.Y1 - v};
}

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

// Reads one highlight or note; false if it isn't one, or makes no sense.
static bool Read(QPDFObjectHandle dict, uint32_t page, const Geometry &g,
                 Annotation &out) {
  std::string subtype = Subtype(dict);
  out = Annotation{};
  out.Page = page;
  out.Color = ReadColor(dict.getKey("/C"));
  QPDFObjectHandle contents = dict.getKey("/Contents");
  if (contents.isString())
    out.Text = contents.getUTF8Value();

  if (subtype == "/Highlight") {
    out.Type = AnnotationType::Highlight;
    // Each quadrilateral (8 numbers) is a line; the viewer keeps rectangles.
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
        out.Rects.push_back({x0, y0, x1, y1});
    }
    return !out.Rects.empty();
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
    if (a.Type == AnnotationType::Highlight && a.Rects.empty())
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
    else
      WriteNote(pdf, dict, a, g);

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

} // namespace PDFEdit::Annotations
