// The shapes on slides, changed in the slide's XML.
#include "PPTXEdit/SlideShapes.h"

#include "PPTXEdit/Nodes.h"

#include "DOCX/Xml.h"

#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

namespace PPTXEdit {

using DocumentCore::NewSlideShape;
using DocumentCore::LineDash;
using DocumentCore::ShapeLook;
using DocumentCore::ShapeOrder;
using DocumentCore::SlideShape;
using DOCX::Child;
using DOCX::Ns;
using DOCX::Package;
using PPTX::PlacedShape;

namespace {

using Doc = std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)>;

bool IsP(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::P, name); }
long ToEmu(double points) { return std::lround(points * 12700); }

void SetLong(xmlNode *n, const char *name, long value) { xmlSetProp(n, X(name), X(std::to_string(value))); }
long GetLong(const xmlNode *n, const char *name) { return DOCX::Number(DOCX::Plain(n, name)).value_or(0); }

// A shape's non-visual properties' p:cNvPr: its id and name.
xmlNode *PropsOf(const xmlNode *shape) {
  for (const xmlNode *c = shape ? shape->children : nullptr; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && std::strncmp(C(c->name), "nv", 2) == 0)
      return Child(c, Ns::P, "cNvPr");
  return nullptr;
}

const xmlNode *TableOf(const xmlNode *shape) {
  return Child(Child(Child(shape, Ns::A, "graphic"), Ns::A, "graphicData"), Ns::A, "tbl");
}

// The shapes an element in the slide's tree stands for: itself, or every
// way an mc:AlternateContent has of drawing one.
std::vector<xmlNode *> Versions(xmlNode *element) {
  if (!DOCX::Is(element, Ns::MC, "AlternateContent"))
    return {element};
  std::vector<xmlNode *> out;
  for (xmlNode *c = element->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE)
      for (xmlNode *s = c->children; s; s = s->next)
        if (s->type == XML_ELEMENT_NODE)
          out.push_back(s);
  return out;
}

// The declaration of DrawingML's namespace in force at n.
xmlNs *DrawingNs(xmlNode *n) {
  for (const char *uri : {"http://schemas.openxmlformats.org/drawingml/2006/main",
                          "http://purl.oclc.org/ooxml/drawingml/main"})
    if (xmlNs *ns = xmlSearchNsByHref(n->doc, n, X(uri)))
      return ns;
  return xmlNewNs(n, X("http://schemas.openxmlformats.org/drawingml/2006/main"), X("a"));
}

xmlNode *First(xmlNode *parent, xmlNs *ns, const char *name) {
  xmlNode *n = xmlNewDocNode(parent->doc, ns, X(name), nullptr);
  if (parent->children)
    xmlAddPrevSibling(parent->children, n);
  else
    xmlAddChild(parent, n);
  return n;
}

// Where a shape says it is, made if it only takes its place from its
// layout; null for a kind there's no doing that for.
xmlNode *PlaceIn(xmlNode *shape) {
  if (IsP(shape, "graphicFrame")) {
    if (xmlNode *xfrm = Child(shape, Ns::P, "xfrm"))
      return xfrm;
    xmlNode *nv = Child(shape, Ns::P, "nvGraphicFramePr");
    if (!nv)
      return nullptr;
    xmlNode *xfrm = xmlNewDocNode(shape->doc, shape->ns, X("xfrm"), nullptr);
    xmlAddNextSibling(nv, xfrm);
    return xfrm;
  }
  xmlNode *props = Child(shape, Ns::P, IsP(shape, "grpSp") ? "grpSpPr" : "spPr");
  if (!props)
    return nullptr;
  if (xmlNode *xfrm = Child(props, Ns::A, "xfrm"))
    return xfrm;
  return IsP(shape, "grpSp") ? nullptr : First(props, DrawingNs(props), "xfrm");
}

// A table's columns and rows scaled with its box.
void ScaleTable(const xmlNode *table, double across, double down) {
  auto scale = [](xmlNode *n, const char *name, double by) {
    SetLong(n, name, std::max(1L, std::lround(GetLong(n, name) * by)));
  };
  for (xmlNode *c = Child(Child(table, Ns::A, "tblGrid"), Ns::A, "gridCol"); c; c = DOCX::Next(c, Ns::A, "gridCol"))
    scale(c, "w", across);
  for (xmlNode *r = Child(table, Ns::A, "tr"); r; r = DOCX::Next(r, Ns::A, "tr"))
    scale(r, "h", down);
}

// What a shape is given of a new place; numbers that are as they were are
// left alone, to the last EMU.
void Place(xmlNode *shape, const PlacedShape &was, const SlideShape &now) {
  xmlNode *xfrm = PlaceIn(shape);
  if (!xfrm)
    return;
  xmlNs *ns = DrawingNs(xfrm);
  xmlNode *off = Child(xfrm, Ns::A, "off"), *ext = Child(xfrm, Ns::A, "ext");
  const bool fresh = !off || !ext;
  if (!off)
    off = First(xfrm, ns, "off");
  if (!ext) {
    ext = xmlNewDocNode(xfrm->doc, ns, X("ext"), nullptr);
    xmlAddNextSibling(off, ext);
  }
  auto set = [&](xmlNode *n, const char *name, double before, double after) {
    if (fresh || std::fabs(before - after) > 0.004)
      SetLong(n, name, ToEmu(after));
  };
  const double w = now.Box.Width(), h = now.Box.Height();
  set(off, "x", was.X, now.Box.X0);
  set(off, "y", was.Y, now.Box.Y0);
  if (const xmlNode *table = TableOf(shape); table && was.W > 0 && was.H > 0 &&
                                             (std::fabs(was.W - w) > 0.004 || std::fabs(was.H - h) > 0.004))
    ScaleTable(table, w / was.W, h / was.H);
  set(ext, "cx", was.W, w);
  set(ext, "cy", was.H, h);
  if (fresh || std::fabs(was.Rotation - now.Rotation) > 0.0005) {
    long rot = std::lround(std::fmod(now.Rotation, 360.0) * 60000);
    if (rot < 0)
      rot += 21600000;
    if (rot)
      SetLong(xfrm, "rot", rot);
    else
      xmlUnsetProp(xfrm, X("rot"));
  }
  auto flag = [&](const char *name, bool before, bool after) {
    if (!fresh && before == after)
      return;
    if (after)
      xmlSetProp(xfrm, X(name), X("1"));
    else
      xmlUnsetProp(xfrm, X(name));
  };
  flag("flipH", was.FlipH, now.FlipH);
  flag("flipV", was.FlipV, now.FlipV);
}

// Attributes that name relationships (r:id, r:embed...), under n.
void EachReference(xmlNode *n, const std::function<void(xmlAttr *, const std::string &)> &f) {
  Each(n, [&](xmlNode *e) {
    for (xmlAttr *a = e->properties; a; a = a->next)
      if (DOCX::NamespaceOf(a) == Ns::R && a->children && a->children->content && *a->children->content)
        f(a, C(a->children->content));
  });
}

std::set<std::string> ReferencesIn(xmlNode *n) {
  std::set<std::string> out;
  EachReference(n, [&](xmlAttr *, const std::string &id) { out.insert(id); });
  return out;
}

// The id of the relationship to a diagram's drawing, which its data part
// names; empty if it doesn't.
std::string DrawingId(const std::string &data) {
  const size_t at = data.find("dataModelExt");
  const size_t from = at == std::string::npos ? at : data.find("relId=\"", at);
  if (from == std::string::npos)
    return {};
  const size_t end = data.find('"', from + 7);
  return end == std::string::npos ? "" : data.substr(from + 7, end - from - 7);
}

// Animations of shapes that are gone: each taken out with as much around
// it as was only about them.
void DropAnimations(xmlNode *root, const std::set<std::string> &ids) {
  xmlNode *timing = Child(root, Ns::P, "timing");
  if (!timing)
    return;
  auto gone = [&](const xmlNode *n) {
    const std::string name = C(n->name);
    return (name == "spTgt" || name == "inkTgt" || name == "subSp") && ids.count(DOCX::Plain(n, "spid").value_or(""));
  };
  auto only = [&](xmlNode *n) { // Every target under n is gone
    bool all = true;
    Each(n, [&](xmlNode *e) {
      const std::string name = C(e->name);
      if ((name == "spTgt" || name == "inkTgt" || name == "sldTgt" || name == "sndTgt") && !gone(e))
        all = false;
    });
    return all;
  };
  for (;;) {
    xmlNode *target = nullptr;
    Each(timing, [&](xmlNode *e) {
      if (!target && gone(e))
        target = e;
    });
    if (!target)
      break;
    xmlNode *drop = target;
    while (drop->parent != timing && only(drop->parent))
      drop = drop->parent;
    // A time node goes whole: its parts can't be missing.
    while (drop->parent != timing) {
      static const std::set<std::string> parts = {"childTnLst", "cTn", "cBhvr", "cMediaNode", "tgtEl", "spTgt", "inkTgt", "subSp"};
      if (!parts.count(C(drop->name)))
        break;
      drop = drop->parent;
    }
    if (drop->parent == timing) {
      Remove(timing);
      return;
    }
    Remove(drop);
  }
  std::vector<xmlNode *> builds;
  if (xmlNode *list = Child(timing, Ns::P, "bldLst")) {
    for (xmlNode *b = list->children; b; b = b->next)
      if (b->type == XML_ELEMENT_NODE && ids.count(DOCX::Plain(b, "spid").value_or("")))
        builds.push_back(b);
    for (xmlNode *b : builds)
      Remove(b);
    if (!xmlFirstElementChild(list))
      Remove(list);
  }
  // Nothing left to animate (what starts things on a click isn't).
  bool any = false;
  Each(timing, [&](xmlNode *e) {
    any = any || (std::strcmp(C(e->name), "tgtEl") == 0 && std::strcmp(C(e->parent->name), "cond") != 0);
  });
  if (!any)
    Remove(timing);
}

// The first shape that's painted in a group, or shape itself.
xmlNode *Painted(xmlNode *shape) {
  if (!IsP(shape, "grpSp"))
    return IsP(shape, "sp") || IsP(shape, "pic") || IsP(shape, "cxnSp") ? shape : nullptr;
  for (xmlNode *c = shape->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE)
      for (xmlNode *version : Versions(c))
        if (xmlNode *found = Painted(version))
          return found;
  return nullptr;
}

bool IsLine(const xmlNode *shape) {
  const std::string outline =
      DOCX::Plain(Child(Child(shape, Ns::P, "spPr"), Ns::A, "prstGeom"), "prst").value_or("");
  return IsP(shape, "cxnSp") || outline == "line" || outline == "straightConnector1";
}

constexpr const char *DashNames[] = {"solid", "sysDot", "dash", "dashDot", "lgDash"}; // By LineDash

LineDash DashOf(const std::vector<double> &pattern) {
  if (pattern.empty())
    return LineDash::Solid;
  if (pattern.size() > 2)
    return LineDash::DashDot;
  return pattern[0] < 4 ? LineDash::Dots : pattern[0] < 6 ? LineDash::Dashes : LineDash::LongDashes;
}

// What a new shape is called, as PowerPoint would.
const char *NameOf(const std::string &outline) {
  static const std::map<std::string, const char *> names = {
      {"text", "TextBox"},
      {"line", "Straight Connector"},
      {"arrow", "Straight Arrow Connector"},
      {"rect", "Rectangle"},
      {"roundRect", "Rectangle: Rounded Corners"},
      {"ellipse", "Oval"},
      {"triangle", "Isosceles Triangle"},
      {"rtTriangle", "Right Triangle"},
      {"diamond", "Diamond"},
      {"pentagon", "Pentagon"},
      {"hexagon", "Hexagon"},
      {"rightArrow", "Arrow: Right"},
      {"leftArrow", "Arrow: Left"},
      {"upArrow", "Arrow: Up"},
      {"downArrow", "Arrow: Down"},
      {"leftRightArrow", "Arrow: Left-Right"},
      {"chevron", "Arrow: Chevron"},
      {"star5", "Star: 5 Points"},
      {"heart", "Heart"},
      {"cloud", "Cloud"},
      {"wedgeRectCallout", "Speech Bubble: Rectangle"},
      {"wedgeRoundRectCallout", "Speech Bubble: Rectangle with Corners Rounded"},
      {"wedgeEllipseCallout", "Speech Bubble: Oval"},
  };
  const auto it = names.find(outline);
  return it == names.end() ? "Shape" : it->second;
}

} // namespace

// ---------------------------------------------------------------------------
// Finding

void SlideShapes::GetShapes(uint32_t page, std::vector<SlideShape> &out) {
  out.clear();
  if (page >= m_Slides.GetPageCount())
    return;
  const std::vector<SlideText::TextPlace> places = m_Text.PlacesOf(page);
  for (const PlacedShape &placed : m_Slides.ShapesOn(page)) {
    SlideShape s;
    s.Index = static_cast<uint32_t>(out.size());
    s.Name = DOCX::Plain(PropsOf(placed.Shape), "name").value_or("");
    s.Box = {static_cast<float>(placed.X), static_cast<float>(placed.Y), static_cast<float>(placed.X + placed.W),
             static_cast<float>(placed.Y + placed.H)};
    s.Rotation = static_cast<float>(placed.Rotation);
    s.FlipH = placed.FlipH;
    s.FlipV = placed.FlipV;
    s.Solid = true;
    bool textBox = false;
    if (IsP(placed.Shape, "pic")) {
      s.Type = SlideShape::Picture;
      s.KeepsRatio = true;
    } else if (IsP(placed.Shape, "grpSp")) {
      s.Type = SlideShape::Group;
    } else if (IsP(placed.Shape, "graphicFrame")) {
      s.Type = TableOf(placed.Shape)             ? SlideShape::Table
               : !ChartPart(page, placed.Shape).empty() ? SlideShape::Chart
                                                        : SlideShape::Other;
      s.Turns = false;
    } else {
      const std::string outline =
          DOCX::Plain(Child(Child(placed.Shape, Ns::P, "spPr"), Ns::A, "prstGeom"), "prst").value_or("");
      if (outline == "line" || outline == "straightConnector1")
        s.Type = SlideShape::Line;
      s.Solid = placed.Filled || IsP(placed.Shape, "cxnSp");
      textBox = placed.Placeholder ||
                DOCX::Plain(Child(Child(placed.Shape, Ns::P, "nvSpPr"), Ns::P, "cNvSpPr"), "txBox").value_or("0") != "0";
    }
    for (const SlideText::TextPlace &place : places) {
      const xmlNode *in = place.Body;
      while (in && in != placed.Element)
        in = in->parent;
      if (!in)
        continue;
      if (!s.CanFormatText)
        s.TextStart = place.Start;
      s.CanFormatText = true;
      s.TextAreas.push_back(s.Type == SlideShape::Table ? place.Box : place.Lines);
      s.HasText = s.HasText || !place.Empty;
      if (s.Type == SlideShape::Shape && !s.CanType) {
        s.CanType = true;
        s.TextEnd = place.End;
        s.TypesAnywhere = textBox && !placed.Filled;
        // An empty shape is picked up, not typed in, by a click.
        if (place.Empty && !textBox)
          s.TextAreas.clear();
      }
    }
    if (const xmlNode *painted = Painted(placed.Shape)) {
      const PPTX::ShapePaint paint = m_Slides.PaintOf(page, painted);
      const bool line = IsLine(painted);
      s.CanOutline = true;
      s.CanFill = IsP(painted, "sp") && !line;
      if (paint.Inside.Type == PPTX::Fill::Solid) {
        s.Look.Fill = paint.Inside.Colour.Hex();
        s.Look.Opacity = static_cast<float>(paint.Inside.Colour.A);
      }
      s.OtherFill = paint.Inside.Set() && paint.Inside.Type != PPTX::Fill::None && paint.Inside.Type != PPTX::Fill::Solid;
      if (paint.Edge.Paint.Type == PPTX::Fill::Solid)
        s.Look.Line = paint.Edge.Paint.Colour.Hex();
      s.Look.LineWidth = static_cast<float>(paint.Edge.Width);
      s.Look.Dash = DashOf(paint.Edge.Dashes);
      s.Look.ArrowStart = line && !paint.Edge.Head.Kind.empty();
      s.Look.ArrowEnd = line && !paint.Edge.Tail.Kind.empty();
      s.Look.Anchor = paint.Anchor == 'c'   ? DocumentCore::TextAnchor::Middle
                      : paint.Anchor == 'b' ? DocumentCore::TextAnchor::Bottom
                                            : DocumentCore::TextAnchor::Top;
    }
    out.push_back(std::move(s));
  }
}

SlideShapes::SlideShapes(PPTX::PPTXDocument &slides, SlideText &text, SlideDeck &deck)
    : m_Slides(slides), m_Text(text), m_Deck(deck) {
  m_Text.RemoveFrame = [this](uint32_t page, xmlNode *frame, std::string &error) {
    const std::vector<PlacedShape> all = m_Slides.ShapesOn(page);
    for (uint32_t i = 0; i < all.size(); ++i)
      if (all[i].Shape == frame)
        return RemoveShapes(page, {i}, error);
    Remove(frame); // One in a group
    m_Text.ChangeSlide(page, {});
    return true;
  };
}

bool SlideShapes::Find(uint32_t page, const std::vector<uint32_t> &indices, std::vector<PlacedShape> &all,
                       std::set<uint32_t> &which, std::string &error) {
  if (page < m_Slides.GetPageCount())
    all = m_Slides.ShapesOn(page);
  which = {indices.begin(), indices.end()};
  if (which.empty() || *which.rbegin() >= all.size()) {
    error = "There's no such shape on this slide";
    return false;
  }
  return true;
}

xmlNode *SlideShapes::TreeOf(uint32_t page) {
  xmlDoc *doc = page < m_Slides.GetPageCount() ? m_Slides.SlideXml(page) : nullptr;
  return doc ? Child(Child(xmlDocGetRootElement(doc), Ns::P, "cSld"), Ns::P, "spTree") : nullptr;
}

long SlideShapes::NewShapeId(uint32_t page) {
  long most = 1;
  Each(TreeOf(page), [&](xmlNode *n) {
    if (std::strcmp(C(n->name), "cNvPr") == 0)
      if (const long id = GetLong(n, "id"); id < 0x7FFFFFFF)
        most = std::max(most, id);
  });
  return most + 1;
}

std::string SlideShapes::Declarations(uint32_t page, std::string *relationships) {
  const xmlNode *tree = TreeOf(page);
  const bool strict = tree && tree->ns && std::strstr(C(tree->ns->href), "purl.oclc.org");
  const std::string r = strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                               : "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
  if (relationships)
    *relationships = r;
  return std::string(" xmlns:a=\"") +
         (strict ? "http://purl.oclc.org/ooxml/drawingml/main" : "http://schemas.openxmlformats.org/drawingml/2006/main") +
         "\" xmlns:r=\"" + r + "\" xmlns:p=\"" +
         (strict ? "http://purl.oclc.org/ooxml/presentationml/main"
                 : "http://schemas.openxmlformats.org/presentationml/2006/main") +
         "\"";
}

// ---------------------------------------------------------------------------
// Moving

bool SlideShapes::PlaceShapes(uint32_t page, const std::vector<SlideShape> &shapes, bool join, std::string &error) {
  std::vector<uint32_t> indices;
  for (const SlideShape &s : shapes) {
    indices.push_back(s.Index);
    for (float v : {s.Box.X0, s.Box.Y0, s.Box.X1, s.Box.Y1, s.Rotation})
      if (!std::isfinite(v) || std::fabs(v) > 100000.0f) {
        error = "That's too far from the slide";
        return false;
      }
    if (s.Box.X1 < s.Box.X0 || s.Box.Y1 < s.Box.Y0) {
      error = "A shape can't be smaller than nothing";
      return false;
    }
  }
  std::vector<PlacedShape> all;
  std::set<uint32_t> which;
  if (!Find(page, indices, all, which, error))
    return false;

  std::string what = "place " + std::to_string(page);
  for (uint32_t i : which)
    what += " " + std::to_string(i);
  for (SlideShape s : shapes) {
    const PlacedShape &was = all[s.Index];
    const bool resized =
        std::fabs(was.W - s.Box.Width()) > 0.004 || std::fabs(was.H - s.Box.Height()) > 0.004;
    const xmlNode *body = resized && IsP(was.Shape, "sp") ? Child(was.Shape, Ns::P, "txBody") : nullptr;
    const SlideText::Fitting before = body ? m_Text.FitOf(page, body) : SlideText::Fitting{};
    if (before.Known && before.Grows) {
      // As tall as its text, whatever's asked: only its width is taken, and
      // the height worked out again from that.
      s.Box.Y0 = static_cast<float>(was.Y);
      s.Box.Y1 = static_cast<float>(was.Y + was.H);
    }
    for (xmlNode *version : Versions(was.Element))
      Place(version, was, s);
    if (before.Known)
      m_Text.FitAgain(page, body, before, true);
    // Rows can't be shorter than their text.
    if (const xmlNode *table = resized ? TableOf(was.Shape) : nullptr)
      m_Text.FitTable(page, const_cast<xmlNode *>(table));
  }
  m_Text.ChangeSlide(page, {}, what, join);
  return true;
}

bool SlideShapes::OrderShapes(uint32_t page, std::vector<uint32_t> &indices, ShapeOrder order, std::string &error) {
  std::vector<PlacedShape> all;
  std::set<uint32_t> which;
  if (!Find(page, indices, all, which, error))
    return false;
  std::vector<uint32_t> now;
  const uint32_t count = static_cast<uint32_t>(all.size());
  for (uint32_t i = 0; i < count; ++i)
    now.push_back(i);
  auto chosen = [&](uint32_t i) { return which.count(i) > 0; };
  switch (order) {
  case ShapeOrder::ToFront:
    std::stable_partition(now.begin(), now.end(), [&](uint32_t i) { return !chosen(i); });
    break;
  case ShapeOrder::ToBack:
    std::stable_partition(now.begin(), now.end(), chosen);
    break;
  case ShapeOrder::Forward: // Each past the next that isn't chosen too
    for (uint32_t k = count - 1; k-- > 0;)
      if (chosen(now[k]) && !chosen(now[k + 1]))
        std::swap(now[k], now[k + 1]);
    break;
  case ShapeOrder::Backward:
    for (uint32_t k = 1; k < count; ++k)
      if (chosen(now[k]) && !chosen(now[k - 1]))
        std::swap(now[k], now[k - 1]);
    break;
  }
  indices.clear();
  for (uint32_t k = 0; k < count; ++k)
    if (chosen(now[k]))
      indices.push_back(k);
  if (std::is_sorted(now.begin(), now.end()))
    return true; // There already

  // Each into the place the one now there had, so what's between them (a
  // hidden shape) stays.
  std::vector<xmlNode *> marks;
  for (const PlacedShape &s : all) {
    marks.push_back(xmlNewDocComment(s.Element->doc, X("")));
    xmlAddPrevSibling(s.Element, marks.back());
  }
  for (uint32_t k = 0; k < count; ++k) {
    xmlAddPrevSibling(marks[k], all[now[k]].Element);
    Remove(marks[k]);
  }
  m_Text.ChangeSlide(page, {});
  return true;
}

// ---------------------------------------------------------------------------
// Looks

bool SlideShapes::Paint(uint32_t page, xmlNode *shape, const ShapeLook &look, const Palette &theme) {
  if (IsP(shape, "grpSp")) {
    bool any = false;
    for (xmlNode *c = shape->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        for (xmlNode *version : Versions(c))
          any = Paint(page, version, look, theme) || any;
    return any;
  }
  const bool filled = IsP(shape, "sp") && !IsLine(shape);
  if (!filled && !IsP(shape, "pic") && !IsLine(shape))
    return false;
  xmlNode *props = Child(shape, Ns::P, "spPr");
  if (!props)
    return false;
  const PPTX::ShapePaint now = m_Slides.PaintOf(page, shape);
  bool any = false;

  // DrawingML elements are made from one: something in props' namespace
  // isn't in it.
  xmlNode like = {};
  like.doc = shape->doc;
  like.ns = DrawingNs(props);
  auto make = [&](const char *name) { return xmlNewDocNode(shape->doc, like.ns, X(name), nullptr); };

  if (filled && (look.Set & (ShapeLook::SetFill | ShapeLook::SetOpacity))) {
    std::optional<uint32_t> colour;
    const bool solid = now.Inside.Type == PPTX::Fill::Solid;
    if (look.Set & ShapeLook::SetFill)
      colour = look.Fill;
    else if (solid)
      colour = now.Inside.Colour.Hex();
    // See-through only changes a colour: not a picture, or no fill.
    if ((look.Set & ShapeLook::SetFill) || solid) {
      const double alpha = look.Set & ShapeLook::SetOpacity ? std::clamp(look.Opacity, 0.0f, 1.0f)
                           : solid                          ? now.Inside.Colour.A
                                                            : 1.0;
      DropChildren(props, {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"});
      PutBefore(props, ColourElement(&like, "solidFill", colour, theme, alpha),
                {"ln", "effectLst", "effectDag", "scene3d", "sp3d", "extLst"});
      any = true;
    }
  }

  const uint32_t arrows = IsLine(shape) ? ShapeLook::SetArrowStart | ShapeLook::SetArrowEnd : 0u;
  if (look.Set & (ShapeLook::SetLine | ShapeLook::SetLineWidth | ShapeLook::SetDash | arrows)) {
    xmlNode *ln = Child(props, Ns::A, "ln");
    if (!ln) {
      ln = make("ln");
      PutBefore(props, ln, {"effectLst", "effectDag", "scene3d", "sp3d", "extLst"});
    }
    const bool drawn = now.Edge.Paint.Set() && now.Edge.Paint.Type != PPTX::Fill::None;
    if (look.Set & ShapeLook::SetLine) {
      DropChildren(ln, {"noFill", "solidFill", "gradFill", "pattFill"});
      PutBefore(ln, ColourElement(&like, "solidFill", look.Line, theme),
                {"prstDash", "custDash", "round", "bevel", "miter", "headEnd", "tailEnd", "extLst"});
    } else if (!drawn) {
      // A width or dashes for an outline there isn't: one the text's colour.
      DropChildren(ln, {"noFill", "solidFill", "gradFill", "pattFill"});
      xmlNode *fill = make("solidFill");
      xmlSetProp(xmlNewChild(fill, like.ns, X("schemeClr"), nullptr), X("val"), X("tx1"));
      PutBefore(ln, fill, {"prstDash", "custDash", "round", "bevel", "miter", "headEnd", "tailEnd", "extLst"});
    }
    if (look.Set & ShapeLook::SetLineWidth)
      SetLong(ln, "w", std::clamp(ToEmu(look.LineWidth), 0L, 20116800L));
    if (look.Set & ShapeLook::SetDash) {
      DropChildren(ln, {"prstDash", "custDash"});
      xmlNode *dash = make("prstDash");
      xmlSetProp(dash, X("val"), X(DashNames[static_cast<int>(look.Dash)]));
      PutBefore(ln, dash, {"round", "bevel", "miter", "headEnd", "tailEnd", "extLst"});
    }
    auto end = [&](const char *name, bool on, bool had, std::initializer_list<const char *> before) {
      if (on && had)
        return; // As it is, whatever kind
      DropChildren(ln, {name});
      xmlNode *n = make(name);
      xmlSetProp(n, X("type"), X(on ? "triangle" : "none"));
      PutBefore(ln, n, before);
    };
    if (look.Set & arrows & ShapeLook::SetArrowStart)
      end("headEnd", look.ArrowStart, !now.Edge.Head.Kind.empty(), {"tailEnd", "extLst"});
    if (look.Set & arrows & ShapeLook::SetArrowEnd)
      end("tailEnd", look.ArrowEnd, !now.Edge.Tail.Kind.empty(), {"extLst"});
    any = true;
  }

  if (look.Set & ShapeLook::SetAnchor)
    if (xmlNode *body = Child(shape, Ns::P, "txBody")) {
      xmlNode *text = Child(body, Ns::A, "bodyPr");
      if (!text)
        text = First(body, like.ns, "bodyPr");
      xmlSetProp(text, X("anchor"),
                 X(look.Anchor == DocumentCore::TextAnchor::Middle   ? "ctr"
                   : look.Anchor == DocumentCore::TextAnchor::Bottom ? "b"
                                                                     : "t"));
      any = true;
    }
  return any;
}

bool SlideShapes::SetLook(uint32_t page, const std::vector<uint32_t> &indices, const ShapeLook &look,
                          std::string &error) {
  std::vector<PlacedShape> all;
  std::set<uint32_t> which;
  if (!Find(page, indices, all, which, error))
    return false;
  const Palette theme = m_Slides.ThemeColours(page);
  bool any = false;
  for (uint32_t i : which)
    for (xmlNode *version : Versions(all[i].Element))
      any = Paint(page, version, look, theme) || any;
  if (any)
    m_Text.ChangeSlide(page, {});
  return true;
}

bool SlideShapes::FormatText(uint32_t page, const std::vector<uint32_t> &indices, const TextEdit &edit,
                             std::string &error) {
  std::vector<PlacedShape> all;
  std::set<uint32_t> which;
  if (!Find(page, indices, all, which, error))
    return false;
  // Where it all is first: positions stay as text is formatted.
  std::vector<std::pair<DocumentCore::TextPosition, DocumentCore::TextPosition>> stretches;
  for (const SlideText::TextPlace &place : m_Text.PlacesOf(page))
    for (uint32_t i : which) {
      const xmlNode *in = place.Body;
      while (in && in != all[i].Element)
        in = in->parent;
      if (in)
        stretches.emplace_back(place.Start, place.End);
    }
  return m_Text.AsOneStep([&] {
    for (const auto &[from, to] : stretches)
      if (!edit(m_Text, from, to, error))
        return false;
    return true;
  });
}

std::vector<uint32_t> SlideShapes::GetThemeColors(uint32_t page) {
  std::vector<uint32_t> out;
  for (const auto &[name, colour] : m_Slides.ThemeColours(page))
    out.push_back(colour);
  return out;
}

// ---------------------------------------------------------------------------
// Adding

xmlNode *SlideShapes::PutIn(uint32_t page, const std::string &xml) {
  xmlNode *tree = TreeOf(page);
  const Doc made(DOCX::Parse(xml), xmlFreeDoc);
  if (!tree || !made)
    return nullptr;
  xmlNode *n = xmlDocCopyNode(xmlDocGetRootElement(made.get()), tree->doc, 1);
  if (!n)
    return nullptr;
  if (xmlNode *last = Child(tree, Ns::P, "extLst"))
    xmlAddPrevSibling(last, n);
  else
    xmlAddChild(tree, n);
  Tidy(n);
  return n;
}

bool SlideShapes::AddShape(uint32_t page, const NewSlideShape &shape, uint32_t &index, std::string &error) {
  if (!TreeOf(page)) {
    error = "There's no such slide";
    return false;
  }
  const long id = NewShapeId(page);
  const bool text = shape.Outline == "text", line = shape.Outline == "line" || shape.Outline == "arrow";
  const std::string name = std::string(NameOf(shape.Outline)) + " " + std::to_string(id - 1);
  const double w = std::max(0.0f, shape.Box.Width()), h = std::max(0.0f, shape.Box.Height());
  const std::string place = std::string("<a:xfrm") + (shape.FlipH ? " flipH=\"1\"" : "") +
                            (shape.FlipV ? " flipV=\"1\"" : "") + "><a:off x=\"" + std::to_string(ToEmu(shape.Box.X0)) +
                            "\" y=\"" + std::to_string(ToEmu(shape.Box.Y0)) + "\"/><a:ext cx=\"" +
                            std::to_string(ToEmu(w)) + "\" cy=\"" + std::to_string(ToEmu(h)) + "\"/></a:xfrm>";
  const std::string props = "<p:cNvPr id=\"" + std::to_string(id) + "\" name=\"" + Escaped(name) + "\"/>";
  const std::string outline =
      "<a:prstGeom prst=\"" + (text ? "rect" : line ? (shape.Outline == "arrow" ? "straightConnector1" : "line") : Escaped(shape.Outline)) +
      "\"><a:avLst/></a:prstGeom>";
  // Looks from the theme, as PowerPoint's new shapes have.
  auto style = [](int lineAt, const char *shade, int fillAt, const char *font) {
    return "<p:style><a:lnRef idx=\"" + std::to_string(lineAt) + "\"><a:schemeClr val=\"accent1\">" + shade +
           "</a:schemeClr></a:lnRef><a:fillRef idx=\"" + std::to_string(fillAt) +
           "\"><a:schemeClr val=\"accent1\"/></a:fillRef><a:effectRef idx=\"0\"><a:schemeClr val=\"accent1\"/>"
           "</a:effectRef><a:fontRef idx=\"minor\"><a:schemeClr val=\"" +
           font + "\"/></a:fontRef></p:style>";
  };
  std::string xml = "<p:" + std::string(line ? "cxnSp" : "sp") + Declarations(page) + ">";
  if (line)
    xml += "<p:nvCxnSpPr>" + props + "<p:cNvCxnSpPr/><p:nvPr/></p:nvCxnSpPr><p:spPr>" + place + outline +
           (shape.Outline == "arrow" ? "<a:ln><a:tailEnd type=\"triangle\"/></a:ln>" : "") + "</p:spPr>" +
           style(1, "", 0, "tx1") + "</p:cxnSp>";
  else if (text)
    xml += "<p:nvSpPr>" + props + "<p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr><p:spPr>" + place + outline +
           "<a:noFill/></p:spPr><p:txBody><a:bodyPr wrap=\"square\" rtlCol=\"0\"><a:spAutoFit/></a:bodyPr><a:lstStyle/>"
           "<a:p><a:endParaRPr lang=\"en-US\"/></a:p></p:txBody></p:sp>";
  else
    xml += "<p:nvSpPr>" + props + "<p:cNvSpPr/><p:nvPr/></p:nvSpPr><p:spPr>" + place + outline + "</p:spPr>" +
           style(2, "<a:shade val=\"50000\"/>", 1, "lt1") +
           "<p:txBody><a:bodyPr rtlCol=\"0\" anchor=\"ctr\"/><a:lstStyle/><a:p><a:pPr algn=\"ctr\"/>"
           "<a:endParaRPr lang=\"en-US\"/></a:p></p:txBody></p:sp>";
  if (!PutIn(page, xml)) {
    error = "The shape couldn't be made";
    return false;
  }
  index = static_cast<uint32_t>(m_Slides.ShapesOn(page).size()) - 1;
  m_Text.ChangeSlide(page, {});
  return true;
}

bool SlideShapes::AddPicture(uint32_t page, DocumentCore::Point centre, const std::filesystem::path &file,
                             uint32_t &index, std::string &error) {
  std::ifstream in(file, std::ios::binary);
  std::stringstream read;
  read << in.rdbuf();
  std::string bytes = read.str();
  if (!in || bytes.empty()) {
    error = "The picture couldn't be read";
    return false;
  }
  const struct {
    const char *Magic;
    size_t Length;
    const char *Extension;
  } kinds[] = {{"\x89PNG", 4, "png"}, {"\xFF\xD8\xFF", 3, "jpeg"}, {"GIF8", 4, "gif"}, {"BM", 2, "bmp"}};
  std::string extension;
  for (const auto &k : kinds)
    if (bytes.size() >= k.Length && !std::memcmp(bytes.data(), k.Magic, k.Length))
      extension = k.Extension;
  int pw = 0, ph = 0, components = 0;
  if (extension.empty() ||
      !stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()), &pw, &ph,
                             &components) ||
      pw <= 0 || ph <= 0) {
    error = "Only PNG, JPEG, GIF and BMP pictures can be put in";
    return false;
  }
  if (!TreeOf(page)) {
    error = "There's no such slide";
    return false;
  }
  // The picture, once however many times it's put in, and the slide's
  // relationship to it.
  m_Deck.NoteOriginal();
  SlideText::Parts parts;
  std::string part;
  for (const auto &[name, had] : m_Slides.Parts().Added())
    if (name.rfind("ppt/media/", 0) == 0 && had == bytes)
      part = name;
  if (part.empty())
    part = m_Deck.NewName("ppt/media/image1." + extension, parts);
  parts[part] = std::move(bytes);
  std::string r;
  const std::string declarations = Declarations(page, &r);
  const std::string own = m_Slides.SlidePart(page);
  const std::string id = m_Deck.Relate(own, r, "image", part, parts);
  if (id.empty()) {
    error = "This slide can't have pictures put in";
    return false;
  }

  // Its pixels at 96 to the inch, or less to leave some of the slide round
  // it.
  const DocumentCore::PageSize size = m_Slides.GetPageSize(page);
  const double fit = std::min({1.0, size.Width * 0.9 / (pw * 0.75), size.Height * 0.9 / (ph * 0.75)});
  const double w = pw * 0.75 * fit, h = ph * 0.75 * fit;
  const long shape = NewShapeId(page);
  if (!PutIn(page, "<p:pic" + declarations + "><p:nvPicPr><p:cNvPr id=\"" + std::to_string(shape) + "\" name=\"Picture " +
                       std::to_string(shape - 1) + "\" descr=\"" + Escaped(file.stem().string()) +
                       "\"/><p:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></p:cNvPicPr><p:nvPr/></p:nvPicPr>"
                       "<p:blipFill><a:blip r:embed=\"" +
                       id + "\"/><a:stretch><a:fillRect/></a:stretch></p:blipFill><p:spPr><a:xfrm><a:off x=\"" +
                       std::to_string(ToEmu(centre.X - w / 2)) + "\" y=\"" + std::to_string(ToEmu(centre.Y - h / 2)) +
                       "\"/><a:ext cx=\"" + std::to_string(ToEmu(w)) + "\" cy=\"" + std::to_string(ToEmu(h)) +
                       "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr></p:pic>")) {
    error = "The picture couldn't be put in";
    return false;
  }
  index = static_cast<uint32_t>(m_Slides.ShapesOn(page).size()) - 1;
  m_Text.ChangeSlide(page, std::move(parts));
  return true;
}

bool SlideShapes::DuplicateShapes(uint32_t page, const std::vector<uint32_t> &indices, std::vector<uint32_t> &copies,
                                  std::string &error) {
  std::vector<PlacedShape> all;
  std::set<uint32_t> which;
  if (!Find(page, indices, all, which, error))
    return false;
  const std::string own = m_Slides.SlidePart(page), relsPart = Package::RelsPath(own);
  SlideText::Parts parts;
  Doc rels(nullptr, xmlFreeDoc);
  if (auto bytes = m_Deck.Read(relsPart, parts))
    rels.reset(DOCX::Parse(*bytes));
  xmlNode *list = rels ? xmlDocGetRootElement(rels.get()) : nullptr;
  const DOCX::Relationships known = m_Slides.Parts().RelationshipsOf(own);
  auto relationship = [&](const std::string &id) -> xmlNode * {
    for (xmlNode *r = list ? list->children : nullptr; r; r = r->next)
      if (r->type == XML_ELEMENT_NODE && DOCX::Plain(r, "Id").value_or("") == id)
        return r;
    return nullptr;
  };

  long next = NewShapeId(page);
  xmlNode *tree = TreeOf(page), *last = Child(tree, Ns::P, "extLst");
  copies.clear();
  for (uint32_t i : which) {
    const PlacedShape &was = all[i];
    xmlNode *copy = xmlDocCopyNode(was.Element, was.Element->doc, 1);
    if (!copy)
      continue;
    if (last)
      xmlAddPrevSibling(last, copy);
    else
      xmlAddChild(tree, copy);
    Tidy(copy);

    // Ids of its own (the same for each way of drawing one), and what
    // joins the copies joined to them.
    std::map<std::string, std::string> renamed;
    std::vector<xmlNode *> drop;
    Each(copy, [&](xmlNode *n) {
      const std::string name = C(n->name);
      if (name == "cNvPr") {
        const std::string id = DOCX::Plain(n, "id").value_or("");
        if (!renamed.count(id))
          renamed[id] = std::to_string(next++);
        xmlSetProp(n, X("id"), X(renamed[id]));
      } else if (name == "creationId" && n->parent && std::strcmp(C(n->parent->name), "ext") == 0) {
        drop.push_back(n->parent);
      }
    });
    for (xmlNode *n : drop) {
      xmlNode *exts = n->parent;
      Remove(n);
      if (exts && !xmlFirstElementChild(exts))
        Remove(exts);
    }
    drop.clear();
    Each(copy, [&](xmlNode *n) {
      if (std::strcmp(C(n->name), "stCxn") != 0 && std::strcmp(C(n->name), "endCxn") != 0)
        return;
      if (auto it = renamed.find(DOCX::Plain(n, "id").value_or("")); it != renamed.end())
        xmlSetProp(n, X("id"), X(it->second));
      else
        drop.push_back(n);
    });
    for (xmlNode *n : drop)
      Remove(n);

    // Charts and the like of its own; pictures are shared.
    std::map<std::string, std::string> copied, ids;
    std::vector<std::pair<xmlAttr *, std::string>> references;
    EachReference(copy, [&](xmlAttr *a, const std::string &id) { references.emplace_back(a, id); });
    auto copyOf = [&](const std::string &id) -> std::string {
      if (auto it = ids.find(id); it != ids.end())
        return it->second;
      const auto rel = known.find(id);
      const xmlNode *r = relationship(id);
      if (rel == known.end() || !r || rel->second.External || SlideDeck::Shared(rel->second.Type) ||
          !m_Deck.Read(rel->second.Target, parts))
        return ids[id] = id;
      m_Deck.NoteOriginal();
      const std::string part = m_Deck.CopyPart(rel->second.Target, copied, parts);
      xmlNode *made = xmlCopyNode(const_cast<xmlNode *>(r), 1);
      const std::string fresh = SlideDeck::NewId(list);
      xmlSetProp(made, X("Id"), X(fresh));
      xmlSetProp(made, X("Target"), X(SlideDeck::Relative(own, part)));
      xmlAddChild(list, made);
      return ids[id] = fresh;
    };
    for (auto &[a, id] : references) {
      const std::string to = copyOf(id);
      if (to == id)
        continue;
      xmlSetNsProp(a->parent, a->ns, a->name, X(to));
      // A diagram's data names its drawing.
      const auto rel = known.find(id);
      const auto data = copied.find(rel->second.Target);
      if (rel->second.Type != "diagramData" || data == copied.end())
        continue;
      std::string &bytes = *parts[data->second];
      if (const std::string drawing = DrawingId(bytes); !drawing.empty())
        if (const std::string its = copyOf(drawing); its != drawing) {
          const std::string says = "relId=\"" + drawing + "\"";
          if (const size_t at = bytes.find(says); at != std::string::npos)
            bytes.replace(at, says.size(), "relId=\"" + its + "\"");
        }
    }

    SlideShape moved;
    constexpr double Aside = 14.4;
    moved.Box = {static_cast<float>(was.X + Aside), static_cast<float>(was.Y + Aside),
                 static_cast<float>(was.X + was.W + Aside), static_cast<float>(was.Y + was.H + Aside)};
    moved.Rotation = static_cast<float>(was.Rotation);
    moved.FlipH = was.FlipH;
    moved.FlipV = was.FlipV;
    for (xmlNode *version : Versions(copy))
      Place(version, was, moved);
    copies.push_back(static_cast<uint32_t>(all.size() + copies.size()));
  }
  if (!parts.empty())
    parts[relsPart] = Serialize(rels.get());
  m_Text.ChangeSlide(page, std::move(parts));
  return true;
}

// ---------------------------------------------------------------------------
// Deleting

bool SlideShapes::RemoveShapes(uint32_t page, const std::vector<uint32_t> &indices, std::string &error) {
  std::vector<PlacedShape> all;
  std::set<uint32_t> which;
  if (!Find(page, indices, all, which, error))
    return false;
  xmlNode *root = xmlDocGetRootElement(m_Slides.SlideXml(page));
  std::set<std::string> ids, references;
  for (uint32_t i : which) {
    Each(all[i].Element, [&](xmlNode *n) {
      if (std::strcmp(C(n->name), "cNvPr") == 0)
        ids.insert(DOCX::Plain(n, "id").value_or(""));
    });
    references.merge(ReferencesIn(all[i].Element));
  }
  for (uint32_t i : which)
    Remove(all[i].Element);

  // What named them.
  DropAnimations(root, ids);
  std::vector<xmlNode *> drop;
  Each(root, [&](xmlNode *n) {
    if ((std::strcmp(C(n->name), "stCxn") == 0 || std::strcmp(C(n->name), "endCxn") == 0) &&
        ids.count(DOCX::Plain(n, "id").value_or("")))
      drop.push_back(n);
  });
  for (xmlNode *n : drop)
    Remove(n);

  // Pictures, charts and links only they used.
  const std::string own = m_Slides.SlidePart(page), relsPart = Package::RelsPath(own);
  const DOCX::Relationships known = m_Slides.Parts().RelationshipsOf(own);
  for (const std::string &id : ReferencesIn(root))
    references.erase(id);
  for (const std::string &id : std::set<std::string>(references))
    if (auto rel = known.find(id); rel != known.end() && rel->second.Type == "diagramData")
      if (auto data = m_Slides.Parts().Read(rel->second.Target))
        references.insert(DrawingId(*data));
  SlideText::Parts parts;
  if (!references.empty())
    if (auto bytes = m_Deck.Read(relsPart, parts))
      if (const Doc rels(DOCX::Parse(*bytes), xmlFreeDoc); rels) {
        drop.clear();
        for (xmlNode *r = xmlDocGetRootElement(rels.get())->children; r; r = r->next)
          if (r->type == XML_ELEMENT_NODE && references.count(DOCX::Plain(r, "Id").value_or("")))
            drop.push_back(r);
        for (xmlNode *r : drop)
          Remove(r);
        if (!drop.empty()) {
          m_Deck.NoteOriginal();
          parts[relsPart] = Serialize(rels.get());
        }
      }
  m_Text.ChangeSlide(page, std::move(parts));
  return true;
}

} // namespace PPTXEdit
