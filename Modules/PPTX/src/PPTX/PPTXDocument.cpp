#include "PPTX/PPTXDocument.h"

#include "DOCX/Xml.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include "stb_image.h"

#include <algorithm>
#include <utility>
#include <cmath>
#include <cstring>
#include <fstream>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace PPTX {

using DocumentCore::OpenError;
using DOCX::Child;
using DOCX::Ns;

// Slides kept parsed, and pictures kept decoded, at once.
static constexpr size_t KeptSlides = 6;
static constexpr size_t KeptPictures = 24;

std::string Family(const std::string &font) {
  static const struct {
    const char *Font, *Instead;
  } extra[] = {
      {"Calibri Light", "Calibri Light,Carlito"},
      {"Calibri", "Calibri,Carlito"},
      {"Cambria", "Cambria,Caladea"},
      {"Segoe UI", "Segoe UI,Selawik,Noto Sans,DejaVu Sans"},
      {"Segoe UI Light", "Segoe UI Light,Selawik,Noto Sans,DejaVu Sans"},
      {"Segoe UI Semibold", "Segoe UI Semibold,Selawik,Noto Sans,DejaVu Sans"},
      {"Aptos", "Aptos,Carlito,Noto Sans"},
      {"Aptos Display", "Aptos Display,Carlito,Noto Sans"},
      {"Century Gothic", "Century Gothic,URW Gothic,TeX Gyre Adventor"},
      {"Gill Sans MT", "Gill Sans MT,Gillius ADF,Noto Sans"},
      {"Franklin Gothic Book", "Franklin Gothic Book,Libre Franklin,Noto Sans"},
      {"Tw Cen MT", "Tw Cen MT,Noto Sans"},
      {"Trebuchet MS", "Trebuchet MS,Ubuntu,Noto Sans"},
      {"Corbel", "Corbel,Noto Sans"},
      {"Candara", "Candara,Noto Sans"},
      {"Constantia", "Constantia,Noto Serif"},
      {"Garamond", "Garamond,EB Garamond,Noto Serif"},
      {"Book Antiqua", "Book Antiqua,TeX Gyre Pagella,Noto Serif"},
      {"Palatino Linotype", "Palatino Linotype,TeX Gyre Pagella,Noto Serif"},
      {"Wingdings", "Wingdings,OpenSymbol,DejaVu Sans"},
      {"Symbol", "Symbol,OpenSymbol,DejaVu Sans"},
  };
  for (const auto &e : extra)
    if (font == e.Font)
      return e.Instead;
  return font;
}

PPTXDocument::PPTXDocument() {
  m_FontMap = pango_cairo_font_map_new();
  m_Context = pango_font_map_create_context(m_FontMap);
  // A point is a unit at every zoom, as in the Word module: text laid out
  // the same for every size it's drawn at.
  pango_cairo_context_set_resolution(m_Context, 72.0);
  cairo_font_options_t *options = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(m_Context, options);
  cairo_font_options_destroy(options);
  pango_context_set_round_glyph_positions(m_Context, FALSE);
}

PPTXDocument::~PPTXDocument() {
  for (auto &[index, doc] : m_SlideDocs)
    xmlFreeDoc(doc);
  for (auto &[part, surface] : m_PictureCache)
    if (surface)
      cairo_surface_destroy(surface);
  for (Layout &l : m_Layouts)
    if (l.Doc)
      xmlFreeDoc(l.Doc);
  for (Master &m : m_Masters) {
    if (m.Doc)
      xmlFreeDoc(m.Doc);
    if (m.Look.Doc)
      xmlFreeDoc(m.Look.Doc);
  }
  if (m_Presentation)
    xmlFreeDoc(m_Presentation);
  if (m_TableStyles)
    xmlFreeDoc(m_TableStyles);
  for (auto &[part, doc] : m_Diagrams)
    if (doc)
      xmlFreeDoc(doc);
  for (auto &[id, doc] : m_BuiltInStyles)
    if (doc)
      xmlFreeDoc(doc);
  g_object_unref(m_Context);
  g_object_unref(m_FontMap);
}

std::unique_ptr<PPTXDocument> PPTXDocument::Open(const std::filesystem::path &path, OpenError &error,
                                                 std::string &message) {
  std::unique_ptr<PPTXDocument> doc(new PPTXDocument());
  if (!doc->Load(path, error, message))
    return nullptr;
  return doc;
}

static xmlDoc *ParsePart(const DOCX::Package &package, const std::string &part) {
  if (part.empty())
    return nullptr;
  auto bytes = package.Read(part);
  return bytes ? DOCX::Parse(*bytes) : nullptr;
}

bool PPTXDocument::Load(const std::filesystem::path &path, OpenError &error, std::string &message) {
  if (!m_Package.Open(path, error, message, "PowerPoint", "ppt/presentation.xml"))
    return false;
  m_Presentation = ParsePart(m_Package, m_Package.MainPart());
  const xmlNode *root = m_Presentation ? xmlDocGetRootElement(m_Presentation) : nullptr;
  if (!root || !DOCX::Is(root, Ns::P, "presentation")) {
    error = OpenError::InvalidFormat;
    message = "This file has no PowerPoint presentation in it.";
    return false;
  }
  if (const xmlNode *size = Child(root, Ns::P, "sldSz")) {
    const long cx = Long(size, "cx").value_or(9144000), cy = Long(size, "cy").value_or(6858000);
    if (cx > 0 && cy > 0) {
      m_Width = Emu(cx);
      m_Height = Emu(cy);
    }
  }
  m_Slides = ReadSlides();
  m_TableStyles = ParsePart(m_Package, m_Package.Related(m_Package.MainPart(), "tableStyles"));
  if (m_Slides.empty()) {
    error = OpenError::InvalidFormat;
    message = "This presentation has no slides.";
    return false;
  }
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  return true;
}

std::vector<PPTXDocument::Slide> PPTXDocument::ReadSlides() const {
  std::vector<Slide> slides;
  const xmlNode *root = xmlDocGetRootElement(m_Presentation);
  const DOCX::Relationships &rels = m_Package.RelationshipsOf(m_Package.MainPart());
  for (const xmlNode *id = Child(Child(root, Ns::P, "sldIdLst"), Ns::P, "sldId"); id;
       id = DOCX::Next(id, Ns::P, "sldId")) {
    auto rid = DOCX::Attr(id, Ns::R, "id");
    auto it = rid ? rels.find(*rid) : rels.end();
    if (it == rels.end() || it->second.External ||
        (!m_Package.Files().Has(it->second.Target) && !m_Package.Added().count(it->second.Target)))
      continue;
    Slide slide;
    slide.Part = it->second.Target;
    slide.Id = *rid;
    slides.push_back(std::move(slide));
  }
  return slides;
}

// ---------------------------------------------------------------------------
// Parts

static Theme ReadTheme(xmlDoc *doc) {
  Theme theme;
  theme.Doc = doc;
  const xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  const xmlNode *elements = Child(root, Ns::A, "themeElements");
  ColourContext none;
  for (const xmlNode *c = Child(elements, Ns::A, "clrScheme"); c && c->children; c = nullptr)
    for (const xmlNode *k = c->children; k; k = k->next)
      if (k->type == XML_ELEMENT_NODE)
        if (auto rgb = ReadColour(k, none))
          theme.Colours[reinterpret_cast<const char *>(k->name)] = rgb->Hex();
  const xmlNode *fonts = Child(elements, Ns::A, "fontScheme");
  auto face = [&](const char *which) -> std::optional<std::string> {
    auto f = Text(Child(Child(fonts, Ns::A, which), Ns::A, "latin"), "typeface");
    return f && !f->empty() ? f : std::nullopt;
  };
  if (auto f = face("majorFont"))
    theme.Major = *f;
  if (auto f = face("minorFont"))
    theme.Minor = *f;
  const xmlNode *format = Child(elements, Ns::A, "fmtScheme");
  auto list = [&](const char *name, std::vector<const xmlNode *> &out) {
    for (const xmlNode *c = Child(format, Ns::A, name); c; c = nullptr)
      for (const xmlNode *k = c->children; k; k = k->next)
        if (k->type == XML_ELEMENT_NODE)
          out.push_back(k);
  };
  list("fillStyleLst", theme.Fills);
  list("lnStyleLst", theme.Lines);
  list("effectStyleLst", theme.Effects);
  list("bgFillStyleLst", theme.Backgrounds);
  return theme;
}

static std::map<std::string, std::string> ReadColourMap(const xmlNode *map) {
  std::map<std::string, std::string> out;
  for (const xmlAttr *a = map ? map->properties : nullptr; a; a = a->next)
    if (a->children && a->children->content)
      out[reinterpret_cast<const char *>(a->name)] = reinterpret_cast<const char *>(a->children->content);
  return out;
}

int PPTXDocument::MasterFor(const std::string &part) {
  for (size_t i = 0; i < m_Masters.size(); ++i)
    if (m_Masters[i].Part == part)
      return static_cast<int>(i);
  Master m;
  m.Part = part;
  m.Doc = ParsePart(m_Package, part);
  m.ThemePart = m_Package.Related(part, "theme");
  m.Look = ReadTheme(ParsePart(m_Package, m.ThemePart));
  if (m.Doc)
    m.ColourMap = ReadColourMap(Child(xmlDocGetRootElement(m.Doc), Ns::P, "clrMap"));
  m_Masters.push_back(std::move(m));
  return static_cast<int>(m_Masters.size() - 1);
}

int PPTXDocument::LayoutFor(const std::string &part) {
  for (size_t i = 0; i < m_Layouts.size(); ++i)
    if (m_Layouts[i].Part == part)
      return static_cast<int>(i);
  Layout l;
  l.Part = part;
  l.Doc = ParsePart(m_Package, part);
  const std::string master = m_Package.Related(part, "slideMaster");
  // Found before the layout goes in: the list may grow.
  const int masterIndex = master.empty() ? -1 : MasterFor(master);
  l.Master = masterIndex;
  m_Layouts.push_back(std::move(l));
  return static_cast<int>(m_Layouts.size() - 1);
}

int PPTXDocument::LayoutOf(uint32_t index) {
  Slide &s = m_Slides[index];
  if (s.Layout == -2) {
    const std::string layout = m_Package.Related(s.Part, "slideLayout");
    s.Layout = layout.empty() ? -1 : LayoutFor(layout);
  }
  return s.Layout;
}

xmlDoc *PPTXDocument::SlideDoc(uint32_t index) {
  for (auto it = m_SlideDocs.begin(); it != m_SlideDocs.end(); ++it)
    if (it->first == index) {
      m_SlideDocs.splice(m_SlideDocs.begin(), m_SlideDocs, it);
      return it->second;
    }
  xmlDoc *doc = ParsePart(m_Package, m_Slides[index].Part);
  if (!doc)
    return nullptr;
  m_SlideDocs.emplace_front(index, doc);
  while (m_SlideDocs.size() > KeptSlides) {
    xmlFreeDoc(m_SlideDocs.back().second);
    m_SlideDocs.pop_back();
  }
  return doc;
}

cairo_surface_t *PPTXDocument::PictureSurface(const std::string &part) {
  for (auto it = m_PictureCache.begin(); it != m_PictureCache.end(); ++it)
    if (it->first == part) {
      m_PictureCache.splice(m_PictureCache.begin(), m_PictureCache, it);
      return it->second;
    }
  cairo_surface_t *surface = nullptr;
  if (auto bytes = m_Package.Read(part)) {
    int w = 0, h = 0, channels = 0;
    stbi_uc *pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes->data()),
                                            static_cast<int>(bytes->size()), &w, &h, &channels, 4);
    if (pixels && w > 0 && h > 0) {
      surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
      if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
        cairo_surface_flush(surface);
        unsigned char *data = cairo_image_surface_get_data(surface);
        const int stride = cairo_image_surface_get_stride(surface);
        for (int y = 0; y < h; ++y) {
          uint32_t *row = reinterpret_cast<uint32_t *>(data + size_t(y) * stride);
          const stbi_uc *in = pixels + size_t(y) * w * 4;
          for (int x = 0; x < w; ++x) {
            const uint32_t a = in[x * 4 + 3];
            auto pre = [&](uint32_t c) { return (c * a + 127) / 255; };
            row[x] = (a << 24) | (pre(in[x * 4]) << 16) | (pre(in[x * 4 + 1]) << 8) | pre(in[x * 4 + 2]);
          }
        }
        cairo_surface_mark_dirty(surface);
      } else {
        cairo_surface_destroy(surface);
        surface = nullptr;
      }
    }
    if (pixels)
      stbi_image_free(pixels);
  }
  m_PictureCache.emplace_front(part, surface);
  while (m_PictureCache.size() > KeptPictures) {
    if (m_PictureCache.back().second)
      cairo_surface_destroy(m_PictureCache.back().second);
    m_PictureCache.pop_back();
  }
  return surface;
}

// ---------------------------------------------------------------------------
// Pages

DocumentCore::PageSize PPTXDocument::GetPageSize(uint32_t index) const {
  if (index >= m_Slides.size())
    return {};
  return {static_cast<float>(m_Width), static_cast<float>(m_Height)};
}

bool PPTXDocument::RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) {
  out.Reset();
  if (index >= m_Slides.size() || scale <= 0.0f)
    return false;
  const int w = std::max(1, static_cast<int>(std::lround(m_Width * scale)));
  const int h = std::max(1, static_cast<int>(std::lround(m_Height * scale)));
  if (cairo_format_stride_for_width(CAIRO_FORMAT_RGB24, w) != w * 4)
    return false;
  out.Pixels.resize(size_t(w) * size_t(h) * 4);
  cairo_surface_t *surface =
      cairo_image_surface_create_for_data(out.Pixels.data(), CAIRO_FORMAT_RGB24, w, h, w * 4);
  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surface);
    out.Reset();
    return false;
  }
  cairo_t *cr = cairo_create(surface);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  cairo_scale(cr, double(w) / m_Width, double(h) / m_Height);
  DrawSlide(cr, index, nullptr);
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  cairo_surface_destroy(surface);
  out.Width = static_cast<uint32_t>(w);
  out.Height = static_cast<uint32_t>(h);
  uint8_t *data = out.Pixels.data();
  const size_t count = size_t(w) * size_t(h);
  for (size_t i = 0; i < count; ++i) {
    uint32_t px;
    std::memcpy(&px, data + i * 4, 4);
    data[i * 4 + 0] = static_cast<uint8_t>(px >> 16);
    data[i * 4 + 1] = static_cast<uint8_t>(px >> 8);
    data[i * 4 + 2] = static_cast<uint8_t>(px);
    data[i * 4 + 3] = 255;
  }
  return true;
}

// The slide gone over for its text (and links) rather than drawn: on a
// surface of nothing, in points.
static cairo_t *MeasuringContext(cairo_surface_t *&surface) {
  surface = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  return cairo_create(surface);
}

bool PPTXDocument::GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) {
  out.clear();
  if (index >= m_Slides.size())
    return false;
  cairo_surface_t *surface = nullptr;
  cairo_t *cr = MeasuringContext(surface);
  Collect collect;
  collect.Words = &out;
  collect.Page = index;
  DrawSlide(cr, index, &collect);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  return true;
}

bool PPTXDocument::GetLinks(std::vector<DocumentCore::PageLink> &out) {
  out.clear();
  cairo_surface_t *surface = nullptr;
  cairo_t *cr = MeasuringContext(surface);
  std::vector<DocumentCore::TextWord> words;
  for (uint32_t i = 0; i < m_Slides.size(); ++i) {
    if (m_Slides[i].Links) {
      out.insert(out.end(), m_Slides[i].Links->begin(), m_Slides[i].Links->end());
      continue;
    }
    std::vector<DocumentCore::PageLink> &links = m_Slides[i].Links.emplace();
    // Only slides that have a link are gone over.
    auto bytes = m_Package.Read(m_Slides[i].Part);
    if (!bytes || bytes->find("hlinkClick") == std::string::npos)
      continue;
    Collect collect;
    collect.Links = &links;
    collect.Words = &words;
    collect.Page = i;
    words.clear();
    cairo_save(cr);
    DrawSlide(cr, i, &collect);
    cairo_restore(cr);
    out.insert(out.end(), links.begin(), links.end());
  }
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  return true;
}

// ---------------------------------------------------------------------------
// For the edit module

void PPTXDocument::LayOutText(uint32_t index, std::vector<LaidBody> &out) {
  out.clear();
  if (index >= m_Slides.size())
    return;
  cairo_surface_t *surface = nullptr;
  cairo_t *cr = MeasuringContext(surface);
  Collect collect;
  collect.Bodies = &out;
  collect.Page = index;
  DrawSlide(cr, index, &collect);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
}

std::optional<std::string> PPTXDocument::EditedSlide(uint32_t index) const {
  return EditedPart(m_Slides[index].Part);
}

xmlNode *PPTXDocument::NotesBody(xmlDoc *notes) {
  const xmlNode *tree = Child(Child(notes ? xmlDocGetRootElement(notes) : nullptr, Ns::P, "cSld"), Ns::P, "spTree");
  for (xmlNode *sp = Child(tree, Ns::P, "sp"); sp; sp = DOCX::Next(sp, Ns::P, "sp")) {
    const xmlNode *ph = Child(Child(Child(sp, Ns::P, "nvSpPr"), Ns::P, "nvPr"), Ns::P, "ph");
    if (ph && Text(ph, "type").value_or("") == "body")
      if (xmlNode *body = Child(sp, Ns::P, "txBody"))
        return body;
  }
  return nullptr;
}

std::string PPTXDocument::GetPageNotes(uint32_t index) {
  std::string out;
  if (index >= m_Slides.size())
    return out;
  xmlDoc *doc = ParsePart(m_Package, m_Package.Related(m_Slides[index].Part, "notesSlide"));
  if (!doc)
    return out;
  bool first = true;
  for (const xmlNode *p = Child(NotesBody(doc), Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
    if (!std::exchange(first, false))
      out += '\n';
    std::string text;
    PiecesOf(p, index, text);
    for (size_t at; (at = text.find("\u2028")) != std::string::npos;)
      text.replace(at, 3, "\n");
    out += text;
  }
  xmlFreeDoc(doc);
  return out;
}

std::string PPTXDocument::NewTableStyle() const {
  const std::string said = Text(m_TableStyles ? xmlDocGetRootElement(m_TableStyles) : nullptr, "def").value_or("");
  // PowerPoint's own: Medium Style 2, in the first accent colour.
  return said.size() == 38 ? said : "{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}";
}

std::optional<std::string> PPTXDocument::EditedPart(const std::string &part) const {
  const auto &added = m_Package.Added();
  auto it = added.find(part);
  return it == added.end() ? std::nullopt : std::optional<std::string>(it->second);
}

void PPTXDocument::SetEditedPart(const std::string &part, std::optional<std::string> bytes) {
  if (bytes)
    m_Package.Add(part, std::move(*bytes));
  else
    m_Package.Remove(part);
}

void PPTXDocument::Reload() {
  m_Package.ForgetRelationships();
  if (xmlDoc *doc = ParsePart(m_Package, m_Package.MainPart())) {
    xmlFreeDoc(m_Presentation);
    m_Presentation = doc;
  }
  for (auto &[index, doc] : m_SlideDocs)
    xmlFreeDoc(doc);
  m_SlideDocs.clear();
  m_Slides = ReadSlides();
}

void PPTXDocument::SetEditedSlide(uint32_t index, std::optional<std::string> bytes, bool parsed) {
  Slide &slide = m_Slides[index];
  if (bytes)
    m_Package.Add(slide.Part, std::move(*bytes));
  else
    m_Package.Remove(slide.Part);
  slide.Title.reset();
  slide.Links.reset();
  if (!parsed)
    ForgetSlide(index);
}

void PPTXDocument::ForgetSlide(uint32_t index) {
  for (auto it = m_SlideDocs.begin(); it != m_SlideDocs.end(); ++it)
    if (it->first == index) {
      xmlFreeDoc(it->second);
      m_SlideDocs.erase(it);
      return;
    }
}

// A placeholder's type, as its p:ph says ("obj" when it doesn't).
static std::string PlaceholderType(const xmlNode *sp) {
  const xmlNode *nv = nullptr;
  for (const xmlNode *c = sp ? sp->children : nullptr; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && std::strncmp(reinterpret_cast<const char *>(c->name), "nv", 2) == 0)
      nv = c;
  const xmlNode *ph = Child(Child(nv, Ns::P, "nvPr"), Ns::P, "ph");
  if (!ph)
    return {};
  return Text(ph, "type").value_or("obj");
}

bool PPTXDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  out.clear();
  for (uint32_t i = 0; i < m_Slides.size(); ++i) {
    // Read on its own, not kept: the outline wants every slide once.
    xmlDoc *doc = m_Slides[i].Title ? nullptr : ParsePart(m_Package, m_Slides[i].Part);
    std::string title = m_Slides[i].Title.value_or("");
    const xmlNode *tree = doc ? Child(Child(xmlDocGetRootElement(doc), Ns::P, "cSld"), Ns::P, "spTree") : nullptr;
    for (const xmlNode *sp = tree ? tree->children : nullptr; sp && title.empty(); sp = sp->next) {
      if (!DOCX::Is(sp, Ns::P, "sp"))
        continue;
      const std::string type = PlaceholderType(sp);
      if (type != "title" && type != "ctrTitle")
        continue;
      // Paragraphs joined by spaces, line breaks too.
      for (const xmlNode *p = Child(Child(sp, Ns::P, "txBody"), Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
        std::string text = DOCX::TextOf(p);
        if (!text.empty())
          title += (title.empty() ? "" : " ") + text;
      }
    }
    if (doc)
      xmlFreeDoc(doc);
    for (char &c : title)
      if (c == '\n' || c == '\t' || c == '\v')
        c = ' ';
    m_Slides[i].Title = title;
    DocumentCore::OutlineItem item;
    item.Title = std::to_string(i + 1) + (title.empty() ? ". Slide " + std::to_string(i + 1) : ". " + title);
    item.Target.Page = static_cast<int32_t>(i);
    out.push_back(std::move(item));
  }
  return true;
}

// ---------------------------------------------------------------------------
// The module

bool PPTXModule::CanOpen(const std::filesystem::path &path) const {
  std::ifstream in(path, std::ios::binary);
  char head[4] = {};
  in.read(head, sizeof(head));
  return in.gcount() == 4 && (std::memcmp(head, "PK\x03\x04", 4) == 0 ||
                              std::memcmp(head, "\xD0\xCF\x11\xE0", 4) == 0);
}

DocumentCore::OpenResult PPTXModule::Open(const std::filesystem::path &path, const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document = PPTXDocument::Open(path, result.Error, result.Message);
  if (!result.Document && result.Error == OpenError::None)
    result.Error = OpenError::Unknown;
  return result;
}

} // namespace PPTX
