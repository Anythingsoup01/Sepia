// Speaker notes: a notes page (p:notes) beside each slide that has any,
// with a picture of the slide and a box of text. They all go by a master
// the presentation has for them, made with the first.
#include "PPTXEdit/Nodes.h"
#include "PPTXEdit/SlideShapes.h"

#include "DOCX/Xml.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace PPTXEdit {

using DOCX::Child;
using DOCX::Ns;

namespace {

using Doc = std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)>;
Doc Parse(const std::optional<std::string> &bytes) {
  return Doc(bytes ? DOCX::Parse(*bytes) : nullptr, xmlFreeDoc);
}

const char *Head = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
const char *TreeStart = "<p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>"
                        "<p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/>"
                        "<a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>";
const char *Types = "application/vnd.openxmlformats-officedocument.presentationml.";

std::string BodyShape(long id) {
  return "<p:sp><p:nvSpPr><p:cNvPr id=\"" + std::to_string(id) + "\" name=\"Notes Placeholder " + std::to_string(id - 1) +
         "\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" idx=\"1\"/></p:nvPr></p:nvSpPr>"
         "<p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"en-US\"/></a:p></p:txBody></p:sp>";
}

} // namespace

std::string SlideShapes::NewNotesMaster(const std::string &r, bool strict, SlideText::Parts &parts) {
  const std::string main = m_Slides.Parts().MainPart();
  const Doc doc = Parse(m_Deck.Read(main, parts));
  xmlNode *root = doc ? xmlDocGetRootElement(doc.get()) : nullptr;
  xmlNode *masters = Child(root, Ns::P, "sldMasterIdLst");
  // It has a theme of its own: like the presentation's.
  std::string theme = m_Slides.Parts().Related(main, "theme");
  if (theme.empty())
    theme = m_Slides.Parts().Related(m_Slides.Parts().Related(main, "slideMaster"), "theme");
  if (!masters || theme.empty() || !m_Deck.Read(theme, parts))
    return {};
  std::map<std::string, std::string> copied;
  theme = m_Deck.CopyPart(theme, copied, parts);
  m_Deck.SetType(theme, "application/vnd.openxmlformats-officedocument.theme+xml");

  // PowerPoint's own notes page, on whatever paper the presentation says.
  const xmlNode *paper = Child(root, Ns::P, "notesSz");
  const double w = static_cast<double>(std::clamp(DOCX::Number(DOCX::Plain(paper, "cx")).value_or(0), 0L, 100000000L)),
               h = static_cast<double>(std::clamp(DOCX::Number(DOCX::Plain(paper, "cy")).value_or(0), 0L, 100000000L));
  const double across = (w > 0 ? w : 6858000) / 6858000, down = (h > 0 ? h : 9144000) / 9144000;
  const DocumentCore::PageSize slide = m_Slides.GetPageSize(0);
  const double shape = slide.Height > 0 ? slide.Width / slide.Height : 16.0 / 9;
  double pictureH = 3086100 * down, pictureW = pictureH * shape;
  if (pictureW > 5486400 * across) {
    pictureW = 5486400 * across;
    pictureH = pictureW / shape;
  }
  auto place = [](double x, double y, double cx, double cy) {
    return "<a:xfrm><a:off x=\"" + std::to_string(std::lround(x)) + "\" y=\"" + std::to_string(std::lround(y)) +
           "\"/><a:ext cx=\"" + std::to_string(std::lround(cx)) + "\" cy=\"" + std::to_string(std::lround(cy)) +
           "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom>";
  };
  auto small = [&](int id, const char *name, const char *ph, double x, double y, const char *align, const char *anchor,
                   const std::string &text) {
    return "<p:sp><p:nvSpPr><p:cNvPr id=\"" + std::to_string(id) + "\" name=\"" + name + " Placeholder " +
           std::to_string(id - 1) + "\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph " + ph +
           "/></p:nvPr></p:nvSpPr><p:spPr>" + place(x * across, y * down, 2971800 * across, 458788 * down) +
           "</p:spPr><p:txBody><a:bodyPr vert=\"horz\" lIns=\"91440\" tIns=\"45720\" rIns=\"91440\" bIns=\"45720\" "
           "rtlCol=\"0\"" + anchor + "/><a:lstStyle><a:lvl1pPr algn=\"" + align +
           "\"><a:defRPr sz=\"1200\"/></a:lvl1pPr></a:lstStyle><a:p>" + text +
           "<a:endParaRPr lang=\"en-US\"/></a:p></p:txBody></p:sp>";
  };
  std::string styles;
  for (int i = 0; i < 9; ++i) {
    const std::string level = "a:lvl" + std::to_string(i + 1) + "pPr";
    styles += "<" + level + " marL=\"" + std::to_string(457200 * i) +
              "\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\">"
              "<a:defRPr sz=\"1200\" kern=\"1200\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill>"
              "<a:latin typeface=\"+mn-lt\"/><a:ea typeface=\"+mn-ea\"/><a:cs typeface=\"+mn-cs\"/></a:defRPr></" +
              level + ">";
  }
  const std::string part = m_Deck.NewName("ppt/notesMasters/notesMaster1.xml", parts);
  parts[part] =
      Head + ("<p:notesMaster" + Declarations(0)) +
      "><p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg>" + TreeStart +
      small(2, "Header", "type=\"hdr\" sz=\"quarter\"", 0, 0, "l", "", "") +
      small(3, "Date", "type=\"dt\" idx=\"1\"", 3884613, 0, "r", "", "") +
      "<p:sp><p:nvSpPr><p:cNvPr id=\"4\" name=\"Slide Image Placeholder 3\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" "
      "noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\" idx=\"2\"/></p:nvPr></p:nvSpPr>"
      "<p:spPr>" +
      place(3429000 * across - pictureW / 2, 1143000 * down, pictureW, pictureH) +
      "<a:noFill/><a:ln w=\"12700\"><a:solidFill><a:prstClr val=\"black\"/></a:solidFill></a:ln></p:spPr></p:sp>"
      "<p:sp><p:nvSpPr><p:cNvPr id=\"5\" name=\"Notes Placeholder 4\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr>"
      "<p:nvPr><p:ph type=\"body\" sz=\"quarter\" idx=\"3\"/></p:nvPr></p:nvSpPr><p:spPr>" +
      place(685800 * across, 4400550 * down, 5486400 * across, 3600450 * down) +
      "</p:spPr><p:txBody><a:bodyPr vert=\"horz\" lIns=\"91440\" tIns=\"45720\" rIns=\"91440\" bIns=\"45720\" "
      "rtlCol=\"0\"/><a:lstStyle/><a:p><a:pPr lvl=\"0\"/><a:r><a:rPr lang=\"en-US\"/><a:t>Click to edit Master text "
      "styles</a:t></a:r></a:p></p:txBody></p:sp>" +
      small(6, "Footer", "type=\"ftr\" sz=\"quarter\" idx=\"4\"", 0, 8685213, "l", " anchor=\"b\"", "") +
      small(7, "Slide Number", "type=\"sldNum\" sz=\"quarter\" idx=\"5\"", 3884613, 8685213, "r", " anchor=\"b\"",
            "<a:fld id=\"{6B2F4D1E-93A7-4C58-8E0D-2A7C5B9F1E34}\" type=\"slidenum\"><a:rPr lang=\"en-US\"/><a:t>\u2039#\u203A"
            "</a:t></a:fld>") +
      "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" "
      "accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" accent5=\"accent5\" accent6=\"accent6\" "
      "hlink=\"hlink\" folHlink=\"folHlink\"/><p:notesStyle>" + styles + "</p:notesStyle></p:notesMaster>";
  m_Deck.SetType(part, std::string(Types) + "notesMaster+xml");
  m_Deck.Relate(part, r, "theme", theme, parts);
  const std::string id = m_Deck.Relate(main, r, "notesMaster", part, parts);

  DropChildren(root, {"notesMasterIdLst"});
  const std::string p = strict ? "http://purl.oclc.org/ooxml/presentationml/main"
                               : "http://schemas.openxmlformats.org/presentationml/2006/main";
  const Doc list = Parse("<p:notesMasterIdLst xmlns:p=\"" + p + "\" xmlns:r=\"" + r + "\"><p:notesMasterId r:id=\"" + id +
                         "\"/></p:notesMasterIdLst>");
  if (id.empty() || !list)
    return {};
  xmlNode *made = xmlDocCopyNode(xmlDocGetRootElement(list.get()), doc.get(), 1);
  xmlAddNextSibling(masters, made);
  Tidy(made);
  parts[main] = Serialize(doc.get());
  return part;
}

bool SlideShapes::SetNotes(uint32_t page, const std::string &text, bool join, std::string &error) {
  if (!TreeOf(page)) {
    error = "There's no such slide";
    return false;
  }
  const std::string own = m_Slides.SlidePart(page);
  std::string part = m_Slides.Parts().Related(own, "notesSlide");
  SlideText::Parts parts;
  Doc doc = Parse(part.empty() ? std::nullopt : m_Slides.Parts().Read(part));
  xmlNode *body = PPTX::PPTXDocument::NotesBody(doc.get());
  if (!body && text.empty())
    return true;
  if (!doc) {
    // The slide's first: a page for them.
    m_Deck.NoteOriginal();
    std::string r;
    const std::string declarations = Declarations(page, &r);
    const bool strict = r.find("purl.oclc.org") != std::string::npos;
    std::string master = m_Slides.Parts().Related(m_Slides.Parts().MainPart(), "notesMaster");
    if (master.empty() || !m_Slides.Parts().Read(master))
      master = NewNotesMaster(r, strict, parts);
    if (master.empty()) {
      error = "This presentation can't have notes added";
      return false;
    }
    part = m_Deck.NewName("ppt/notesSlides/notesSlide1.xml", parts);
    doc = Parse(Head + ("<p:notes" + declarations) + "><p:cSld>" + TreeStart +
                "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide Image Placeholder 1\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" "
                "noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\"/></p:nvPr></p:nvSpPr>"
                "<p:spPr/></p:sp>" +
                BodyShape(3) +
                "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:notes>");
    parts[part] = std::string(); // Its name is taken from here on
    m_Deck.SetType(part, std::string(Types) + "notesSlide+xml");
    if (m_Deck.Relate(part, r, "notesMaster", master, parts).empty() ||
        m_Deck.Relate(part, r, "slide", own, parts).empty() ||
        m_Deck.Relate(own, r, "notesSlide", part, parts).empty()) {
      error = "This slide can't have notes added";
      return false;
    }
    body = PPTX::PPTXDocument::NotesBody(doc.get());
  } else if (!body) {
    // A notes page with no box for them.
    xmlNode *tree = Child(Child(xmlDocGetRootElement(doc.get()), Ns::P, "cSld"), Ns::P, "spTree");
    long most = 1;
    Each(tree, [&](xmlNode *n) {
      if (std::strcmp(C(n->name), "cNvPr") == 0)
        most = std::max(most, std::min(DOCX::Number(DOCX::Plain(n, "id")).value_or(0), 2147483000L));
    });
    std::string shape = BodyShape(most + 1);
    const Doc made = Parse(shape.insert(5, Declarations(page)));
    if (tree && made) {
      xmlNode *sp = xmlDocCopyNode(xmlDocGetRootElement(made.get()), doc.get(), 1);
      PutBefore(tree, sp, {"extLst"});
      Tidy(sp);
      body = PPTX::PPTXDocument::NotesBody(doc.get());
    }
  }
  if (!body) {
    error = "This slide's notes can't be read";
    return false;
  }
  if (!SlideText::ChangeBody(body, page, text))
    return true;
  parts[part] = Serialize(doc.get());
  m_Text.ChangeParts(std::move(parts), "notes " + std::to_string(page), join);
  return true;
}

} // namespace PPTXEdit
