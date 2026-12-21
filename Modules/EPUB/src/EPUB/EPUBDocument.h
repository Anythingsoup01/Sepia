#pragma once

#include "DocumentCore/Document.h"
#include "DocumentCore/FlowText.h"
#include "DocumentCore/Module.h"
#include "EPUB/Book.h"
#include "EPUB/Content.h"

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

typedef struct _PangoFontMap PangoFontMap;
typedef struct _PangoContext PangoContext;
typedef struct _PangoLayout PangoLayout;
typedef struct _cairo_surface cairo_surface_t;

namespace EPUB {

// An e-book laid out on pages the size of a paperback (6 by 9 inches), the
// way a reader shows it: every chapter starts a new page. Its annotations
// are kept in the app's folder, under the book's identifier, anchored in
// the text so they follow it wherever the pages put it.
//
// The edit module's document builds on this one: chapters are laid out on
// their own, so an edit lays out only the chapter it changed.
class EPUBDocument : public DocumentCore::IDocument {
public:
  // dataFolder: where annotations are kept; empty keeps none.
  static std::unique_ptr<EPUBDocument> Open(const std::filesystem::path &path,
                                            const std::filesystem::path &dataFolder,
                                            DocumentCore::OpenError &error,
                                            std::string &message);
  ~EPUBDocument() override;

  uint32_t GetPageCount() const override {
    return static_cast<uint32_t>(m_PageIndex.size());
  }
  DocumentCore::PageSize GetPageSize(uint32_t index) const override;
  bool RenderPage(uint32_t index, float scale,
                  DocumentCore::PageBitmap &out) override;
  bool GetPageText(uint32_t index,
                   std::vector<DocumentCore::TextWord> &out) override;
  bool GetLinks(std::vector<DocumentCore::PageLink> &out) override;
  bool GetOutline(std::vector<DocumentCore::OutlineItem> &out) override;

  bool LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                       std::string &error) override;
  bool KeepsAnnotations() const override { return !m_DataFolder.empty(); }
  bool SaveAnnotations(const std::vector<DocumentCore::Annotation> &annotations,
                       std::string &error) override;
  void PlaceAnnotations(std::vector<DocumentCore::Annotation> &annotations) override;

protected:
  EPUBDocument();
  // Reads the book and lays it out.
  bool Load(const std::filesystem::path &path, const std::filesystem::path &dataFolder,
            DocumentCore::OpenError &error, std::string &message);
  // Every chapter, from the book (m_Chapters), before they're laid out.
  virtual bool ReadChapters(std::string &message);

  // Where a block, or part of one, is on a page.
  struct Placed {
    uint32_t Chapter = 0, Block = 0;
    // Text: lines First to First + Count of the block's layout; the top of
    // the first goes at Y. Top and Bottom are those lines' extent in the
    // layout.
    uint32_t First = 0, Count = 0;
    float Top = 0, Bottom = 0;
    // Everything: where it is on the page.
    float X = 0, Y = 0, Width = 0, Height = 0;
  };
  struct Page {
    std::vector<Placed> Items;
  };
  struct LineBox {
    float Top = 0, Bottom = 0; // In the layout, points
  };
  // A chapter's pages, and where its ids are (pages counted from its
  // first).
  // A text block's lines, kept so that laying a chapter out again after an
  // edit only breaks the lines of the blocks that changed: Key says what
  // they were broken from.
  struct BlockLines {
    uint64_t Key = 0;
    std::vector<LineBox> Lines;
    std::vector<int> AnchorLines; // The line each of its anchors is on
  };
  struct Laid {
    std::vector<Page> Pages;
    std::map<std::string, DocumentCore::Destination> Ids;
    std::vector<BlockLines> Blocks; // As many as the chapter has
  };
  uint64_t LayoutKey(const Block &block) const;
  // A place in the book: a chapter, a block of it, a byte offset into its
  // text.
  struct Spot {
    uint32_t Chapter = 0, Block = 0, Offset = 0;
    bool operator<(const Spot &o) const {
      if (Chapter != o.Chapter)
        return Chapter < o.Chapter;
      return Block != o.Block ? Block < o.Block : Offset < o.Offset;
    }
    bool operator==(const Spot &o) const {
      return Chapter == o.Chapter && Block == o.Block && Offset == o.Offset;
    }
  };

  // Laying out.
  void Paginate();               // Every chapter
  void LayChapter(uint32_t c);   // One, after it changed
  void Reindex();                // Page and paragraph numbers, after either
  // In context, or the document's own one: each thread needs its own.
  PangoLayout *MakeLayout(const Block &block, PangoContext *context = nullptr) const;
  static PangoContext *NewContext(PangoFontMap *fontMap);
  // A text block's lines, and the line each of its anchors is on.
  BlockLines BreakLines(const Block &block, PangoContext *context = nullptr) const;
  // Every chapter's text blocks broken into lines, on several threads, into
  // m_Laid's line caches for LayChapter to find.
  void BreakAllLines();
  // The block's layout, kept for a while; owned here.
  PangoLayout *LayoutOf(uint32_t chapter, uint32_t block);
  void ForgetLayouts(uint32_t chapter); // After the chapter changed
  void ForgetAllLayouts();
  static std::vector<LineBox> Lines(PangoLayout *layout);
  // Each character's line and horizontal extent, in text order, read in one
  // pass (asking Pango character by character is quadratic in a paragraph).
  struct CharBox {
    size_t Index = 0; // Byte offset in the block's text
    int Line = 0;
    float X0 = 0, X1 = 0;
  };
  struct Geometry {
    std::vector<LineBox> Lines;
    std::vector<CharBox> Chars;
  };
  static Geometry GeometryOf(PangoLayout *layout);
  float LeftOf(const Block &block) const;
  const Page &PageAt(uint32_t index) const;

  // Positions.
  DocumentCore::TextPosition ToPosition(const Spot &spot) const;
  Spot ToSpot(DocumentCore::TextPosition position) const;
  uint32_t ParagraphCount() const;
  // Where a spot is on the pages: its page, the placed part of the block,
  // the line, and the caret's x and the line's top and bottom on the page.
  struct Where {
    uint32_t Page = 0;
    const Placed *Item = nullptr;
    int Line = 0;
    float X = 0, Top = 0, Bottom = 0;
  };
  bool Locate(const Spot &spot, Where &out);
  // The spot nearest a point on a page; text blocks only.
  bool SpotAt(uint32_t page, DocumentCore::Point point, Spot &out);
  // Rectangles covering from..to, a line on a page each.
  void RangeRects(const Spot &from, const Spot &to,
                  std::vector<DocumentCore::PageRect> &out);
  std::string TextBetween(const Spot &from, const Spot &to) const;

  // Text from..to of a block, a piece for each of the item's lines it's on,
  // with its box on the page.
  struct Piece {
    int Line = 0;
    size_t From = 0, To = 0;
    DocumentCore::Rect Box;
  };
  std::vector<Piece> Pieces(const Placed &item, const Geometry &geometry,
                            size_t from, size_t to) const;
  // The words of the part of a block on a page.
  void Words(const Placed &item, PangoLayout *layout,
             std::vector<DocumentCore::TextWord> &out) const;
  DocumentCore::Destination Find(const std::string &target) const;
  void Convert(const std::vector<TocEntry> &from,
               std::vector<DocumentCore::OutlineItem> &to) const;
  cairo_surface_t *Picture(const std::string &path);
  // Pictures kept unpacked, the least recently used let go past a count or size.
  void TrimPictures();
  void *SvgPicture(const std::string &path);

  // Annotations.
  std::filesystem::path AnnotationFile() const;
  bool AnchorAnnotation(DocumentCore::Annotation &a);
  bool PlaceAnnotation(DocumentCore::Annotation &a);
  // Where text from an anchor is now: its chapter by path (or any), near
  // its block, by what it says and what's either side of it.
  bool FindQuote(const std::string &path, uint32_t block, const std::string &exact,
                 const std::string &prefix, const std::string &suffix,
                 Spot &from, Spot &to) const;
  int ChapterByPath(const std::string &path) const;

  Book m_Book;
  Metrics m_Metrics;
  float m_PageWidth = 432, m_PageHeight = 648;
  float m_Margin = 48, m_Top = 54, m_Bottom = 54;
  std::vector<Chapter> m_Chapters;
  std::vector<Laid> m_Laid;
  // Every page: its chapter and page in it.
  std::vector<std::pair<uint32_t, uint32_t>> m_PageIndex;
  std::vector<uint32_t> m_FirstPage;  // Each chapter's first page
  std::vector<uint32_t> m_FirstBlock; // Each chapter's first paragraph
  Page m_Empty;                       // For a book with nothing in it

  std::filesystem::path m_DataFolder;
  std::string m_Key; // The book's, as it was opened: its annotations' file

  PangoFontMap *m_FontMap = nullptr;
  PangoContext *m_Context = nullptr;

  struct KeptLayout {
    uint32_t Chapter = 0, Block = 0;
    PangoLayout *Layout = nullptr;
  };
  std::vector<KeptLayout> m_Layouts; // Newest first

  // Pictures drawn lately, newest first.
  struct Kept {
    std::string Path;
    cairo_surface_t *Surface = nullptr;
    void *Svg = nullptr; // RsvgHandle
  };
  std::vector<Kept> m_Pictures;
};

class EPUBModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "EPUB"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
  void SetDataFolder(const std::filesystem::path &folder) override {
    m_DataFolder = folder;
  }
  static bool LooksLikeEpub(const std::filesystem::path &path);

protected:
  std::filesystem::path m_DataFolder;
};

} // namespace EPUB
