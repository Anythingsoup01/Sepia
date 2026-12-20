#pragma once

#include "DocumentCore/Annotation.h"
#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentCore {

class IEditableDocument;

// One word of a page's text and where it is, for selecting and highlighting.
struct TextWord {
  std::string Text; // UTF-8
  Rect Box;
  bool SpaceAfter = false; // Followed by a space on the same line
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

  // This document's editing side, or null when it was opened for viewing.
  // Asked instead of using dynamic_cast, which isn't reliable across shared
  // libraries loaded with RTLD_LOCAL.
  virtual IEditableDocument *AsEditable() { return nullptr; }
};

} // namespace DocumentCore
