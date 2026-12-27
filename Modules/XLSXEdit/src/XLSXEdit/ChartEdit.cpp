// Charts over a sheet's cells made and changed (see ChartEdit.h). Only what
// was changed is written: a chart keeps the look it has, as far as another
// type can have it too.
#include "XLSXEdit/ChartEdit.h"

#include "XLSX/Nodes.h"
#include "XLSXEdit/SheetWriter.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>

namespace XLSXEdit {

using DocumentCore::ChartType;
using XLSX::After;
using XLSX::Named;
using XLSX::Sub;
using XLSX::Text;

namespace {

using Point = XLSX::XLSXDocument::ChartPoint;

const xmlChar *X(const std::string &s) { return reinterpret_cast<const xmlChar *>(s.c_str()); }
xmlNode *Child(const xmlNode *n, const char *name) { return const_cast<xmlNode *>(Sub(n, name)); }
std::string Name(const xmlNode *n) { return reinterpret_cast<const char *>(n->name); }
std::string Val(const xmlNode *n) { return Text(n, "val").value_or(""); }

void Remove(xmlNode *n) {
  if (!n)
    return;
  xmlUnlinkNode(n);
  xmlFreeNode(n);
}
void RemoveAll(xmlNode *parent, std::initializer_list<const char *> names) {
  for (const char *name : names)
    while (xmlNode *n = Child(parent, name))
      Remove(n);
}

// What comes in an element, in the order it has to.
using Order = std::vector<const char *>;
const Order ChartOrder = {"title", "autoTitleDeleted", "pivotFmts", "view3D", "floor", "sideWall", "backWall", "plotArea", "legend", "plotVisOnly", "dispBlanksAs", "showDLblsOverMax", "extLst"};
const Order SeriesOrder = {"idx", "order", "tx", "spPr", "invertIfNegative", "pictureOptions", "marker", "explosion", "dPt", "dLbls", "trendline", "errBars", "cat", "xVal", "val", "yVal", "bubbleSize", "bubble3D", "smooth", "shape", "extLst"};
const Order AxisOrder = {"axId", "scaling", "delete", "axPos", "majorGridlines", "minorGridlines", "title", "numFmt", "majorTickMark", "minorTickMark", "tickLblPos", "spPr", "txPr", "crossAx", "crosses", "crossesAt", "crossBetween", "extLst"};
const Order ScalingOrder = {"logBase", "orientation", "max", "min", "extLst"};
const Order ShapeOrder = {"xfrm", "custGeom", "prstGeom", "noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill", "ln", "effectLst", "effectDag", "scene3d", "sp3d", "extLst"};
const Order LineOrder = {"noFill", "solidFill", "gradFill", "pattFill", "prstDash", "custDash", "round", "bevel", "miter", "headEnd", "tailEnd", "extLst"};

// One just linked in goes by the names its new place has for its
// namespaces: those it came with may go with where it was.
xmlNode *Adopt(xmlNode *n) {
  bool all = true;
  auto settle = [&](auto &&self, xmlNode *at) -> void {
    auto name = [&](xmlNs *&ns) {
      if (!ns)
        return;
      if (xmlNs *there = xmlSearchNsByHref(n->doc, n->parent, ns->href))
        ns = there;
      else
        all = false;
    };
    name(at->ns);
    for (xmlAttr *a = at->properties; a; a = a->next)
      name(a->ns);
    for (xmlNode *c = at->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        self(self, c);
  };
  settle(settle, n);
  if (all && n->nsDef) {
    xmlFreeNsList(n->nsDef);
    n->nsDef = nullptr;
  } else if (!all) {
    xmlReconciliateNs(n->doc, n);
  }
  return n;
}

// In its place in parent, instead of one called the same.
xmlNode *Put(xmlNode *parent, xmlNode *made, const Order &order) {
  if (!made)
    return nullptr;
  const std::string name = Name(made);
  if (xmlNode *old = Child(parent, name.c_str())) {
    xmlAddPrevSibling(old, made);
    Remove(old);
    return Adopt(made);
  }
  auto place = [&](const std::string &n) { return std::find_if(order.begin(), order.end(), [&](const char *o) { return n == o; }) - order.begin(); };
  const auto at = place(name);
  for (xmlNode *c = parent->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && place(Name(c)) > at)
      return Adopt(xmlAddPrevSibling(c, made));
  return Adopt(xmlAddChild(parent, made));
}

struct Maker {
  xmlDoc *Doc;
  std::string Spaces;
  explicit Maker(xmlDoc *doc) : Doc(doc) {
    const xmlNode *root = xmlDocGetRootElement(doc);
    Spaces = Declared(root && root->ns && std::strstr(reinterpret_cast<const char *>(root->ns->href), "purl.oclc.org"));
  }
  static std::string Declared(bool strict) {
    const std::string at = strict ? "http://purl.oclc.org/ooxml/" : "http://schemas.openxmlformats.org/", year = strict ? "" : "/2006";
    return " xmlns:c=\"" + at + "drawingml" + year + "/chart\" xmlns:a=\"" + at + "drawingml" + year + "/main\"";
  }
  // One element, or more, for this document.
  std::vector<xmlNode *> All(const std::string &xml) const {
    std::vector<xmlNode *> out;
    if (xmlDoc *from = DOCX::Parse("<c:x" + Spaces + ">" + xml + "</c:x>")) {
      for (xmlNode *c = xmlFirstElementChild(xmlDocGetRootElement(from)); c; c = xmlNextElementSibling(c))
        out.push_back(xmlDocCopyNode(c, Doc, 1));
      xmlFreeDoc(from);
    }
    return out;
  }
  xmlNode *One(const std::string &xml) const {
    const std::vector<xmlNode *> all = All(xml);
    return all.empty() ? nullptr : all.front();
  }
};

std::string Number(double v) {
  char out[40];
  std::snprintf(out, sizeof out, "%.15g", v);
  return out;
}
std::string Hex(uint32_t colour) {
  char out[8];
  std::snprintf(out, sizeof out, "%06X", colour & 0xFFFFFF);
  return out;
}

// ---------------------------------------------------------------------------
// What's in one

// Its plots of the kinds there's a way to draw, in the order they're read.
std::vector<xmlNode *> PlotsOf(xmlNode *area) {
  static const char *const kinds[] = {"barChart", "bar3DChart", "lineChart", "line3DChart", "stockChart", "areaChart", "area3DChart", "pieChart", "pie3DChart",
                                      "ofPieChart", "doughnutChart", "scatterChart", "bubbleChart", "radarChart"};
  std::vector<xmlNode *> out;
  for (xmlNode *n = area ? area->children : nullptr; n; n = n->next)
    for (const char *kind : kinds)
      if (Named(n, kind) && Sub(n, "ser"))
        out.push_back(n);
  return out;
}
std::vector<xmlNode *> SeriesOf(const std::vector<xmlNode *> &plots) {
  std::vector<xmlNode *> out;
  for (xmlNode *p : plots)
    for (const xmlNode *s = Sub(p, "ser"); s; s = After(s, "ser"))
      out.push_back(const_cast<xmlNode *>(s));
  return out;
}

ChartType TypeOf(const std::vector<xmlNode *> &plots) {
  if (plots.size() != 1)
    return ChartType::Other;
  const std::string name = Name(plots[0]);
  if (name == "barChart" || name == "bar3DChart")
    return Val(Sub(plots[0], "barDir")) == "bar" ? ChartType::Bar : ChartType::Column;
  return name == "lineChart" || name == "line3DChart"   ? ChartType::Line
         : name == "areaChart" || name == "area3DChart" ? ChartType::Area
         : name == "pieChart" || name == "pie3DChart"   ? ChartType::Pie
         : name == "doughnutChart"                      ? ChartType::Doughnut
         : name == "scatterChart"                       ? ChartType::Scatter
                                                        : ChartType::Other;
}
bool IsRound(ChartType t) { return t == ChartType::Pie || t == ChartType::Doughnut; }
bool IsLines(const xmlNode *plot) {
  const std::string name = Name(plot);
  return name.rfind("line", 0) == 0 || name == "scatterChart" || name == "radarChart" || name == "stockChart";
}

// The cells a source is from, or its own numbers as "{1,2}".
std::string FormulaOf(const xmlNode *source) {
  for (const char *kind : {"numRef", "strRef", "multiLvlStrRef"})
    if (const xmlNode *ref = Sub(source, kind))
      return DOCX::TextOf(Sub(ref, "f"));
  for (const char *kind : {"numLit", "strLit"})
    if (const xmlNode *own = Sub(source, kind)) {
      std::string out = "{";
      for (const xmlNode *p = Sub(own, "pt"); p; p = After(p, "pt"))
        out += (out.size() > 1 ? "," : "") + (kind[0] == 'n' ? DOCX::TextOf(Sub(p, "v")) : "\"" + DOCX::TextOf(Sub(p, "v")) + "\"");
      return out + "}";
    }
  return {};
}
std::string SeriesName(const xmlNode *series) {
  const xmlNode *tx = Sub(series, "tx");
  const std::string from = FormulaOf(tx);
  return from.empty() ? DOCX::TextOf(Sub(tx, "v")) : "=" + from;
}

struct Axes {
  xmlNode *Across = nullptr, *Values = nullptr; // The categories' (or X), and the values'
};
Axes AxesOf(xmlNode *area) {
  Axes out;
  for (const char *name : {"catAx", "dateAx"})
    if (!out.Across)
      out.Across = Child(area, name);
  out.Values = Child(area, "valAx");
  if (!out.Across)
    if (xmlNode *second = const_cast<xmlNode *>(After(out.Values, "valAx"))) {
      const std::string at = Val(Sub(second, "axPos"));
      const bool side = at == "l" || at == "r";
      out.Across = side ? out.Values : second;
      out.Values = side ? second : out.Values;
    }
  return out;
}

// ---------------------------------------------------------------------------
// Pieces of one

std::string Points(const std::vector<Point> &all, bool numbers) {
  std::string out = "<c:ptCount val=\"" + std::to_string(all.size()) + "\"/>";
  for (size_t i = 0; i < all.size(); ++i) {
    const Point &p = all[i];
    if (numbers ? std::isnan(p.Number) : p.Text.empty())
      continue;
    out += "<c:pt idx=\"" + std::to_string(i) + "\"><c:v>" + (numbers ? Number(p.Number) : Escaped(p.Text, false)) + "</c:v></c:pt>";
  }
  return out;
}

// "tx", "cat", "val", "xVal" or "yVal", from some cells or numbers.
bool Source(const Maker &make, xmlNode *series, const char *what, const std::string &formula, const PointReader &read, std::string &error) {
  if (formula.empty()) {
    RemoveAll(series, {what});
    return true;
  }
  const std::string open = std::string("<c:") + what + ">", close = std::string("</c:") + what + ">";
  const bool values = !std::strcmp(what, "val") || !std::strcmp(what, "yVal");
  if (formula.front() == '{') {
    std::vector<Point> own;
    bool numbers = true;
    std::string body = formula.substr(1, formula.size() - (formula.back() == '}' ? 2 : 1));
    for (size_t at = 0; at <= body.size() && !body.empty();) {
      size_t end = body.find_first_of(",;", at);
      if (at < body.size() && body[at] == '"')
        if (const size_t quote = body.find('"', at + 1); quote != std::string::npos)
          end = body.find_first_of(",;", quote);
      end = std::min(end, body.size());
      Point p;
      p.Text = body.substr(at, end - at);
      if (p.Text.size() > 1 && p.Text.front() == '"' && p.Text.back() == '"')
        p.Text = p.Text.substr(1, p.Text.size() - 2);
      const auto v = DOCX::Real(p.Text);
      numbers &= v.has_value();
      p.Number = v.value_or(std::nan(""));
      own.push_back(std::move(p));
      at = end + 1;
    }
    if (own.empty() || (values && !numbers)) {
      error = "\"" + formula + "\" isn't a list of numbers";
      return false;
    }
    Put(series, make.One(open + (numbers ? "<c:numLit><c:formatCode>General</c:formatCode>" : "<c:strLit>") + Points(own, numbers) +
                         (numbers ? "</c:numLit>" : "</c:strLit>") + close), SeriesOrder);
    return true;
  }
  std::vector<Point> points;
  if (!read(formula, points)) {
    error = "\"" + formula + "\" isn't cells of this workbook";
    return false;
  }
  if (points.size() > 32000 * 8) {
    error = "That's more cells than a chart can show";
    return false;
  }
  const bool numbers = values || (std::strcmp(what, "tx") && std::any_of(points.begin(), points.end(), [](const Point &p) { return p.IsNumber; }) &&
                                  std::all_of(points.begin(), points.end(), [](const Point &p) { return p.IsNumber || p.Text.empty(); }));
  const std::string of = "<c:f>" + Escaped(formula, false) + "</c:f>";
  Put(series, make.One(open + (numbers ? "<c:numRef>" + of + "<c:numCache><c:formatCode>General</c:formatCode>" + Points(points, true) + "</c:numCache></c:numRef>"
                                       : "<c:strRef>" + of + "<c:strCache>" + Points(points, false) + "</c:strCache></c:strRef>") + close), SeriesOrder);
  return true;
}

bool NameSeries(const Maker &make, xmlNode *series, const std::string &name, const PointReader &read, std::string &error) {
  if (name.size() > 1 && name.front() == '=')
    return Source(make, series, "tx", name.substr(1), read, error);
  if (name.empty())
    RemoveAll(series, {"tx"});
  else
    Put(series, make.One("<c:tx><c:v>" + Escaped(name, false) + "</c:v></c:tx>"), SeriesOrder);
  return true;
}

// A series' own colour as a fill, or null: of its line, for one that's drawn
// as one.
xmlNode *InkOf(const xmlNode *series, bool lines) {
  const xmlNode *look = Sub(series, "spPr");
  if (lines) {
    if (const xmlNode *own = Sub(Sub(look, "ln"), "solidFill"))
      return const_cast<xmlNode *>(own);
    look = Sub(Sub(series, "marker"), "spPr");
  }
  return Child(look, "solidFill");
}

void Colour(const Maker &make, xmlNode *series, const std::string &plot, xmlNode *fill) {
  const bool line = plot.rfind("line", 0) == 0 || plot == "radarChart" || plot == "stockChart", scatter = plot == "scatterChart";
  xmlNode *look = Child(series, "spPr");
  if (!look)
    look = Put(series, make.One("<c:spPr/>"), SeriesOrder);
  auto copy = [&] { return xmlDocCopyNode(fill, make.Doc, 1); };
  const bool joined = !scatter || (Sub(look, "ln") && !Sub(Sub(look, "ln"), "noFill"));
  if (line || scatter) {
    if (joined) {
      xmlNode *ln = Child(look, "ln");
      if (!ln)
        ln = Put(look, make.One("<a:ln w=\"28575\" cap=\"rnd\"><a:round/></a:ln>"), ShapeOrder);
      RemoveAll(ln, {"noFill", "solidFill", "gradFill", "pattFill"});
      if (fill)
        Put(ln, copy(), LineOrder);
    }
    xmlNode *marker = Child(series, "marker");
    if (marker || scatter) {
      if (!marker)
        marker = Put(series, make.One("<c:marker><c:symbol val=\"circle\"/><c:size val=\"5\"/></c:marker>"), SeriesOrder);
      if (Val(Sub(marker, "symbol")) != "none") {
        RemoveAll(marker, {"spPr"});
        if (fill)
          if (xmlNode *own = xmlAddChild(marker, make.One("<c:spPr/>"))) {
            Adopt(own);
            Adopt(xmlAddChild(own, copy()));
            xmlNode *ln = Adopt(xmlAddChild(own, make.One("<a:ln w=\"9525\"/>")));
            Adopt(xmlAddChild(ln, copy()));
          }
      }
    }
  } else {
    RemoveAll(look, {"noFill", "solidFill", "gradFill", "blipFill", "pattFill"});
    if (fill)
      Put(look, copy(), ShapeOrder);
  }
  if (!look->children)
    Remove(look);
}

// ---------------------------------------------------------------------------
// The look Excel gives them

const std::string Grey = "<a:solidFill><a:srgbClr val=\"595959\"/></a:solidFill>";
const std::string Pale = "<a:ln w=\"9525\" cap=\"flat\"><a:solidFill><a:srgbClr val=\"D9D9D9\"/></a:solidFill><a:round/></a:ln>";

std::string TextLook(int size) {
  return "<c:txPr><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr sz=\"" + std::to_string(size) + "\" b=\"0\">" + Grey +
         "</a:defRPr></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr>";
}
std::string TitleXml(const std::string &text, int size, bool up) {
  std::string out = "<c:title><c:tx><c:rich><a:bodyPr" + std::string(up ? " rot=\"-5400000\" vert=\"horz\"" : "") + "/><a:lstStyle/>";
  for (size_t at = 0; at <= text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size());
    const std::string look = " lang=\"en-US\" sz=\"" + std::to_string(size) + "\" b=\"0\">" + Grey + "</a:";
    out += "<a:p><a:pPr><a:defRPr sz=\"" + std::to_string(size) + "\" b=\"0\">" + Grey + "</a:defRPr></a:pPr>";
    if (end > at)
      out += "<a:r><a:rPr" + look + "rPr><a:t>" + Escaped(text.substr(at, end - at), false) + "</a:t></a:r>";
    out += "</a:p>";
    at = end + 1;
  }
  return out + "</c:rich></c:tx><c:overlay val=\"0\"/></c:title>";
}

std::string AxesXml(ChartType type) {
  const bool scatter = type == ChartType::Scatter, bars = type == ChartType::Bar;
  const std::string ticks = "<c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/><c:tickLblPos val=\"nextTo\"/>";
  const std::string line = "<c:spPr><a:noFill/>" + Pale + "</c:spPr>", none = "<c:spPr><a:noFill/><a:ln><a:noFill/></a:ln></c:spPr>";
  const std::string grid = "<c:majorGridlines><c:spPr>" + Pale + "</c:spPr></c:majorGridlines>";
  auto start = [](const char *kind, const char *id, const char *at) {
    return std::string("<c:") + kind + "><c:axId val=\"" + id + "\"/><c:scaling><c:orientation val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"" + at + "\"/>";
  };
  const std::string format = "<c:numFmt formatCode=\"General\" sourceLinked=\"1\"/>";
  std::string out;
  if (scatter)
    out = start("valAx", "500000001", "b") + format + ticks + line + TextLook(900) + "<c:crossAx val=\"500000002\"/><c:crosses val=\"autoZero\"/><c:crossBetween val=\"midCat\"/></c:valAx>";
  else
    out = start("catAx", "500000001", bars ? "l" : "b") + format + ticks + line + TextLook(900) +
          "<c:crossAx val=\"500000002\"/><c:crosses val=\"autoZero\"/><c:auto val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl val=\"0\"/></c:catAx>";
  return out + start("valAx", "500000002", bars ? "b" : "l") + grid + format + ticks + (scatter ? line : none) + TextLook(900) +
         "<c:crossAx val=\"500000001\"/><c:crosses val=\"autoZero\"/><c:crossBetween val=\"" + (scatter || type == ChartType::Area ? "midCat" : "between") + "\"/></c:valAx>";
}

std::string PlotXml(ChartType type, bool stacked) {
  const std::string axes = "<c:axId val=\"500000001\"/><c:axId val=\"500000002\"/>";
  switch (type) {
  case ChartType::Line: return "<c:lineChart><c:grouping val=\"" + std::string(stacked ? "stacked" : "standard") + "\"/><c:varyColors val=\"0\"/><c:marker val=\"1\"/>" + axes + "</c:lineChart>";
  case ChartType::Area: return "<c:areaChart><c:grouping val=\"" + std::string(stacked ? "stacked" : "standard") + "\"/><c:varyColors val=\"0\"/>" + axes + "</c:areaChart>";
  case ChartType::Pie: return "<c:pieChart><c:varyColors val=\"1\"/><c:firstSliceAng val=\"0\"/></c:pieChart>";
  case ChartType::Doughnut: return "<c:doughnutChart><c:varyColors val=\"1\"/><c:firstSliceAng val=\"0\"/><c:holeSize val=\"75\"/></c:doughnutChart>";
  case ChartType::Scatter: return "<c:scatterChart><c:scatterStyle val=\"lineMarker\"/><c:varyColors val=\"0\"/>" + axes + "</c:scatterChart>";
  default: break;
  }
  return "<c:barChart><c:barDir val=\"" + std::string(type == ChartType::Bar ? "bar" : "col") + "\"/><c:grouping val=\"" + (stacked ? "stacked" : "clustered") +
         "\"/><c:varyColors val=\"0\"/><c:gapWidth val=\"" + (stacked ? "150" : "219") + "\"/><c:overlap val=\"" + (stacked ? "100" : "-27") + "\"/>" + axes + "</c:barChart>";
}

// A series into a plot, after its others.
void Into(xmlNode *plot, xmlNode *series) {
  xmlNode *last = nullptr;
  for (xmlNode *c = plot->children; c; c = c->next)
    for (const char *name : {"barDir", "grouping", "varyColors", "scatterStyle", "radarStyle", "ofPieType", "wireframe", "ser"})
      if (Named(c, name))
        last = c;
  if (last)
    xmlAddNextSibling(last, series);
  else if (plot->children)
    xmlAddPrevSibling(plot->children, series);
  else
    xmlAddChild(plot, series);
  Adopt(series);
}

// What a series of one kind of plot has that another's can't.
void Suit(const Maker &make, xmlNode *series, const std::string &from, const std::string &to) {
  const bool lines = from.rfind("line", 0) == 0 || from == "scatterChart" || from == "radarChart" || from == "stockChart";
  xmlNode *ink = InkOf(series, lines);
  xmlNode *const fill = ink ? xmlDocCopyNode(ink, make.Doc, 1) : nullptr;
  RemoveAll(series, {"spPr", "marker", "dPt", "extLst", "explosion", "invertIfNegative", "pictureOptions", "smooth", "shape", "bubbleSize", "bubble3D"});
  if (to == "pieChart" || to == "doughnutChart")
    RemoveAll(series, {"errBars", "trendline"});
  // Bars for how far off it may be: one lot, up and down, but for a scatter
  // plot.
  if (to != "scatterChart") {
    bool one = false;
    for (xmlNode *n = Child(series, "errBars"); n;) {
      xmlNode *next = const_cast<xmlNode *>(After(n, "errBars"));
      if (Val(Sub(n, "errDir")) == "x" || std::exchange(one, true))
        Remove(n);
      n = next;
    }
  }
  // Labels stay, but where one kind has them another may not.
  if (xmlNode *labels = Child(series, "dLbls")) {
    RemoveAll(labels, {"dLbl", "dLblPos", "extLst"});
    if (to != "pieChart" && to != "doughnutChart")
      RemoveAll(labels, {"showLeaderLines", "leaderLines"});
  }
  if (to == "scatterChart")
    Put(series, make.One("<c:spPr><a:ln w=\"25400\" cap=\"rnd\"><a:noFill/><a:round/></a:ln></c:spPr>"), SeriesOrder);
  if (to == "lineChart")
    Put(series, make.One("<c:marker><c:symbol val=\"none\"/></c:marker>"), SeriesOrder);
  if (to == "barChart")
    Put(series, make.One("<c:invertIfNegative val=\"0\"/>"), SeriesOrder);
  if (to == "lineChart" || to == "scatterChart")
    Put(series, make.One("<c:smooth val=\"0\"/>"), SeriesOrder);
  if (fill) {
    Colour(make, series, to, fill);
    xmlFreeNode(fill);
  }
  // Its cells, by what they're called there.
  for (const auto &[one, other] : {std::pair("cat", "xVal"), {"val", "yVal"}})
    if (xmlNode *n = Child(series, to == "scatterChart" ? one : other))
      xmlNodeSetName(n, X(to == "scatterChart" ? other : one));
}

void Upright(xmlNode *axis, bool up) {
  xmlNode *title = Child(axis, "title");
  for (xmlNode *body : {Child(Child(Child(title, "tx"), "rich"), "bodyPr"), Child(Child(title, "txPr"), "bodyPr")}) {
    if (!body)
      continue;
    if (up)
      xmlSetProp(body, X("rot"), X("-5400000")), xmlSetProp(body, X("vert"), X("horz"));
    else
      xmlUnsetProp(body, X("rot"));
  }
}

} // namespace

// ---------------------------------------------------------------------------

bool ReadGridChart(xmlDoc *doc, const DOCX::Theme &theme, const PointReader &read, GridChart &out) {
  DOCX::Chart drawn;
  if (!doc || !DOCX::ReadChart(doc, theme, drawn))
    return false;
  out = GridChart();
  xmlNode *root = xmlDocGetRootElement(doc), *chart = Child(root, "chart"), *area = Child(chart, "plotArea");
  const std::vector<xmlNode *> plots = PlotsOf(area), series = SeriesOf(plots);
  out.Type = TypeOf(plots);
  if (!plots.empty()) {
    const std::string grouping = Val(Sub(plots[0], "grouping"));
    out.Stacked = grouping == "stacked" || grouping == "percentStacked";
  }
  out.OfPivot = drawn.Pivot;
  out.Legend = Sub(chart, "legend") != nullptr;
  auto word = [&](const std::string &name) {
    std::vector<Point> points;
    if (name.empty() || name.front() != '=' || !read(name.substr(1), points))
      return name.empty() || name.front() != '=' ? name : std::string();
    std::string text;
    for (const Point &p : points)
      text += (text.empty() || p.Text.empty() ? "" : " ") + p.Text;
    return text;
  };
  std::vector<const DOCX::ChartSeries *> read_;
  for (const DOCX::ChartPlot &p : drawn.Plots)
    for (const DOCX::ChartSeries &s : p.Series)
      read_.push_back(&s);
  for (size_t i = 0; i < series.size(); ++i) {
    GridChart::Series s;
    const xmlNode *n = series[i];
    const bool scatter = Sub(n, "yVal") || Sub(n, "xVal");
    s.Name = SeriesName(n);
    s.Shown = word(s.Name);
    if (s.Shown.empty() && i < read_.size())
      s.Shown = read_[i]->Name;
    if (s.Shown.empty())
      s.Shown = "Series" + std::to_string(i + 1);
    s.Values = FormulaOf(Sub(n, scatter ? "yVal" : "val"));
    if (scatter)
      s.X = FormulaOf(Sub(n, "xVal"));
    else if (out.Categories.empty())
      out.Categories = FormulaOf(Sub(n, "cat"));
    const int32_t own = i < read_.size() ? read_[i]->Colour : -1;
    if (own >= 0)
      s.Colour = static_cast<uint32_t>(own);
    s.Now = own >= 0 ? static_cast<uint32_t>(own) : drawn.Palette.empty() ? 0x4472C4 : drawn.Palette[i % drawn.Palette.size()];
    s.From = static_cast<int>(i);
    out.Data.push_back(std::move(s));
  }
  if (drawn.HasTitle) {
    out.Title = drawn.TitleIsName && !out.Data.empty() ? out.Data[0].Shown : drawn.Title;
    if (!drawn.TitleFrom.empty())
      if (const std::string now = word("=" + drawn.TitleFrom); !now.empty())
        out.Title = now;
  }
  const Axes axes = AxesOf(area);
  out.Gridlines = Sub(axes.Values, "majorGridlines") != nullptr;
  out.XTitle = drawn.XTitle, out.YTitle = drawn.YTitle;
  const xmlNode *scaling = Sub(axes.Values, "scaling");
  out.Min = XLSX::Real(Sub(scaling, "min"), "val");
  out.Max = XLSX::Real(Sub(scaling, "max"), "val");
  return true;
}

bool ChangeGridChart(xmlDoc *doc, const GridChart &was, const GridChart &now, const PointReader &read, std::string &error) {
  xmlNode *root = xmlDocGetRootElement(doc), *chart = Child(root, "chart"), *area = Child(chart, "plotArea");
  if (!area || now.Data.empty()) {
    error = area ? "A chart needs a series at least" : "This chart can't be changed";
    return false;
  }
  if (now.Data.size() > 255) {
    error = "That's more series than a chart can have";
    return false;
  }
  const Maker make(doc);
  std::vector<xmlNode *> plots = PlotsOf(area);
  if (plots.empty())
    for (xmlNode *n = area->children; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE && Name(n).size() > 5 && Name(n).rfind("Chart") == Name(n).size() - 5)
        plots.push_back(n);
  std::vector<xmlNode *> series = SeriesOf(plots);

  // Another type of plot, with the same series.
  const bool other = now.Type != ChartType::Other && (now.Type != was.Type || now.Stacked != was.Stacked);
  if (other) {
    xmlNode *plot = make.One(PlotXml(now.Type, now.Stacked));
    const std::string to = Name(plot), from = plots.empty() ? to : Name(plots[0]);
    const Axes had = AxesOf(area);
    const bool scatters = now.Type == ChartType::Scatter, scattered = !Sub(area, "catAx") && !Sub(area, "dateAx");
    const bool keeps = had.Across && had.Values && !IsRound(now.Type) && scatters == scattered;
    // (Bars keep how close they are, whichever way they go.)
    if (from == to && from == "barChart" && now.Stacked == was.Stacked)
      for (const char *name : {"gapWidth", "overlap", "varyColors"})
        if (const xmlNode *n = Sub(plots[0], name))
          xmlSetProp(Child(plot, name), X("val"), X(Val(n)));
    plots.empty() ? xmlAddChild(area, plot) : xmlAddPrevSibling(plots[0], plot);
    Adopt(plot);
    for (xmlNode *s : series) {
      const std::string of = Name(s->parent);
      xmlUnlinkNode(s);
      if (of != to)
        Suit(make, s, of, to);
      Into(plot, s);
    }
    for (xmlNode *n = area->children; n;) {
      xmlNode *next = n->next;
      const std::string name = n->type == XML_ELEMENT_NODE ? Name(n) : "";
      const bool isPlot = name.size() > 5 && name.rfind("Chart") == name.size() - 5, isAxis = name.size() > 2 && name.rfind("Ax") == name.size() - 2;
      if ((isPlot && n != plot) || (isAxis && !(keeps && (n == had.Across || n == had.Values))))
        Remove(n);
      n = next;
    }
    if (keeps) {
      // Those it had: the other way round for bars across.
      size_t i = 0;
      const std::string ids[] = {Val(Sub(had.Across, "axId")), Val(Sub(had.Values, "axId"))};
      for (xmlNode *n = Child(plot, "axId"); n && i < 2; n = const_cast<xmlNode *>(After(n, "axId")))
        xmlSetProp(n, X("val"), X(ids[i++]));
      const bool across = now.Type == ChartType::Bar;
      xmlSetProp(Child(had.Across, "axPos"), X("val"), X(across ? "l" : "b"));
      xmlSetProp(Child(had.Values, "axPos"), X("val"), X(across ? "b" : "l"));
      Upright(had.Across, across);
      Upright(had.Values, !across);
      if (xmlNode *between = Child(had.Values, "crossBetween"))
        xmlSetProp(between, X("val"), X(scatters || now.Type == ChartType::Area ? "midCat" : "between"));
    } else if (!IsRound(now.Type)) {
      xmlNode *after = plot;
      for (xmlNode *n : make.All(AxesXml(now.Type)))
        after = Adopt(xmlAddNextSibling(after, n));
    }
    RemoveAll(area, {"dTable"});
    RemoveAll(chart, {"view3D", "floor", "sideWall", "backWall"});
    plots = {plot};
  }
  if (plots.empty()) {
    error = "This chart can't be changed";
    return false;
  }

  // Its series: those that stay, in the order they're wanted, and new ones
  // like the last.
  if (!was.OfPivot) {
    std::vector<xmlNode *> wanted;
    std::vector<bool> stays(series.size());
    for (const GridChart::Series &s : now.Data) {
      const bool had = s.From >= 0 && static_cast<size_t>(s.From) < series.size() && !stays[static_cast<size_t>(s.From)];
      if (had)
        stays[static_cast<size_t>(s.From)] = true;
      wanted.push_back(had ? series[static_cast<size_t>(s.From)] : nullptr);
    }
    xmlNode *const last = plots.back();
    for (xmlNode *&n : wanted) {
      if (n)
        continue;
      n = make.One("<c:ser><c:idx val=\"0\"/><c:order val=\"0\"/></c:ser>");
      const std::string to = Name(last);
      Suit(make, n, to, to == "bar3DChart" ? "barChart" : to == "line3DChart" ? "lineChart" : to);
      Into(last, n);
      if (IsLines(last) && !series.empty() && InkOf(series.back(), true) == nullptr)
        continue;
      if (to == "lineChart")
        Put(n, make.One("<c:spPr><a:ln w=\"28575\" cap=\"rnd\"><a:round/></a:ln></c:spPr>"), SeriesOrder);
    }
    for (size_t i = 0; i < series.size(); ++i)
      if (!stays[i])
        Remove(series[i]);
    // Numbers that are theirs alone: the colour goes by them, so those that
    // stay keep theirs.
    std::set<long> taken;
    for (size_t i = 0; i < wanted.size(); ++i)
      if (now.Data[i].From >= 0)
        taken.insert(XLSX::Whole(Sub(wanted[i], "idx"), "val").value_or(0));
    long free = 0;
    bool reordered = wanted.size() != series.size();
    for (size_t i = 0; i < wanted.size(); ++i)
      reordered |= now.Data[i].From != static_cast<int>(i);
    for (size_t i = 0; i < wanted.size(); ++i) {
      xmlNode *n = wanted[i];
      const GridChart::Series &s = now.Data[i];
      const GridChart::Series *old = s.From >= 0 && static_cast<size_t>(s.From) < was.Data.size() ? &was.Data[static_cast<size_t>(s.From)] : nullptr;
      if (!old) {
        while (taken.count(free))
          ++free;
        taken.insert(free);
        xmlSetProp(Child(n, "idx"), X("val"), X(std::to_string(free)));
      }
      xmlSetProp(Child(n, "order"), X("val"), X(std::to_string(i)));
      if (n->parent == plots.back() && reordered) {
        xmlUnlinkNode(n);
        Into(plots.back(), n);
      }
      const std::string plot = Name(n->parent);
      const bool scatter = plot == "scatterChart" || plot == "bubbleChart";
      if ((!old || old->Name != s.Name) && !NameSeries(make, n, s.Name, read, error))
        return false;
      if (s.Values.empty()) {
        error = "\"" + (s.Shown.empty() ? "Series" + std::to_string(i + 1) : s.Shown) + "\" needs the cells its values are in";
        return false;
      }
      if (FormulaOf(Sub(n, scatter ? "yVal" : "val")) != s.Values && !Source(make, n, scatter ? "yVal" : "val", s.Values, read, error))
        return false;
      // (Made a scatter plot, what they were named by is what they're at.)
      const std::string along = scatter ? (s.X.empty() && other ? now.Categories : s.X)
                                : other && now.Categories.empty() ? now.Data[0].X : now.Categories;
      if (FormulaOf(Sub(n, scatter ? "xVal" : "cat")) != along && !(!scatter && old && now.Categories == was.Categories && !other) &&
          !Source(make, n, scatter ? "xVal" : "cat", along, read, error))
        return false;
      if (s.Colour != (old ? old->Colour : std::nullopt)) {
        xmlNode *fill = s.Colour ? make.One("<a:solidFill><a:srgbClr val=\"" + Hex(*s.Colour) + "\"/></a:solidFill>") : nullptr;
        Colour(make, n, plot, fill);
        if (fill)
          xmlFreeNode(fill);
      }
    }
    // A plot of several with nothing left in it.
    for (xmlNode *p : plots)
      if (plots.size() > 1 && !Sub(p, "ser"))
        Remove(p);
    for (xmlNode *n = area->children; n;) {
      xmlNode *next = n->next;
      if (n->type == XML_ELEMENT_NODE && Name(n).size() > 2 && Name(n).rfind("Ax") == Name(n).size() - 2) {
        const std::string id = Val(Sub(n, "axId"));
        bool used = false;
        for (const xmlNode *p = area->children; p; p = p->next)
          for (const xmlNode *a = Sub(p, "axId"); a && Name(p).rfind("Ax") != Name(p).size() - 2; a = After(a, "axId"))
            used |= Val(a) == id;
        if (!used)
          Remove(n);
      }
      n = next;
    }
  }

  if (now.Title != was.Title) {
    if (now.Title.empty()) {
      RemoveAll(chart, {"title"});
    } else {
      xmlNode *made = make.One(TitleXml(now.Title, 1400, false));
      if (xmlNode *title = Child(chart, "title")) {
        // Its words only, in the look its first had.
        xmlNode *text = Child(made, "tx");
        const xmlNode *look = Sub(Sub(Sub(Sub(title, "tx"), "rich"), "p"), "r");
        look = look ? Sub(look, "rPr") : Sub(Sub(Sub(Sub(title, "txPr"), "p"), "pPr"), "defRPr");
        for (xmlNode *p = Child(Child(text, "rich"), "p"); look && p; p = const_cast<xmlNode *>(After(p, "p")))
          for (xmlNode *r = Child(p, "r"); r; r = const_cast<xmlNode *>(After(r, "r"))) {
            xmlNode *copy = xmlDocCopyNode(const_cast<xmlNode *>(look), doc, 1);
            xmlNodeSetName(copy, X("rPr"));
            xmlNode *old = Child(r, "rPr");
            Adopt(xmlAddPrevSibling(old, copy));
            Remove(old);
          }
        xmlUnlinkNode(text);
        RemoveAll(title, {"tx", "txPr"});
        title->children ? xmlAddPrevSibling(title->children, text) : xmlAddChild(title, text);
        Adopt(text);
        xmlFreeNode(made);
      } else {
        Put(chart, made, ChartOrder);
      }
    }
    Put(chart, make.One(std::string("<c:autoTitleDeleted val=\"") + (now.Title.empty() ? "1" : "0") + "\"/>"), ChartOrder);
  }
  if (now.Legend != was.Legend) {
    if (now.Legend)
      Put(chart, make.One("<c:legend><c:legendPos val=\"b\"/><c:overlay val=\"0\"/>" + TextLook(900) + "</c:legend>"), ChartOrder);
    else
      RemoveAll(chart, {"legend"});
  }
  const Axes axes = AxesOf(area);
  const bool across = now.Type == ChartType::Bar;
  auto name = [&](xmlNode *axis, const std::string &to, bool up) {
    RemoveAll(axis, {"title"});
    if (!to.empty())
      Put(axis, make.One(TitleXml(to, 1000, up)), AxisOrder);
  };
  if (axes.Across && now.XTitle != (other && !Sub(axes.Across, "title") ? "" : was.XTitle))
    name(axes.Across, now.XTitle, across);
  if (axes.Values) {
    if (now.YTitle != (other && !Sub(axes.Values, "title") ? "" : was.YTitle))
      name(axes.Values, now.YTitle, !across);
    const bool lines = Sub(axes.Values, "majorGridlines") != nullptr;
    // (One made another type of from a pie starts with them.)
    if (now.Gridlines != lines && (now.Gridlines != was.Gridlines || !IsRound(was.Type))) {
      if (now.Gridlines)
        Put(axes.Values, make.One("<c:majorGridlines><c:spPr>" + Pale + "</c:spPr></c:majorGridlines>"), AxisOrder);
      else
        RemoveAll(axes.Values, {"majorGridlines"});
    }
    if (now.Min && now.Max && *now.Min >= *now.Max) {
      error = "The axis has to end at more than it starts at";
      return false;
    }
    if (now.Min != was.Min || now.Max != was.Max || other) {
      xmlNode *scaling = Child(axes.Values, "scaling");
      if (!scaling)
        scaling = Put(axes.Values, make.One("<c:scaling><c:orientation val=\"minMax\"/></c:scaling>"), AxisOrder);
      for (const auto &[which, value] : {std::pair("max", now.Max), {"min", now.Min}}) {
        RemoveAll(scaling, {which});
        if (value)
          Put(scaling, make.One(std::string("<c:") + which + " val=\"" + Number(*value) + "\"/>"), ScalingOrder);
      }
    }
  }
  return true;
}

bool FollowPivot(xmlDoc *doc, const XLSX::Pivot &was, const XLSX::Pivot &now, const std::function<Point(DocumentCore::CellRef)> &read, SeriesSeen &seen) {
  using Lines = std::vector<XLSX::Pivot::Line>;
  const Maker make(doc);
  xmlNode *area = Child(Child(xmlDocGetRootElement(doc), "chart"), "plotArea");
  const std::vector<xmlNode *> all = SeriesOf(PlotsOf(area));
  if (all.empty())
    return false;
  // Those that aren't headings or totals of others.
  auto leaves = [](const Lines &lines) {
    std::vector<uint32_t> out;
    for (uint32_t n = 0; n < lines.size(); ++n) {
      const auto &line = lines[n];
      bool heads = false;
      for (size_t k = 0; k < line.Items.size() && n + 1 < lines.size() && lines[n + 1].Type == 'd'; ++k) {
        if (line.Items[k] < 0) {
          heads = k > 0 && lines[n + 1].Items[k] >= 0;
          break;
        }
        if (lines[n + 1].Items[k] != line.Items[k])
          break;
      }
      if (line.Type == 'd' && !heads)
        out.push_back(n);
    }
    return out;
  };
  auto key = [](const XLSX::Pivot::Line &line) {
    std::string out(1, line.Type);
    for (int i : line.Items)
      out += "," + std::to_string(i);
    return out + "/" + std::to_string(line.Data);
  };
  const std::vector<uint32_t> rows = leaves(now.Rows), columns = leaves(now.Columns);
  auto cells = [](const xmlNode *source, std::string &sheet) -> std::optional<DocumentCore::CellRange> {
    std::string f = FormulaOf(source);
    const size_t mark = f.rfind('!');
    if (mark == std::string::npos)
      return {};
    sheet = f.substr(0, mark + 1);
    f = f.substr(mark + 1);
    std::erase(f, '$');
    return DocumentCore::ReadCellName(f);
  };
  auto name = [](const std::string &sheet, const DocumentCore::CellRange &r) {
    auto one = [](uint32_t row, uint32_t column) { return "$" + DocumentCore::ColumnName(column) + "$" + std::to_string(row + 1); };
    return sheet + one(r.Row0, r.Column0) + (r.Row0 == r.Row1 && r.Column0 == r.Column1 ? "" : ":" + one(r.Row1, r.Column1));
  };
  const uint32_t body = was.Where.Row0 + was.FirstRow, first = was.Where.Column0 + was.FirstColumn;
  struct One {
    xmlNode *Node;
    std::string Key;
  };
  std::vector<One> mine;
  std::string sheet;
  int tail = 0; // How far past the table's last row its values go
  for (xmlNode *series : all) {
    const auto where = cells(Sub(series, "val"), sheet);
    if (!where || !was.Where.Contains({where->Row0, where->Column0}) || where->Row0 < body || where->Column0 < first ||
        where->Column0 - first >= std::max<size_t>(1, was.Columns.size()))
      continue;
    tail = static_cast<int>(where->Row1) - static_cast<int>(was.Where.Row1);
    mine.push_back({series, was.Columns.empty() ? "" : key(was.Columns[where->Column0 - first])});
  }
  if (mine.empty())
    return false;
  {
    xmlChar *text = nullptr;
    int size = 0;
    xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
    const std::string whole(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
    xmlFree(text);
    for (const One &one : mine)
      seen[one.Key] = {whole, static_cast<size_t>(std::find(all.begin(), all.end(), one.Node) - all.begin())};
  }
  // Which series there are now, each by its column: those there were, those
  // there have been, or ones like the last.
  std::vector<One> next;
  for (uint32_t c : columns) {
    const std::string k = now.Columns.empty() ? "" : key(now.Columns[c]);
    const auto it = std::find_if(mine.begin(), mine.end(), [&](const One &o) { return o.Key == k; });
    next.push_back({it == mine.end() ? nullptr : it->Node, k});
  }
  if (next.empty())
    next.push_back({mine[0].Node, mine[0].Key});
  xmlNode *after = mine.back().Node;
  for (One &one : next)
    if (!one.Node) {
      if (const auto it = seen.find(one.Key); it != seen.end()) {
        const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> old(DOCX::Parse(it->second.first), xmlFreeDoc);
        const auto there = SeriesOf(PlotsOf(Child(Child(xmlDocGetRootElement(old.get()), "chart"), "plotArea")));
        if (it->second.second < there.size())
          one.Node = xmlDocCopyNode(there[it->second.second], doc, 1);
      }
      if (!one.Node) {
        one.Node = xmlDocCopyNode(after, doc, 1);
        RemoveAll(one.Node, {"spPr", "dPt", "marker"});
      }
      xmlAddNextSibling(after, one.Node);
      Adopt(one.Node);
      after = one.Node;
    }
  for (const One &one : mine)
    if (std::none_of(next.begin(), next.end(), [&](const One &o) { return o.Node == one.Node; }))
      Remove(one.Node);
  auto refill = [&](xmlNode *source, const DocumentCore::CellRange &range, const std::vector<Point> &points) {
    if (!source)
      return;
    xmlNode *reference = nullptr;
    for (const char *kind : {"strRef", "numRef", "multiLvlStrRef"})
      if (xmlNode *n = Child(source, kind))
        reference = n;
    if (!reference)
      return;
    if (xmlNode *f = Child(reference, "f"))
      xmlNodeSetContent(f, X(Escaped(name(sheet, range), false)));
    for (const char *kind : {"strCache", "numCache"})
      if (xmlNode *cache = Child(reference, kind)) {
        RemoveAll(cache, {"ptCount", "pt"});
        const std::string wrapped = "<c:strCache>" + Points(points, !std::strcmp(kind, "numCache")) + "</c:strCache>";
        xmlNode *made = make.One(wrapped);
        xmlNode *extra = Child(cache, "extLst");
        for (xmlNode *n = made->children; n;) {
          xmlNode *then = n->next;
          xmlUnlinkNode(n);
          extra ? xmlAddPrevSibling(extra, n) : xmlAddChild(cache, n);
          Adopt(n);
          n = then;
        }
        xmlFreeNode(made);
      }
    // Labels inside others: the innermost first, the others' where they start.
    if (xmlNode *cache = Child(reference, "multiLvlStrCache")) {
      RemoveAll(cache, {"ptCount", "lvl"});
      std::string xml = "<c:multiLvlStrCache><c:ptCount val=\"" + std::to_string(rows.size()) + "\"/>";
      for (uint32_t c = range.Column1 + 1; c-- > range.Column0;) {
        xml += "<c:lvl>";
        for (size_t i = 0; i < rows.size(); ++i)
          if (const Point p = read({now.Where.Row0 + now.FirstRow + rows[i], c}); !p.Text.empty())
            xml += "<c:pt idx=\"" + std::to_string(i) + "\"><c:v>" + Escaped(p.Text, false) + "</c:v></c:pt>";
        xml += "</c:lvl>";
      }
      xmlNode *made = make.One(xml + "</c:multiLvlStrCache>");
      xmlReplaceNode(cache, made);
      xmlFreeNode(cache);
      Adopt(made);
    }
  };
  long number = 0;
  for (const xmlNode *series : SeriesOf(PlotsOf(area)))
    if (std::none_of(next.begin(), next.end(), [&](const One &o) { return o.Node == series; }))
      number = std::max(number, XLSX::Whole(Sub(series, "idx"), "val").value_or(0) + 1);
  const uint32_t start = now.Where.Row0 + now.FirstRow, end = std::max(start, static_cast<uint32_t>(std::max(0, static_cast<int>(now.Where.Row1) + tail)));
  std::set<long> taken;
  for (size_t i = 0; i < next.size(); ++i) {
    xmlNode *series = next[i].Node;
    const uint32_t column = now.Where.Column0 + now.FirstColumn + (i < columns.size() ? columns[i] : 0);
    long index = XLSX::Whole(Sub(series, "idx"), "val").value_or(0);
    while (taken.count(index) || (index < number && number > 0 && all.size() > mine.size()))
      ++index;
    taken.insert(index);
    if (xmlNode *n = Child(series, "idx"))
      xmlSetProp(n, X("val"), X(std::to_string(index)));
    if (xmlNode *n = Child(series, "order"))
      xmlSetProp(n, X("val"), X(std::to_string(number + long(i))));
    std::string of;
    if (auto title = cells(Sub(series, "tx"), of)) {
      title->Row0 = title->Row0 - was.Where.Row0 + now.Where.Row0, title->Row1 = title->Row1 - was.Where.Row0 + now.Where.Row0;
      title->Column0 = title->Column1 = column;
      std::vector<Point> points;
      for (uint32_t r = title->Row0; r <= title->Row1; ++r)
        points.push_back(read({r, column}));
      // (One that was there keeps its name: a lone one's is "Total", which no
      // cell says.)
      const bool there = std::any_of(mine.begin(), mine.end(), [&](const One &o) { return o.Node == series; });
      if (xmlNode *f = there ? Child(Child(Child(series, "tx"), "strRef"), "f") : nullptr)
        xmlNodeSetContent(f, X(Escaped(name(sheet, *title), false)));
      else
        refill(Child(series, "tx"), *title, points);
    }
    if (auto labels = cells(Sub(series, "cat"), of)) {
      labels->Row0 = start, labels->Row1 = end;
      std::vector<Point> points;
      for (uint32_t r : rows)
        points.push_back(read({start + r, labels->Column0}));
      refill(Child(series, "cat"), *labels, points);
    }
    std::vector<Point> points;
    for (uint32_t r : rows)
      points.push_back(read({start + r, column}));
    refill(Child(series, "val"), {start, column, end, column}, points);
  }
  return true;
}

std::string EmptyChart(ChartType type, bool strict) {
  return "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<c:chartSpace" + Maker::Declared(strict) +
         "><c:date1904 val=\"0\"/><c:roundedCorners val=\"0\"/><c:chart><c:autoTitleDeleted val=\"1\"/><c:plotArea><c:layout/>" + PlotXml(type, false) +
         (IsRound(type) ? "" : AxesXml(type)) + "</c:plotArea><c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart><c:spPr><a:solidFill><a:srgbClr val=\"FFFFFF\"/></a:solidFill>" +
         Pale + "</c:spPr><c:txPr><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr/></a:pPr><a:endParaRPr lang=\"en-US\"/></a:p></c:txPr></c:chartSpace>";
}

} // namespace XLSXEdit
