// Slides drawn: the background, the master's and layout's own shapes, then
// the slide's, each placeholder taking what it doesn't say itself (its
// place, outline, fill, line, text box) from its layout's placeholder and
// the master's.
#include "PPTX/PPTXDocument.h"

#include "DOCX/Chart.h"
#include "DOCX/Styles.h"
#include "DOCX/Xml.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PPTX {

using DOCX::Child;
using DOCX::Ns;

namespace {

bool IsP(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::P, name); }
bool IsA(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::A, name); }

const char *LocalName(const xmlNode *n) { return reinterpret_cast<const char *>(n->name); }

// A shape's non-visual properties (p:nvSpPr, p:nvPicPr...).
const xmlNode *NonVisual(const xmlNode *shape) {
  for (const xmlNode *c = shape ? shape->children : nullptr; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && std::strncmp(LocalName(c), "nv", 2) == 0)
      return c;
  return nullptr;
}

const xmlNode *PlaceholderOf(const xmlNode *shape) {
  return Child(Child(NonVisual(shape), Ns::P, "nvPr"), Ns::P, "ph");
}

bool Hidden(const xmlNode *shape) {
  const xmlNode *c = Child(NonVisual(shape), Ns::P, "cNvPr");
  return c && Flag(c, "hidden", false);
}

// The kinds of placeholder that stand for one another when matched by
// type.
std::string Normalised(const std::string &type) {
  if (type == "ctrTitle" || type == "title")
    return "title";
  if (type.empty() || type == "obj" || type == "body" || type == "subTitle")
    return "body";
  return type;
}

struct Box {
  double X = 0, Y = 0, W = 0, H = 0;
  double Rotation = 0; // Degrees clockwise
  bool FlipH = false, FlipV = false;
  bool Has = false;
};

Box ReadXfrm(const xmlNode *xfrm);

// A box in a group's children's space, in the group's: boxes are mapped,
// not drawn scaled, so lines and text stay their own size.
template <typename S> Box Mapped(Box b, const S &scope) {
  if (!b.Has)
    return b;
  b.X = (b.X - scope.ChildX) * scope.ScaleX;
  b.Y = (b.Y - scope.ChildY) * scope.ScaleY;
  b.W *= scope.ScaleX;
  b.H *= scope.ScaleY;
  return b;
}

Box ReadXfrm(const xmlNode *xfrm) {
  Box b;
  if (!xfrm)
    return b;
  const xmlNode *off = Child(xfrm, Ns::A, "off"), *ext = Child(xfrm, Ns::A, "ext");
  if (!off || !ext)
    return b;
  b.X = Emu(Long(off, "x").value_or(0));
  b.Y = Emu(Long(off, "y").value_or(0));
  b.W = Emu(Long(ext, "cx").value_or(0));
  b.H = Emu(Long(ext, "cy").value_or(0));
  b.Rotation = Degrees(Long(xfrm, "rot").value_or(0));
  b.FlipH = Flag(xfrm, "flipH", false);
  b.FlipV = Flag(xfrm, "flipV", false);
  b.Has = true;
  return b;
}

// Into the box's own space: (0, 0) its top left, turned and flipped about
// its centre.
void Enter(cairo_t *cr, const Box &b, bool flips = true) {
  cairo_translate(cr, b.X + b.W / 2, b.Y + b.H / 2);
  if (b.Rotation != 0)
    cairo_rotate(cr, b.Rotation * M_PI / 180.0);
  if (flips && (b.FlipH || b.FlipV))
    cairo_scale(cr, b.FlipH ? -1 : 1, b.FlipV ? -1 : 1);
  cairo_translate(cr, -b.W / 2, -b.H / 2);
}

void SetSource(cairo_t *cr, const Rgba &c) { cairo_set_source_rgba(cr, c.R, c.G, c.B, c.A); }

DOCX::Theme ChartTheme(const Theme *theme) {
  DOCX::Theme t;
  if (theme) {
    t.Major = theme->Major;
    t.Minor = theme->Minor;
    t.Colours = theme->Colours;
  }
  return t;
}

} // namespace

// ---------------------------------------------------------------------------
// Placeholders

const xmlNode *PPTXDocument::FindPlaceholder(const xmlNode *tree, const std::string &type,
                                             std::optional<long> idx, bool masterLevel) const {
  if (!tree)
    return nullptr;
  const xmlNode *byType = nullptr;
  const std::string want = Normalised(type);
  for (const xmlNode *sp = tree->children; sp; sp = sp->next) {
    if (sp->type != XML_ELEMENT_NODE)
      continue;
    const xmlNode *ph = PlaceholderOf(sp);
    if (!ph)
      continue;
    const std::string theirs = Text(ph, "type").value_or("");
    if (!masterLevel && idx) {
      if (Long(ph, "idx").value_or(0) == *idx)
        return sp;
    }
    if (!byType) {
      if (masterLevel ? Normalised(theirs.empty() ? "body" : theirs) == want
                      : Normalised(theirs) == want && (type.empty() || !theirs.empty() || want == "body"))
        byType = sp;
    }
  }
  // An idx with no match falls back to the type, but a body placeholder
  // (the type for all those without one) only to a body.
  return byType;
}

PPTXDocument::Chain PPTXDocument::ChainOf(const xmlNode *sp, const Scope &scope) const {
  Chain chain;
  chain.Own = sp;
  const xmlNode *ph = PlaceholderOf(sp);
  if (!ph)
    return chain;
  const std::optional<std::string> ownType = Text(ph, "type");
  const std::optional<long> idx = Long(ph, "idx");
  std::string type = ownType.value_or("");
  auto treeOf = [](xmlDoc *doc) -> const xmlNode * {
    return doc ? Child(Child(xmlDocGetRootElement(doc), Ns::P, "cSld"), Ns::P, "spTree") : nullptr;
  };
  if (scope.Kind == 0 && scope.LayoutPart) {
    chain.Layout = FindPlaceholder(treeOf(scope.LayoutPart->Doc), type, idx, false);
    if (chain.Layout && !ownType)
      if (auto t = Text(PlaceholderOf(chain.Layout), "type"))
        type = *t;
  }
  if (scope.Kind <= 1 && scope.MasterPart)
    chain.Master = FindPlaceholder(treeOf(scope.MasterPart->Doc), type.empty() ? "body" : type, std::nullopt, true);
  chain.Type = type.empty() ? "obj" : type;
  return chain;
}

// ---------------------------------------------------------------------------
// Slides

PPTXDocument::Scope PPTXDocument::ScopeOf(uint32_t index, xmlDoc *doc) {
  const int layoutIndex = LayoutOf(index);
  const Layout *layout = layoutIndex >= 0 ? &m_Layouts[layoutIndex] : nullptr;
  const Master *master = layout && layout->Master >= 0 ? &m_Masters[layout->Master] : nullptr;
  Scope scope;
  scope.Slide = index;
  scope.SlideDoc = doc;
  scope.LayoutPart = layout;
  scope.MasterPart = master;
  scope.Colours.Palette = master ? &master->Look : nullptr;
  if (master)
    scope.Colours.Map = master->ColourMap;
  // A colour map of the layout's or the slide's own, over the master's.
  auto overrideMap = [&](const xmlNode *r) {
    const xmlNode *over = Child(Child(r, Ns::P, "clrMapOvr"), Ns::A, "overrideClrMapping");
    for (const xmlAttr *a = over ? over->properties : nullptr; a; a = a->next)
      if (a->children && a->children->content)
        scope.Colours.Map[LocalName(reinterpret_cast<const xmlNode *>(a))] =
            reinterpret_cast<const char *>(a->children->content);
  };
  const xmlNode *layoutRoot = layout && layout->Doc ? xmlDocGetRootElement(layout->Doc) : nullptr;
  overrideMap(layoutRoot);
  overrideMap(xmlDocGetRootElement(doc));
  scope.Rels = &m_Package.RelationshipsOf(m_Slides[index].Part);
  return scope;
}

void PPTXDocument::DrawSlide(cairo_t *cr, uint32_t index, Collect *collect) {
  const int layoutIndex = LayoutOf(index);
  xmlDoc *doc = SlideDoc(index);
  const xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  if (!root)
    return;
  const Layout *layout = layoutIndex >= 0 ? &m_Layouts[layoutIndex] : nullptr;
  const Master *master = layout && layout->Master >= 0 ? &m_Masters[layout->Master] : nullptr;

  Scope scope = ScopeOf(index, doc);
  const xmlNode *layoutRoot = layout && layout->Doc ? xmlDocGetRootElement(layout->Doc) : nullptr;
  const xmlNode *masterRoot = master && master->Doc ? xmlDocGetRootElement(master->Doc) : nullptr;

  DrawBackground(cr, root, layout, master, scope);

  // The master's shapes, then the layout's, unless the slide (or for the
  // master's, the layout) hides them.
  const bool slideShows = Flag(root, "showMasterSp", true);
  const bool layoutShows = Flag(layoutRoot, "showMasterSp", true);
  auto treeOf = [](const xmlNode *r) { return Child(Child(r, Ns::P, "cSld"), Ns::P, "spTree"); };
  if (slideShows && layoutShows && masterRoot) {
    Scope s = scope;
    s.Kind = 2;
    s.Rels = &m_Package.RelationshipsOf(master->Part);
    DrawTree(cr, treeOf(masterRoot), s, false, collect, nullptr);
  }
  if (slideShows && layoutRoot) {
    Scope s = scope;
    s.Kind = 1;
    s.Rels = &m_Package.RelationshipsOf(layout->Part);
    DrawTree(cr, treeOf(layoutRoot), s, false, collect, nullptr);
  }
  DrawTree(cr, treeOf(root), scope, true, collect, nullptr);
}

void PPTXDocument::DrawBackground(cairo_t *cr, const xmlNode *slideRoot, const Layout *layout,
                                  const Master *master, const Scope &scope) {
  struct Level {
    const xmlNode *Root;
    std::string Part;
  } levels[] = {
      {slideRoot, m_Slides[scope.Slide].Part},
      {layout && layout->Doc ? xmlDocGetRootElement(layout->Doc) : nullptr, layout ? layout->Part : ""},
      {master && master->Doc ? xmlDocGetRootElement(master->Doc) : nullptr, master ? master->Part : ""},
  };
  for (const Level &level : levels) {
    const xmlNode *bg = Child(Child(level.Root, Ns::P, "cSld"), Ns::P, "bg");
    if (!bg)
      continue;
    const DOCX::Relationships &rels = m_Package.RelationshipsOf(level.Part);
    Fill fill;
    if (const xmlNode *props = Child(bg, Ns::P, "bgPr")) {
      fill = ReadFill(props, scope.Colours, rels);
    } else if (const xmlNode *ref = Child(bg, Ns::P, "bgRef")) {
      ColourContext colours = scope.Colours;
      colours.Placeholder = ReadColour(ref, scope.Colours);
      if (scope.Colours.Palette)
        fill = ThemeFill(*scope.Colours.Palette, static_cast<int>(Long(ref, "idx").value_or(0)), colours,
                         master ? m_Package.RelationshipsOf(master->ThemePart) : rels);
    }
    if (!fill.Set())
      continue;
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, m_Width, m_Height);
    PaintFill(cr, fill, m_Width, m_Height, 0);
    cairo_new_path(cr);
    cairo_restore(cr);
    return;
  }
}

void PPTXDocument::DrawTree(cairo_t *cr, const xmlNode *tree, const Scope &scope, bool placeholders,
                            Collect *collect, const Fill *groupFill) {
  for (const xmlNode *c = tree ? tree->children : nullptr; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE)
      continue;
    const xmlNode *shape = c;
    // Markup compatibility: what PowerPoint 2007 would draw (its Fallback),
    // which every newer kind of shape has.
    if (DOCX::Is(c, Ns::MC, "AlternateContent")) {
      const xmlNode *pick = Child(c, Ns::MC, "Fallback");
      if (!pick || !pick->children)
        pick = Child(c, Ns::MC, "Choice");
      if (!pick)
        continue;
      for (const xmlNode *k = pick->children; k; k = k->next)
        if (k->type == XML_ELEMENT_NODE) {
          shape = k;
          break;
        }
      if (shape == c)
        continue;
    }
    if (Hidden(shape))
      continue;
    if (!placeholders && PlaceholderOf(shape))
      continue;
    cairo_save(cr);
    if (IsP(shape, "sp") || IsP(shape, "cxnSp"))
      DrawShape(cr, shape, scope, collect, groupFill);
    else if (IsP(shape, "pic"))
      DrawPicture(cr, shape, scope, collect);
    else if (IsP(shape, "grpSp"))
      DrawGroup(cr, shape, scope, collect, groupFill);
    else if (IsP(shape, "graphicFrame"))
      DrawFrame(cr, shape, scope, collect);
    cairo_restore(cr);
  }
}

// The same shapes as DrawTree goes through, for their text.
static void BodiesIn(xmlNode *tree, std::vector<xmlNode *> &out) {
  for (xmlNode *shape = tree ? tree->children : nullptr; shape; shape = shape->next) {
    if (shape->type != XML_ELEMENT_NODE || Hidden(shape))
      continue;
    if (IsP(shape, "sp")) {
      xmlNode *body = Child(shape, Ns::P, "txBody");
      if (body && Child(body, Ns::A, "p"))
        out.push_back(body);
    } else if (IsP(shape, "grpSp")) {
      BodiesIn(shape, out);
    } else if (IsP(shape, "graphicFrame")) {
      const xmlNode *tbl = Child(Child(Child(shape, Ns::A, "graphic"), Ns::A, "graphicData"), Ns::A, "tbl");
      for (xmlNode *tr = Child(tbl, Ns::A, "tr"); tr; tr = DOCX::Next(tr, Ns::A, "tr"))
        for (xmlNode *tc = Child(tr, Ns::A, "tc"); tc; tc = DOCX::Next(tc, Ns::A, "tc")) {
          if (Flag(tc, "hMerge", false) || Flag(tc, "vMerge", false))
            continue;
          xmlNode *body = Child(tc, Ns::A, "txBody");
          if (body && Child(body, Ns::A, "p"))
            out.push_back(body);
        }
    }
  }
}

std::vector<xmlNode *> PPTXDocument::TextBodies(uint32_t index) {
  std::vector<xmlNode *> out;
  if (xmlDoc *doc = index < m_Slides.size() ? SlideDoc(index) : nullptr)
    BodiesIn(Child(Child(xmlDocGetRootElement(doc), Ns::P, "cSld"), Ns::P, "spTree"), out);
  return out;
}

// ---------------------------------------------------------------------------
// Shapes

namespace {

// The first of the chain's (own, layout's, master's) to have it.
template <typename F> const xmlNode *First(const xmlNode *const (&chain)[3], F &&get) {
  for (const xmlNode *n : chain)
    if (n)
      if (const xmlNode *v = get(n))
        return v;
  return nullptr;
}

} // namespace

std::vector<PlacedShape> PPTXDocument::ShapesOn(uint32_t index) {
  std::vector<PlacedShape> out;
  xmlDoc *doc = index < m_Slides.size() ? SlideDoc(index) : nullptr;
  if (!doc)
    return out;
  const Scope scope = ScopeOf(index, doc);
  xmlNode *tree = Child(Child(xmlDocGetRootElement(doc), Ns::P, "cSld"), Ns::P, "spTree");
  for (xmlNode *c = tree ? tree->children : nullptr; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE)
      continue;
    xmlNode *shape = c;
    if (DOCX::Is(c, Ns::MC, "AlternateContent")) {
      // The one DrawTree draws.
      xmlNode *pick = Child(c, Ns::MC, "Fallback");
      if (!pick || !pick->children)
        pick = Child(c, Ns::MC, "Choice");
      shape = pick ? xmlFirstElementChild(pick) : nullptr;
    }
    if (!shape || Hidden(shape))
      continue;
    const Chain chain = ChainOf(shape, scope);
    const xmlNode *const levels[3] = {chain.Own, chain.Layout, chain.Master};
    const xmlNode *xfrm = nullptr;
    if (IsP(shape, "grpSp"))
      xfrm = Child(Child(shape, Ns::P, "grpSpPr"), Ns::A, "xfrm");
    else if (IsP(shape, "graphicFrame"))
      xfrm = Child(shape, Ns::P, "xfrm");
    else if (!IsP(shape, "sp") && !IsP(shape, "pic") && !IsP(shape, "cxnSp"))
      continue;
    if (!xfrm && !IsP(shape, "grpSp"))
      xfrm = First(levels, [](const xmlNode *n) { return Child(Child(n, Ns::P, "spPr"), Ns::A, "xfrm"); });
    const Box box = ReadXfrm(xfrm);
    if (!box.Has)
      continue;
    PlacedShape placed;
    placed.Element = c;
    placed.Shape = shape;
    placed.X = box.X;
    placed.Y = box.Y;
    placed.W = box.W;
    placed.H = box.H;
    placed.Rotation = box.Rotation;
    placed.FlipH = box.FlipH;
    placed.FlipV = box.FlipV;
    placed.Placeholder = PlaceholderOf(shape) != nullptr;
    const xmlNode *props = Child(shape, Ns::P, "spPr");
    bool said = false;
    for (const char *fill : {"solidFill", "gradFill", "blipFill", "pattFill", "grpFill"})
      if (Child(props, Ns::A, fill))
        said = placed.Filled = true;
    if (!said && !Child(props, Ns::A, "noFill"))
      placed.Filled =
          Long(Child(Child(shape, Ns::P, "style"), Ns::A, "fillRef"), "idx").value_or(0) > 0;
    out.push_back(placed);
  }
  return out;
}

void PPTXDocument::ResolvePaint(const Chain &chain, const Scope &scope, Fill &fill, Line &line) const {
  const xmlNode *const levels[3] = {chain.Own, chain.Layout, chain.Master};
  // Each level's parts, for pictures its fills name.
  const DOCX::Relationships *rels[3] = {
      scope.Rels,
      scope.LayoutPart ? &m_Package.RelationshipsOf(scope.LayoutPart->Part) : scope.Rels,
      scope.MasterPart ? &m_Package.RelationshipsOf(scope.MasterPart->Part) : scope.Rels,
  };

  // The shape style: references into the theme's fills, lines and fonts.
  // It counts at the level it's at: over what the levels above say, under
  // what its own level's spPr says.
  int styleLevel = 3;
  const xmlNode *style = nullptr;
  for (int k = 0; k < 3 && !style; ++k)
    if (levels[k] && (style = Child(levels[k], Ns::P, "style")))
      styleLevel = k;
  const Theme *theme = scope.Colours.Palette;
  const DOCX::Relationships &themeRels =
      scope.MasterPart ? m_Package.RelationshipsOf(scope.MasterPart->ThemePart) : *scope.Rels;

  for (int k = 0; k < 3 && !fill.Set(); ++k) {
    if (levels[k])
      fill = ReadFill(Child(levels[k], Ns::P, "spPr"), scope.Colours, *rels[k]);
    if (!fill.Set() && k == styleLevel && theme) {
      const xmlNode *ref = Child(style, Ns::A, "fillRef");
      ColourContext c = scope.Colours;
      c.Placeholder = ReadColour(ref, scope.Colours);
      fill = ThemeFill(*theme, static_cast<int>(Long(ref, "idx").value_or(0)), c, themeRels);
      if (!fill.Set())
        fill.Type = Fill::None; // fillRef 0: no fill, whatever's above
    }
  }
  for (int k = 2; k >= 0; --k) {
    if (k == styleLevel && theme) {
      const xmlNode *ref = Child(style, Ns::A, "lnRef");
      ColourContext c = scope.Colours;
      c.Placeholder = ReadColour(ref, scope.Colours);
      const long idx = Long(ref, "idx").value_or(0);
      line = idx > 0 ? ThemeLine(*theme, static_cast<int>(idx), c) : Line{};
    }
    if (levels[k])
      ReadLine(Child(Child(levels[k], Ns::P, "spPr"), Ns::A, "ln"), scope.Colours, line);
  }
}

ShapePaint PPTXDocument::PaintOf(uint32_t index, const xmlNode *shape) {
  ShapePaint out;
  xmlDoc *doc = index < m_Slides.size() ? SlideDoc(index) : nullptr;
  if (!doc)
    return out;
  const Scope scope = ScopeOf(index, doc);
  const Chain chain = ChainOf(shape, scope);
  ResolvePaint(chain, scope, out.Inside, out.Edge);
  for (const xmlNode *n : {chain.Master, chain.Layout, chain.Own})
    if (auto a = Text(Child(Child(n, Ns::P, "txBody"), Ns::A, "bodyPr"), "anchor"))
      out.Anchor = *a == "ctr" ? 'c' : *a == "b" ? 'b' : 't';
  return out;
}

std::vector<std::pair<std::string, uint32_t>> PPTXDocument::ThemeColours(uint32_t index) {
  std::vector<std::pair<std::string, uint32_t>> out;
  xmlDoc *doc = index < m_Slides.size() ? SlideDoc(index) : nullptr;
  if (!doc)
    return out;
  const Scope scope = ScopeOf(index, doc);
  if (!scope.Colours.Palette)
    return out;
  const auto &colours = scope.Colours.Palette->Colours;
  for (const char *name : {"bg1", "tx1", "bg2", "tx2", "accent1", "accent2", "accent3", "accent4", "accent5", "accent6"}) {
    const auto mapped = scope.Colours.Map.find(name);
    const auto it = colours.find(mapped == scope.Colours.Map.end() ? name : mapped->second);
    if (it != colours.end())
      out.emplace_back(name, it->second);
  }
  return out;
}

void PPTXDocument::DrawShape(cairo_t *cr, const xmlNode *sp, const Scope &scope, Collect *collect,
                             const Fill *groupFill) {
  const Chain chain = ChainOf(sp, scope);
  const xmlNode *const levels[3] = {chain.Own, chain.Layout, chain.Master};
  const xmlNode *xfrm = First(levels, [](const xmlNode *n) { return Child(Child(n, Ns::P, "spPr"), Ns::A, "xfrm"); });
  Box box = Mapped(ReadXfrm(xfrm), scope);
  if (!box.Has)
    return;

  Fill fill;
  Line line;
  ResolvePaint(chain, scope, fill, line);
  if (fill.Type == Fill::Group)
    fill = groupFill ? *groupFill : Fill{};

  Outline outline;
  bool drawn = false;
  for (const xmlNode *n : levels) {
    if (!n)
      continue;
    const xmlNode *props = Child(n, Ns::P, "spPr");
    if (const xmlNode *preset = Child(props, Ns::A, "prstGeom")) {
      drawn = PresetOutline(Text(preset, "prst").value_or("rect"), Child(preset, Ns::A, "avLst"), box.W, box.H, outline);
      if (!drawn)
        RectOutline(box.W, box.H, outline), drawn = true;
      break;
    }
    if (const xmlNode *custom = Child(props, Ns::A, "custGeom")) {
      drawn = CustomOutline(custom, box.W, box.H, outline);
      if (!drawn) {
        // Nothing to draw; any text still goes in the box.
        RectOutline(box.W, box.H, outline);
        outline.Paths.clear();
        drawn = true;
      }
      break;
    }
  }
  if (!drawn)
    RectOutline(box.W, box.H, outline);

  cairo_save(cr);
  Enter(cr, box);
  if (!collect)
    Paint(cr, outline, fill, line, box.W, box.H);
  ShapeLink(cr, sp, box.W, box.H, scope, collect);
  cairo_restore(cr);

  // The text.
  const xmlNode *body = Child(sp, Ns::P, "txBody");
  if (!body || !Child(body, Ns::A, "p"))
    return;
  TextBox text;
  text.Body = body;
  for (int k = 2; k >= 0; --k)
    if (levels[k])
      text.BodyProps.push_back(Child(Child(levels[k], Ns::P, "txBody"), Ns::A, "bodyPr"));
  text.ListStyles = ListStylesFor(chain, scope);
  text.Placeholder = chain.Type;
  if (const xmlNode *style = First(levels, [](const xmlNode *n) { return Child(n, Ns::P, "style"); })) {
    const xmlNode *ref = Child(style, Ns::A, "fontRef");
    if (ref) {
      text.FontColour = ReadColour(ref, scope.Colours);
      text.FontRef = Text(ref, "idx").value_or("");
    }
  }
  if (chain.Type == "title" || chain.Type == "ctrTitle")
    text.FontRef = text.FontRef.empty() ? "major" : text.FontRef;
  text.X = outline.TextL;
  text.Y = outline.TextT;
  text.W = outline.TextR - outline.TextL;
  text.H = outline.TextB - outline.TextT;
  // A SmartArt shape's text has a box of its own, turned as it says.
  if (const xmlNode *tx = Child(sp, Ns::P, "txXfrm")) {
    Box t = Mapped(ReadXfrm(tx), scope);
    t.Rotation += box.Rotation; // Its turn is on top of the shape's
    if (t.Has) {
      text.X = 0;
      text.Y = 0;
      text.W = t.W;
      text.H = t.H;
      cairo_save(cr);
      Enter(cr, t, false);
      DrawText(cr, text, scope, collect);
      cairo_restore(cr);
      return;
    }
  }
  // Text isn't mirrored with its shape: flipped upside down, it's turned
  // half round instead.
  cairo_save(cr);
  Box textBox = box;
  textBox.FlipH = false;
  textBox.FlipV = false;
  if (box.FlipV)
    textBox.Rotation += 180;
  Enter(cr, textBox, false);
  if (box.FlipH != box.FlipV && (box.FlipH || box.FlipV)) {
    // The text box mirrored to where it is in the flipped outline.
    if (box.FlipH)
      text.X = box.W - outline.TextR;
    if (box.FlipV) {
      text.X = box.W - outline.TextR;
      text.Y = box.H - outline.TextB;
    }
  } else if (box.FlipV) {
    text.X = box.W - outline.TextR;
    text.Y = box.H - outline.TextB;
  }
  // bodyPr's rot turns the text in its box.
  double turn = 0;
  for (const xmlNode *bp : text.BodyProps)
    if (bp)
      if (auto r = Long(bp, "rot"))
        turn = Degrees(*r);
  if (turn != 0) {
    const double cx = text.X + text.W / 2, cy = text.Y + text.H / 2;
    cairo_translate(cr, cx, cy);
    cairo_rotate(cr, turn * M_PI / 180);
    cairo_translate(cr, -cx, -cy);
  }
  DrawText(cr, text, scope, collect);
  cairo_restore(cr);
}

void PPTXDocument::DrawPicture(cairo_t *cr, const xmlNode *pic, const Scope &scope, Collect *collect) {
  const Chain chain = ChainOf(pic, scope);
  const xmlNode *const levels[3] = {chain.Own, chain.Layout, chain.Master};
  const xmlNode *xfrm = First(levels, [](const xmlNode *n) { return Child(Child(n, Ns::P, "spPr"), Ns::A, "xfrm"); });
  Box box = Mapped(ReadXfrm(xfrm), scope);
  if (!box.Has || box.W <= 0 || box.H <= 0)
    return;
  const xmlNode *props = Child(pic, Ns::P, "spPr");
  Outline outline;
  if (const xmlNode *preset = Child(props, Ns::A, "prstGeom")) {
    if (!PresetOutline(Text(preset, "prst").value_or("rect"), Child(preset, Ns::A, "avLst"), box.W, box.H, outline))
      RectOutline(box.W, box.H, outline);
  } else if (const xmlNode *custom = Child(props, Ns::A, "custGeom")) {
    if (!CustomOutline(custom, box.W, box.H, outline))
      RectOutline(box.W, box.H, outline);
  } else {
    RectOutline(box.W, box.H, outline);
  }
  Fill picture = ReadFillElement(Child(pic, Ns::P, "blipFill"), scope.Colours, *scope.Rels);
  // A picture's own spPr fill is drawn behind it (a transparent picture
  // shows it).
  Fill back = ReadFill(props, scope.Colours, *scope.Rels);
  Line line;
  if (const xmlNode *style = Child(pic, Ns::P, "style"); style && scope.Colours.Palette) {
    const xmlNode *ref = Child(style, Ns::A, "lnRef");
    ColourContext c = scope.Colours;
    c.Placeholder = ReadColour(ref, scope.Colours);
    if (long idx = Long(ref, "idx").value_or(0); idx > 0)
      line = ThemeLine(*scope.Colours.Palette, static_cast<int>(idx), c);
  }
  ReadLine(Child(props, Ns::A, "ln"), scope.Colours, line);
  Enter(cr, box);
  if (collect) {
    ShapeLink(cr, pic, box.W, box.H, scope, collect);
    return;
  }
  if (back.Set() && back.Type != Fill::None)
    Paint(cr, outline, back, Line{}, box.W, box.H);
  Paint(cr, outline, picture, line, box.W, box.H);
}

void PPTXDocument::DrawGroup(cairo_t *cr, const xmlNode *grpSp, const Scope &scope, Collect *collect,
                             const Fill *groupFill) {
  const xmlNode *props = Child(grpSp, Ns::P, "grpSpPr");
  const xmlNode *xfrm = Child(props, Ns::A, "xfrm");
  Box box = Mapped(ReadXfrm(xfrm), scope);
  Scope inner = scope;
  if (box.Has) {
    Enter(cr, box);
    const xmlNode *chOff = Child(xfrm, Ns::A, "chOff"), *chExt = Child(xfrm, Ns::A, "chExt");
    const double cw = Emu(Long(chExt, "cx").value_or(0)), ch = Emu(Long(chExt, "cy").value_or(0));
    inner.ChildX = Emu(Long(chOff, "x").value_or(0));
    inner.ChildY = Emu(Long(chOff, "y").value_or(0));
    inner.ScaleX = cw > 0 ? box.W / cw : 1;
    inner.ScaleY = ch > 0 ? box.H / ch : 1;
  }
  Fill own = ReadFill(props, scope.Colours, *scope.Rels);
  if (own.Type == Fill::Group)
    own = groupFill ? *groupFill : Fill{};
  const Fill *passed = own.Set() ? &own : groupFill;
  DrawTree(cr, grpSp, inner, true, collect, passed);
}

void PPTXDocument::DrawFrame(cairo_t *cr, const xmlNode *frame, const Scope &scope, Collect *collect) {
  Box box = Mapped(ReadXfrm(Child(frame, Ns::P, "xfrm")), scope);
  if (!box.Has) {
    // A placeholder's frame may take its place from the layout.
    const Chain chain = ChainOf(frame, scope);
    const xmlNode *const levels[3] = {chain.Own, chain.Layout, chain.Master};
    box = Mapped(ReadXfrm(First(levels, [](const xmlNode *n) { return Child(Child(n, Ns::P, "spPr"), Ns::A, "xfrm"); })), scope);
    if (!box.Has)
      return;
  }
  const xmlNode *data = Child(Child(frame, Ns::A, "graphic"), Ns::A, "graphicData");
  if (!data)
    return;
  Enter(cr, box);
  if (const xmlNode *tbl = Child(data, Ns::A, "tbl")) {
    DrawTable(cr, tbl, box.W, box.H, scope, collect);
    return;
  }
  for (const xmlNode *c = data->children; c; c = c->next) {
    // SmartArt: drawn from the drawing kept with it. Its data part names
    // the drawing (dsp:dataModelExt's relId, among the slide's parts).
    if (c->type == XML_ELEMENT_NODE && std::strcmp(LocalName(c), "relIds") == 0) {
      std::string drawing;
      Fill backdrop;
      if (auto dm = DOCX::Attr(c, Ns::R, "dm"))
        if (auto it = scope.Rels->find(*dm); it != scope.Rels->end())
          if (auto bytes = m_Package.Read(it->second.Target)) {
            const size_t at = bytes->find("dataModelExt");
            const size_t rel = at == std::string::npos ? at : bytes->find("relId=\"", at);
            if (rel != std::string::npos) {
              const size_t end = bytes->find('"', rel + 7);
              const std::string id = bytes->substr(rel + 7, end - rel - 7);
              if (auto d = scope.Rels->find(id); d != scope.Rels->end())
                drawing = d->second.Target;
            }
            // The diagram's background (dgm:bg).
            if (bytes->find("<dgm:bg>") != std::string::npos)
              if (xmlDoc *model = DOCX::Parse(*bytes)) {
                for (const xmlNode *k = xmlDocGetRootElement(model)->children; k; k = k->next)
                  if (k->type == XML_ELEMENT_NODE && std::strcmp(LocalName(k), "bg") == 0)
                    backdrop = ReadFill(k, scope.Colours, m_Package.RelationshipsOf(it->second.Target));
                xmlFreeDoc(model);
              }
          }
      auto target = [&](const char *name) -> std::string {
        auto id = DOCX::Attr(c, Ns::R, name);
        auto it = id ? scope.Rels->find(*id) : scope.Rels->end();
        return it == scope.Rels->end() ? "" : it->second.Target;
      };
      xmlDoc *doc = drawing.empty() ? nullptr : DiagramDrawing(drawing, target("dm"), target("cs"));
      if (!doc)
        return;
      if (!collect && backdrop.Set() && backdrop.Type != Fill::None) {
        cairo_rectangle(cr, 0, 0, box.W, box.H);
        PaintFill(cr, backdrop, box.W, box.H, 0);
        cairo_new_path(cr);
      }
      Scope inner = scope;
      inner.Rels = &m_Package.RelationshipsOf(drawing);
      inner.ChildX = inner.ChildY = 0;
      inner.ScaleX = inner.ScaleY = 1;
      DrawTree(cr, Child(xmlDocGetRootElement(doc), Ns::P, "spTree"), inner, true, collect, nullptr);
      return;
    }
    if (DOCX::Is(c, Ns::C, "chart")) {
      if (collect)
        return;
      auto id = DOCX::Attr(c, Ns::R, "id");
      auto it = id ? scope.Rels->find(*id) : scope.Rels->end();
      if (it != scope.Rels->end() && !it->second.External)
        DrawChart(cr, it->second.Target, box.W, box.H, scope);
      return;
    }
    // Anything else with a picture of itself (OLE objects, in an
    // mc:Fallback or a p:oleObj's p:pic).
    if (c->type == XML_ELEMENT_NODE && std::strcmp(LocalName(c), "oleObj") == 0) {
      const xmlNode *pic = Child(c, Ns::P, "pic");
      if (pic && !collect) {
        Fill picture = ReadFillElement(Child(pic, Ns::P, "blipFill"), scope.Colours, *scope.Rels);
        Outline outline;
        RectOutline(box.W, box.H, outline);
        Paint(cr, outline, picture, Line{}, box.W, box.H);
      }
      return;
    }
    if (DOCX::Is(c, Ns::MC, "AlternateContent")) {
      const xmlNode *fallback = Child(c, Ns::MC, "Fallback");
      const xmlNode *ole = fallback ? Child(fallback, Ns::P, "oleObj") : nullptr;
      const xmlNode *pic = ole ? Child(ole, Ns::P, "pic") : nullptr;
      if (pic && !collect) {
        Fill picture = ReadFillElement(Child(pic, Ns::P, "blipFill"), scope.Colours, *scope.Rels);
        Outline outline;
        RectOutline(box.W, box.H, outline);
        Paint(cr, outline, picture, Line{}, box.W, box.H);
      }
      return;
    }
  }
}

namespace {

// Elements in one namespace moved into another, all through a tree.
void MoveNamespace(xmlNode *node, const char *from, xmlNs *to) {
  for (xmlNode *n = node; n; n = n->next) {
    if (n->type != XML_ELEMENT_NODE)
      continue;
    if (n->ns && n->ns->href && std::strcmp(reinterpret_cast<const char *>(n->ns->href), from) == 0)
      n->ns = to;
    MoveNamespace(n->children, from, to);
  }
}

// Every element named name under node, depth first.
void FindAll(xmlNode *node, const char *name, std::vector<xmlNode *> &out) {
  for (xmlNode *n = node; n; n = n->next) {
    if (n->type != XML_ELEMENT_NODE)
      continue;
    if (std::strcmp(reinterpret_cast<const char *>(n->name), name) == 0)
      out.push_back(n);
    FindAll(n->children, name, out);
  }
}

} // namespace

xmlDoc *PPTXDocument::DiagramDrawing(const std::string &part, const std::string &data, const std::string &colours) {
  if (auto it = m_Diagrams.find(part); it != m_Diagrams.end())
    return it->second;
  xmlDoc *doc = nullptr;
  if (auto bytes = m_Package.Read(part))
    if ((doc = DOCX::Parse(*bytes))) {
      xmlNode *root = xmlDocGetRootElement(doc);
      xmlNs *p = xmlNewNs(root, reinterpret_cast<const xmlChar *>("http://schemas.openxmlformats.org/presentationml/2006/main"),
                          reinterpret_cast<const xmlChar *>("p"));
      MoveNamespace(root, "http://schemas.microsoft.com/office/drawing/2008/diagram", p);

      // Text colours: shape (modelId) -> its point's style label (data) ->
      // that label's text fill (colours).
      auto readPart = [&](const std::string &name) -> xmlDoc * {
        auto b = name.empty() ? std::nullopt : m_Package.Read(name);
        return b ? DOCX::Parse(*b) : nullptr;
      };
      xmlDoc *dataDoc = readPart(data), *coloursDoc = readPart(colours);
      if (dataDoc && coloursDoc) {
        std::map<std::string, std::string> labels;
        std::vector<xmlNode *> points;
        FindAll(xmlDocGetRootElement(dataDoc), "pt", points);
        for (xmlNode *pt : points)
          for (xmlNode *c = pt->children; c; c = c->next)
            if (c->type == XML_ELEMENT_NODE && std::strcmp(LocalName(c), "prSet") == 0)
              if (auto label = Text(c, "presStyleLbl"))
                labels[Text(pt, "modelId").value_or("")] = *label;
        std::map<std::string, xmlNode *> fills;
        std::vector<xmlNode *> styles;
        FindAll(xmlDocGetRootElement(coloursDoc), "styleLbl", styles);
        for (xmlNode *style : styles)
          for (xmlNode *c = style->children; c; c = c->next)
            if (c->type == XML_ELEMENT_NODE && std::strcmp(LocalName(c), "txFillClrLst") == 0)
              for (xmlNode *k = c->children; k; k = k->next)
                if (k->type == XML_ELEMENT_NODE) {
                  fills[Text(style, "name").value_or("")] = k;
                  break;
                }
        std::vector<xmlNode *> shapes;
        FindAll(root, "sp", shapes);
        for (xmlNode *sp : shapes) {
          auto label = labels.find(Text(sp, "modelId").value_or(""));
          if (label == labels.end())
            continue;
          auto fill = fills.find(label->second);
          xmlNode *fontRef = Child(Child(sp, Ns::P, "style"), Ns::A, "fontRef");
          if (fill == fills.end() || !fontRef)
            continue;
          while (xmlNode *old = fontRef->children) {
            xmlUnlinkNode(old);
            xmlFreeNode(old);
          }
          xmlNode *copy = xmlDocCopyNode(fill->second, doc, 1);
          xmlAddChild(fontRef, copy);
          xmlReconciliateNs(doc, copy);
        }
      }
      if (dataDoc)
        xmlFreeDoc(dataDoc);
      if (coloursDoc)
        xmlFreeDoc(coloursDoc);
    }
  m_Diagrams[part] = doc;
  return doc;
}

void PPTXDocument::DrawChart(cairo_t *cr, const std::string &part, double w, double h, const Scope &scope) {
  auto bytes = m_Package.Read(part);
  xmlDoc *doc = bytes ? DOCX::Parse(*bytes) : nullptr;
  if (!doc)
    return;
  DOCX::Theme theme = ChartTheme(scope.Colours.Palette);
  // A chart's own colours (a theme override, as a chart copied from
  // another presentation keeps).
  if (auto over = m_Package.Read(m_Package.Related(part, "themeOverride")))
    if (xmlDoc *o = DOCX::Parse(*over)) {
      const xmlNode *scheme = Child(xmlDocGetRootElement(o), Ns::A, "clrScheme");
      ColourContext none;
      for (const xmlNode *k = scheme ? scheme->children : nullptr; k; k = k->next)
        if (k->type == XML_ELEMENT_NODE)
          if (auto rgb = ReadColour(k, none))
            theme.Colours[LocalName(k)] = rgb->Hex();
      xmlFreeDoc(o);
    }
  DOCX::Chart chart;
  if (DOCX::ReadChart(doc, theme, chart))
    DOCX::DrawChart(cr, m_Context, chart, 0, 0, w, h);
  xmlFreeDoc(doc);
}

void PPTXDocument::ShapeLink(cairo_t *cr, const xmlNode *shape, double w, double h, const Scope &scope,
                             Collect *collect) {
  if (!collect || !collect->Links)
    return;
  const xmlNode *link = Child(Child(NonVisual(shape), Ns::P, "cNvPr"), Ns::A, "hlinkClick");
  if (!link)
    return;
  DocumentCore::PageLink pl;
  pl.Page = collect->Page;
  if (!ResolveLink(link, scope, pl))
    return;
  double xs[4] = {0, w, w, 0}, ys[4] = {0, 0, h, h};
  DocumentCore::Rect r{1e9f, 1e9f, -1e9f, -1e9f};
  for (int k = 0; k < 4; ++k) {
    cairo_user_to_device(cr, &xs[k], &ys[k]);
    r.X0 = std::min(r.X0, static_cast<float>(xs[k]));
    r.Y0 = std::min(r.Y0, static_cast<float>(ys[k]));
    r.X1 = std::max(r.X1, static_cast<float>(xs[k]));
    r.Y1 = std::max(r.Y1, static_cast<float>(ys[k]));
  }
  pl.Area = r;
  collect->Links->push_back(std::move(pl));
}

// ---------------------------------------------------------------------------
// Painting

void PPTXDocument::PaintFill(cairo_t *cr, const Fill &fill, double w, double h, double shade) {
  switch (fill.Type) {
  case Fill::Unset:
  case Fill::None:
  case Fill::Group:
    return;
  case Fill::Solid:
    SetSource(cr, fill.Colour);
    cairo_fill_preserve(cr);
    break;
  case Fill::Pattern: {
    // A hatch drawn as its two colours mixed, lighter where the pattern
    // has less of the foreground.
    SetSource(cr, fill.Back);
    cairo_fill_preserve(cr);
    Rgba fg = fill.Colour;
    fg.A *= 0.4;
    SetSource(cr, fg);
    cairo_fill_preserve(cr);
    break;
  }
  case Fill::Gradient: {
    if (fill.Stops.empty())
      return;
    cairo_pattern_t *pattern;
    if (fill.Radial) {
      const double cx = fill.FocusX * w, cy = fill.FocusY * h;
      const double rx = std::max(cx, w - cx), ry = std::max(cy, h - cy);
      pattern = cairo_pattern_create_radial(cx, cy, 0, cx, cy, std::hypot(rx, ry));
    } else {
      const double a = fill.Angle * M_PI / 180.0;
      const double dx = std::cos(a), dy = std::sin(a);
      const double half = (std::fabs(w * dx) + std::fabs(h * dy)) / 2;
      pattern = cairo_pattern_create_linear(w / 2 - dx * half, h / 2 - dy * half, w / 2 + dx * half,
                                            h / 2 + dy * half);
    }
    for (const GradientStop &s : fill.Stops)
      cairo_pattern_add_color_stop_rgba(pattern, std::clamp(s.At, 0.0, 1.0), s.Colour.R, s.Colour.G, s.Colour.B,
                                        s.Colour.A);
    cairo_set_source(cr, pattern);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(pattern);
    break;
  }
  case Fill::Picture: {
    cairo_surface_t *surface = PictureSurface(fill.PicturePart);
    if (!surface)
      break;
    const double pw = cairo_image_surface_get_width(surface), ph = cairo_image_surface_get_height(surface);
    cairo_save(cr);
    cairo_clip_preserve(cr);
    if (fill.Tile) {
      cairo_pattern_t *pattern = cairo_pattern_create_for_surface(surface);
      cairo_pattern_set_extend(pattern, CAIRO_EXTEND_REPEAT);
      cairo_matrix_t m;
      cairo_matrix_init_scale(&m, 96.0 / 72.0, 96.0 / 72.0);
      cairo_pattern_set_matrix(pattern, &m);
      cairo_set_source(cr, pattern);
      cairo_paint_with_alpha(cr, fill.PictureAlpha);
      cairo_pattern_destroy(pattern);
    } else {
      // Stretched to the box, less what a:srcRect crops off (negative
      // crops leave room round it).
      const double sw = pw * (1 - fill.CropL - fill.CropR), sh = ph * (1 - fill.CropT - fill.CropB);
      if (sw > 0 && sh > 0) {
        cairo_scale(cr, w / sw, h / sh);
        cairo_translate(cr, -pw * fill.CropL, -ph * fill.CropT);
        cairo_set_source_surface(cr, surface, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint_with_alpha(cr, fill.PictureAlpha);
      }
    }
    cairo_restore(cr);
    break;
  }
  }
  if (shade != 0) {
    // Lighter or darker parts of a shape (a cube's sides).
    cairo_set_source_rgba(cr, shade > 0 ? 1 : 0, shade > 0 ? 1 : 0, shade > 0 ? 1 : 0, std::fabs(shade));
    cairo_fill_preserve(cr);
  }
}

void PPTXDocument::Paint(cairo_t *cr, const Outline &outline, const Fill &fill, const Line &line, double w,
                         double h) {
  for (const Outline::Path &path : outline.Paths) {
    if (path.Fill == Outline::Path::None || !fill.Set() || fill.Type == Fill::None)
      continue;
    cairo_new_path(cr);
    AddPath(cr, path);
    const double shade = path.Fill == Outline::Path::Lighten       ? 0.4
                         : path.Fill == Outline::Path::LightenLess ? 0.2
                         : path.Fill == Outline::Path::Darken      ? -0.4
                         : path.Fill == Outline::Path::DarkenLess  ? -0.2
                                                                   : 0.0;
    PaintFill(cr, fill, w, h, shade);
  }
  cairo_new_path(cr);
  if (line.Paint.Type == Fill::None || line.Paint.Type == Fill::Unset || line.Width <= 0)
    return;
  Rgba colour = line.Paint.Colour;
  if (line.Paint.Type == Fill::Gradient && !line.Paint.Stops.empty())
    colour = line.Paint.Stops.front().Colour;
  // Lines are as wide whatever the shape's been stretched by.
  cairo_matrix_t m;
  cairo_get_matrix(cr, &m);
  // Thin lines at least a pixel wide, as PowerPoint shows them.
  double px = 1, py = 0;
  cairo_device_to_user_distance(cr, &px, &py);
  const double width = std::max(line.Width, std::hypot(px, py));
  for (const Outline::Path &path : outline.Paths) {
    if (!path.Stroke)
      continue;
    cairo_new_path(cr);
    AddPath(cr, path);
  }
  cairo_set_line_width(cr, width);
  cairo_set_line_cap(cr, line.Cap == 'r' ? CAIRO_LINE_CAP_ROUND : line.Cap == 's' ? CAIRO_LINE_CAP_SQUARE : CAIRO_LINE_CAP_BUTT);
  cairo_set_line_join(cr, line.Join == 'b' ? CAIRO_LINE_JOIN_BEVEL : line.Join == 'm' ? CAIRO_LINE_JOIN_MITER : CAIRO_LINE_JOIN_ROUND);
  if (!line.Dashes.empty()) {
    std::vector<double> dashes;
    for (double d : line.Dashes)
      dashes.push_back(std::max(0.01, d * width));
    cairo_set_dash(cr, dashes.data(), static_cast<int>(dashes.size()), 0);
  }
  // Each path again, so a line goes round all of them.
  cairo_new_path(cr);
  for (const Outline::Path &path : outline.Paths)
    if (path.Stroke)
      AddPath(cr, path);
  SetSource(cr, colour);
  cairo_stroke(cr);
  cairo_set_dash(cr, nullptr, 0, 0);
  if (!line.Head.Kind.empty() || !line.Tail.Kind.empty())
    DrawArrowheads(cr, outline, line);
}

void PPTXDocument::DrawArrowheads(cairo_t *cr, const Outline &outline, const Line &line) {
  // The first stroked path's ends, and which way each points.
  const Outline::Path *path = nullptr;
  for (const Outline::Path &p : outline.Paths)
    if (p.Stroke && !p.Segments.empty()) {
      path = &p;
      break;
    }
  if (!path)
    return;
  std::vector<std::pair<double, double>> points;
  for (const Outline::Segment &s : path->Segments) {
    if (s.Type == Outline::Segment::Close)
      return; // Closed outlines have no ends
    if (s.Type == Outline::Segment::Curve)
      for (int k = 0; k < 3; ++k)
        points.push_back({s.X[k], s.Y[k]});
    else
      points.push_back({s.X[0], s.Y[0]});
  }
  if (points.size() < 2)
    return;
  // Arrowheads are sized from the line's width, but not less than 2pt's.
  const double width = std::max(line.Width, 2.0);
  Rgba colour = line.Paint.Colour;
  auto draw = [&](const LineEnd &end, std::pair<double, double> tip, std::pair<double, double> from) {
    if (end.Kind.empty() || end.Kind == "none")
      return;
    // Skip points on top of the tip.
    double dx = tip.first - from.first, dy = tip.second - from.second;
    const double length = std::hypot(dx, dy);
    if (length < 1e-6)
      return;
    dx /= length, dy /= length;
    auto factor = [](char c) { return c == 's' ? 2.0 : c == 'l' ? 5.0 : 3.0; };
    const double along = factor(end.Length) * width, across = factor(end.Width) * width / 2;
    const double bx = tip.first - dx * along, by = tip.second - dy * along;
    const double nx = -dy, ny = dx;
    cairo_new_path(cr);
    SetSource(cr, colour);
    if (end.Kind == "oval") {
      cairo_save(cr);
      cairo_translate(cr, tip.first, tip.second);
      cairo_rotate(cr, std::atan2(dy, dx));
      cairo_scale(cr, along / 2, across);
      cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
      cairo_restore(cr);
      cairo_fill(cr);
    } else if (end.Kind == "diamond") {
      cairo_move_to(cr, tip.first + dx * along / 2, tip.second + dy * along / 2);
      cairo_line_to(cr, tip.first + nx * across, tip.second + ny * across);
      cairo_line_to(cr, tip.first - dx * along / 2, tip.second - dy * along / 2);
      cairo_line_to(cr, tip.first - nx * across, tip.second - ny * across);
      cairo_close_path(cr);
      cairo_fill(cr);
    } else if (end.Kind == "arrow") {
      cairo_move_to(cr, bx + nx * across, by + ny * across);
      cairo_line_to(cr, tip.first, tip.second);
      cairo_line_to(cr, bx - nx * across, by - ny * across);
      cairo_set_line_width(cr, std::max(line.Width, 0.75));
      cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
      cairo_stroke(cr);
    } else {
      // triangle, stealth
      cairo_move_to(cr, tip.first, tip.second);
      cairo_line_to(cr, bx + nx * across, by + ny * across);
      if (end.Kind == "stealth")
        cairo_line_to(cr, tip.first - dx * along * 0.6, tip.second - dy * along * 0.6);
      cairo_line_to(cr, bx - nx * across, by - ny * across);
      cairo_close_path(cr);
      cairo_fill(cr);
    }
  };
  auto away = [&](size_t tipIndex, int step) {
    const auto tip = points[tipIndex];
    for (size_t i = tipIndex + step; i < points.size(); i += step) {
      if (std::hypot(points[i].first - tip.first, points[i].second - tip.second) > 1e-6)
        return points[i];
      if (i == 0)
        break;
    }
    return tip;
  };
  draw(line.Head, points.front(), away(0, 1));
  draw(line.Tail, points.back(), away(points.size() - 1, -1));
}

} // namespace PPTX
