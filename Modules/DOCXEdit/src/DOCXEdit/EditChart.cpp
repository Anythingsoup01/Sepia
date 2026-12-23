// Charts, as Word keeps them: a chart part (c:chartSpace) the drawing
// refers to, holding what it shows and the numbers it was last drawn from
// (c:strCache, c:numCache), and beside it a workbook (an .xlsx in
// word/embeddings) Word opens to edit the data. Changing the data changes
// both: the caches here, and a new workbook the chart's relationship is
// pointed at (so undo, which puts the relationship back, puts the old
// workbook back too).
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include "DOCX/Chart.h"
#include "DOCX/Styles.h"

#include <DocumentCore/Zip.h>

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace DOCXEdit {

using DocumentCore::ChartData;
using DocumentCore::ChartType;
using DOCX::Paragraph;

namespace {

const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }

bool Named(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && !std::strcmp(reinterpret_cast<const char *>(n->name), name);
}

std::string Escape(const std::string &s) {
  std::string out;
  for (char c : s) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default:
      if (static_cast<unsigned char>(c) >= 0x20 || c == '\t' || c == '\n')
        out += c;
    }
  }
  return out;
}

std::string Num(double v) {
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.15g", v);
  return buf;
}

// A spreadsheet's column: 0 is A.
std::string Column(size_t n) {
  std::string out;
  for (++n; n > 0; n = (n - 1) / 26)
    out.insert(out.begin(), static_cast<char>('A' + (n - 1) % 26));
  return out;
}

struct Spaces {
  std::string C, A, R;
  explicit Spaces(bool strict)
      : C(strict ? "http://purl.oclc.org/ooxml/drawingml/chart"
                 : "http://schemas.openxmlformats.org/drawingml/2006/chart"),
        A(strict ? "http://purl.oclc.org/ooxml/drawingml/main"
                 : "http://schemas.openxmlformats.org/drawingml/2006/main"),
        R(strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                 : "http://schemas.openxmlformats.org/officeDocument/2006/relationships") {}
  std::string Declare() const {
    return " xmlns:c=\"" + C + "\" xmlns:a=\"" + A + "\" xmlns:r=\"" + R + "\"";
  }
};

bool Numeric(const std::string &s, double &v) {
  if (s.empty())
    return false;
  char *end = nullptr;
  v = std::strtod(s.c_str(), &end);
  return end && *end == '\0';
}

bool AllNumeric(const std::vector<std::string> &items) {
  double v;
  return !items.empty() && std::all_of(items.begin(), items.end(),
                                       [&](const std::string &s) { return Numeric(s, v); });
}

// A series' pieces: its name, categories (or X values) and values.
std::string SeriesName(const ChartData &d, size_t i) {
  return "<c:tx><c:strRef><c:f>Sheet1!$" + Column(i + 1) + "$1</c:f><c:strCache><c:ptCount val=\"1\"/>"
         "<c:pt idx=\"0\"><c:v>" + Escape(d.Series[i]) + "</c:v></c:pt></c:strCache></c:strRef></c:tx>";
}

std::string CategoriesXml(const ChartData &d, const char *element) {
  const std::string range = "Sheet1!$A$2:$A$" + std::to_string(d.Categories.size() + 1);
  const std::string count = "<c:ptCount val=\"" + std::to_string(d.Categories.size()) + "\"/>";
  std::string pts;
  if (AllNumeric(d.Categories) && !std::strcmp(element, "xVal")) {
    for (size_t k = 0; k < d.Categories.size(); ++k)
      pts += "<c:pt idx=\"" + std::to_string(k) + "\"><c:v>" + Escape(d.Categories[k]) + "</c:v></c:pt>";
    return std::string("<c:") + element + "><c:numRef><c:f>" + range +
           "</c:f><c:numCache><c:formatCode>General</c:formatCode>" + count + pts +
           "</c:numCache></c:numRef></c:" + element + ">";
  }
  for (size_t k = 0; k < d.Categories.size(); ++k)
    pts += "<c:pt idx=\"" + std::to_string(k) + "\"><c:v>" + Escape(d.Categories[k]) + "</c:v></c:pt>";
  return std::string("<c:") + element + "><c:strRef><c:f>" + range + "</c:f><c:strCache>" + count +
         pts + "</c:strCache></c:strRef></c:" + element + ">";
}

std::string ValuesXml(const ChartData &d, size_t i, const char *element) {
  const std::string col = Column(i + 1);
  std::string pts;
  for (size_t k = 0; k < d.Categories.size(); ++k) {
    const double v = i < d.Values.size() && k < d.Values[i].size()
                         ? d.Values[i][k]
                         : std::numeric_limits<double>::quiet_NaN();
    if (!std::isnan(v))
      pts += "<c:pt idx=\"" + std::to_string(k) + "\"><c:v>" + Num(v) + "</c:v></c:pt>";
  }
  return std::string("<c:") + element + "><c:numRef><c:f>Sheet1!$" + col + "$2:$" + col + "$" +
         std::to_string(d.Categories.size() + 1) +
         "</c:f><c:numCache><c:formatCode>General</c:formatCode><c:ptCount val=\"" +
         std::to_string(d.Categories.size()) + "\"/>" + pts + "</c:numCache></c:numRef></c:" +
         element + ">";
}

std::string TitleXml(const std::string &title) {
  return "<c:title><c:tx><c:rich><a:bodyPr/><a:lstStyle/><a:p><a:pPr><a:defRPr/></a:pPr><a:r>"
         "<a:t>" + Escape(title) + "</a:t></a:r></a:p></c:rich></c:tx><c:overlay val=\"0\"/></c:title>";
}

const char *LegendXml = "<c:legend><c:legendPos val=\"b\"/><c:overlay val=\"0\"/></c:legend>";

// A whole chart part for the data, in Office's default look.
std::string ChartXml(const ChartData &d, const Spaces &ns, const std::string &workbookId) {
  const bool pie = d.Type == ChartType::Pie || d.Type == ChartType::Doughnut;
  const bool scatter = d.Type == ChartType::Scatter;
  std::string series;
  const size_t count = pie ? std::min<size_t>(1, d.Series.size()) : d.Series.size();
  for (size_t i = 0; i < count; ++i) {
    series += "<c:ser><c:idx val=\"" + std::to_string(i) + "\"/><c:order val=\"" + std::to_string(i) +
              "\"/>" + SeriesName(d, i);
    if (scatter)
      series += "<c:spPr><a:ln w=\"19050\" cap=\"rnd\"><a:noFill/></a:ln></c:spPr>";
    if (d.Type == ChartType::Column || d.Type == ChartType::Bar)
      series += "<c:invertIfNegative val=\"0\"/>";
    if (d.Type == ChartType::Line)
      series += "<c:marker><c:symbol val=\"none\"/></c:marker>";
    series += CategoriesXml(d, scatter ? "xVal" : "cat") + ValuesXml(d, i, scatter ? "yVal" : "val");
    if (d.Type == ChartType::Line || scatter)
      series += "<c:smooth val=\"0\"/>";
    series += "</c:ser>";
  }
  const std::string axes = "<c:axId val=\"500000001\"/><c:axId val=\"500000002\"/>";
  std::string plot;
  switch (d.Type) {
  case ChartType::Bar:
  case ChartType::Column:
  case ChartType::Other:
    plot = std::string("<c:barChart><c:barDir val=\"") + (d.Type == ChartType::Bar ? "bar" : "col") +
           "\"/><c:grouping val=\"" + (d.Stacked ? "stacked" : "clustered") +
           "\"/><c:varyColors val=\"0\"/>" + series + "<c:gapWidth val=\"" +
           (d.Stacked ? "150" : "219") + "\"/><c:overlap val=\"" + (d.Stacked ? "100" : "-27") +
           "\"/>" + axes + "</c:barChart>";
    break;
  case ChartType::Line:
    plot = "<c:lineChart><c:grouping val=\"standard\"/><c:varyColors val=\"0\"/>" + series +
           "<c:marker val=\"1\"/>" + axes + "</c:lineChart>";
    break;
  case ChartType::Area:
    plot = std::string("<c:areaChart><c:grouping val=\"") + (d.Stacked ? "stacked" : "standard") +
           "\"/><c:varyColors val=\"0\"/>" + series + axes + "</c:areaChart>";
    break;
  case ChartType::Pie:
    plot = "<c:pieChart><c:varyColors val=\"1\"/>" + series + "<c:firstSliceAng val=\"0\"/></c:pieChart>";
    break;
  case ChartType::Doughnut:
    plot = "<c:doughnutChart><c:varyColors val=\"1\"/>" + series +
           "<c:firstSliceAng val=\"0\"/><c:holeSize val=\"75\"/></c:doughnutChart>";
    break;
  case ChartType::Scatter:
    plot = "<c:scatterChart><c:scatterStyle val=\"lineMarker\"/><c:varyColors val=\"0\"/>" + series +
           axes + "</c:scatterChart>";
    break;
  }
  const std::string common = "<c:majorTickMark val=\"none\"/><c:minorTickMark val=\"none\"/>"
                             "<c:tickLblPos val=\"nextTo\"/>";
  std::string axisXml;
  if (!pie) {
    const bool across = d.Type == ChartType::Bar;
    const std::string first =
        scatter ? "<c:valAx><c:axId val=\"500000001\"/><c:scaling><c:orientation val=\"minMax\"/>"
                  "</c:scaling><c:delete val=\"0\"/><c:axPos val=\"b\"/><c:numFmt formatCode=\"General\" "
                  "sourceLinked=\"1\"/>" + common + "<c:crossAx val=\"500000002\"/><c:crosses "
                  "val=\"autoZero\"/><c:crossBetween val=\"midCat\"/></c:valAx>"
                : std::string("<c:catAx><c:axId val=\"500000001\"/><c:scaling><c:orientation "
                              "val=\"minMax\"/></c:scaling><c:delete val=\"0\"/><c:axPos val=\"") +
                      (across ? "l" : "b") + "\"/><c:numFmt formatCode=\"General\" sourceLinked=\"1\"/>" +
                      common + "<c:crossAx val=\"500000002\"/><c:crosses val=\"autoZero\"/><c:auto "
                      "val=\"1\"/><c:lblAlgn val=\"ctr\"/><c:lblOffset val=\"100\"/><c:noMultiLvlLbl "
                      "val=\"0\"/></c:catAx>";
    axisXml = first + "<c:valAx><c:axId val=\"500000002\"/><c:scaling><c:orientation val=\"minMax\"/>"
                      "</c:scaling><c:delete val=\"0\"/><c:axPos val=\"" + (across ? "b" : "l") +
              "\"/><c:majorGridlines/><c:numFmt formatCode=\"General\" sourceLinked=\"1\"/>" + common +
              "<c:crossAx val=\"500000001\"/><c:crosses val=\"autoZero\"/><c:crossBetween val=\"" +
              (scatter || d.Type == ChartType::Area ? "midCat" : "between") +
              "\"/></c:valAx>";
  }
  std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<c:chartSpace" +
                    ns.Declare() + "><c:date1904 val=\"0\"/><c:roundedCorners val=\"0\"/><c:chart>";
  if (!d.Title.empty())
    xml += TitleXml(d.Title) + "<c:autoTitleDeleted val=\"0\"/>";
  else
    xml += "<c:autoTitleDeleted val=\"1\"/>";
  xml += "<c:plotArea><c:layout/>" + plot + axisXml + "</c:plotArea>";
  if (d.Legend)
    xml += LegendXml;
  xml += "<c:plotVisOnly val=\"1\"/><c:dispBlanksAs val=\"gap\"/></c:chart>";
  if (!workbookId.empty())
    xml += "<c:externalData r:id=\"" + workbookId + "\"><c:autoUpdate val=\"0\"/></c:externalData>";
  xml += "</c:chartSpace>";
  return xml;
}

// The data as a workbook: categories down column A, a series in each
// column after it, names in row 1.
std::string Workbook(const ChartData &d) {
  auto cell = [](const std::string &ref, const std::string &text) {
    double v;
    if (Numeric(text, v))
      return "<c r=\"" + ref + "\"><v>" + Num(v) + "</v></c>";
    return "<c r=\"" + ref + "\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" + Escape(text) +
           "</t></is></c>";
  };
  std::string rows = "<row r=\"1\">";
  for (size_t i = 0; i < d.Series.size(); ++i)
    rows += "<c r=\"" + Column(i + 1) + "1\" t=\"inlineStr\"><is><t xml:space=\"preserve\">" +
            Escape(d.Series[i]) + "</t></is></c>";
  rows += "</row>";
  for (size_t k = 0; k < d.Categories.size(); ++k) {
    const std::string r = std::to_string(k + 2);
    rows += "<row r=\"" + r + "\">" + cell("A" + r, d.Categories[k]);
    for (size_t i = 0; i < d.Series.size(); ++i)
      if (i < d.Values.size() && k < d.Values[i].size() && !std::isnan(d.Values[i][k]))
        rows += "<c r=\"" + Column(i + 1) + r + "\"><v>" + Num(d.Values[i][k]) + "</v></c>";
    rows += "</row>";
  }
  const std::string head = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
  const std::string main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
  const std::string rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
  DocumentCore::ZipWriter zip;
  zip.Add("[Content_Types].xml",
          head + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                 "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
                 "relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                 "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd."
                 "openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override "
                 "PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd."
                 "openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/></Types>");
  zip.Add("_rels/.rels",
          head + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                 "<Relationship Id=\"rId1\" Type=\"" + rel + "/officeDocument\" "
                 "Target=\"xl/workbook.xml\"/></Relationships>");
  zip.Add("xl/workbook.xml", head + "<workbook xmlns=\"" + main + "\" xmlns:r=\"" + rel +
                                 "\"><sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/>"
                                 "</sheets></workbook>");
  zip.Add("xl/_rels/workbook.xml.rels",
          head + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                 "<Relationship Id=\"rId1\" Type=\"" + rel + "/worksheet\" "
                 "Target=\"worksheets/sheet1.xml\"/></Relationships>");
  zip.Add("xl/worksheets/sheet1.xml",
          head + "<worksheet xmlns=\"" + main + "\"><sheetData>" + rows + "</sheetData></worksheet>");
  std::string bytes;
  zip.Finish(bytes);
  return bytes;
}

// Elements from XML written in c: (and a:, r:), for near's document.
std::vector<xmlNode *> Fragment(xmlNode *near, const Spaces &ns, const std::string &xml) {
  std::vector<xmlNode *> out;
  const std::string wrapped = "<c:x" + ns.Declare() + ">" + xml + "</c:x>";
  xmlDoc *tmp = xmlReadMemory(wrapped.c_str(), static_cast<int>(wrapped.size()), nullptr, nullptr,
                              XML_PARSE_NONET);
  if (!tmp)
    return out;
  for (xmlNode *c = Wml::FirstElement(xmlDocGetRootElement(tmp)); c; c = Wml::NextElement(c))
    out.push_back(xmlDocCopyNode(c, near->doc, 1));
  xmlFreeDoc(tmp);
  return out;
}

xmlNode *ChildNamed(xmlNode *n, const char *name) {
  for (xmlNode *c = n ? n->children : nullptr; c; c = c->next)
    if (Named(c, name))
      return c;
  return nullptr;
}

// n replaced by made (or, if there's no n, made put before the first child
// of parent named in before, or at the end).
void Put(xmlNode *parent, xmlNode *n, xmlNode *made, std::initializer_list<const char *> before) {
  if (n) {
    xmlAddPrevSibling(n, made);
    xmlUnlinkNode(n);
    xmlFreeNode(n);
    return;
  }
  for (xmlNode *c = parent->children; c; c = c->next)
    for (const char *name : before)
      if (Named(c, name)) {
        xmlAddPrevSibling(c, made);
        return;
      }
  xmlAddChild(parent, made);
}

ChartType TypeOf(const DOCX::ChartPlot &plot) {
  switch (plot.Kind) {
  case DOCX::ChartKind::Bar: return plot.Horizontal ? ChartType::Bar : ChartType::Column;
  case DOCX::ChartKind::Line: return ChartType::Line;
  case DOCX::ChartKind::Area: return ChartType::Area;
  case DOCX::ChartKind::Pie: return ChartType::Pie;
  case DOCX::ChartKind::Doughnut: return ChartType::Doughnut;
  case DOCX::ChartKind::Scatter: return ChartType::Scatter;
  default: return ChartType::Other;
  }
}

ChartData Sample(ChartType type) {
  ChartData d;
  d.Type = type;
  if (type == ChartType::Pie || type == ChartType::Doughnut) {
    d.Title = "Sales";
    d.Categories = {"1st Qtr", "2nd Qtr", "3rd Qtr", "4th Qtr"};
    d.Series = {"Sales"};
    d.Values = {{8.2, 3.2, 1.4, 1.2}};
    d.Legend = true;
    return d;
  }
  if (type == ChartType::Scatter) {
    d.Title = "Y-Values";
    d.Categories = {"0.7", "1.8", "2.6"};
    d.Series = {"Y-Values"};
    d.Values = {{2.7, 3.2, 0.8}};
    d.Legend = false;
    return d;
  }
  d.Title = "Chart Title";
  d.Categories = {"Category 1", "Category 2", "Category 3", "Category 4"};
  d.Series = {"Series 1", "Series 2", "Series 3"};
  d.Values = {{4.3, 2.5, 3.5, 4.5}, {2.4, 4.4, 1.8, 2.8}, {2, 2, 3, 5}};
  return d;
}

} // namespace

long EditDocument::NextDrawingId() {
  long next = 1;
  std::vector<xmlNode *> stack;
  for (const auto &[name, doc] : m_Docs)
    if (doc && xmlDocGetRootElement(doc) && name.size() > 4 &&
        name.compare(name.size() - 4, 4, ".xml") == 0)
      stack.push_back(xmlDocGetRootElement(doc));
  while (!stack.empty()) {
    xmlNode *n = stack.back();
    stack.pop_back();
    if (Named(n, "docPr"))
      if (xmlChar *id = xmlGetProp(n, X("id"))) {
        next = std::max(next, std::atol(reinterpret_cast<const char *>(id)) + 1);
        xmlFree(id);
      }
    for (xmlNode *c = n->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        stack.push_back(c);
  }
  return next;
}

std::string EditDocument::ChartPartAt(TextPosition at) {
  if (m_Editable.empty())
    return {};
  at = Clamp(at);
  xmlNode *drawing = PictureNode(at);
  if (!drawing)
    return {};
  std::vector<xmlNode *> stack{drawing};
  while (!stack.empty()) {
    xmlNode *n = stack.back();
    stack.pop_back();
    if (Named(n, "chart") && Named(n->parent, "graphicData"))
      for (xmlAttr *a = n->properties; a; a = a->next)
        if (a->ns && !std::strcmp(reinterpret_cast<const char *>(a->name), "id")) {
          xmlChar *id = xmlNodeGetContent(reinterpret_cast<xmlNode *>(a));
          const std::string rid = id ? reinterpret_cast<const char *>(id) : "";
          xmlFree(id);
          const DOCX::Relationships &rels = m_Package.RelationshipsOf(PartOf(drawing));
          auto it = rels.find(rid);
          return it != rels.end() && !it->second.External ? it->second.Target : std::string();
        }
    for (xmlNode *c = n->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        stack.push_back(c);
  }
  return {};
}

bool EditDocument::ChartAt(TextPosition at, ChartData &out) {
  const std::string part = ChartPartAt(at);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  DOCX::Chart chart;
  if (!doc || !DOCX::ReadChart(doc, DOCX::Theme(), chart))
    return false;
  out = ChartData();
  const DOCX::ChartPlot &first = chart.Plots.front();
  out.Type = TypeOf(first);
  if (chart.Plots.size() > 1)
    out.Type = ChartType::Other;
  out.Stacked = first.Grouping != DOCX::ChartGrouping::Clustered;
  out.Title = chart.HasTitle ? chart.Title : "";
  out.Legend = chart.Legend;
  out.Categories = chart.Categories;
  size_t count = out.Categories.size();
  for (const DOCX::ChartPlot &p : chart.Plots)
    for (const DOCX::ChartSeries &s : p.Series)
      count = std::max(count, s.Values.size());
  if (out.Type == ChartType::Scatter && !first.Series.empty()) {
    out.Categories.clear();
    for (double x : first.Series.front().X)
      out.Categories.push_back(DOCX::FormatChartNumber(x, "General"));
  }
  out.Categories.resize(count);
  for (size_t k = 0; k < count; ++k)
    if (out.Categories[k].empty())
      out.Categories[k] = std::to_string(k + 1);
  for (const DOCX::ChartPlot &p : chart.Plots)
    for (const DOCX::ChartSeries &s : p.Series) {
      out.Series.push_back(s.Name.empty() ? "Series " + std::to_string(out.Series.size() + 1) : s.Name);
      std::vector<double> values = s.Values;
      values.resize(count, std::numeric_limits<double>::quiet_NaN());
      out.Values.push_back(std::move(values));
    }
  return true;
}

bool EditDocument::SetChartData(TextPosition at, const ChartData &given, std::string &error) {
  const std::string part = ChartPartAt(at);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  if (!doc) {
    error = "There's no chart there";
    return false;
  }
  ChartData d = given;
  if (d.Series.empty() || d.Categories.empty()) {
    error = "A chart needs a series and a category at least";
    return false;
  }
  if (d.Categories.size() > 4000 || d.Series.size() > 255) {
    error = "That's more data than a chart can show";
    return false;
  }
  d.Values.resize(d.Series.size());
  for (auto &row : d.Values)
    row.resize(d.Categories.size(), std::numeric_limits<double>::quiet_NaN());
  ChartData was;
  ChartAt(at, was);
  xmlNode *root = xmlDocGetRootElement(doc);
  const bool strict = root && root->ns && root->ns->href &&
                      !xmlStrcmp(root->ns->href, X("http://purl.oclc.org/ooxml/drawingml/chart"));
  const Spaces ns(strict);

  bool newStep = false;
  Begin(false, newStep);
  Touch(part);
  m_Changed.insert(Para(Clamp(at).Paragraph).Element);
  m_LayoutAll = true;

  // The workbook: a new one, the chart's relationship pointed at it.
  const std::string rels = DOCX::Package::RelsPath(part);
  std::string workbookId;
  if (xmlNode *external = ChildNamed(root, "externalData"))
    for (xmlAttr *a = external->properties; a; a = a->next)
      if (a->ns && !std::strcmp(reinterpret_cast<const char *>(a->name), "id")) {
        xmlChar *id = xmlNodeGetContent(reinterpret_cast<xmlNode *>(a));
        workbookId = id ? reinterpret_cast<const char *>(id) : "";
        xmlFree(id);
      }
  std::string name;
  for (int i = 1; name.empty() || m_Package.Read(name); ++i)
    name = "word/embeddings/Microsoft_Excel_Worksheet" + std::to_string(i) + ".xlsx";
  const std::string relative = "../embeddings/" + name.substr(name.rfind('/') + 1);
  m_Package.Add(name, Workbook(d));
  AddDefaultType("xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
  bool pointed = false;
  if (!workbookId.empty())
    if (xmlDoc *relsDoc = Doc(rels)) {
      Touch(rels);
      for (xmlNode *r = Wml::FirstElement(xmlDocGetRootElement(relsDoc)); r; r = Wml::NextElement(r)) {
        xmlChar *id = xmlGetProp(r, X("Id"));
        const bool match = id && workbookId == reinterpret_cast<const char *>(id);
        xmlFree(id);
        if (match) {
          xmlSetProp(r, X("Target"), X(relative.c_str()));
          xmlUnsetProp(r, X("TargetMode"));
          pointed = true;
        }
      }
      m_Package.ForgetRelationships();
    }
  if (!pointed)
    workbookId = AddRelationship(part, "package", relative);

  const bool sameKind = was.Type == d.Type && was.Type != ChartType::Other &&
                        was.Stacked == d.Stacked && d.Type != ChartType::Scatter;
  if (!sameKind) {
    // Another kind of chart: made again, in Office's default look.
    const std::string xml = ChartXml(d, ns, workbookId);
    xmlDoc *made = xmlReadMemory(xml.c_str(), static_cast<int>(xml.size()), nullptr, nullptr,
                                 XML_PARSE_NONET);
    if (!made) {
      Abandon(newStep);
      error = "The chart couldn't be made";
      return false;
    }
    xmlFreeDoc(m_Docs[part]);
    m_Docs[part] = made;
    Commit(newStep);
    return true;
  }

  // The same kind: its series' data changed where they are, so it keeps
  // its look.
  xmlNode *chart = ChildNamed(root, "chart");
  xmlNode *plotArea = ChildNamed(chart, "plotArea");
  xmlNode *plot = nullptr;
  for (xmlNode *c = plotArea ? plotArea->children : nullptr; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && std::strstr(reinterpret_cast<const char *>(c->name), "Chart"))
      plot = plot ? plot : c;
  if (!plot) {
    Abandon(newStep);
    error = "This chart can't be changed";
    return false;
  }
  std::vector<xmlNode *> series;
  for (xmlNode *c = plot->children; c; c = c->next)
    if (Named(c, "ser"))
      series.push_back(c);
  const bool pie = d.Type == ChartType::Pie || d.Type == ChartType::Doughnut;
  const size_t wanted = pie ? 1 : d.Series.size();
  while (series.size() > wanted) {
    xmlUnlinkNode(series.back());
    xmlFreeNode(series.back());
    series.pop_back();
  }
  while (series.size() < wanted) {
    // Like the last, without its own colours (the palette's next).
    xmlNode *copy = xmlDocCopyNode(series.back(), doc, 1);
    for (const char *name : {"spPr", "dPt", "dLbls", "trendline", "errBars"})
      while (xmlNode *n = ChildNamed(copy, name)) {
        xmlUnlinkNode(n);
        xmlFreeNode(n);
      }
    xmlAddNextSibling(series.back(), copy);
    series.push_back(copy);
  }
  for (size_t i = 0; i < series.size(); ++i) {
    xmlNode *ser = series[i];
    for (const char *name : {"idx", "order"}) {
      xmlNode *n = ChildNamed(ser, name);
      if (n)
        xmlSetProp(n, X("val"), X(std::to_string(i).c_str()));
    }
    const std::vector<xmlNode *> tx = Fragment(ser, ns, SeriesName(d, i));
    const std::vector<xmlNode *> cat = Fragment(ser, ns, CategoriesXml(d, "cat"));
    const std::vector<xmlNode *> val = Fragment(ser, ns, ValuesXml(d, i, "val"));
    if (tx.empty() || cat.empty() || val.empty())
      continue;
    Put(ser, ChildNamed(ser, "tx"), tx.front(),
        {"spPr", "invertIfNegative", "pictureOptions", "marker", "dPt", "dLbls", "trendline",
         "errBars", "cat", "val", "smooth", "shape", "explosion", "extLst"});
    Put(ser, ChildNamed(ser, "cat"), cat.front(), {"val", "smooth", "shape", "extLst"});
    Put(ser, ChildNamed(ser, "val"), val.front(), {"smooth", "shape", "bubble3D", "extLst"});
    // Points coloured by number past the end go.
    for (xmlNode *c = ser->children; c;) {
      xmlNode *next = c->next;
      if (Named(c, "dPt"))
        if (xmlNode *idx = ChildNamed(c, "idx")) {
          xmlChar *v = xmlGetProp(idx, X("val"));
          const long n = v ? std::atol(reinterpret_cast<const char *>(v)) : 0;
          xmlFree(v);
          if (n >= static_cast<long>(d.Categories.size())) {
            xmlUnlinkNode(c);
            xmlFreeNode(c);
          }
        }
      c = next;
    }
  }
  // The title and legend.
  xmlNode *title = ChildNamed(chart, "title");
  xmlNode *deleted = ChildNamed(chart, "autoTitleDeleted");
  if (d.Title != was.Title) {
    if (!d.Title.empty()) {
      const std::vector<xmlNode *> made = Fragment(chart, ns, TitleXml(d.Title));
      if (!made.empty()) {
        if (title) {
          // Its text only: its look stays.
          xmlNode *tx = ChildNamed(made.front(), "tx");
          xmlUnlinkNode(tx);
          Put(title, ChildNamed(title, "tx"), tx, {"layout", "overlay", "spPr", "txPr", "extLst"});
          // Its namespaces are declared on what it came out of: here now.
          xmlReconciliateNs(doc, tx);
          xmlFreeNode(made.front());
        } else {
          Put(chart, nullptr, made.front(),
              {"autoTitleDeleted", "pivotFmts", "view3D", "floor", "sideWall", "backWall", "plotArea"});
        }
      }
      if (deleted)
        xmlSetProp(deleted, X("val"), X("0"));
    } else {
      if (title) {
        xmlUnlinkNode(title);
        xmlFreeNode(title);
      }
      if (!deleted) {
        const std::vector<xmlNode *> made = Fragment(chart, ns, "<c:autoTitleDeleted val=\"1\"/>");
        if (!made.empty())
          Put(chart, nullptr, made.front(),
              {"pivotFmts", "view3D", "floor", "sideWall", "backWall", "plotArea"});
      } else {
        xmlSetProp(deleted, X("val"), X("1"));
      }
    }
  }
  xmlNode *legend = ChildNamed(chart, "legend");
  if (d.Legend && !legend) {
    const std::vector<xmlNode *> made = Fragment(chart, ns, LegendXml);
    if (!made.empty())
      Put(chart, nullptr, made.front(), {"plotVisOnly", "dispBlanksAs", "showDLblsOverMax", "extLst"});
  } else if (!d.Legend && legend) {
    xmlUnlinkNode(legend);
    xmlFreeNode(legend);
  }
  // The workbook it's drawn from.
  if (!ChildNamed(root, "externalData")) {
    const std::vector<xmlNode *> made = Fragment(
        root, ns, "<c:externalData r:id=\"" + workbookId + "\"><c:autoUpdate val=\"0\"/></c:externalData>");
    if (!made.empty())
      Put(root, nullptr, made.front(), {"printSettings", "userShapes", "extLst"});
  }
  Commit(newStep);
  return true;
}

bool EditDocument::InsertChart(TextPosition from, TextPosition to, ChartType type,
                               TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  caret = from;
  Paragraph &p = Para(to.Paragraph);
  const long room = TextWidth(to.Paragraph) * 635; // EMUs
  xmlNode *element = p.Element;
  xmlDoc *main = element ? element->doc : nullptr;
  xmlNode *mainRoot = main ? xmlDocGetRootElement(main) : nullptr;
  if (!mainRoot || !mainRoot->ns) {
    error = "A chart can't go there";
    return false;
  }
  const bool strict = !xmlStrcmp(mainRoot->ns->href, X("http://purl.oclc.org/ooxml/wordprocessingml/main"));
  const Spaces ns(strict);
  const std::string textPart = PartOf(element);
  const size_t slash = textPart.rfind('/');
  const std::string folder = slash == std::string::npos ? "" : textPart.substr(0, slash + 1);

  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  m_LayoutAll = true;

  // The chart's part, its workbook, and their relationships and types.
  std::string part;
  for (int i = 1; part.empty() || m_Package.Read(part) || Doc(part); ++i)
    part = folder + "charts/chart" + std::to_string(i) + ".xml";
  const ChartData data = Sample(type);
  std::string workbook;
  for (int i = 1; workbook.empty() || m_Package.Read(workbook); ++i)
    workbook = "word/embeddings/Microsoft_Excel_Worksheet" + std::to_string(i) + ".xlsx";
  m_Package.Add(workbook, Workbook(data));
  AddDefaultType("xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
  Touch(part);
  const std::string workbookId =
      AddRelationship(part, "package", "../embeddings/" + workbook.substr(workbook.rfind('/') + 1));
  const std::string xml = ChartXml(data, ns, workbookId);
  xmlDoc *chartDoc = xmlReadMemory(xml.c_str(), static_cast<int>(xml.size()), nullptr, nullptr,
                                   XML_PARSE_NONET);
  if (!chartDoc) {
    Abandon(newStep);
    error = "The chart couldn't be made";
    return false;
  }
  m_Docs[part] = chartDoc;
  if (xmlDoc *types = Doc("[Content_Types].xml")) {
    Touch("[Content_Types].xml");
    xmlNode *typesRoot = xmlDocGetRootElement(types);
    xmlNode *o = xmlNewDocNode(types, typesRoot->ns, X("Override"), nullptr);
    const std::string name = "/" + part;
    xmlSetProp(o, X("PartName"), X(name.c_str()));
    xmlSetProp(o, X("ContentType"),
               X("application/vnd.openxmlformats-officedocument.drawingml.chart+xml"));
    Wml::Append(o, typesRoot);
  }
  const std::string chartId = AddRelationship(textPart, "chart", part.substr(folder.size()));

  // The drawing, in the text, as big as Word makes one: smaller, in its
  // shape, where the text is narrower.
  const long id = NextDrawingId();
  long cx = 5486400, cy = 3200400;
  if (room > 0 && room < cx) {
    cy = cy * room / cx;
    cx = room;
  }
  const std::string wp = strict ? "http://purl.oclc.org/ooxml/drawingml/wordprocessingDrawing"
                                : "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
  const std::string drawingXml =
      "<w:x xmlns:w=\"" + std::string(reinterpret_cast<const char *>(mainRoot->ns->href)) +
      "\" xmlns:wp=\"" + wp + "\"" + ns.Declare() +
      "><w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
      "<wp:extent cx=\"" + std::to_string(cx) + "\" cy=\"" + std::to_string(cy) + "\"/>"
      "<wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>"
      "<wp:docPr id=\"" + std::to_string(id) + "\" name=\"Chart " + std::to_string(id) + "\"/>"
      "<wp:cNvGraphicFramePr/><a:graphic><a:graphicData uri=\"" + ns.C + "\">"
      "<c:chart r:id=\"" + chartId + "\"/></a:graphicData></a:graphic></wp:inline></w:drawing></w:x>";
  xmlDoc *tmp = xmlReadMemory(drawingXml.c_str(), static_cast<int>(drawingXml.size()), nullptr,
                              nullptr, XML_PARSE_NONET);
  xmlNode *drawing =
      tmp ? xmlDocCopyNode(Wml::FirstElement(xmlDocGetRootElement(tmp)), main, 1) : nullptr;
  if (tmp)
    xmlFreeDoc(tmp);
  if (drawing)
    InsertAt(p, to.Offset, Wml::Marker());
  if (!drawing || !Wml::ReplaceMarker(p.Element, drawing)) {
    if (drawing)
      xmlFreeNode(drawing);
    Abandon(newStep);
    error = "A chart can't go there";
    return false;
  }
  DeleteRange(from, to);
  Commit(newStep);
  caret = Clamp({from.Paragraph, from.Offset + 3});
  return true;
}

} // namespace DOCXEdit
