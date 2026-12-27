// What's over the cells: pictures, shapes and charts put in, moved, sized,
// ordered, copied, painted, written in and taken out, and sheets split or
// frozen. Each is a change to an anchor of the sheet's drawing, logged as
// moves of cells are, so that saving, undoing and copies of sheets go
// through the same.
#include "XLSXEdit/CellEdit.h"

#include "XLSX/Nodes.h"
#include "XLSXEdit/ChartEdit.h"
#include "XLSXEdit/Parts.h"
#include "XLSXEdit/SheetWriter.h"

#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace XLSXEdit {

using DocumentCore::GridObject;
using DocumentCore::LineDash;
using DocumentCore::ShapeLook;
using DocumentCore::ShapeOrder;
using DocumentCore::TextFormat;
using XLSX::After;
using XLSX::Named;
using XLSX::Placed;
using XLSX::Sheet;
using XLSX::Sub;
using XLSX::Text;

namespace {

constexpr double Emu = 12700; // To a point

const xmlChar *X(const std::string &s) { return reinterpret_cast<const xmlChar *>(s.c_str()); }
xmlNode *Child(const xmlNode *n, const char *name) { return const_cast<xmlNode *>(Sub(n, name)); }
void Remove(xmlNode *n) {
  xmlUnlinkNode(n);
  xmlFreeNode(n);
}
void RemoveAll(xmlNode *parent, std::initializer_list<const char *> names) {
  for (const char *name : names)
    while (xmlNode *n = Child(parent, name))
      Remove(n);
}
void Set(xmlNode *n, const char *name, const std::string &value) { xmlSetProp(n, X(name), X(value)); }
void Set(xmlNode *n, const char *name, double points) { Set(n, name, std::to_string(std::llround(points * Emu))); }

// Before the first of some, or last.
xmlNode *PutBefore(xmlNode *parent, xmlNode *made, std::initializer_list<const char *> before) {
  for (xmlNode *c = parent->children; c; c = c->next)
    for (const char *name : before)
      if (Named(c, name))
        return xmlAddPrevSibling(c, made);
  return xmlAddChild(parent, made);
}

std::string Dumped(xmlDoc *doc) {
  xmlChar *text = nullptr;
  int size = 0;
  xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
  std::string out(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
  xmlFree(text);
  return out;
}

// Every element in one, and itself.
template <typename F> void Each(xmlNode *n, F &&each) {
  if (!n || n->type != XML_ELEMENT_NODE)
    return;
  each(n);
  for (xmlNode *c = n->children; c;) {
    xmlNode *next = c->next;
    Each(c, each);
    c = next;
  }
}

// What's in an anchor, each version of it.
std::vector<xmlNode *> Contents(xmlNode *anchor) {
  std::vector<xmlNode *> out;
  auto take = [&](xmlNode *in) {
    for (xmlNode *n = in ? in->children : nullptr; n; n = n->next)
      for (const char *name : {"sp", "pic", "cxnSp", "grpSp", "graphicFrame", "contentPart"})
        if (Named(n, name))
          out.push_back(n);
  };
  take(anchor);
  if (const xmlNode *either = Sub(anchor, "AlternateContent")) {
    take(Child(either, "Choice"));
    take(Child(either, "Fallback"));
  }
  return out;
}
bool IsLine(const xmlNode *n) { return Named(n, "cxnSp") || Text(Sub(Sub(n, "spPr"), "prstGeom"), "prst") == "line"; }

// The namespace DrawingML is in, for an element beside one of a drawing's.
xmlNs *DrawingSpace(xmlNode *n) {
  const bool strict = n->ns && std::strstr(reinterpret_cast<const char *>(n->ns->href), "purl.oclc.org");
  const char *space = strict ? "http://purl.oclc.org/ooxml/drawingml/main" : "http://schemas.openxmlformats.org/drawingml/2006/main";
  xmlNs *ns = xmlSearchNsByHref(n->doc, n, X(space));
  return ns ? ns : xmlNewNs(n, X(space), xmlSearchNs(n->doc, n, X("a")) ? X("dml") : X("a"));
}

struct Colours { // The theme's, by what they're called in a drawing
  const XLSX::Workbook &Book;
  std::string Element(uint32_t colour) const {
    static const char *const names[] = {"accent1", "accent2", "accent3", "accent4", "accent5", "accent6"};
    for (int i = 0; i < 6; ++i)
      if (Book.ThemeColour(4 + i) == static_cast<int32_t>(colour))
        return names[i];
    return {};
  }
};

xmlNode *Fill(xmlNode *near, xmlNs *a, const char *name, std::optional<uint32_t> colour, const Colours &theme, double opacity = 1) {
  xmlNode *fill = xmlNewDocNode(near->doc, a, X(colour ? name : "noFill"), nullptr);
  if (!colour)
    return fill;
  const std::string themed = theme.Element(*colour);
  char hex[8];
  std::snprintf(hex, sizeof hex, "%06X", *colour & 0xFFFFFF);
  xmlNode *c = xmlNewChild(fill, a, X(themed.empty() ? "srgbClr" : "schemeClr"), nullptr);
  Set(c, "val", themed.empty() ? std::string(hex) : themed);
  if (opacity < 0.9995)
    Set(xmlNewChild(c, a, X("alpha"), nullptr), "val", std::to_string(std::lround(std::max(0.0, opacity) * 100000)));
  return fill;
}

void Paint(xmlNode *shape, const ShapeLook &look, const Colours &theme, double opacityNow, std::optional<uint32_t> fillNow) {
  if (Named(shape, "grpSp")) {
    for (xmlNode *n = shape->children; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE)
        Paint(n, look, theme, opacityNow, fillNow);
    return;
  }
  const bool line = IsLine(shape), filled = Named(shape, "sp") && !line;
  xmlNode *props = Child(shape, "spPr");
  if (!props || (!filled && !line && !Named(shape, "pic")))
    return;
  xmlNs *a = DrawingSpace(props);
  if (filled && (look.Set & (ShapeLook::SetFill | ShapeLook::SetOpacity))) {
    const std::optional<uint32_t> colour = look.Set & ShapeLook::SetFill ? look.Fill : fillNow;
    if ((look.Set & ShapeLook::SetFill) || colour) {
      RemoveAll(props, {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"});
      PutBefore(props, Fill(props, a, "solidFill", colour, theme, look.Set & ShapeLook::SetOpacity ? look.Opacity : opacityNow),
                {"ln", "effectLst", "effectDag", "scene3d", "sp3d", "extLst"});
    }
  }
  const uint32_t heads = line ? ShapeLook::SetArrowStart | ShapeLook::SetArrowEnd : 0u;
  if (look.Set & (ShapeLook::SetLine | ShapeLook::SetLineWidth | ShapeLook::SetDash | heads)) {
    xmlNode *ln = Child(props, "ln");
    if (!ln)
      ln = PutBefore(props, xmlNewDocNode(props->doc, a, X("ln"), nullptr), {"effectLst", "effectDag", "scene3d", "sp3d", "extLst"});
    const auto after = {"prstDash", "custDash", "round", "bevel", "miter", "headEnd", "tailEnd", "extLst"};
    // A width or dashes for an outline there isn't: a black one.
    const xmlNode *styled = Sub(Sub(shape, "style"), "lnRef");
    const bool drawn = Sub(ln, "solidFill") || Sub(ln, "gradFill") || (!Sub(ln, "noFill") && XLSX::Whole(styled, "idx").value_or(0) > 0);
    if ((look.Set & ShapeLook::SetLine) || !drawn) {
      RemoveAll(ln, {"noFill", "solidFill", "gradFill", "pattFill"});
      PutBefore(ln, Fill(ln, a, "solidFill", look.Set & ShapeLook::SetLine ? look.Line : std::optional<uint32_t>(0), theme), after);
    }
    if (look.Set & ShapeLook::SetLineWidth)
      Set(ln, "w", std::clamp<double>(look.LineWidth, 0, 1584));
    if (look.Set & ShapeLook::SetDash) {
      RemoveAll(ln, {"prstDash", "custDash"});
      static const char *const names[] = {"solid", "sysDot", "dash", "dashDot", "lgDash"}; // By LineDash
      Set(PutBefore(ln, xmlNewDocNode(ln->doc, a, X("prstDash"), nullptr), {"round", "bevel", "miter", "headEnd", "tailEnd", "extLst"}), "val",
          std::string(names[static_cast<int>(look.Dash)]));
    }
    auto head = [&](const char *name, bool on, std::initializer_list<const char *> before) {
      if (const xmlNode *had = Sub(ln, name); on && had && Text(had, "type").value_or("none") != "none")
        return; // Whatever kind it is
      RemoveAll(ln, {name});
      Set(PutBefore(ln, xmlNewDocNode(ln->doc, a, X(name), nullptr), before), "type", std::string(on ? "triangle" : "none"));
    };
    if (look.Set & heads & ShapeLook::SetArrowStart)
      head("headEnd", look.ArrowStart, {"tailEnd", "extLst"});
    if (look.Set & heads & ShapeLook::SetArrowEnd)
      head("tailEnd", look.ArrowEnd, {"extLst"});
  }
  if (look.Set & ShapeLook::SetAnchor)
    if (xmlNode *body = Child(Child(shape, "txBody"), "bodyPr"))
      Set(body, "anchor", std::string(look.Anchor == DocumentCore::TextAnchor::Middle ? "ctr" : look.Anchor == DocumentCore::TextAnchor::Bottom ? "b" : "t"));
}

void Format(xmlNode *look, const TextFormat &f, const Colours &theme) {
  xmlNs *a = look->ns;
  if (f.Set & TextFormat::SetBold)
    Set(look, "b", std::string(f.Bold ? "1" : "0"));
  if (f.Set & TextFormat::SetItalic)
    Set(look, "i", std::string(f.Italic ? "1" : "0"));
  if (f.Set & TextFormat::SetUnderline)
    Set(look, "u", std::string(f.Underline ? "sng" : "none"));
  if (f.Set & TextFormat::SetStrike)
    Set(look, "strike", std::string(f.Strike ? "sngStrike" : "noStrike"));
  if (f.Set & TextFormat::SetScript)
    Set(look, "baseline", std::string(f.Script == DocumentCore::TextScript::Superscript ? "30000" : f.Script == DocumentCore::TextScript::Subscript ? "-25000" : "0"));
  if ((f.Set & TextFormat::SetSize) && f.Size > 0)
    Set(look, "sz", std::to_string(std::lround(std::clamp(f.Size, 1.0f, 400.0f) * 100)));
  const auto late = {"effectLst", "effectDag", "highlight", "uLnTx", "uLn", "uFillTx", "uFill", "latin", "ea", "cs", "sym", "hlinkClick", "hlinkMouseOver", "rtl", "extLst"};
  if (f.Set & TextFormat::SetColor) {
    RemoveAll(look, {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"});
    if (f.Color)
      PutBefore(look, Fill(look, a, "solidFill", f.Color, theme), late);
  }
  if (f.Set & TextFormat::SetHighlight) {
    RemoveAll(look, {"highlight"});
    if (f.Highlight)
      PutBefore(look, Fill(look, a, "highlight", f.Highlight, theme), {"uLnTx", "uLn", "uFillTx", "uFill", "latin", "ea", "cs", "sym", "hlinkClick", "hlinkMouseOver", "rtl", "extLst"});
  }
  if ((f.Set & TextFormat::SetFont) && !f.Font.empty()) {
    RemoveAll(look, {"latin", "cs"});
    Set(PutBefore(look, xmlNewDocNode(look->doc, a, X("latin"), nullptr), {"ea", "sym", "hlinkClick", "hlinkMouseOver", "rtl", "extLst"}), "typeface", f.Font);
    Set(PutBefore(look, xmlNewDocNode(look->doc, a, X("cs"), nullptr), {"sym", "hlinkClick", "hlinkMouseOver", "rtl", "extLst"}), "typeface", f.Font);
  }
}

} // namespace

// ---------------------------------------------------------------------------
// The drawing

struct CellEdit::Drawn {
  std::unique_ptr<Drawing> Now;
  DOCX::Relationships Links; // All of them
  xmlNode *Find(uint32_t key) const {
    size_t i = 0;
    for (xmlNode *n = Now ? xmlDocGetRootElement(Now->Doc)->children : nullptr; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE && i < Now->Keys.size() && Now->Keys[i++] == key)
        return n;
    return nullptr;
  }
};

CellEdit::Drawn CellEdit::DrawingOf(uint32_t sheet) const {
  const Sheet &s = m_Book.Sheets[sheet];
  const std::string part = m_Book.Package.Related(s.Part, "drawing");
  Drawn out;
  out.Now = DrawingAfter(part.empty() ? std::nullopt : m_Book.Package.Read(part), Follower(m_Log, s.Id), !s.SavedAs.empty());
  if (!part.empty())
    out.Links = m_Book.Package.RelationshipsOf(part);
  if (out.Now)
    for (const auto &[id, rel] : out.Now->More)
      out.Links[id] = rel;
  return out;
}

bool CellEdit::CheckObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) const {
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet can't have anything put over it, or changed";
    return false;
  }
  const Sheet &s = m_Book.Sheets[sheet];
  if (ids.empty() && s.KeepsObjects) {
    error = "This sheet is protected: nothing can be put over its cells";
    return false;
  }
  for (uint32_t id : ids) {
    const auto p = std::find_if(s.Placings.begin(), s.Placings.end(), [&](const Placed &x) { return x.Key == id; });
    if (p == s.Placings.end()) {
      error = "That isn't there any more";
      return false;
    }
    if (s.KeepsObjects && p->Locked) {
      error = "This sheet is protected, and what's over its cells can't be changed";
      return false;
    }
  }
  return true;
}

// The moves done, as one step. where is shown when it's undone.
bool CellEdit::ChangeObjects(uint32_t sheet, std::vector<Move> moves) {
  if (moves.empty())
    return true;
  Sheet &s = m_Book.Sheets[sheet];
  m_Step = Step();
  m_Step.Where = {sheet, s.Selected};
  m_Step.Where.Objects = true;
  Keep(sheet);
  Shape &shape = Moving();
  shape.Quiet = true;
  for (Move &move : moves) {
    move.Id = s.Id;
    move.Sheet = s.Name;
    shape.Moves.push_back(move);
    m_Log.push_back(std::move(move));
  }
  m_Book.PlaceObjects(s);
  End();
  return true;
}

XLSX::Corner CellEdit::CornerAt(uint32_t sheet, double x, double y) const {
  const Sheet &s = m_Book.Sheets[sheet];
  XLSX::Corner c;
  x = std::clamp(x, 0.0, s.Along.GetLength()), y = std::clamp(y, 0.0, s.Down.GetLength());
  c.Column = s.Along.At(x), c.Row = s.Down.At(y);
  c.X = std::llround(std::clamp<double>(x - s.Along.StartOf(c.Column), 0, s.Along.SizeOf(c.Column)) * Emu);
  c.Y = std::llround(std::clamp<double>(y - s.Down.StartOf(c.Row), 0, s.Down.SizeOf(c.Row)) * Emu);
  return c;
}

// An anchor's corners and its content's own box, where an object now is.
void CellEdit::PutAnchor(uint32_t sheet, xmlNode *anchor, const GridObject &where) const {
  double x = std::max(0.0, where.X), y = std::max(0.0, where.Y), w = std::max(0.0, where.Width), h = std::max(0.0, where.Height);
  const float turn = std::fmod(std::fmod(where.Rotation, 360.0f) + 360.0f, 360.0f);
  for (xmlNode *n : Contents(anchor)) {
    xmlNode *props = Child(n, Named(n, "grpSp") ? "grpSpPr" : "spPr"), *own = Child(props, "xfrm");
    if (!props || Named(n, "graphicFrame"))
      continue;
    if (!own) {
      own = xmlNewDocNode(props->doc, DrawingSpace(props), X("xfrm"), nullptr);
      props->children ? xmlAddPrevSibling(props->children, own) : xmlAddChild(props, own);
    }
    if (!Named(n, "grpSp")) {
      if (turn > 0.001f)
        Set(own, "rot", std::to_string(std::lround(turn * 60000)));
      else
        xmlUnsetProp(own, X("rot"));
      for (const auto &[name, on] : {std::pair("flipH", where.FlipH), {"flipV", where.FlipV}})
        if (on)
          Set(own, name, std::string("1"));
        else
          xmlUnsetProp(own, X(name));
    }
    xmlNode *off = Child(own, "off"), *ext = Child(own, "ext");
    if (!off) {
      off = xmlNewDocNode(own->doc, own->ns, X("off"), nullptr);
      own->children ? xmlAddPrevSibling(own->children, off) : xmlAddChild(own, off);
    }
    if (!ext)
      ext = xmlAddNextSibling(off, xmlNewDocNode(own->doc, own->ns, X("ext"), nullptr));
    Set(off, "x", x), Set(off, "y", y);
    Set(ext, "cx", w), Set(ext, "cy", h);
  }
  if (XLSX::IsSideways(turn)) {
    x += (w - h) / 2, y += (h - w) / 2;
    std::swap(w, h);
    x = std::max(0.0, x), y = std::max(0.0, y);
  }
  auto put = [](xmlNode *corner, const XLSX::Corner &c) {
    for (const auto &[name, value] : {std::pair("col", long(c.Column)), {"colOff", c.X}, {"row", long(c.Row)}, {"rowOff", c.Y}}) {
      xmlNode *n = Child(corner, name);
      if (!n)
        n = xmlNewChild(corner, corner->ns, X(name), nullptr);
      xmlNodeSetContent(n, X(std::to_string(value)));
    }
  };
  if (xmlNode *from = Child(anchor, "from"))
    put(from, CornerAt(sheet, x, y));
  if (xmlNode *pos = Child(anchor, "pos"))
    Set(pos, "x", x), Set(pos, "y", y);
  if (xmlNode *to = Child(anchor, "to"))
    put(to, CornerAt(sheet, x + w, y + h));
  if (xmlNode *ext = Child(anchor, "ext"))
    Set(ext, "cx", w), Set(ext, "cy", h);
}

// Each of some changed by change, given its anchor.
bool CellEdit::EditObjects(uint32_t sheet, const std::vector<uint32_t> &ids, const std::function<void(xmlNode *, uint32_t)> &change, std::string &error) {
  if (ids.empty())
    return true;
  if (!CheckObjects(sheet, ids, error))
    return false;
  const Drawn drawn = DrawingOf(sheet);
  std::vector<Move> moves;
  for (uint32_t id : ids) {
    xmlNode *anchor = drawn.Find(id);
    if (!anchor)
      continue;
    Move move;
    move.What = Move::Kind::Object;
    move.Object = id;
    const std::string was = AnchorXml(anchor);
    change(anchor, id);
    move.Xml = AnchorXml(anchor);
    if (move.Xml != was)
      moves.push_back(std::move(move));
  }
  return ChangeObjects(sheet, std::move(moves));
}

// ---------------------------------------------------------------------------
// Where they are

bool CellEdit::PlaceObjects(uint32_t sheet, const std::vector<GridObject> &objects, bool join, std::string &error) {
  std::vector<uint32_t> ids;
  for (const GridObject &o : objects)
    ids.push_back(o.Id);
  if (!CheckObjects(sheet, ids, error))
    return false;
  // Nudged again: that and this are one step.
  if (join && m_Done && m_Done == m_Steps.size() && m_Done != m_Saved && m_Steps.back().Moved && m_Steps.back().Moved->Nudged == ids &&
      m_Steps.back().Where.Sheet == sheet)
    Undo();
  const size_t before = m_Done;
  if (!EditObjects(sheet, ids, [&](xmlNode *anchor, uint32_t id) {
        for (const GridObject &o : objects)
          if (o.Id == id)
            PutAnchor(sheet, anchor, o);
      }, error))
    return false;
  if (join && m_Done > before)
    m_Steps.back().Moved->Nudged = ids;
  return true;
}

bool CellEdit::RemoveObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) {
  if (ids.empty())
    return true;
  if (!CheckObjects(sheet, ids, error))
    return false;
  std::vector<Move> moves;
  for (uint32_t id : ids) {
    Move move;
    move.What = Move::Kind::ObjectGone;
    move.Object = id;
    moves.push_back(std::move(move));
  }
  return ChangeObjects(sheet, std::move(moves));
}

bool CellEdit::OrderObjects(uint32_t sheet, const std::vector<uint32_t> &ids, ShapeOrder order, std::string &error) {
  if (!CheckObjects(sheet, ids, error))
    return false;
  const Drawn drawn = DrawingOf(sheet);
  if (!drawn.Now)
    return true;
  auto chosen = [&](uint32_t key) { return std::find(ids.begin(), ids.end(), key) != ids.end(); };
  std::vector<uint32_t> now = drawn.Now->Keys;
  if (order == ShapeOrder::ToFront)
    std::stable_partition(now.begin(), now.end(), [&](uint32_t k) { return !chosen(k); });
  else if (order == ShapeOrder::ToBack)
    std::stable_partition(now.begin(), now.end(), chosen);
  else if (order == ShapeOrder::Forward) {
    for (size_t i = now.size(); i-- > 1;)
      if (chosen(now[i - 1]) && !chosen(now[i]))
        std::swap(now[i - 1], now[i]);
  } else {
    for (size_t i = 1; i < now.size(); ++i)
      if (chosen(now[i]) && !chosen(now[i - 1]))
        std::swap(now[i], now[i - 1]);
  }
  if (now == drawn.Now->Keys)
    return true;
  Move move;
  move.What = Move::Kind::ObjectOrder;
  move.Keys = std::move(now);
  std::vector<Move> moves;
  moves.push_back(std::move(move));
  return ChangeObjects(sheet, std::move(moves));
}

// ---------------------------------------------------------------------------
// Put in

bool CellEdit::IsStrict() const {
  const auto links = m_Book.Package.Read("_rels/.rels");
  return links && links->find("purl.oclc.org/ooxml/officeDocument/relationships/officeDocument") != std::string::npos;
}

std::string CellEdit::FreeIn(const std::string &stem, const std::string &end) const {
  const std::string main = m_Book.Package.MainPart();
  const size_t slash = main.rfind('/');
  const std::string start = (slash == std::string::npos ? "" : main.substr(0, slash + 1)) + stem;
  for (int n = 1;; ++n)
    if (const std::string part = start + std::to_string(n) + end; !m_Book.Package.Files().Has(part) && !m_Book.Package.Added().count(part))
      return part;
}

// Something in front of the rest, from its element: numbered and named
// here ("%ID", "%NAME" in it), with an anchor round it.
bool CellEdit::AddAnchor(uint32_t sheet, const GridObject &where, const std::string &content, const std::string &name, DOCX::Relationships links, uint32_t &id, std::string &error) {
  if (!CheckObjects(sheet, {}, error))
    return false;
  const Drawn drawn = DrawingOf(sheet);
  long last = 1;
  if (drawn.Now)
    Each(xmlDocGetRootElement(drawn.Now->Doc), [&](xmlNode *n) {
      if (Named(n, "cNvPr"))
        last = std::max(last, XLSX::Whole(n, "id").value_or(0));
    });
  const bool strict = IsStrict();
  const std::string space = strict ? "http://purl.oclc.org/ooxml/drawingml/" : "http://schemas.openxmlformats.org/drawingml/2006/";
  std::string body = content;
  for (const auto &[mark, value] : {std::pair(std::string("%ID"), std::to_string(last + 1)), {"%NAME", Escaped(name + " " + std::to_string(last), false)}})
    for (size_t at; (at = body.find(mark)) != std::string::npos;)
      body.replace(at, mark.size(), value);
  const std::string corner = "<xdr:col>0</xdr:col><xdr:colOff>0</xdr:colOff><xdr:row>0</xdr:row><xdr:rowOff>0</xdr:rowOff>";
  const std::string xml = "<xdr:twoCellAnchor xmlns:xdr=\"" + space + "spreadsheetDrawing\" xmlns:a=\"" + space + "main\" xmlns:r=\"" +
                          (strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships" : "http://schemas.openxmlformats.org/officeDocument/2006/relationships") + "\"" +
                          (where.KeepsRatio ? " editAs=\"oneCell\"" : "") + "><xdr:from>" + corner + "</xdr:from><xdr:to>" + corner + "</xdr:to>" + body + "<xdr:clientData/></xdr:twoCellAnchor>";
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(xml), xmlFreeDoc);
  if (!doc) {
    error = "That couldn't be put in";
    return false;
  }
  PutAnchor(sheet, xmlDocGetRootElement(doc.get()), where);
  Move move;
  move.What = Move::Kind::Object;
  move.Object = id = m_NextObject++;
  move.Xml = AnchorXml(xmlDocGetRootElement(doc.get()));
  move.Links = std::move(links);
  std::vector<Move> moves;
  moves.push_back(std::move(move));
  return ChangeObjects(sheet, std::move(moves));
}

// Relationships' ids are for the whole workbook, so that what uses them can
// go from one sheet to another.
std::string CellEdit::FreeLink() { return "rIdS" + std::to_string(++m_LastLink); }

bool CellEdit::AddObject(uint32_t sheet, const GridObject &where, const std::string &outline, uint32_t &id, std::string &error) {
  const bool line = outline == "line" || outline == "arrow", text = outline == "text";
  static const std::pair<const char *, const char *> names[] = {{"rect", "Rectangle"}, {"roundRect", "Rounded Rectangle"}, {"ellipse", "Oval"}, {"triangle", "Triangle"},
                                                                {"line", "Straight Connector"}, {"arrow", "Straight Arrow Connector"}, {"text", "TextBox"}};
  std::string name = "Shape";
  for (const auto &[kind, called] : names)
    if (outline == kind)
      name = called;
  auto style = [](const char *ln, const char *lnColour, const char *fill, const char *fillColour, const char *font) {
    return std::string("<xdr:style><a:lnRef idx=\"") + ln + "\">" + lnColour + "</a:lnRef><a:fillRef idx=\"" + fill + "\">" + fillColour + "</a:fillRef><a:effectRef idx=\"0\">" + fillColour +
           "</a:effectRef><a:fontRef idx=\"minor\"><a:schemeClr val=\"" + font + "\"/></a:fontRef></xdr:style>";
  };
  const char *accent = "<a:schemeClr val=\"accent1\"/>", *dark = "<a:schemeClr val=\"accent1\"><a:shade val=\"50000\"/></a:schemeClr>", *none = "<a:scrgbClr r=\"0\" g=\"0\" b=\"0\"/>";
  std::string xml;
  if (line)
    xml = "<xdr:cxnSp macro=\"\"><xdr:nvCxnSpPr><xdr:cNvPr id=\"%ID\" name=\"%NAME\"/><xdr:cNvCxnSpPr/></xdr:nvCxnSpPr><xdr:spPr><a:prstGeom prst=\"" +
          std::string(outline == "arrow" ? "straightConnector1" : "line") + "\"><a:avLst/></a:prstGeom>" + (outline == "arrow" ? "<a:ln><a:tailEnd type=\"triangle\"/></a:ln>" : "") +
          "</xdr:spPr>" + style("1", accent, "0", accent, "tx1") + "</xdr:cxnSp>";
  else
    xml = std::string("<xdr:sp macro=\"\" textlink=\"\"><xdr:nvSpPr><xdr:cNvPr id=\"%ID\" name=\"%NAME\"/><xdr:cNvSpPr") + (text ? " txBox=\"1\"" : "") + "/></xdr:nvSpPr><xdr:spPr><a:prstGeom prst=\"" +
          Escaped(text ? "rect" : outline, false) + "\"><a:avLst/></a:prstGeom>" +
          (text ? "<a:solidFill><a:schemeClr val=\"lt1\"/></a:solidFill><a:ln w=\"9525\" cmpd=\"sng\"><a:solidFill><a:schemeClr val=\"lt1\"><a:shade val=\"50000\"/></a:schemeClr></a:solidFill></a:ln>" : "") +
          "</xdr:spPr>" + (text ? style("0", none, "0", none, "dk1") : style("2", dark, "1", accent, "lt1")) +
          "<xdr:txBody><a:bodyPr vertOverflow=\"clip\" horzOverflow=\"clip\" wrap=\"square\" rtlCol=\"0\" anchor=\"" + (text ? "t" : "ctr") + "\"/><a:lstStyle/><a:p><a:pPr algn=\"" + (text ? "l" : "ctr") +
          "\"/><a:endParaRPr lang=\"en-US\" sz=\"1100\"/></a:p></xdr:txBody></xdr:sp>";
  return AddAnchor(sheet, where, xml, name, {}, id, error);
}

bool CellEdit::AddPicture(uint32_t sheet, double x, double y, const std::filesystem::path &file, uint32_t &id, std::string &error) {
  if (!CheckObjects(sheet, {}, error))
    return false;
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
    const char *Ending;
  } kinds[] = {{"\x89PNG", 4, "png"}, {"\xFF\xD8\xFF", 3, "jpeg"}, {"GIF8", 4, "gif"}, {"BM", 2, "bmp"}};
  std::string ending;
  for (const auto &k : kinds)
    if (bytes.size() >= k.Length && !std::memcmp(bytes.data(), k.Magic, k.Length))
      ending = k.Ending;
  int width = 0, height = 0, channels = 0;
  if (ending.empty() || bytes.size() > INT32_MAX ||
      !stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()), static_cast<int>(bytes.size()), &width, &height, &channels) || width <= 0 || height <= 0) {
    error = "Only PNG, JPEG, GIF and BMP pictures can be put in";
    return false;
  }
  // Once, however often it's put in.
  std::string part;
  for (const auto &[name, had] : m_Book.Package.Added())
    if (name.find("/media/") != std::string::npos && had == bytes)
      part = name;
  if (part.empty())
    m_Book.Package.Add(part = FreeIn("media/image", "." + ending), std::move(bytes));
  GridObject where;
  where.X = x, where.Y = y;
  // A pixel is three quarters of a point; not wider than a screen shows.
  const double fit = std::min({1.0, 720 / (width * 0.75), 540 / (height * 0.75)});
  where.Width = width * 0.75 * fit, where.Height = height * 0.75 * fit;
  where.KeepsRatio = true;
  const std::string link = FreeLink();
  return AddAnchor(sheet, where, "<xdr:pic><xdr:nvPicPr><xdr:cNvPr id=\"%ID\" name=\"%NAME\"/><xdr:cNvPicPr><a:picLocks noChangeAspect=\"1\"/></xdr:cNvPicPr></xdr:nvPicPr><xdr:blipFill><a:blip r:embed=\"" + link +
                                     "\"/><a:stretch><a:fillRect/></a:stretch></xdr:blipFill><xdr:spPr><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></xdr:spPr></xdr:pic>",
                   "Picture", {{link, {"image", part, false}}}, id, error);
}

bool CellEdit::Hold(uint32_t sheet, const std::vector<uint32_t> &ids, std::vector<Held> &out, std::string &error) const {
  out.clear();
  if (sheet >= m_Book.Sheets.size())
    return false;
  const Drawn from = DrawingOf(sheet);
  for (const GridObject &o : m_Document.GetObjects(sheet)) { // (In the order they're in.)
    if (std::find(ids.begin(), ids.end(), o.Id) == ids.end())
      continue;
    const xmlNode *anchor = from.Find(o.Id);
    if (!anchor || o.Type == GridObject::Slicer) {
      error = "A slicer can't be copied";
      return false;
    }
    Held held;
    held.Where = o;
    held.Xml = AnchorXml(anchor);
    for (const std::string &id : LinksIn(anchor)) {
      const auto rel = from.Links.find(id);
      if (rel == from.Links.end())
        continue;
      const DOCX::Relationship &is = rel->second;
      if (!is.External && (is.Type == "chart" || is.Type == "chartEx")) {
        // One of its own, without the workbook or shapes it may have.
        const auto bytes = m_Book.Package.Read(is.Target);
        std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
            bytes ? DOCX::Parse(ChartAfter(*bytes, Follower(m_Log, m_Book.Sheets[sheet].Id), is.Target).value_or(*bytes)) : nullptr, xmlFreeDoc);
        if (!doc) {
          error = "\"" + o.Name + "\" can't be copied";
          return false;
        }
        RemoveAll(xmlDocGetRootElement(doc.get()), {"externalData", "userShapes"});
        const std::set<std::string> used = LinksIn(xmlDocGetRootElement(doc.get()));
        std::string pictures;
        for (const auto &[own, r] : m_Book.Package.RelationshipsOf(is.Target))
          if (used.count(own) && !r.External)
            pictures += "<Relationship Id=\"" + own + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" + r.Type + "\" Target=\"/" + r.Target + "\"/>";
        held.Charts[id] = {Dumped(doc.get()), pictures};
      } else if (!is.External && is.Type != "image") {
        error = "\"" + o.Name + "\" can't be copied";
        return false;
      }
      held.Links[id] = is;
    }
    out.push_back(std::move(held));
  }
  return true;
}

bool CellEdit::Put(uint32_t to, const std::vector<Held> &all, double right, double down, std::vector<uint32_t> &copies, std::string &error) {
  copies.clear();
  if (!CheckObjects(to, {}, error))
    return false;
  const Drawn into = DrawingOf(to);
  long last = 1;
  if (into.Now)
    Each(xmlDocGetRootElement(into.Now->Doc), [&](xmlNode *n) {
      if (Named(n, "cNvPr"))
        last = std::max(last, XLSX::Whole(n, "id").value_or(0));
    });
  std::vector<Move> moves;
  for (const Held &held : all) {
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(held.Xml), xmlFreeDoc);
    if (!doc)
      continue;
    Move move;
    move.What = Move::Kind::Object;
    std::map<std::string, std::string> links;
    for (const auto &[id, rel] : held.Links) {
      DOCX::Relationship is = rel;
      if (const auto chart = held.Charts.find(id); chart != held.Charts.end()) {
        is.Target = FreeIn(is.Type == "chart" ? "charts/chart" : "charts/chartEx", ".xml");
        m_Book.Package.Add(is.Target, chart->second.first);
        if (!chart->second.second.empty())
          m_Book.Package.Add(DOCX::Package::RelsPath(is.Target), "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">" +
                                                                     chart->second.second + "</Relationships>");
      }
      move.Links[links[id] = FreeLink()] = is;
    }
    xmlNode *anchor = xmlDocGetRootElement(doc.get());
    Each(anchor, [&](xmlNode *n) {
      if (Named(n, "cNvPr"))
        Set(n, "id", std::to_string(++last));
      for (xmlAttr *a = n->properties; a; a = a->next)
        if (a->ns && std::strstr(reinterpret_cast<const char *>(a->ns->href), "/relationships"))
          if (const auto it = links.find(DOCX::TextOf(reinterpret_cast<const xmlNode *>(a))); it != links.end())
            xmlNodeSetContent(reinterpret_cast<xmlNode *>(a), X(it->second));
      // (Its number in the wider world is the other's.)
      if (Named(n, "creationId"))
        Set(n, "id", std::string("{00000000-0000-0000-0000-000000000000}"));
    });
    GridObject where = held.Where;
    where.X += right, where.Y += down;
    PutAnchor(to, anchor, where);
    move.Object = m_NextObject++;
    copies.push_back(move.Object);
    move.Xml = AnchorXml(anchor);
    moves.push_back(std::move(move));
  }
  return ChangeObjects(to, std::move(moves));
}

bool CellEdit::DuplicateObjects(uint32_t sheet, const std::vector<uint32_t> &ids, uint32_t to, double right, double down, std::vector<uint32_t> &copies, std::string &error) {
  std::vector<Held> held;
  return Hold(sheet, ids, held, error) && Put(to, held, right, down, copies, error);
}

bool CellEdit::CopyObjects(uint32_t sheet, const std::vector<uint32_t> &ids, std::string &error) {
  std::vector<Held> held;
  if (!Hold(sheet, ids, held, error))
    return false;
  m_Held = std::move(held);
  return true;
}

bool CellEdit::PasteObjects(uint32_t sheet, double x, double y, std::vector<uint32_t> &copies, std::string &error) {
  if (m_Held.empty())
    return false;
  double left = m_Held[0].Where.X, top = m_Held[0].Where.Y;
  for (const Held &h : m_Held)
    left = std::min(left, h.Where.X), top = std::min(top, h.Where.Y);
  return Put(sheet, m_Held, x - left, y - top, copies, error);
}

std::vector<uint32_t> CellEdit::GetThemeColours() const {
  std::vector<uint32_t> out;
  for (int i = 0; i < 10; ++i)
    out.push_back(static_cast<uint32_t>(m_Book.ThemeColour(i)));
  return out;
}

// ---------------------------------------------------------------------------
// Charts

std::string CellEdit::ChartPart(uint32_t sheet, uint32_t id) const {
  const Sheet &s = m_Book.Sheets[sheet];
  for (const Placed &p : s.Placings)
    if (p.Key == id && p.Type == Placed::Chart && p.Count)
      return s.Objects[p.First].Part;
  return {};
}

std::string CellEdit::ChartXml(uint32_t sheet, const std::string &part) const {
  const auto bytes = part.empty() ? std::nullopt : m_Book.Package.Read(part);
  if (!bytes)
    return {};
  return ChartAfter(*bytes, Follower(m_Log, m_Book.Sheets[sheet].Id), part).value_or(*bytes);
}

bool CellEdit::GetChart(uint32_t sheet, uint32_t id, DocumentCore::GridChart &out) {
  if (sheet >= m_Book.Sheets.size())
    return false;
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(ChartXml(sheet, ChartPart(sheet, id))), xmlFreeDoc);
  return doc && ReadGridChart(doc.get(), m_Book.Theme, [&](const std::string &f, auto &points) { return m_Document.ReadPoints(sheet, f, points); }, out);
}

// Cells named without a sheet are this one's.
static void Settled(DocumentCore::GridChart &chart, const std::string &sheet) {
  auto cells = [&](std::string &f) {
    while (!f.empty() && (f.front() == '=' || f.front() == ' '))
      f.erase(0, 1);
    while (!f.empty() && f.back() == ' ')
      f.pop_back();
    if (!f.empty() && f.front() != '{')
      f = Qualified(f, QuotedSheet(sheet));
  };
  cells(chart.Categories);
  for (DocumentCore::GridChart::Series &s : chart.Data) {
    cells(s.Values), cells(s.X);
    if (s.Name.size() > 1 && s.Name.front() == '=') {
      cells(s.Name);
      s.Name = "=" + s.Name;
    }
  }
}

bool CellEdit::SetChart(uint32_t sheet, uint32_t id, const DocumentCore::GridChart &chart, std::string &error) {
  if (!CheckObjects(sheet, {id}, error))
    return false;
  DocumentCore::GridChart was, now = chart;
  const std::string part = ChartPart(sheet, id);
  if (!GetChart(sheet, id, was)) {
    error = "This chart can't be changed";
    return false;
  }
  Settled(now, m_Book.Sheets[sheet].Name);
  Move move;
  move.What = Move::Kind::Chart;
  move.Object = id;
  move.Name = part;
  const std::string before = ChartXml(sheet, part);
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(before), xmlFreeDoc);
  const std::string same = Dumped(doc.get());
  if (!ChangeGridChart(doc.get(), was, now, [&](const std::string &f, auto &points) { return m_Document.ReadPoints(sheet, f, points); }, error))
    return false;
  move.Xml = Dumped(doc.get());
  if (move.Xml == same)
    return true;
  std::vector<Move> moves;
  moves.push_back(std::move(move));
  return ChangeObjects(sheet, std::move(moves));
}

bool CellEdit::AddChart(uint32_t sheet, const GridObject &where, const DocumentCore::GridChart &chart, uint32_t &id, std::string &error) {
  if (!CheckObjects(sheet, {}, error))
    return false;
  DocumentCore::GridChart was, now = chart;
  was.Type = now.Type == DocumentCore::ChartType::Other ? DocumentCore::ChartType::Column : now.Type;
  now.Type = was.Type;
  was.Legend = false;
  for (DocumentCore::GridChart::Series &s : now.Data)
    s.From = -1;
  Settled(now, m_Book.Sheets[sheet].Name);
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(EmptyChart(now.Type, IsStrict())), xmlFreeDoc);
  if (!doc || !ChangeGridChart(doc.get(), was, now, [&](const std::string &f, auto &points) { return m_Document.ReadPoints(sheet, f, points); }, error))
    return false;
  const std::string part = FreeIn("charts/chart", ".xml"), link = FreeLink();
  m_Book.Package.Add(part, Dumped(doc.get()));
  const std::string space = IsStrict() ? "http://purl.oclc.org/ooxml/drawingml/chart" : "http://schemas.openxmlformats.org/drawingml/2006/chart";
  return AddAnchor(sheet, where, "<xdr:graphicFrame macro=\"\"><xdr:nvGraphicFramePr><xdr:cNvPr id=\"%ID\" name=\"%NAME\"/><xdr:cNvGraphicFramePr/></xdr:nvGraphicFramePr><xdr:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/>"
                                 "</xdr:xfrm><a:graphic><a:graphicData uri=\"" + space + "\"><c:chart xmlns:c=\"" + space + "\" r:id=\"" + link + "\"/></a:graphicData></a:graphic></xdr:graphicFrame>",
                   "Chart", {{link, {"chart", part, false}}}, id, error);
}

DocumentCore::GridChart CellEdit::GuessChart(uint32_t sheet, const CellRange &cells, DocumentCore::ChartType type, std::optional<bool> byRows) {
  DocumentCore::GridChart out;
  out.Type = type;
  if (sheet >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[sheet];
  CellRange r = cells;
  r.Row1 = std::min(r.Row1, std::max(r.Row0, s.UsedRows ? s.UsedRows - 1 : 0));
  r.Column1 = std::min(r.Column1, std::max(r.Column0, s.UsedColumns ? s.UsedColumns - 1 : 0));
  // A row of texts at the top (or years, over an empty corner) is headings;
  // so is a column at the left, of texts or dates.
  enum class Is : uint8_t { Nothing, Text, Date, Number };
  auto at = [&](uint32_t row, uint32_t column) {
    const XLSX::Cell *cell = s.CellAt({row, column});
    if (!cell || cell->Kind == XLSX::CellKind::Empty)
      return Is::Nothing;
    if (cell->Kind == XLSX::CellKind::Text)
      return Is::Text;
    return m_Book.Formats[m_Book.Looks[cell->Look].Format].IsDate() ? Is::Date : Is::Number;
  };
  const bool corner = at(r.Row0, r.Column0) == Is::Nothing;
  bool top = r.Row1 > r.Row0, left = r.Column1 > r.Column0;
  size_t texts = 0, numbers = 0;
  for (uint32_t c = r.Column0 + (left ? 1 : 0); c <= r.Column1; ++c)
    at(r.Row0, c) == Is::Number ? ++numbers : ++texts;
  top = top && (corner || texts > numbers);
  texts = numbers = 0;
  const uint32_t looked = std::min(r.Row1, r.Row0 + 200);
  for (uint32_t row = r.Row0 + (top ? 1 : 0); row <= looked; ++row)
    at(row, r.Column0) == Is::Number ? ++numbers : ++texts;
  left = left && (corner || texts > numbers || type == DocumentCore::ChartType::Scatter);
  const uint32_t row0 = r.Row0 + top, column0 = r.Column0 + left;
  const bool rows = byRows.value_or(r.Row1 - row0 < r.Column1 - column0);
  const std::string on = QuotedSheet(s.Name) + "!";
  auto name = [&](uint32_t y0, uint32_t x0, uint32_t y1, uint32_t x1) {
    auto one = [](uint32_t y, uint32_t x) { return "$" + DocumentCore::ColumnName(x) + "$" + std::to_string(y + 1); };
    return on + one(y0, x0) + (y0 == y1 && x0 == x1 ? "" : ":" + one(y1, x1));
  };
  if (rows ? top : left)
    out.Categories = rows ? name(r.Row0, column0, r.Row0, r.Column1) : name(row0, r.Column0, r.Row1, r.Column0);
  const uint32_t first = rows ? row0 : column0, last = std::min(rows ? r.Row1 : r.Column1, first + 254);
  for (uint32_t i = first; i <= last; ++i) {
    DocumentCore::GridChart::Series series;
    series.Values = rows ? name(i, column0, i, r.Column1) : name(row0, i, r.Row1, i);
    if (rows ? left : top)
      series.Name = "=" + (rows ? name(i, r.Column0, i, r.Column0) : name(r.Row0, i, r.Row0, i));
    if (type == DocumentCore::ChartType::Scatter)
      series.X = out.Categories;
    // A column with nothing to draw in it: another's texts.
    bool any = false;
    for (uint32_t k = 0; !any && k <= (rows ? r.Column1 - column0 : std::min(r.Row1 - row0, 2000u)); ++k)
      any = rows ? at(i, column0 + k) >= Is::Date : at(row0 + k, i) >= Is::Date;
    if (any || first == last)
      out.Data.push_back(std::move(series));
  }
  if (out.Data.empty() && first <= last) {
    DocumentCore::GridChart::Series series;
    series.Values = rows ? name(first, column0, first, r.Column1) : name(row0, first, r.Row1, first);
    out.Data.push_back(std::move(series));
  }
  std::vector<XLSX::XLSXDocument::ChartPoint> points;
  for (DocumentCore::GridChart::Series &one : out.Data)
    if (!one.Name.empty() && m_Document.ReadPoints(sheet, one.Name.substr(1), points) && !points.empty())
      one.Shown = points[0].Text;
  const bool round = type == DocumentCore::ChartType::Pie || type == DocumentCore::ChartType::Doughnut;
  out.Legend = out.Data.size() > 1 || round;
  out.Title = out.Data.size() == 1 && !out.Data[0].Shown.empty() ? out.Data[0].Shown : "Chart Title";
  return out;
}

// ---------------------------------------------------------------------------
// How they look

bool CellEdit::SetObjectLook(uint32_t sheet, const std::vector<uint32_t> &ids, const ShapeLook &look, std::string &error) {
  if (sheet >= m_Book.Sheets.size())
    return false;
  const std::vector<GridObject> all = m_Document.GetObjects(sheet);
  return EditObjects(sheet, ids, [&](xmlNode *anchor, uint32_t id) {
    const auto o = std::find_if(all.begin(), all.end(), [&](const GridObject &x) { return x.Id == id; });
    for (xmlNode *n : Contents(anchor))
      Paint(n, look, Colours{m_Book}, o == all.end() ? 1 : o->Look.Opacity, o == all.end() || o->OtherFill ? std::nullopt : o->Look.Fill);
  }, error);
}

bool CellEdit::SetObjectText(uint32_t sheet, uint32_t id, const std::string &text, std::string &error) {
  return EditObjects(sheet, {id}, [&](xmlNode *anchor, uint32_t) {
    for (xmlNode *shape : Contents(anchor)) {
      if (!Named(shape, "sp") || IsLine(shape))
        continue;
      xmlNs *a = DrawingSpace(shape);
      xmlNode *body = Child(shape, "txBody");
      if (!body) {
        body = xmlAddChild(shape, xmlNewDocNode(shape->doc, shape->ns, X("txBody"), nullptr));
        Set(xmlNewChild(body, a, X("bodyPr"), nullptr), "anchor", std::string("ctr"));
        xmlNewChild(body, a, X("lstStyle"), nullptr);
      }
      if (Text(shape, "textlink"))
        xmlUnsetProp(shape, X("textlink")); // It said a cell's
      // In the look it began with.
      const xmlNode *first = Sub(body, "p"), *looks = nullptr;
      for (const xmlNode *p = first; p && !looks; p = After(p, "p"))
        looks = Sub(Sub(p, "r"), "rPr");
      if (!looks)
        looks = Sub(first, "endParaRPr");
      xmlNode *paragraph = Sub(first, "pPr") ? xmlDocCopyNode(Child(first, "pPr"), shape->doc, 1) : nullptr;
      xmlNode *look = looks ? xmlDocCopyNode(const_cast<xmlNode *>(looks), shape->doc, 1) : xmlNewDocNode(shape->doc, a, X("rPr"), nullptr);
      if (!looks)
        Set(look, "lang", std::string("en-US")), Set(look, "sz", std::string("1100"));
      RemoveAll(body, {"p"});
      for (size_t at = 0; at <= text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        xmlNode *p = xmlNewChild(body, a, X("p"), nullptr);
        if (paragraph)
          xmlAddChild(p, xmlDocCopyNode(paragraph, shape->doc, 1));
        xmlNode *style = xmlDocCopyNode(look, shape->doc, 1);
        if (end > at) {
          xmlNode *run = xmlNewChild(p, a, X("r"), nullptr);
          xmlNodeSetName(style, X("rPr"));
          xmlAddChild(run, style);
          std::string words = text.substr(at, end - at);
          std::erase_if(words, [](char c) { return static_cast<unsigned char>(c) < 0x20 && c != '\t'; });
          xmlNewTextChild(run, a, X("t"), X(words));
        } else {
          xmlNodeSetName(style, X("endParaRPr"));
          xmlAddChild(p, style);
        }
        at = end + 1;
      }
      if (paragraph)
        xmlFreeNode(paragraph);
      xmlFreeNode(look);
    }
  }, error);
}

bool CellEdit::FormatObjectText(uint32_t sheet, const std::vector<uint32_t> &ids, const TextFormat &format, std::optional<DocumentCore::TextAlign> align, std::string &error) {
  return EditObjects(sheet, ids, [&](xmlNode *anchor, uint32_t) {
    Each(anchor, [&](xmlNode *n) {
      if (!Named(n, "p") || !Named(n->parent, "txBody"))
        return;
      if (align) {
        xmlNode *look = Child(n, "pPr");
        if (!look) {
          look = xmlNewDocNode(n->doc, n->ns, X("pPr"), nullptr);
          n->children ? xmlAddPrevSibling(n->children, look) : xmlAddChild(n, look);
        }
        using DocumentCore::TextAlign;
        Set(look, "algn", std::string(*align == TextAlign::Center ? "ctr" : *align == TextAlign::Right ? "r" : *align == TextAlign::Justify ? "just" : "l"));
      }
      if (!format.Set)
        return;
      for (xmlNode *r = n->children; r; r = r->next) {
        if (Named(r, "endParaRPr"))
          Format(r, format, Colours{m_Book});
        if (!Named(r, "r") && !Named(r, "fld"))
          continue;
        xmlNode *look = Child(r, "rPr");
        if (!look) {
          look = xmlNewDocNode(r->doc, r->ns, X("rPr"), nullptr);
          r->children ? xmlAddPrevSibling(r->children, look) : xmlAddChild(r, look);
        }
        Format(look, format, Colours{m_Book});
      }
    });
  }, error);
}

// ---------------------------------------------------------------------------
// Panes

bool CellEdit::SetPanes(uint32_t sheet, uint32_t rows, uint32_t columns, float splitX, float splitY, std::string &error) {
  if (sheet >= m_Book.Sheets.size() || m_Book.Sheets[sheet].Chart || m_Book.Sheets[sheet].Part.empty()) {
    error = "This sheet can't be split";
    return false;
  }
  Sheet &s = m_Book.Sheets[sheet];
  if (rows > 1000 || columns > 1000) {
    error = "That's too much of the sheet to keep in sight";
    return false;
  }
  if (rows || columns)
    splitX = splitY = 0;
  if (s.FrozenRows == rows && s.FrozenColumns == columns && s.SplitX == splitX && s.SplitY == splitY)
    return true;
  m_Step = Step();
  m_Step.Where = {sheet, s.Selected, true};
  Keep(sheet);
  Moving().Quiet = true;
  s.FrozenRows = rows, s.FrozenColumns = columns;
  s.SplitX = std::max(0.0f, splitX), s.SplitY = std::max(0.0f, splitY);
  End();
  return true;
}

} // namespace XLSXEdit
