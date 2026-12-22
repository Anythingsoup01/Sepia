// Pictures, as Word puts them in: the file as a part of its own in the
// package's media folder, a relationship to it from the document, and a
// w:drawing in the text holding a DrawingML picture (wp:inline) that shows
// it at a size. The part is held by the package until the document is
// saved; a picture taken out again by undo isn't saved.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include "stb_image.h"

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace DOCXEdit {

using DOCX::Paragraph;
using DOCX::Source;
using DOCX::SourceKind;

static const xmlChar *X(const char *s) { return reinterpret_cast<const xmlChar *>(s); }

static bool Named(const xmlNode *n, const char *name) {
  return n && n->type == XML_ELEMENT_NODE && !std::strcmp(reinterpret_cast<const char *>(n->name), name);
}

static std::string Prop(xmlNode *n, const char *name) {
  xmlChar *v = xmlGetProp(n, X(name));
  std::string out = v ? reinterpret_cast<const char *>(v) : "";
  xmlFree(v);
  return out;
}

static bool IsStrict(const xmlNode *n) {
  return n && n->ns && n->ns->href &&
         !std::strcmp(reinterpret_cast<const char *>(n->ns->href),
                      "http://purl.oclc.org/ooxml/wordprocessingml/main");
}

// ---------------------------------------------------------------------------
// The package

std::string EditDocument::AddRelationship(const std::string &part, const std::string &kind,
                                          const std::string &target, bool external) {
  const std::string rels = DOCX::Package::RelsPath(part);
  Touch(rels);
  xmlDoc *relsDoc = Doc(rels);
  if (!relsDoc) {
    relsDoc = xmlNewDoc(X("1.0"));
    relsDoc->standalone = 1;
    xmlNode *top = xmlNewDocNode(relsDoc, nullptr, X("Relationships"), nullptr);
    xmlDocSetRootElement(relsDoc, top);
    xmlSetNs(top, xmlNewNs(top, X("http://schemas.openxmlformats.org/package/2006/relationships"),
                           nullptr));
    m_Docs[rels] = relsDoc;
  }
  xmlNode *root = xmlDocGetRootElement(relsDoc);
  std::set<std::string> ids;
  for (xmlNode *r = root->children; r; r = r->next)
    if (r->type == XML_ELEMENT_NODE)
      ids.insert(Prop(r, "Id"));
  std::string id;
  for (int i = 1; id.empty() || ids.count(id); ++i)
    id = "rId" + std::to_string(i);
  xmlDoc *main = Doc(MainPart());
  const bool strict = main && IsStrict(xmlDocGetRootElement(main));
  xmlNode *rel = xmlNewDocNode(relsDoc, root->ns, X("Relationship"), nullptr);
  xmlSetProp(rel, X("Id"), X(id.c_str()));
  const std::string type =
      (strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships/"
              : "http://schemas.openxmlformats.org/officeDocument/2006/relationships/") +
      kind;
  xmlSetProp(rel, X("Type"), X(type.c_str()));
  xmlSetProp(rel, X("Target"), X(target.c_str()));
  if (external)
    xmlSetProp(rel, X("TargetMode"), X("External"));
  Wml::Append(rel, root);
  m_Package.ForgetRelationships();
  return id;
}

void EditDocument::AddDefaultType(const std::string &extension, const std::string &contentType) {
  const std::string types = "[Content_Types].xml";
  xmlDoc *doc = Doc(types);
  if (!doc)
    return;
  xmlNode *root = xmlDocGetRootElement(doc);
  xmlNode *firstOverride = nullptr;
  for (xmlNode *n = root->children; n; n = n->next) {
    if (Named(n, "Default")) {
      std::string e = Prop(n, "Extension");
      std::transform(e.begin(), e.end(), e.begin(), ::tolower);
      if (e == extension)
        return;
    }
    if (Named(n, "Override") && !firstOverride)
      firstOverride = n;
  }
  Touch(types);
  xmlNode *d = xmlNewDocNode(doc, root->ns, X("Default"), nullptr);
  xmlSetProp(d, X("Extension"), X(extension.c_str()));
  xmlSetProp(d, X("ContentType"), X(contentType.c_str()));
  if (firstOverride)
    Wml::InsertBefore(d, firstOverride);
  else
    Wml::Append(d, root);
}

// ---------------------------------------------------------------------------
// Putting one in

bool EditDocument::InsertPicture(TextPosition from, TextPosition to, const std::string &path,
                                 TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  std::stringstream read;
  read << in.rdbuf();
  std::string bytes = read.str();
  if (!in || bytes.empty()) {
    error = "The picture couldn't be read";
    return false;
  }
  // What it is, by its first bytes.
  const struct {
    const char *Magic;
    size_t Length;
    const char *Extension, *Type;
  } kinds[] = {
      {"\x89PNG", 4, "png", "image/png"},
      {"\xFF\xD8\xFF", 3, "jpeg", "image/jpeg"},
      {"GIF8", 4, "gif", "image/gif"},
      {"BM", 2, "bmp", "image/bmp"},
  };
  const char *extension = nullptr, *contentType = nullptr;
  for (const auto &k : kinds)
    if (bytes.size() >= k.Length && !std::memcmp(bytes.data(), k.Magic, k.Length)) {
      extension = k.Extension;
      contentType = k.Type;
    }
  int pw = 0, ph = 0, components = 0;
  if (!extension ||
      !stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()),
                             static_cast<int>(bytes.size()), &pw, &ph, &components) ||
      pw <= 0 || ph <= 0) {
    error = "Only PNG, JPEG, GIF and BMP pictures can be put in";
    return false;
  }
  Order(from, to);
  caret = from;
  // The part the text is in: the document, or a header, footer or note.
  xmlNode *element = Para(to.Paragraph).Element;
  xmlDoc *main = element ? element->doc : nullptr;
  const std::string part = PartOf(element);
  xmlNode *mainRoot = main ? xmlDocGetRootElement(main) : nullptr;
  if (!mainRoot || !mainRoot->ns) {
    error = "This document can't have pictures put in";
    return false;
  }
  const bool strict = IsStrict(mainRoot);

  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);

  // The part, beside the document: word/media/image1.png...
  const size_t slash = part.rfind('/');
  const std::string folder = slash == std::string::npos ? "" : part.substr(0, slash + 1);
  std::string target;
  for (int i = 1; target.empty() || m_Package.Read(folder + target); ++i)
    target = "media/image" + std::to_string(i) + "." + extension;
  m_Package.Add(folder + target, std::move(bytes));
  const std::string id = AddRelationship(part, "image", target);
  AddDefaultType(extension, contentType);

  // Its size: its pixels at 96 to the inch, no wider than the text.
  double width = pw * 0.75, height = ph * 0.75;
  const double room = TextWidth(to.Paragraph) / 20.0;
  if (width > room) {
    height *= room / width;
    width = room;
  }
  const long cx = std::lround(width * 12700.0), cy = std::lround(height * 12700.0);
  // Drawings' ids are unique in the document, its headers and notes too.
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
      next = std::max(next, std::atol(Prop(n, "id").c_str()) + 1);
    for (xmlNode *c = n->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        stack.push_back(c);
  }

  const std::string drawingNs = strict ? "http://purl.oclc.org/ooxml/drawingml/" :
                                         "http://schemas.openxmlformats.org/drawingml/2006/";
  const std::string wp = strict ? drawingNs + "wordprocessingDrawing"
                                : "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
  const std::string a = drawingNs + "main", pic = drawingNs + "picture";
  const std::string r = strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                               : "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
  const std::string name = "Picture " + std::to_string(next);
  const std::string file = target.substr(target.rfind('/') + 1);
  const std::string xml =
      "<w:x xmlns:w=\"" + std::string(reinterpret_cast<const char *>(mainRoot->ns->href)) +
      "\" xmlns:wp=\"" + wp + "\" xmlns:a=\"" + a + "\" xmlns:pic=\"" + pic + "\" xmlns:r=\"" + r +
      "\"><w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
      "<wp:extent cx=\"" + std::to_string(cx) + "\" cy=\"" + std::to_string(cy) + "\"/>"
      "<wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>"
      "<wp:docPr id=\"" + std::to_string(next) + "\" name=\"" + name + "\"/>"
      "<wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>"
      "<a:graphic><a:graphicData uri=\"" + pic + "\"><pic:pic><pic:nvPicPr>"
      "<pic:cNvPr id=\"0\" name=\"" + file + "\"/><pic:cNvPicPr/></pic:nvPicPr>"
      "<pic:blipFill><a:blip r:embed=\"" + id + "\"/><a:stretch><a:fillRect/></a:stretch>"
      "</pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"" +
      std::to_string(cx) + "\" cy=\"" + std::to_string(cy) +
      "\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>"
      "</a:graphicData></a:graphic></wp:inline></w:drawing></w:x>";
  xmlDoc *tmp = xmlReadMemory(xml.c_str(), static_cast<int>(xml.size()), nullptr, nullptr,
                              XML_PARSE_NONET);
  xmlNode *drawing = tmp ? xmlDocCopyNode(Wml::FirstElement(xmlDocGetRootElement(tmp)), main, 1)
                         : nullptr;
  if (tmp)
    xmlFreeDoc(tmp);
  Paragraph &p = Para(to.Paragraph);
  if (drawing)
    InsertAt(p, to.Offset, Wml::Marker());
  if (!drawing || !Wml::ReplaceMarker(p.Element, drawing)) {
    if (drawing)
      xmlFreeNode(drawing);
    Abandon(newStep);
    error = "A picture can't go there";
    return false;
  }
  DeleteRange(from, to);
  Commit(newStep);
  caret = Clamp({from.Paragraph, from.Offset + 3}); // U+FFFC
  return true;
}

// ---------------------------------------------------------------------------
// Its size

xmlNode *EditDocument::PictureNode(TextPosition at) {
  const Paragraph &p = Para(at.Paragraph);
  for (const Source &s : p.Sources)
    if (s.Kind != SourceKind::Text && s.Start == at.Offset && s.End > s.Start)
      return Wml::RunChildOf(s.Node, p.Element);
  return nullptr;
}

bool EditDocument::PictureAt(TextPosition at, float &width, float &height) {
  if (m_Editable.empty())
    return false;
  at = Clamp(at);
  // A picture from a part, or a chart (drawn from its numbers).
  auto chart = [&](const DOCX::Picture &picture) {
    return picture.Drawing >= 0 && static_cast<size_t>(picture.Drawing) < m_Body.Floats.size() &&
           m_Body.Floats[static_cast<size_t>(picture.Drawing)].Chart >= 0;
  };
  for (const DOCX::Picture &picture : Para(at.Paragraph).Pictures)
    if (picture.At == at.Offset && (!picture.Part.empty() || chart(picture))) {
      width = picture.Width;
      height = picture.Height;
      return PictureNode(at) != nullptr;
    }
  return false;
}

bool EditDocument::SetPictureSize(TextPosition at, float width, float height,
                                  std::string &error) {
  float w0 = 0, h0 = 0;
  if (!PictureAt(at, w0, h0)) {
    error = "There's no picture there";
    return false;
  }
  at = Clamp(at);
  xmlNode *node = PictureNode(at);
  const long cx = std::lround(std::clamp(width, 1.0f, 1584.0f) * 12700.0);
  const long cy = std::lround(std::clamp(height, 1.0f, 1584.0f) * 12700.0);
  // Its frame (wp:extent) and the picture in it (pic:spPr's a:ext), in
  // every alternative of it.
  std::vector<xmlNode *> sizes;
  std::vector<xmlNode *> stack{node};
  while (!stack.empty()) {
    xmlNode *n = stack.back();
    stack.pop_back();
    if (Named(n, "extent") && (Named(n->parent, "inline") || Named(n->parent, "anchor")))
      sizes.push_back(n);
    if (Named(n, "ext") && Named(n->parent, "xfrm") && Named(n->parent->parent, "spPr") &&
        Named(n->parent->parent->parent, "pic"))
      sizes.push_back(n);
    for (xmlNode *c = n->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        stack.push_back(c);
  }
  if (sizes.empty()) {
    error = "This picture can't be resized yet";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(at, at);
  m_Changed.insert(Para(at.Paragraph).Element);
  for (xmlNode *n : sizes) {
    xmlSetProp(n, X("cx"), X(std::to_string(cx).c_str()));
    xmlSetProp(n, X("cy"), X(std::to_string(cy).c_str()));
  }
  Commit(newStep);
  return true;
}

} // namespace DOCXEdit
