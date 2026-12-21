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
// section's page size and margins, its paragraphs' spacing, indents, tab
// stops and lists, and pictures in the text. Text is laid out once, in
// points, and drawn the same at every zoom.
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

  // One line of a paragraph, as laid out.
  struct Line {
    float Top = 0;      // From the top of the paragraph's first line
    float Height = 0;   // With the paragraph's line spacing
    float Baseline = 0; // From Top
    float X = 0;        // Where it starts in the layout (indents, alignment)
  };
  // Where a picture ended up: its line, and x in the layout.
  struct PicturePlace {
    int Line = 0;
    float X = 0;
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
    float X = 0, Width = 0; // The layout's left edge on the page, and width
    std::vector<Line> Lines;
    std::vector<PicturePlace> Pictures; // As many as the paragraph has
    std::vector<Leader> Leaders;
    float Height() const {
      return Lines.empty() ? 0 : Lines.back().Top + Lines.back().Height;
    }
  };
  // Some lines of a paragraph on a page.
  struct Placed {
    uint32_t Para = 0;
    uint32_t First = 0, Count = 0;
    float Y = 0; // Top of line First on the page
  };
  struct Page {
    uint32_t Section = 0;
    std::vector<Placed> Items;
  };

  // Laying out.
  PangoLayout *MakeLayout(uint32_t para, const Laid &laid) const;
  Laid LayParagraph(uint32_t para);
  void Paginate();
  PangoLayout *LayoutOf(uint32_t para); // Kept for a while; owned here
  void ForgetLayouts();
  struct FontMetrics {
    float Ascent = 0, Descent = 0, Height = 0;
  };
  FontMetrics MetricsOf(PangoFont *font);

  // Text.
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
  std::vector<Piece> Pieces(const Placed &item, const std::vector<CharBox> &chars,
                            size_t from, size_t to) const;
  // Where a byte of a paragraph is: its page and y there.
  DocumentCore::Destination Where(uint32_t para, size_t at);
  float LineTopOnPage(const Placed &item, int line) const;

  // Drawing.
  cairo_surface_t *Picture(const std::string &part);
  void DrawBox(cairo_t *cr, float x, float y, float w, float h, const std::string &label);

  Package m_Package;
  Body m_Body;
  std::vector<Laid> m_Laid;
  std::vector<Page> m_Pages;
  // Each paragraph's places: (page, item) pairs, in order.
  std::vector<std::vector<std::pair<uint32_t, uint32_t>>> m_Places;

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

} // namespace DOCX
