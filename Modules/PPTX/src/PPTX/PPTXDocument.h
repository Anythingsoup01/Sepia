#pragma once

#include "PPTX/Drawing.h"
#include "PPTX/Geometry.h"

#include "DOCX/Package.h"

#include "DocumentCore/Document.h"
#include "DocumentCore/Module.h"

#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

typedef struct _PangoFontMap PangoFontMap;
typedef struct _PangoContext PangoContext;
typedef struct _PangoLayout PangoLayout;
typedef struct _cairo cairo_t;
typedef struct _cairo_surface cairo_surface_t;

namespace PPTX {

// A PowerPoint presentation, a slide to a page, drawn as PowerPoint draws
// them: each slide over its layout and master (their backgrounds and
// shapes, their placeholders' places and text styles), with the theme's
// colours, fonts and shape styles; shapes of every preset outline, text in
// them laid out with Pango, pictures, tables and charts.
//
// Slides are drawn from their XML each time: a few recently drawn slides
// are kept parsed, and the layouts, masters and themes for the whole time,
// so opening is quick however many slides there are.
//
// PPTXDocument.cpp opens the presentation and answers for text, links and
// the outline; Slide.cpp draws slides and their shapes; Text.cpp lays out
// and draws text bodies; Table.cpp draws tables.
class PPTXDocument : public DocumentCore::IDocument {
public:
  static std::unique_ptr<PPTXDocument> Open(const std::filesystem::path &path,
                                            DocumentCore::OpenError &error, std::string &message);
  ~PPTXDocument() override;

  uint32_t GetPageCount() const override { return static_cast<uint32_t>(m_Slides.size()); }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) override;
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override;
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override;

protected:
  PPTXDocument();
  bool Load(const std::filesystem::path &path, DocumentCore::OpenError &error, std::string &message);

  // ---------------------------------------------------------------------
  // The presentation's parts

  struct Master {
    std::string Part;
    xmlDoc *Doc = nullptr;
    PPTX::Theme Look;
    std::string ThemePart;
    std::map<std::string, std::string> ColourMap; // p:clrMap
  };
  struct Layout {
    std::string Part;
    xmlDoc *Doc = nullptr;
    int Master = -1;
  };
  struct Slide {
    std::string Part;
    int Layout = -2; // -2: not looked up yet; -1: none
  };

  // A slide's parsed document, kept among the few most recently used.
  xmlDoc *SlideDoc(uint32_t index);
  // Its layout (found the first time); -1 if it has none.
  int LayoutOf(uint32_t index);
  int LayoutFor(const std::string &part);
  int MasterFor(const std::string &part);

  // ---------------------------------------------------------------------
  // Drawing (Slide.cpp, Text.cpp, Table.cpp)

  // Words and links found while a slide is drawn for its text.
  struct Collect {
    std::vector<DocumentCore::TextWord> *Words = nullptr;
    std::vector<DocumentCore::PageLink> *Links = nullptr;
    uint32_t Page = 0;
  };

  // Which part a shape is drawn from, and what its colours are read
  // against there.
  struct Scope {
    int Kind = 0; // 0 slide, 1 layout, 2 master
    uint32_t Slide = 0;
    const struct Master *MasterPart = nullptr;
    const struct Layout *LayoutPart = nullptr;
    xmlDoc *SlideDoc = nullptr;
    const DOCX::Relationships *Rels = nullptr;
    ColourContext Colours;
    // Inside a group: its children's space (chOff, and chExt to ext) mapped
    // to the group's box, the cairo origin at that box's corner.
    double ChildX = 0, ChildY = 0, ScaleX = 1, ScaleY = 1;
  };

  // A shape and those it takes from: its layout's placeholder and the
  // master's, when it's a placeholder.
  struct Chain {
    const xmlNode *Own = nullptr, *Layout = nullptr, *Master = nullptr;
    std::string Type; // The placeholder's type ("title", "body"...), empty if none
  };

  void DrawSlide(cairo_t *cr, uint32_t index, Collect *collect);
  void DrawBackground(cairo_t *cr, const xmlNode *slideRoot, const Layout *layout, const Master *master,
                      const Scope &scope);
  void DrawTree(cairo_t *cr, const xmlNode *tree, const Scope &scope, bool placeholders, Collect *collect,
                const Fill *groupFill);
  void DrawShape(cairo_t *cr, const xmlNode *sp, const Scope &scope, Collect *collect, const Fill *groupFill);
  void DrawPicture(cairo_t *cr, const xmlNode *pic, const Scope &scope, Collect *collect);
  void DrawGroup(cairo_t *cr, const xmlNode *grpSp, const Scope &scope, Collect *collect, const Fill *groupFill);
  void DrawFrame(cairo_t *cr, const xmlNode *frame, const Scope &scope, Collect *collect);
  void DrawTable(cairo_t *cr, const xmlNode *tbl, double w, double h, const Scope &scope, Collect *collect);
  void DrawChart(cairo_t *cr, const std::string &part, double w, double h, const Scope &scope);

  Chain ChainOf(const xmlNode *sp, const Scope &scope) const;
  const xmlNode *FindPlaceholder(const xmlNode *tree, const std::string &type, std::optional<long> idx,
                                 bool masterLevel) const;

  // Paints the outline's paths with fill and line.
  void Paint(cairo_t *cr, const Outline &outline, const Fill &fill, const Line &line, double w, double h);
  void PaintFill(cairo_t *cr, const Fill &fill, double w, double h, double shade);
  void DrawArrowheads(cairo_t *cr, const Outline &outline, const Line &line);

  // Text bodies (Text.cpp): drawn in the box (x, y, w, h) of the shape's
  // space; tables' cells measure them first.
  struct TextBox {
    const xmlNode *Body = nullptr;                 // The shape's p:txBody (or a cell's a:txBody)
    std::vector<const xmlNode *> BodyProps;        // a:bodyPr, most general first
    std::vector<const xmlNode *> ListStyles;       // Level styles, most general first
    std::optional<Rgba> FontColour;                // A shape style's fontRef colour
    std::string FontRef;                           // "major" or "minor", from that style
    std::optional<bool> Bold, Italic;              // A table style's, for its cells' text
    double X = 0, Y = 0, W = 0, H = 0;
    char Anchor = 't';                             // 't', 'c', 'b'
    bool CellInsets = false;                       // A table cell: insets from its tcPr
    double Insets[4] = {7.2, 3.6, 7.2, 3.6};       // l, t, r, b
  };
  // Lays out (and, when cr isn't null, draws) the box's text; gives its
  // height.
  double DrawText(cairo_t *cr, const TextBox &box, const Scope &scope, Collect *collect);
  // The level styles for a shape's text: the presentation's, the master's
  // for its kind of placeholder, its placeholders', then its own.
  std::vector<const xmlNode *> ListStylesFor(const Chain &chain, const Scope &scope) const;

  // One of PowerPoint's built-in table styles (an a:tblStyle), made from
  // its family's template the first time; null if id isn't one.
  const xmlNode *BuiltInTableStyle(const std::string &id);
  std::map<std::string, xmlDoc *> m_BuiltInStyles;

  // Where an a:hlinkClick goes, into out's Uri or Target; false if
  // nowhere this can follow.
  bool ResolveLink(const xmlNode *link, const Scope &scope, DocumentCore::PageLink &out) const;
  // A shape that's a link as a whole: its box (w by h, in the space now
  // set) as a link.
  void ShapeLink(cairo_t *cr, const xmlNode *shape, double w, double h, const Scope &scope, Collect *collect);

  // A SmartArt diagram's drawing (the shapes PowerPoint drew it as, kept
  // with it), its elements put in PresentationML's namespace so it draws
  // as a group of ordinary shapes; null if it has none.
  // Its text colours are put in from the diagram's colours (colours, by
  // each shape's style label in data), which PowerPoint doesn't write in
  // the drawing.
  xmlDoc *DiagramDrawing(const std::string &part, const std::string &data, const std::string &colours);
  std::map<std::string, xmlDoc *> m_Diagrams;

  // Pictures, decoded and kept (the most recently used few).
  cairo_surface_t *PictureSurface(const std::string &part);

  DOCX::Package m_Package;
  xmlDoc *m_Presentation = nullptr;
  xmlDoc *m_TableStyles = nullptr;
  double m_Width = 720, m_Height = 540; // Points
  std::vector<Slide> m_Slides;
  std::vector<Layout> m_Layouts;
  std::vector<Master> m_Masters;
  std::list<std::pair<uint32_t, xmlDoc *>> m_SlideDocs; // Most recent first
  std::list<std::pair<std::string, cairo_surface_t *>> m_PictureCache;

  PangoFontMap *m_FontMap = nullptr;
  PangoContext *m_Context = nullptr;
};

class PPTXModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "PowerPoint"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  DocumentCore::OpenResult Open(const std::filesystem::path &path, const std::string &password) override;
};

// Office's fonts and the ones Linux has in their place.
std::string Family(const std::string &font);

} // namespace PPTX
