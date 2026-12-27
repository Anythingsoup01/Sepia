// Tables and charts put on slides, and what charts show.
#include "PPTXEdit/Nodes.h"
#include "PPTXEdit/SlideShapes.h"

#include "DOCX/ChartMake.h"
#include "DOCX/Xml.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace PPTXEdit {

using DocumentCore::ChartData;
using DocumentCore::ChartType;
using DOCX::Child;
using DOCX::Ns;
using DOCX::Package;
using PPTX::PlacedShape;

namespace {

using Doc = std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)>;
Doc Parse(const std::optional<std::string> &bytes) {
  return Doc(bytes ? DOCX::Parse(*bytes) : nullptr, xmlFreeDoc);
}

std::string Emu(double points) { return std::to_string(std::lround(points * 12700)); }

const xmlNode *PlaceholderOf(const xmlNode *shape) {
  return Child(Child(Child(shape, Ns::P, "nvSpPr"), Ns::P, "nvPr"), Ns::P, "ph");
}

constexpr double RowHeight = 29.2;   // A line of 18 pt text and its margins
constexpr float ChartTextSize = 14;  // As big as reads well on a slide
constexpr uint32_t MostCells = 75;   // PowerPoint's most rows, and columns

} // namespace

SlideShapes::Room SlideShapes::RoomFor(uint32_t page, const std::string &kind, double across, double down) {
  const std::vector<PlacedShape> all = m_Slides.ShapesOn(page);
  Room room;
  for (const std::string &wanted : {kind, std::string("obj")})
    for (uint32_t i = 0; i < all.size(); ++i) {
      const PlacedShape &s = all[i];
      const xmlNode *ph = s.Element == s.Shape ? PlaceholderOf(s.Shape) : nullptr;
      if (!ph || DOCX::Plain(ph, "type").value_or("obj") != wanted || s.Filled || s.Rotation != 0 || s.W < 36 || s.H < 36)
        continue;
      const xmlNode *body = Child(s.Shape, Ns::P, "txBody");
      if (!DOCX::TextOf(body).empty())
        continue;
      return {s.X, s.Y, s.W, s.H, s.Element, i};
    }
  const DocumentCore::PageSize size = m_Slides.GetPageSize(page);
  room.W = size.Width * across;
  room.H = size.Height * down;
  room.X = (size.Width - room.W) / 2;
  room.Y = (size.Height - room.H) / 2;
  return room;
}

bool SlideShapes::PutFrame(uint32_t page, const Room &room, const std::string &name, const std::string &data,
                           uint32_t &index) {
  // One in a placeholder's place is that shape, as far as what names it (an
  // animation) knows.
  const xmlNode *props = Child(Child(room.Instead, Ns::P, "nvSpPr"), Ns::P, "cNvPr");
  const long id = props ? DOCX::Number(DOCX::Plain(props, "id")).value_or(NewShapeId(page)) : NewShapeId(page);
  xmlNode *frame = PutIn(
      page, "<p:graphicFrame" + Declarations(page) + "><p:nvGraphicFramePr><p:cNvPr id=\"" + std::to_string(id) +
                "\" name=\"" + name + " " + std::to_string(std::max(1L, id - 1)) +
                "\"/><p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr><p:nvPr/>"
                "</p:nvGraphicFramePr><p:xfrm><a:off x=\"" +
                Emu(room.X) + "\" y=\"" + Emu(room.Y) + "\"/><a:ext cx=\"" + Emu(room.W) + "\" cy=\"" + Emu(room.H) +
                "\"/></p:xfrm><a:graphic>" + data + "</a:graphic></p:graphicFrame>");
  if (!frame)
    return false;
  if (room.Instead) {
    if (const xmlNode *ph = PlaceholderOf(room.Instead)) {
      xmlNode *copy = xmlDocCopyNode(const_cast<xmlNode *>(ph), frame->doc, 1);
      xmlAddChild(Child(Child(frame, Ns::P, "nvGraphicFramePr"), Ns::P, "nvPr"), copy);
      Tidy(copy);
    }
    xmlAddPrevSibling(room.Instead, frame);
    Remove(room.Instead);
    index = room.Index;
  } else {
    index = static_cast<uint32_t>(m_Slides.ShapesOn(page).size()) - 1;
  }
  return true;
}

bool SlideShapes::AddTable(uint32_t page, uint32_t rows, uint32_t columns, uint32_t &index, std::string &error) {
  if (!TreeOf(page)) {
    error = "There's no such slide";
    return false;
  }
  rows = std::clamp(rows, 1u, MostCells);
  columns = std::clamp(columns, 1u, MostCells);
  const double height = RowHeight * rows;
  Room room = RoomFor(page, "tbl", 2.0 / 3, std::min(0.9, height / m_Slides.GetPageSize(page).Height));
  room.H = height;
  const bool strict = Declarations(page).find("purl.oclc.org") != std::string::npos;
  std::string xml = std::string("<a:graphicData uri=\"") +
                    (strict ? "http://purl.oclc.org/ooxml/drawingml/table"
                            : "http://schemas.openxmlformats.org/drawingml/2006/table") +
                    "\"><a:tbl><a:tblPr firstRow=\"1\" bandRow=\"1\"><a:tableStyleId>" +
                    Escaped(m_Slides.NewTableStyle()) + "</a:tableStyleId></a:tblPr><a:tblGrid>";
  for (uint32_t c = 0; c < columns; ++c)
    xml += "<a:gridCol w=\"" + Emu(room.W / columns) + "\"/>";
  xml += "</a:tblGrid>";
  for (uint32_t r = 0; r < rows; ++r) {
    xml += "<a:tr h=\"" + Emu(RowHeight) + "\">";
    for (uint32_t c = 0; c < columns; ++c)
      xml += "<a:tc><a:txBody><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"en-US\"/></a:p></a:txBody><a:tcPr/></a:tc>";
    xml += "</a:tr>";
  }
  xml += "</a:tbl></a:graphicData>";
  if (!PutFrame(page, room, "Table", xml, index)) {
    error = "The table couldn't be made";
    return false;
  }
  m_Text.ChangeSlide(page, {});
  return true;
}

// ---------------------------------------------------------------------------
// Charts

std::string SlideShapes::ChartPart(uint32_t page, const xmlNode *frame) {
  const xmlNode *chart = Child(Child(Child(frame, Ns::A, "graphic"), Ns::A, "graphicData"), Ns::C, "chart");
  const auto id = DOCX::Attr(chart, Ns::R, "id");
  if (!id)
    return {};
  const DOCX::Relationships &rels = m_Slides.Parts().RelationshipsOf(m_Slides.SlidePart(page));
  const auto it = rels.find(*id);
  return it == rels.end() || it->second.External ? "" : it->second.Target;
}

bool SlideShapes::AddChart(uint32_t page, ChartType type, uint32_t &index, std::string &error) {
  if (!TreeOf(page)) {
    error = "There's no such slide";
    return false;
  }
  m_Deck.NoteOriginal();
  std::string r;
  const std::string declarations = Declarations(page, &r);
  const bool strict = r.find("purl.oclc.org") != std::string::npos;
  const ChartData data = DOCX::SampleChart(type);
  // The chart, its workbook, and what says which is whose.
  SlideText::Parts parts;
  const std::string part = m_Deck.NewName("ppt/charts/chart1.xml", parts);
  parts[part] = std::string();
  const std::string workbook = m_Deck.NewName("ppt/embeddings/Microsoft_Excel_Worksheet1.xlsx", parts);
  parts[workbook] = DOCX::ChartWorkbook(data);
  const std::string workbookId = m_Deck.Relate(part, r, "package", workbook, parts);
  const std::string id = m_Deck.Relate(m_Slides.SlidePart(page), r, "chart", part, parts);
  if (id.empty() || workbookId.empty()) {
    error = "This slide can't have a chart put in";
    return false;
  }
  parts[part] = DOCX::MakeChart(data, strict, workbookId, ChartTextSize);
  m_Deck.SetType(part, "application/vnd.openxmlformats-officedocument.drawingml.chart+xml");

  const std::string uri = strict ? "http://purl.oclc.org/ooxml/drawingml/chart"
                                 : "http://schemas.openxmlformats.org/drawingml/2006/chart";
  if (!PutFrame(page, RoomFor(page, "chart", 2.0 / 3, 0.79), "Chart",
                "<a:graphicData uri=\"" + uri + "\"><c:chart xmlns:c=\"" + uri + "\" r:id=\"" + id + "\"/></a:graphicData>",
                index)) {
    error = "The chart couldn't be put in";
    return false;
  }
  m_Text.ChangeSlide(page, std::move(parts));
  return true;
}

bool SlideShapes::GetChart(uint32_t page, uint32_t index, ChartData &out) {
  const std::vector<PlacedShape> all = page < m_Slides.GetPageCount() ? m_Slides.ShapesOn(page) : std::vector<PlacedShape>{};
  const std::string part = index < all.size() ? ChartPart(page, all[index].Shape) : "";
  const Doc doc = Parse(part.empty() ? std::nullopt : m_Slides.Parts().Read(part));
  return doc && DOCX::ReadChartData(doc.get(), out);
}

bool SlideShapes::SetChart(uint32_t page, uint32_t index, const ChartData &given, std::string &error) {
  const std::vector<PlacedShape> all = page < m_Slides.GetPageCount() ? m_Slides.ShapesOn(page) : std::vector<PlacedShape>{};
  const std::string part = index < all.size() ? ChartPart(page, all[index].Shape) : "";
  const Doc doc = Parse(part.empty() ? std::nullopt : m_Slides.Parts().Read(part));
  if (!doc || !xmlDocGetRootElement(doc.get())) {
    error = "There's no chart there";
    return false;
  }
  ChartData data = given;
  if (!DOCX::CheckChart(data, error))
    return false;
  m_Deck.NoteOriginal();
  std::string r;
  Declarations(page, &r);
  // A new workbook, in place of the one it had (or was linked to).
  SlideText::Parts parts;
  const std::string workbook = m_Deck.NewName("ppt/embeddings/Microsoft_Excel_Worksheet1.xlsx", parts);
  parts[workbook] = DOCX::ChartWorkbook(data);
  std::string workbookId = DOCX::ChartWorkbookId(doc.get());
  const std::string relsPart = Package::RelsPath(part);
  bool pointed = false;
  if (const Doc rels = Parse(workbookId.empty() ? std::nullopt : m_Deck.Read(relsPart, parts))) {
    const xmlNode *list = xmlDocGetRootElement(rels.get());
    for (xmlNode *n = list ? list->children : nullptr; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE && DOCX::Plain(n, "Id").value_or("") == workbookId) {
        xmlSetProp(n, X("Type"), X(r + "/package"));
        xmlSetProp(n, X("Target"), X(SlideDeck::Relative(part, workbook)));
        xmlUnsetProp(n, X("TargetMode"));
        pointed = true;
      }
    if (pointed)
      parts[relsPart] = Serialize(rels.get());
  }
  if (!pointed)
    workbookId = m_Deck.Relate(part, r, "package", workbook, parts);
  xmlDoc *made = DOCX::ChangeChart(doc.get(), data, workbookId, error);
  if (!made)
    return false;
  const Doc own(made == doc.get() ? nullptr : made, xmlFreeDoc);
  parts[part] = Serialize(made);
  m_Text.ChangeSlide(page, std::move(parts));
  return true;
}

} // namespace PPTXEdit
