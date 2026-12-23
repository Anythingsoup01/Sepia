#pragma once

#include "DOCX/Content.h"
#include "DOCX/Package.h"

#include "DocumentCore/Document.h"
#include "DocumentCore/Module.h"

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

typedef struct _PangoFontMap PangoFontMap;
typedef struct _PangoContext PangoContext;
typedef struct _PangoLayout PangoLayout;
typedef struct _PangoFont PangoFont;
typedef struct _cairo cairo_t;
typedef struct _cairo_surface cairo_surface_t;

namespace DOCX {

// A Word document laid out on its own pages, the way Word prints it: each
// section's page size, margins, headers and footers, its paragraphs and
// tables, footnotes at the foot of their page, endnotes at the end, and
// drawings placed where they say. Text is laid out once, in points, and
// drawn the same at every zoom.
//
// Layout is in three files: Layout.cpp lays out paragraphs, tables and
// whole stories (a cell's, a header's) without pages; Paginate.cpp flows the
// main story onto pages; Render.cpp draws a page.
class DOCXDocument : public DocumentCore::IDocument {
public:
  static std::unique_ptr<DOCXDocument> Open(const std::filesystem::path &path,
                                            DocumentCore::OpenError &error,
                                            std::string &message);
  ~DOCXDocument() override;

  uint32_t GetPageCount() const override { return static_cast<uint32_t>(m_Pages.size()); }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale, DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index, std::vector<DocumentCore::TextWord> &out) override;
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override;
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override;

protected:
  DOCXDocument();
  bool Load(const std::filesystem::path &path, DocumentCore::OpenError &error,
            std::string &message);

  // ---------------------------------------------------------------------
  // A paragraph laid out

  struct Line {
    float Top = 0;      // From the top of the paragraph's first line
    float Height = 0;   // With the paragraph's line spacing
    float Baseline = 0; // From Top
    float X = 0;        // Where it starts in the layout (indents, alignment)
  };
  struct PicturePlace {
    int Line = 0;
    float X = 0; // In the layout
  };
  // Dots (or a line) drawn across a tab, out to a stop with a leader.
  struct Leader {
    int Line = 0;
    float X0 = 0, X1 = 0;
    char Kind = '.';
    float Size = 11;
    uint32_t Colour = 0;
  };
  struct Laid {
    // The layout's left edge, from the left of what holds the paragraph
    // (the text column, a cell), and its width.
    float X = 0, Width = 0;
    float For = -1; // The width it was laid out in
    std::vector<Line> Lines;
    std::vector<PicturePlace> Pictures; // As many as the paragraph has
    std::vector<Leader> Leaders;
    std::vector<int> NoteLines; // The line each of its notes is on
    float Height() const {
      return Lines.empty() ? 0 : Lines.back().Top + Lines.back().Height;
    }
  };

  // ---------------------------------------------------------------------
  // What's on a page, or in a story laid out on its own (positions are
  // then from its top left). Everything is in a layer: behind the text,
  // the text, in front of it.

  enum Layer : uint8_t { Behind = 0, Main = 1, Front = 2 };
  // Some lines of a paragraph.
  struct Placed {
    uint32_t Para = 0;
    uint32_t First = 0, Count = 0;
    float X = 0; // The left of what holds the paragraph
    float Y = 0; // Top of line First
    uint8_t Layer = Main;
    float Width = 0; // What it was laid out in (one story can be at two widths)
  };
  struct Fill {
    DocumentCore::Rect Area;
    uint32_t Colour = 0;
    uint8_t Layer = Main;
  };
  struct Rule {
    float X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    Border Look;
    uint8_t Layer = Main;
  };
  struct Drawn {
    const Float *Drawing = nullptr;
    DocumentCore::Rect Box;
    uint8_t Layer = Front;
  };
  // A drawing anchored in a story laid out on its own, placed when the
  // story is put on a page: its paragraph's top, and the story's left.
  struct Anchored {
    uint32_t Float = 0;
    float ParaY = 0, X = 0;
  };
  struct Frags {
    std::vector<Placed> Items;
    std::vector<Fill> Fills;
    std::vector<Rule> Rules;
    std::vector<Drawn> Drawings;
    std::vector<Anchored> Floats;
    float Height = 0;
    // other's, moved by dx, dy (and into a layer, if one is given).
    void Add(const Frags &other, float dx, float dy, int layer = -1);
    bool Empty() const {
      return Items.empty() && Fills.empty() && Rules.empty() && Drawings.empty();
    }
  };

  struct Page {
    uint32_t Section = 0;
    int Number = 1;               // As it's shown (page numbers can restart)
    uint32_t SectionFirst = 0;    // The first page of its section
    Frags Content;
  };

  // ---------------------------------------------------------------------
  // Layout.cpp

  PangoLayout *MakeLayout(const Paragraph &p, const Laid &laid) const;
  Laid LayParagraph(const Paragraph &p, float width);
  // Lays the paragraph out at a width, keeping the result in m_Laid.
  const Laid &Lay(uint32_t para, float width);
  PangoLayout *LayoutOf(uint32_t para); // Kept for a while; owned here
  void ForgetLayouts();
  struct FontMetrics {
    float Ascent = 0, Descent = 0, Height = 0;
  };
  FontMetrics MetricsOf(PangoFont *font);

  // A paragraph's lines from..to as items, with its shading and borders.
  // top: the paragraph starts here (its first border); bottom: it ends.
  void AddParagraph(Frags &to, uint32_t para, uint32_t from, uint32_t count, float x, float y,
                    bool top, bool bottom);
  // Paragraphs next to each other with the same borders and shading make
  // one box.
  bool SameBorders(uint32_t a, uint32_t b) const;
  float BorderSpace(uint32_t para, bool top) const; // Room a top or bottom border takes

  // A story (blocks) laid out at a width, without pages.
  Frags LayBlocks(const Blocks &blocks, float width, int depth = 0);
  const Frags &StoryFrags(uint32_t story, float width);

  struct LaidCell {
    uint32_t Cell = 0;    // In its row
    float X = 0, Width = 0; // From the table's left; the whole cell
    uint32_t Rows = 1;    // How many rows it's merged down over
    Frags Content;        // From the content's top left (inside the margins)
  };
  struct LaidRow {
    float Height = 0;
    std::vector<LaidCell> Cells;
  };
  struct LaidTable {
    float X = 0, Width = 0; // From the left of what holds it
    std::vector<LaidRow> Rows;
  };
  LaidTable LayTable(uint32_t table, float width, int depth);
  // A row (or what's left of one) as it's drawn, rowHeight tall, at x, y.
  void AddRow(Frags &to, uint32_t table, const LaidTable &laid, size_t row, float x, float y,
              float rowHeight, bool firstPiece, bool lastPiece);
  // Cuts what's laid out at y: what's above stays in head, the rest moves
  // up to the top of tail.
  void Split(const Frags &all, float y, Frags &head, Frags &tail) const;

  // Where a drawing goes on a page, with its text and its children's.
  void PlaceFloat(Frags &to, uint32_t index, const Page &page, float paraY, float columnX);
  void AddDrawing(Frags &to, const Float &f, DocumentCore::Rect box, uint8_t layer);

  // ---------------------------------------------------------------------
  // Paginate.cpp

  void Paginate();
  // The page's header (and border); its footer goes in footer, to come
  // after the text.
  void AddHeaders(Page &page, bool first, float &top, float &bottom, Frags &footer);
  int32_t HeaderStory(uint32_t section, int kind, bool footer) const;

  // ---------------------------------------------------------------------
  // Render.cpp

  void DrawLayer(cairo_t *cr, const Page &page, uint8_t layer);
  void DrawItem(cairo_t *cr, const Page &page, const Placed &item);
  void DrawFloat(cairo_t *cr, const Float &f, DocumentCore::Rect box);
  void DrawRule(cairo_t *cr, const Rule &rule);
  cairo_surface_t *Picture(const std::string &part);
  void DrawBox(cairo_t *cr, float x, float y, float w, float h, const std::string &label);
  void DrawPicture(cairo_t *cr, const std::string &part, DocumentCore::Rect box, float cropLeft,
                   float cropTop, float cropRight, float cropBottom, const std::string &label);
  // A paragraph with its page number fields filled in for a page; null if
  // it has none.
  bool WithFields(uint32_t para, const Page &page, Paragraph &out) const;

  // ---------------------------------------------------------------------
  // Text (DOCXDocument.cpp)

  struct CharBox {
    size_t Index = 0;
    int Line = 0;
    float X0 = 0, X1 = 0;
  };
  static std::vector<CharBox> CharsOf(PangoLayout *layout);
  struct Piece {
    int Line = 0;
    size_t From = 0, To = 0;
    DocumentCore::Rect Box;
  };
  // from..to of the paragraph, a piece for each of the item's lines.
  std::vector<Piece> Pieces(const Placed &item, const Laid &laid,
                            const std::vector<CharBox> &chars, size_t from, size_t to) const;
  float LineTop(const Placed &item, const Laid &laid, int line) const;
  void DrawBreaks(cairo_t *cr, const Page &page);
  bool m_ShowBreaks = false; // An editor's: page and section breaks drawn
  // The paragraph laid out as the item was.
  const Laid &LaidFor(const Placed &item) { return Lay(item.Para, item.Width); }
  // Where a byte of a paragraph is: its page and y there.
  DocumentCore::Destination Where(uint32_t para, size_t at);
  void MainParagraphs(const Blocks &blocks, std::vector<uint32_t> &out) const;

  Package m_Package;
  Body m_Body;
  std::vector<Laid> m_Laid; // Every paragraph's, once it's laid out
  // Layouts kept from before the body was read again (by the edit module,
  // for the paragraphs an edit didn't change), by paragraph: Paginate
  // starts from them.
  std::vector<Laid> m_Carried;
  std::vector<Page> m_Pages;
  // Each paragraph's places: (page, item) pairs, in order.
  std::vector<std::vector<std::pair<uint32_t, uint32_t>>> m_Places;
  std::map<std::pair<uint32_t, int>, Frags> m_Stories; // By story and width
  int m_TotalPages = 1;

  PangoFontMap *m_FontMap = nullptr;
  PangoContext *m_Context = nullptr;
  std::map<PangoFont *, FontMetrics> m_Metrics;

  struct KeptLayout {
    uint32_t Para = 0;
    PangoLayout *Layout = nullptr;
  };
  std::vector<KeptLayout> m_Layouts; // Newest first
  struct KeptPicture {
    std::string Part;
    cairo_surface_t *Surface = nullptr; // Null: it couldn't be read
  };
  std::vector<KeptPicture> m_Pictures; // Newest first
};

class DOCXModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "Word"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
};

// Text helpers shared by the files.
size_t SeparatorAt(const std::string &t, size_t i);

} // namespace DOCX
