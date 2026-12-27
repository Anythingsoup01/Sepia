// Charts, as Word keeps them: a chart part (c:chartSpace) the drawing
// refers to, holding what it shows and the numbers it was last drawn from
// (c:strCache, c:numCache), and beside it a workbook (an .xlsx in
// word/embeddings) Word opens to edit the data. Changing the data changes
// both: the caches here, and a new workbook the chart's relationship is
// pointed at (so undo, which puts the relationship back, puts the old
// workbook back too).
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include "DOCX/ChartMake.h"

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace DOCXEdit {

using DocumentCore::ChartData;
using DocumentCore::ChartType;
using DOCX::Paragraph;

namespace {

const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }

bool Named(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && !std::strcmp(reinterpret_cast<const char *>(n->name), name);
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
  return doc && DOCX::ReadChartData(doc, out);
}

bool EditDocument::SetChartData(TextPosition at, const ChartData &given, std::string &error) {
  const std::string part = ChartPartAt(at);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  if (!doc) {
    error = "There's no chart there";
    return false;
  }
  ChartData d = given;
  if (!DOCX::CheckChart(d, error))
    return false;

  bool newStep = false;
  Begin(false, newStep);
  Touch(part);
  m_Changed.insert(Para(Clamp(at).Paragraph).Element);
  m_LayoutAll = true;

  // The workbook: a new one, the chart's relationship pointed at it.
  const std::string rels = DOCX::Package::RelsPath(part);
  std::string workbookId = DOCX::ChartWorkbookId(doc);
  std::string name;
  for (int i = 1; name.empty() || m_Package.Read(name); ++i)
    name = "word/embeddings/Microsoft_Excel_Worksheet" + std::to_string(i) + ".xlsx";
  const std::string relative = "../embeddings/" + name.substr(name.rfind('/') + 1);
  m_Package.Add(name, DOCX::ChartWorkbook(d));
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
          // It may have been a link to a workbook elsewhere: this one's in it.
          if (xmlChar *type = xmlGetProp(r, X("Type"))) {
            const std::string kind = reinterpret_cast<const char *>(type);
            xmlSetProp(r, X("Type"), X((kind.substr(0, kind.rfind('/') + 1) + "package").c_str()));
            xmlFree(type);
          }
          pointed = true;
        }
      }
      m_Package.ForgetRelationships();
    }
  if (!pointed)
    workbookId = AddRelationship(part, "package", relative);

  xmlDoc *made = DOCX::ChangeChart(doc, d, workbookId, error);
  if (!made) {
    Abandon(newStep);
    return false;
  }
  if (made != doc) {
    xmlFreeDoc(doc);
    m_Docs[part] = made;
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
  const ChartData data = DOCX::SampleChart(type);
  std::string workbook;
  for (int i = 1; workbook.empty() || m_Package.Read(workbook); ++i)
    workbook = "word/embeddings/Microsoft_Excel_Worksheet" + std::to_string(i) + ".xlsx";
  m_Package.Add(workbook, DOCX::ChartWorkbook(data));
  AddDefaultType("xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
  Touch(part);
  const std::string workbookId =
      AddRelationship(part, "package", "../embeddings/" + workbook.substr(workbook.rfind('/') + 1));
  const std::string xml = DOCX::MakeChart(data, strict, workbookId);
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
  const std::string iso = "http://purl.oclc.org/ooxml/", usual = "http://schemas.openxmlformats.org/";
  const std::string chartNs = strict ? iso + "drawingml/chart" : usual + "drawingml/2006/chart";
  const std::string declarations =
      " xmlns:c=\"" + chartNs + "\" xmlns:a=\"" +
      (strict ? iso + "drawingml/main" : usual + "drawingml/2006/main") + "\" xmlns:r=\"" +
      (strict ? iso + "officeDocument/relationships" : usual + "officeDocument/2006/relationships") + "\"";
  const std::string drawingXml =
      "<w:x xmlns:w=\"" + std::string(reinterpret_cast<const char *>(mainRoot->ns->href)) +
      "\" xmlns:wp=\"" + wp + "\"" + declarations +
      "><w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
      "<wp:extent cx=\"" + std::to_string(cx) + "\" cy=\"" + std::to_string(cy) + "\"/>"
      "<wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>"
      "<wp:docPr id=\"" + std::to_string(id) + "\" name=\"Chart " + std::to_string(id) + "\"/>"
      "<wp:cNvGraphicFramePr/><a:graphic><a:graphicData uri=\"" + chartNs + "\">"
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
