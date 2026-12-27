#pragma once

#include "DocumentCore/Annotation.h"
#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentCore {

class IEditableDocument;
class IGrid;

// One word of a page's text and where it is, for selecting and highlighting.
struct TextWord {
  std::string Text; // UTF-8
  Rect Box;
  bool SpaceAfter = false; // Followed by a space on the same line
};

// A place in the document: a page, and how far down it, in points from the
// top as shown. Page is -1 when it doesn't point anywhere; Y is -1 for the
// top of the page.
struct Destination {
  int32_t Page = -1;
  float Y = -1.0f;
};

// A clickable area on a page: to another place in the document, or to a web
// address (Uri set, Target unused).
struct PageLink {
  uint32_t Page = 0; // The page it's on
  Rect Area;         // In points from the top left of that page, as shown
  Destination Target;
  std::string Uri;
};

// One entry of the table of contents, with the entries under it.
struct OutlineItem {
  std::string Title; // UTF-8
  Destination Target;
  bool Open = false; // Shown expanded when the document opens
  std::vector<OutlineItem> Children;
};

// The pixels of one rendered page: Width * Height RGBA values, 4 bytes each,
// row by row from the top. This matches Ferret::Texture2D::Create, so a
// bitmap can be uploaded to the GPU as is.
struct PageBitmap {
  uint32_t Width = 0;
  uint32_t Height = 0;
  std::vector<uint8_t> Pixels;

  // Resizes the buffer and fills it with opaque white.
  void Allocate(uint32_t width, uint32_t height);
  // Empty, but keeping the buffer's memory for the next page rendered into
  // it: a renderer starts with this, not by replacing the bitmap.
  void Reset() {
    Width = Height = 0;
    Pixels.clear();
  }
  bool IsValid() const { return Width > 0 && Height > 0 && !Pixels.empty(); }
};

// An open document. Created by an IDocumentModule, and it must not outlive
// the module that made it: its code lives in that module's shared library.
// A format's view module makes read only documents; its edit module, loaded
// only for edit mode, makes ones that are also an IEditableDocument.
//
// Not thread safe. The caller makes sure only one thread uses a document at
// a time; it does not have to be the main thread.
class IDocument {
public:
  virtual ~IDocument() = default;

  virtual uint32_t GetPageCount() const = 0;

  // index is 0 based. Cheap: it must not render anything, so the viewer can
  // lay out every page before any of them are drawn.
  virtual PageSize GetPageSize(uint32_t index) const = 0;

  // Renders one page at the given scale into out, replacing its contents.
  // Returns false if the page can't be rendered; out is then left invalid.
  virtual bool RenderPage(uint32_t index, float scale, PageBitmap &out) = 0;

  // The page's words in reading order, replacing out's contents. Returns
  // false if the format has no text or it can't be read; a page that simply
  // has no text (a scan, say) returns true with out empty.
  virtual bool GetPageText(uint32_t index, std::vector<TextWord> &out) {
    (void)index;
    out.clear();
    return false;
  }

  // The document's annotations, to show them, or to edit them for an edit
  // module's document. Returns false, with error set, if they exist but
  // can't be read; having none is true with out empty. True with error set
  // is a warning: some couldn't be read, the rest are in out.
  virtual bool LoadAnnotations(std::vector<Annotation> &out,
                               std::string &error) {
    (void)error;
    out.clear();
    return true;
  }

  // Every link on every page, replacing out's contents. Read when the
  // document is opened and after each edit; none is true with out empty.
  virtual bool GetLinks(std::vector<PageLink> &out) {
    out.clear();
    return true;
  }

  // The table of contents (bookmarks), replacing out's contents; empty when
  // the document has none.
  virtual bool GetOutline(std::vector<OutlineItem> &out) {
    out.clear();
    return true;
  }

  // What a presentation's author wrote to say with a slide (its speaker
  // notes), a line to a paragraph. Empty for none.
  virtual std::string GetPageNotes(uint32_t index) {
    (void)index;
    return {};
  }
  // Whether its pages can have those: a presentation.
  virtual bool HasPageNotes() const { return false; }

  // Annotations the document keeps itself, outside its file (an e-book's),
  // which can be added and changed while viewing too. LoadAnnotations reads
  // them; SaveAnnotations stores them as they are now, right away.
  virtual bool KeepsAnnotations() const { return false; }
  virtual bool SaveAnnotations(const std::vector<Annotation> &annotations,
                               std::string &error) {
    (void)annotations;
    error = "This document can't keep annotations";
    return false;
  }
  // Puts annotations where their text is now, for documents whose text
  // flows (the pages may have been laid out again): one with no Anchor is
  // anchored to what's under it, then every one's Page, Rects and X, Y
  // follow its anchor. Documents with fixed pages leave them alone.
  virtual void PlaceAnnotations(std::vector<Annotation> &annotations) {
    (void)annotations;
  }

  // A spreadsheet's sheets of cells, or null. Its pages are what printing
  // it gives.
  virtual IGrid *AsGrid() { return nullptr; }

  // This document's editing side, or null when it was opened for viewing.
  // Asked instead of using dynamic_cast, which isn't reliable across shared
  // libraries loaded with RTLD_LOCAL.
  virtual IEditableDocument *AsEditable() { return nullptr; }
};

} // namespace DocumentCore
