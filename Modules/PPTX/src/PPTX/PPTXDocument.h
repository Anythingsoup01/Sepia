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

// A piece of a paragraph: a run's text, a line break, or a field (whose
// text is worked out, and is all one to an editor).
struct TextPiece {
  const xmlNode *Node = nullptr; // The a:r, a:br or a:fld
  enum Kind : uint8_t { Run, Break, Field } Is = Run;
  uint32_t From = 0, To = 0; // Its bytes in the paragraph's text
};
// A paragraph's (a:p's) pieces, their text put together in text. A line
// break is U+2028.
std::vector<TextPiece> PiecesOf(const xmlNode *p, uint32_t slide, std::string &text);

// Text as it's laid out on a slide, for an editor: where each line of each
// paragraph of a text body is, and how its text looks. Element pointers
// are good until the slide's XML changes.
struct LaidRun {
  uint32_t From = 0, To = 0;
  bool Bold = false, Italic = false;
  double Size = 18;
  std::string Font;
  bool Underline = false, Strike = false;
  double Baseline = 0; // Above 0 superscript, below it subscript
  std::optional<uint32_t> Colour, Highlight;
};
struct LaidParagraph {
  const xmlNode *Element = nullptr; // Its a:p
  std::string Text;
  std::shared_ptr<PangoLayout> Layout;
  double X = 0;                  // The layout's left edge
  std::vector<double> Baselines; // Each line's
  std::vector<double> Shifts;    // How far right each is (its column)
  std::vector<LaidRun> Runs;
  LaidRun Mark; // The paragraph's mark: how an empty one is set
  char Align = 'l';
  int Level = 0;
  int Bullet = 0; // 0 none, 1 a character, 2 numbering
  double Margin = 0;
  double Spacing = 1;           // Between lines, a multiple; 0 for an exact height
  double Before = 0, After = 0; // Points
};
struct LaidBody {
  const xmlNode *Element = nullptr; // Its txBody
  double Matrix[6] = {1, 0, 0, 1, 0, 0}; // To the page: xx, yx, xy, yy, x0, y0
  double X = 0, Y = 0, W = 0, H = 0;     // Its box, before that
  double Total = 0, Room = 0;            // The text's height, and the room for it
  enum Fit : uint8_t { None, Shrink, Grow } Fits = None; // normAutofit, spAutoFit
  double FontScale = 1, SpacingCut = 0;  // What Shrink has come to
  double ScaleY = 1;                     // Its group's children's scale down
  bool Turned = false;                   // Vertical text
  char Anchor = 't';
  std::string Placeholder; // Its type ("title", "body"...), empty if it isn't one
  std::vector<LaidParagraph> Paragraphs;
};

// A shape on a slide itself, for an editor: where it's drawn, in points.
struct PlacedShape {
  xmlNode *Element = nullptr; // In the slide's tree: the shape, or an mc:AlternateContent
  xmlNode *Shape = nullptr;   // The one that's drawn
  double X = 0, Y = 0, W = 0, H = 0, Rotation = 0;
  bool FlipH = false, FlipV = false;
  bool Placeholder = false;
  bool Filled = false; // Has a fill of its own (as far as its own XML says)
};

// How a shape is painted, whether it or the theme says so.
struct ShapePaint {
  Fill Inside;
  Line Edge;
  char Anchor = 't'; // Its text: 't', 'c', 'b'
};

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
  std::string GetPageNotes(uint32_t index) override;
  bool HasPageNotes() const override { return true; }

  // For the edit module, which changes slides' XML in place.
  //
  const DOCX::Package &Parts() const { return m_Package; }
  // The text body with what a notes page says (its body placeholder's), or
  // null.
  static xmlNode *NotesBody(xmlDoc *notes);
  // The style new tables are given.
  std::string NewTableStyle() const;
  // A slide's XML, parsed. Kept until a few other slides have been used.
  xmlDoc *SlideXml(uint32_t index) { return SlideDoc(index); }
  // The text bodies on a slide that can be edited, in drawing order:
  // shapes' (p:txBody) and table cells' (a:txBody). Not those in
  // mc:AlternateContent, which are there twice.
  std::vector<xmlNode *> TextBodies(uint32_t index);
  // Those bodies laid out.
  void LayOutText(uint32_t index, std::vector<LaidBody> &out);
  // The shapes on a slide, back to front. Those with no place, or hidden,
  // aren't there.
  std::vector<PlacedShape> ShapesOn(uint32_t index);
  // How a shape, picture or connector on a slide (in a group or not) is
  // painted.
  ShapePaint PaintOf(uint32_t index, const xmlNode *shape);
  // The slide's theme's colours, by the names slides use for them ("tx2",
  // "accent1"), in the order to offer them.
  std::vector<std::pair<std::string, uint32_t>> ThemeColours(uint32_t index);
  // A slide's new XML as it's to be saved, or nothing if it's as it was in
  // the file; and setting it. parsed: the kept XML already is what bytes
  // say (it's what they were made from).
  std::optional<std::string> EditedSlide(uint32_t index) const;
  void SetEditedSlide(uint32_t index, std::optional<std::string> bytes, bool parsed);
  // The same for any part, once every part that's to change is set:
  // Reload reads which slides there are again.
  std::optional<std::string> EditedPart(const std::string &part) const;
  void SetEditedPart(const std::string &part, std::optional<std::string> bytes);
  void Reload();
  const std::string &SlidePart(uint32_t index) const { return m_Slides[index].Part; }
  // Its relationship's id in the presentation ("rId2").
  const std::string &SlideId(uint32_t index) const { return m_Slides[index].Id; }
  // The kept XML forgotten, and read again from what was last set.
  void ForgetSlide(uint32_t index);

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
    std::string Id;  // The relationship that says so
    int Layout = -2; // -2: not looked up yet; -1: none
    // Read once, and again when the slide is changed.
    std::optional<std::string> Title;
    std::optional<std::vector<DocumentCore::PageLink>> Links;
  };

  // The slides m_Presentation lists.
  std::vector<Slide> ReadSlides() const;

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
    std::vector<LaidBody> *Bodies = nullptr; // The slide's own only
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

  // What a slide's own shapes are read against.
  Scope ScopeOf(uint32_t index, xmlDoc *doc);
  // A shape's fill and line: its own, over its placeholders' and style's.
  void ResolvePaint(const Chain &chain, const Scope &scope, Fill &fill, Line &line) const;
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
    std::string Placeholder;                       // The shape's type of placeholder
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
