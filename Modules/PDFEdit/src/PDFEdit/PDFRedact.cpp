#include "PDFEdit/PDFRedact.h"
#include "PDF/PDFGeometry.h"
#include "PDFEdit/PDFPageText.h"

#include <qpdf/Pl_String.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAcroFormDocumentHelper.hh>
#include <qpdf/QPDFAnnotationObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFTokenizer.hh>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

namespace PDFEdit::Redact {

using namespace PDF; // Geometry
using DocumentCore::Rect;
using Token = QPDFTokenizer::Token;

// Forms inside forms are followed this deep; past it, one touching an area
// is removed whole.
static constexpr int MaxDepth = 8;

// ---------------------------------------------------------------------------
// Matrices, as PDF writes them: [a b c d e f]

using Matrix = std::array<double, 6>;
static constexpr Matrix Identity{1, 0, 0, 1, 0, 0};

// m, then n.
static Matrix Multiply(const Matrix &m, const Matrix &n) {
  return {m[0] * n[0] + m[1] * n[2],        m[0] * n[1] + m[1] * n[3],
          m[2] * n[0] + m[3] * n[2],        m[2] * n[1] + m[3] * n[3],
          m[4] * n[0] + m[5] * n[2] + n[4], m[4] * n[1] + m[5] * n[3] + n[5]};
}

static std::pair<double, double> Apply(const Matrix &m, double x, double y) {
  return {x * m[0] + y * m[2] + m[4], x * m[1] + y * m[3] + m[5]};
}

static std::optional<Matrix> Invert(const Matrix &m) {
  const double det = m[0] * m[3] - m[1] * m[2];
  if (std::abs(det) < 1e-12)
    return std::nullopt;
  return Matrix{m[3] / det,
                -m[1] / det,
                -m[2] / det,
                m[0] / det,
                (m[2] * m[5] - m[3] * m[4]) / det,
                (m[1] * m[4] - m[0] * m[5]) / det};
}

static Matrix ReadMatrix(QPDFObjectHandle array) {
  Matrix m = Identity;
  if (array.isArray() && array.getArrayNItems() == 6)
    for (int i = 0; i < 6; ++i)
      if (array.getArrayItem(i).isNumber())
        m[i] = array.getArrayItem(i).getNumericValue();
  return m;
}

static std::string Number(double v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.3f", v);
  std::string s = buffer;
  s.erase(s.find_last_not_of('0') + 1);
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  return s == "-0" ? "0" : s;
}

static bool Intersects(const Rect &a, const Rect &b) {
  return a.X0 < b.X1 && b.X0 < a.X1 && a.Y0 < b.Y1 && b.Y0 < a.Y1;
}

// ---------------------------------------------------------------------------

struct Context {
  QPDF &Pdf;
  Geometry G;
  const std::vector<Rect> &Boxes;
  uint32_t Color;
};

// The box (display coordinates) round a rectangle in some space, drawn with
// matrix ctm to page space.
static Rect ViewBounds(const Context &c, const Matrix &ctm, double x0,
                       double y0, double x1, double y1) {
  Rect r{1e9f, 1e9f, -1e9f, -1e9f};
  const double corners[4][2] = {{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}};
  for (const auto &corner : corners) {
    auto [px, py] = Apply(ctm, corner[0], corner[1]);
    auto [vx, vy] = ToView(c.G, px, py);
    r.X0 = std::min(r.X0, vx), r.Y0 = std::min(r.Y0, vy);
    r.X1 = std::max(r.X1, vx), r.Y1 = std::max(r.Y1, vy);
  }
  return r;
}

static bool TouchesAny(const Context &c, const Rect &r) {
  return std::any_of(c.Boxes.begin(), c.Boxes.end(),
                     [&](const Rect &box) { return Intersects(box, r); });
}

// A stream like source, with new (unfiltered) data: qpdf compresses it again
// when it writes.
static QPDFObjectHandle CopyStream(QPDF &pdf, QPDFObjectHandle source,
                                   const std::string &data) {
  QPDFObjectHandle copy = QPDFObjectHandle::newStream(&pdf, data);
  QPDFObjectHandle dict = copy.getDict();
  for (const auto &[key, value] : source.getDict().ditems())
    if (key != "/Filter" && key != "/DecodeParms" && key != "/Length" &&
        key != "/DL")
      dict.replaceKey(key, value);
  return copy;
}

// How many colour components a picture's pixels have, if it's a kind whose
// pixels can be painted over: 8 bits each, not a mask.
static int Components(QPDFObjectHandle dict) {
  QPDFObjectHandle mask = dict.getKey("/ImageMask");
  if (mask.isBool() && mask.getBoolValue())
    return 0;
  QPDFObjectHandle bits = dict.getKey("/BitsPerComponent");
  if (!bits.isInteger() || bits.getIntValue() != 8)
    return 0;
  QPDFObjectHandle space = dict.getKey("/ColorSpace");
  if (space.isName()) {
    const std::string name = space.getName();
    return name == "/DeviceGray" ? 1
           : name == "/DeviceRGB" ? 3
           : name == "/DeviceCMYK" ? 4
                                   : 0;
  }
  if (space.isArray() && space.getArrayNItems() >= 1 &&
      space.getArrayItem(0).isName()) {
    const std::string family = space.getArrayItem(0).getName();
    if (family == "/Indexed" || family == "/CalGray")
      return 1;
    if (family == "/CalRGB" || family == "/Lab")
      return 3;
    if (family == "/ICCBased" && space.getArrayNItems() >= 2) {
      QPDFObjectHandle n = space.getArrayItem(1).isStream()
                               ? space.getArrayItem(1).getDict().getKey("/N")
                               : QPDFObjectHandle::newNull();
      if (n.isInteger() && (n.getIntValue() == 1 || n.getIntValue() == 3 ||
                            n.getIntValue() == 4))
        return static_cast<int>(n.getIntValue());
    }
  }
  return 0;
}

// A copy of a picture, drawn with ctm, with its pixels inside the areas
// painted over; nothing if it isn't a kind that can be.
static std::optional<QPDFObjectHandle>
PaintOver(Context &c, QPDFObjectHandle image, const Matrix &ctm) {
  QPDFObjectHandle dict = image.getDict();
  const int n = Components(dict);
  QPDFObjectHandle w = dict.getKey("/Width"), h = dict.getKey("/Height");
  std::optional<Matrix> inverse = Invert(ctm);
  if (n == 0 || !w.isInteger() || !h.isInteger() || !inverse)
    return std::nullopt;
  const long width = w.getIntValue(), height = h.getIntValue();
  if (width <= 0 || height <= 0 || width * height > 400'000'000L)
    return std::nullopt;
  std::string pixels;
  try {
    std::shared_ptr<Buffer> data = image.getStreamData(qpdf_dl_all);
    pixels.assign(reinterpret_cast<const char *>(data->getBuffer()),
                  data->getSize());
  } catch (const std::exception &) {
    return std::nullopt; // A compression qpdf can't undo
  }
  const size_t rowBytes = static_cast<size_t>(width) * n;
  if (pixels.size() < rowBytes * static_cast<size_t>(height))
    return std::nullopt;

  // The fill colour in the picture's own components.
  const double r = ((c.Color >> 16) & 0xFF) / 255.0;
  const double g = ((c.Color >> 8) & 0xFF) / 255.0;
  const double b = (c.Color & 0xFF) / 255.0;
  unsigned char fill[4] = {0, 0, 0, 0};
  auto byte = [](double v) {
    return static_cast<unsigned char>(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5);
  };
  QPDFObjectHandle space = dict.getKey("/ColorSpace");
  const bool indexed = space.isArray() && space.getArrayNItems() > 0 &&
                       space.getArrayItem(0).isName() &&
                       space.getArrayItem(0).getName() == "/Indexed";
  if (indexed)
    fill[0] = 0;
  else if (n == 1)
    fill[0] = byte(0.299 * r + 0.587 * g + 0.114 * b);
  else if (n == 3)
    fill[0] = byte(r), fill[1] = byte(g), fill[2] = byte(b);
  else {
    const double k = 1.0 - std::max({r, g, b});
    const double d = k < 1.0 ? 1.0 - k : 1.0;
    fill[0] = byte((1 - r - k) / d), fill[1] = byte((1 - g - k) / d);
    fill[2] = byte((1 - b - k) / d), fill[3] = byte(k);
  }

  bool painted = false;
  for (const Rect &box : c.Boxes) {
    // The area in the picture's pixels: its unit square, with rows from
    // the top.
    double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
    const float corners[4][2] = {{box.X0, box.Y0}, {box.X1, box.Y0},
                                 {box.X0, box.Y1}, {box.X1, box.Y1}};
    for (const auto &corner : corners) {
      auto [px, py] = ToPage(c.G, corner[0], corner[1]);
      auto [u, v] = Apply(*inverse, px, py);
      const double x = u * width, y = (1.0 - v) * height;
      x0 = std::min(x0, x), y0 = std::min(y0, y);
      x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
    const long left = std::clamp(static_cast<long>(std::floor(x0)), 0L, width);
    const long right = std::clamp(static_cast<long>(std::ceil(x1)), 0L, width);
    const long top = std::clamp(static_cast<long>(std::floor(y0)), 0L, height);
    const long bottom = std::clamp(static_cast<long>(std::ceil(y1)), 0L, height);
    for (long y = top; y < bottom; ++y)
      for (long x = left; x < right; ++x) {
        char *p = pixels.data() + y * rowBytes + x * n;
        for (int i = 0; i < n; ++i)
          p[i] = static_cast<char>(fill[i]);
        painted = true;
      }
  }
  if (!painted)
    return image;
  return CopyStream(c.Pdf, image, pixels.substr(0, rowBytes * height));
}

static std::string RedactContent(Context &c, const std::string &content,
                                 QPDFObjectHandle resources, const Matrix &ctm,
                                 int depth, QPDFObjectHandle &newResources);

// Copies content through, following the graphics state's matrix, taking out
// inline images in the areas and calls to draw pictures and forms that
// can't be redacted, and making redacted copies of those that can.
class Scanner : public QPDFObjectHandle::TokenFilter {
public:
  Scanner(Context &c, QPDFObjectHandle resources, const Matrix &ctm, int depth)
      : m_C(c), m_Resources(resources), m_Ctm(ctm), m_Depth(depth) {}

  // The pictures and forms to draw instead, by resource name.
  const std::map<std::string, QPDFObjectHandle> &Replacements() const {
    return m_Replace;
  }

  void handleToken(const Token &token) override {
    if (m_Inline) {
      m_Pending.push_back(token);
      if (token.getType() == QPDFTokenizer::tt_inline_image)
        m_InlineData = true;
      else if (token.getType() == QPDFTokenizer::tt_word &&
               token.getValue() == "EI" && m_InlineData)
        FinishInline();
      return;
    }
    if (token.getType() != QPDFTokenizer::tt_word) {
      m_Pending.push_back(token);
      return;
    }
    const std::string op = token.getValue();
    if (op == "q") {
      m_Stack.push_back(m_Ctm);
    } else if (op == "Q") {
      if (!m_Stack.empty()) {
        m_Ctm = m_Stack.back();
        m_Stack.pop_back();
      }
    } else if (op == "cm") {
      std::vector<double> numbers;
      for (const Token &t : m_Pending)
        if (t.getType() == QPDFTokenizer::tt_integer ||
            t.getType() == QPDFTokenizer::tt_real)
          numbers.push_back(std::strtod(t.getValue().c_str(), nullptr));
      if (numbers.size() >= 6) {
        const size_t i = numbers.size() - 6;
        m_Ctm = Multiply({numbers[i], numbers[i + 1], numbers[i + 2],
                          numbers[i + 3], numbers[i + 4], numbers[i + 5]},
                         m_Ctm);
      }
    } else if (op == "BI") {
      Flush();
      m_Inline = true;
      m_InlineData = false;
      m_Pending.push_back(token);
      return;
    } else if (op == "Do") {
      std::string name;
      for (const Token &t : m_Pending)
        if (t.getType() == QPDFTokenizer::tt_name)
          name = t.getValue();
      if (!name.empty() && !Draw(name)) {
        m_Pending.clear(); // Taken out
        return;
      }
    }
    Flush();
    writeToken(token);
  }

  void handleEOF() override { Flush(); }

private:
  void Flush() {
    for (const Token &t : m_Pending)
      writeToken(t);
    m_Pending.clear();
  }

  // An inline image fills its unit square, like any picture.
  void FinishInline() {
    m_Inline = false;
    if (TouchesAny(m_C, ViewBounds(m_C, m_Ctm, 0, 0, 1, 1)))
      m_Pending.clear();
    else
      Flush();
  }

  // A picture or form drawn here: false to take the call out.
  bool Draw(const std::string &name) {
    auto replaced = m_Replace.find(name);
    QPDFObjectHandle xobject =
        replaced != m_Replace.end()
            ? replaced->second
            : (m_Resources.isDictionary()
                   ? m_Resources.getKey("/XObject").getKey(name)
                   : QPDFObjectHandle::newNull());
    if (!xobject.isStream())
      return true;
    QPDFObjectHandle dict = xobject.getDict();
    QPDFObjectHandle subtype = dict.getKey("/Subtype");
    if (!subtype.isName())
      return true;

    if (subtype.getName() == "/Image") {
      if (!TouchesAny(m_C, ViewBounds(m_C, m_Ctm, 0, 0, 1, 1)))
        return true;
      std::optional<QPDFObjectHandle> painted = PaintOver(m_C, xobject, m_Ctm);
      if (!painted)
        return false;
      m_Replace[name] = *painted;
      return true;
    }

    if (subtype.getName() == "/Form") {
      const Matrix ctm = Multiply(ReadMatrix(dict.getKey("/Matrix")), m_Ctm);
      QPDFObjectHandle bbox = dict.getKey("/BBox");
      if (bbox.isRectangle()) {
        auto r = bbox.getArrayAsRectangle();
        if (!TouchesAny(m_C, ViewBounds(m_C, ctm, r.llx, r.lly, r.urx, r.ury)))
          return true;
      }
      if (m_Depth >= MaxDepth)
        return false;
      std::string content;
      try {
        std::shared_ptr<Buffer> data =
            xobject.getStreamData(qpdf_dl_generalized);
        content.assign(reinterpret_cast<const char *>(data->getBuffer()),
                       data->getSize());
      } catch (const std::exception &) {
        return false;
      }
      // A form without resources of its own uses its caller's.
      QPDFObjectHandle resources = dict.getKey("/Resources");
      if (!resources.isDictionary())
        resources = m_Resources;
      QPDFObjectHandle newResources = resources;
      std::string redacted =
          RedactContent(m_C, content, resources, ctm, m_Depth + 1, newResources);
      QPDFObjectHandle copy = CopyStream(m_C.Pdf, xobject, redacted);
      if (newResources.isDictionary())
        copy.getDict().replaceKey("/Resources", newResources);
      m_Replace[name] = m_C.Pdf.makeIndirectObject(copy);
      return true;
    }
    return true;
  }

  Context &m_C;
  QPDFObjectHandle m_Resources;
  Matrix m_Ctm;
  int m_Depth;
  std::vector<Matrix> m_Stack;
  std::vector<Token> m_Pending;
  bool m_Inline = false, m_InlineData = false;
  std::map<std::string, QPDFObjectHandle> m_Replace;
};

// Content with the areas redacted: its text, then its pictures and forms.
// newResources is set to resources, or a copy pointing at redacted copies
// of the pictures and forms used.
static std::string RedactContent(Context &c, const std::string &content,
                                 QPDFObjectHandle resources, const Matrix &ctm,
                                 int depth, QPDFObjectHandle &newResources) {
  QPDFObjectHandle fonts = resources.isDictionary()
                               ? resources.getKey("/Font")
                               : QPDFObjectHandle::newNull();
  int removed = 0;
  std::string text =
      PageText::RemoveGlyphs(c.Pdf, content, fonts, c.G, ctm, c.Boxes, removed);

  Scanner scanner(c, resources, ctm, depth);
  QPDFObjectHandle stream = QPDFObjectHandle::newStream(&c.Pdf, text);
  std::string out;
  Pl_String pipeline("redacted", nullptr, out);
  stream.filterAsContents(&scanner, &pipeline);

  newResources = resources;
  if (!scanner.Replacements().empty()) {
    newResources = resources.isDictionary() ? resources.shallowCopy()
                                            : QPDFObjectHandle::newDictionary();
    QPDFObjectHandle existing = newResources.getKey("/XObject");
    QPDFObjectHandle xobjects = existing.isDictionary()
                                    ? existing.shallowCopy()
                                    : QPDFObjectHandle::newDictionary();
    for (const auto &[name, object] : scanner.Replacements())
      xobjects.replaceKey(name, object.isIndirect()
                                    ? object
                                    : c.Pdf.makeIndirectObject(object));
    newResources.replaceKey("/XObject", xobjects);
  }
  return out;
}

// Takes annotations touching the areas off a page: comments, links, added
// text and pictures, and form fields (from the form too).
static void RemoveAnnotations(Context &c, QPDFPageObjectHelper &page) {
  QPDFObjectHandle object = page.getObjectHandle();
  QPDFObjectHandle annots = object.getKey("/Annots");
  if (!annots.isArray())
    return;
  std::vector<QPDFObjectHandle> kept;
  std::set<QPDFObjGen> removed, fields;
  QPDFAcroFormDocumentHelper forms(c.Pdf);
  for (QPDFObjectHandle a : annots.aitems()) {
    QPDFObjectHandle rect = a.isDictionary() ? a.getKey("/Rect")
                                             : QPDFObjectHandle::newNull();
    if (!rect.isRectangle() ||
        !TouchesAny(c, ToView(c.G, rect.getArrayAsRectangle()))) {
      kept.push_back(a);
      continue;
    }
    if (a.isIndirect())
      removed.insert(a.getObjGen());
    QPDFObjectHandle subtype = a.getKey("/Subtype");
    if (subtype.isName() && subtype.getName() == "/Widget") {
      QPDFFormFieldObjectHelper field =
          forms.getFieldForAnnotation(QPDFAnnotationObjectHelper(a));
      if (field.getObjectHandle().isIndirect())
        fields.insert(field.getObjectHandle().getObjGen());
    }
  }
  // Pop ups belong to what they pop up from.
  std::vector<QPDFObjectHandle> left;
  for (QPDFObjectHandle a : kept) {
    QPDFObjectHandle parent =
        a.isDictionary() ? a.getKey("/Parent") : QPDFObjectHandle::newNull();
    if (parent.isIndirect() && removed.count(parent.getObjGen()))
      continue;
    left.push_back(a);
  }
  if (left.empty())
    object.removeKey("/Annots");
  else
    object.replaceKey("/Annots", QPDFObjectHandle::newArray(left));
  if (!fields.empty())
    forms.removeFormFields(fields);
}

void Apply(QPDF &pdf, const std::vector<DocumentCore::Redaction> &redactions,
           uint32_t color) {
  std::map<uint32_t, std::vector<Rect>> byPage;
  for (const DocumentCore::Redaction &r : redactions)
    for (const Rect &area : r.Areas)
      if (area.X1 > area.X0 && area.Y1 > area.Y0)
        byPage[r.Page].push_back(area);
  if (byPage.empty())
    throw std::runtime_error("Nothing is marked for redaction.");

  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  for (auto &[index, boxes] : byPage) {
    if (index >= pages.size())
      throw std::runtime_error("That page no longer exists.");
    QPDFPageObjectHelper &page = pages[index];
    Context c{pdf, GetGeometry(page), boxes, color};

    std::string content;
    Pl_String contents("page", nullptr, content);
    page.pipeContents(&contents);
    QPDFObjectHandle resources = page.getAttribute("/Resources", false);
    QPDFObjectHandle newResources = resources;
    std::string redacted =
        RedactContent(c, content, resources, Identity, 0, newResources);
    if (newResources.isDictionary())
      page.getObjectHandle().replaceKey("/Resources", newResources);

    // Each area filled, over what's left there.
    const double r = ((color >> 16) & 0xFF) / 255.0;
    const double g = ((color >> 8) & 0xFF) / 255.0;
    const double b = (color & 0xFF) / 255.0;
    std::string fill = "q " + Number(r) + " " + Number(g) + " " + Number(b) +
                       " rg\n";
    for (const Rect &box : boxes) {
      auto [x0, y0] = ToPage(c.G, box.X0, box.Y0);
      auto [x1, y1] = ToPage(c.G, box.X1, box.Y1);
      fill += Number(std::min(x0, x1)) + " " + Number(std::min(y0, y1)) + " " +
              Number(std::abs(x1 - x0)) + " " + Number(std::abs(y1 - y0)) +
              " re\n";
    }
    fill += "f Q\n";
    page.getObjectHandle().replaceKey(
        "/Contents", QPDFObjectHandle::newStream(
                         &pdf, "q\n" + redacted + "\nQ\n" + fill));
    RemoveAnnotations(c, page);
  }
}

} // namespace PDFEdit::Redact
