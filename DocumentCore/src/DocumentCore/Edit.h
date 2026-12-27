#pragma once

#include "DocumentCore/Document.h"
#include "DocumentCore/FlowText.h"
#include "DocumentCore/Form.h"
#include "DocumentCore/Grid.h"
#include "DocumentCore/PageItem.h"
#include "DocumentCore/SlideShapes.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace DocumentCore {

// What an editable document lets the user do, as bit flags. The viewer offers
// only the tools for the features a document has.
enum EditFeature : uint32_t {
  EditFeature_Highlights = 1 << 0,
  EditFeature_Notes = 1 << 1,
  EditFeature_Pages = 1 << 2, // Delete, rotate, move and insert pages (slides don't rotate)
  EditFeature_Forms = 1 << 3, // Fill in form fields
  EditFeature_PageItems = 1 << 4, // Add text and pictures
  EditFeature_PageText = 1 << 5,  // Turn a page's own text into text boxes
  EditFeature_Markup = 1 << 6, // Underline, strike out and squiggly lines
  EditFeature_Shapes = 1 << 7, // Rectangles, ellipses, lines and drawing
  EditFeature_Redaction = 1 << 8, // Marking content and removing it for good
  EditFeature_TextLayer = 1 << 9, // Adding recognised text (OCR) to pages
  EditFeature_FlowText = 1 << 10, // Editing text that flows: AsFlowText
  // A book's tools for flowing text: chapters (IFlowText::StartChapter),
  // clean-ups (Clean) and its details (GetInfo, SetInfo).
  EditFeature_Book = 1 << 11,
  // A word processor's formatting for flowing text: fonts, sizes, colours,
  // styles, spacing, indents and breaks (IFlowText::SetTextFormat...).
  EditFeature_RichText = 1 << 12,
  // Tables in flowing text (IFlowText::InsertTable, EditTable...).
  EditFeature_Tables = 1 << 13,
  // Pictures in flowing text (IFlowText::InsertPicture, SetPictureSize).
  EditFeature_Pictures = 1 << 14,
  // A word processor's other stories: footnotes, endnotes, headers and
  // footers, and page number fields (IFlowText::InsertNote, GoToHeader,
  // InsertField).
  EditFeature_Stories = 1 << 15,
  // Page size, orientation and margins, and section breaks, in flowing text
  // (IFlowText::GetPageSetup, SetPageSetup, FlowBreak::Section...).
  EditFeature_PageSetup = 1 << 16,
  // Links in flowing text (IFlowText::LinkAt, SetLink).
  EditFeature_Links = 1 << 17,
  // Charts in flowing text (IFlowText::InsertChart, ChartAt, SetChartData).
  EditFeature_Charts = 1 << 18,
  EditFeature_Review = 1 << 19,   // Comments and tracked changes in flowing text
  EditFeature_Contents = 1 << 20, // A table of contents in flowing text
  // The text is slides' (IFlowText over their text boxes, each a story of
  // its own): line breaks, list levels, and IFlowText::GetPrompts.
  EditFeature_Slides = 1 << 21,
  EditFeature_Cells = 1 << 22, // A spreadsheet's cells: AsGridEdit
};

// Where each page went after a page edit: map[old index] is its new index,
// or PageRemoved. New pages (inserted ones) have no entry.
inline constexpr uint32_t PageRemoved = UINT32_MAX;
using PageMap = std::vector<uint32_t>;

// What to remove from a page for good: everything inside the areas
// (display coordinates), which are then filled with a colour.
struct Redaction {
  uint32_t Page = 0;
  std::vector<Rect> Areas;
};

// Text recognised in a picture of a page (by OCR), to make it searchable:
// words in display coordinates, in reading order.
struct PageWords {
  uint32_t Page = 0;
  std::vector<TextWord> Words;
};

// Some of a document's pages, in the order given, and the new file to write
// them to.
struct PageGroup {
  std::vector<uint32_t> Pages;
  std::filesystem::path Path;
};

// A document opened by a format's edit module. Format specific editing lives
// behind this interface, so the viewer and the view modules never carry it.
//
// Edits change the document in memory only, until Save. Each page edit is
// one undo step. After any edit, page count, sizes and contents may all have
// changed, so the caller reads them again. Annotations are the viewer's to
// edit: LoadAnnotations gives them, and Save stores them, in the file itself
// where the format allows.
//
// The same one thread at a time rule as IDocument applies to every call.
// Every call that fails sets error to say why, for the user.
class IEditableDocument : public IDocument {
public:
  IEditableDocument *AsEditable() override { return this; }
  // Editing text that flows from page to page (EditFeature_FlowText), or
  // null.
  virtual IFlowText *AsFlowText() { return nullptr; }
  // Shapes on slides (EditFeature_Slides), or null.
  virtual ISlideShapes *AsSlideShapes() { return nullptr; }
  // A spreadsheet's cells (EditFeature_Cells), or null.
  virtual IGridEdit *AsGridEdit() { return nullptr; }

  // EditFeature flags. Fixed for the document's lifetime.
  virtual uint32_t GetEditFeatures() const = 0;

  // Page edits. Page indices are 0 based, before the edit.
  virtual bool DeletePages(const std::vector<uint32_t> &pages, PageMap &map,
                           std::string &error) = 0;
  // degrees is a multiple of 90, clockwise.
  virtual bool RotatePages(const std::vector<uint32_t> &pages, int degrees,
                           std::string &error) = 0;
  // Moves pages, keeping their order, to just before page before (the page
  // count to move them to the end).
  virtual bool MovePages(const std::vector<uint32_t> &pages, uint32_t before,
                         PageMap &map, std::string &error) = 0;
  // Inserts count blank pages of the given size before page at.
  virtual bool InsertBlankPages(uint32_t at, uint32_t count, PageSize size,
                                PageMap &map, std::string &error) = 0;
  // Inserts every page of another file of this format before page at.
  virtual bool InsertPagesFrom(const std::filesystem::path &source,
                               uint32_t at, PageMap &map,
                               std::string &error) = 0;

  // Copies of pages, put after the last of them, in order.
  virtual bool DuplicatePages(const std::vector<uint32_t> &pages, PageMap &map,
                              std::string &error) {
    (void)pages, (void)map;
    error = "This kind of document's pages can't be duplicated";
    return false;
  }
  // An EditFeature_Slides document's: the names of the layouts a slide put
  // in at a place can have, and putting one in, with the layout's empty
  // boxes. layout -1 is the usual one there.
  virtual std::vector<std::string> GetSlideLayouts(uint32_t at) {
    (void)at;
    return {};
  }
  virtual bool InsertSlide(uint32_t at, int layout, PageMap &map, std::string &error) {
    (void)at, (void)layout, (void)map;
    error = "This kind of document has no slides";
    return false;
  }

  // Writes each group's pages, as they are now, to a new file of this
  // format, with the annotations on them (as given, which replace those
  // LoadAnnotations gave, as for Save). The document itself doesn't change,
  // and keeps its path. Files are written one at a time; one that fails
  // stops the rest, leaving those already written.
  virtual bool ExtractPages(const std::vector<PageGroup> &groups,
                            const std::vector<Annotation> &annotations,
                            std::string &error) = 0;

  // The document's form, for an EditFeature_Forms document. Read again after
  // any edit: indices and boxes may change.
  virtual void GetForm(std::vector<FormField> &fields,
                       std::vector<FormWidget> &widgets) = 0;
  // Sets a field's value, as one undo step: text, a choice's OptionValue, or
  // for check boxes and radio buttons a widget's OnValue, or "Off". Pages
  // keep their count and sizes; only what's drawn on them changes.
  virtual bool SetFieldValue(uint32_t field, const std::string &value,
                             std::string &error) = 0;

  // Text and pictures on pages, for an EditFeature_PageItems document, in
  // page order. Like the form, read again after any edit. Each change below
  // is one undo step that keeps every page and its size.
  virtual void GetPageItems(std::vector<PageItem> &items) = 0;
  // Adds a text box (item's Type must be Text).
  virtual bool AddText(const PageItem &item, std::string &error) = 0;
  // Adds a picture from a file (PNG or JPEG), centred on x, y (display
  // coordinates on page): width points wide, or with width 0, at its
  // natural size or less, to fit the page.
  virtual bool AddImage(uint32_t page, float x, float y,
                        const std::filesystem::path &file, float width,
                        std::string &error) = 0;
  // Moves or resizes an item; for text, also sets its text, size and
  // colour. Its page and type stay the same.
  virtual bool UpdatePageItem(uint32_t index, const PageItem &item,
                              std::string &error) = 0;
  virtual bool RemovePageItem(uint32_t index, std::string &error) = 0;

  // Turns text drawn on a page into a text box, for an EditFeature_PageText
  // document: the glyphs inside words (display coordinates, as GetPageText
  // gives) leave the page, and a text box holding text, in the installed
  // font closest to theirs, takes their place. index is set to the new
  // item's. Fails, changing nothing, if none of the text can be taken out.
  virtual bool ConvertPageText(uint32_t page, const std::vector<Rect> &words,
                               const std::string &text, TextAlign align,
                               uint32_t &index, std::string &error) = 0;

  // Removes, as one undo step, everything drawn inside the areas: text,
  // the parts of pictures there, and any annotation or page item touching
  // them; then fills each area with color (0xRRGGBB). Drawings under them
  // are covered. The viewer removes its own annotations there.
  virtual bool ApplyRedactions(const std::vector<Redaction> &redactions,
                               uint32_t color, std::string &error) = 0;

  // Adds recognised text to pages, as one undo step, for an
  // EditFeature_TextLayer document: invisible, where the words are in the
  // page's picture, so it can be found, chosen and copied. Pages keep their
  // count, size and look.
  virtual bool AddTextLayers(const std::vector<PageWords> &pages,
                             std::string &error) = 0;

  // Undoes and redoes page edits, field values and page items.
  virtual bool CanUndo() const = 0;
  virtual bool CanRedo() const = 0;
  virtual bool Undo(std::string &error) = 0;
  virtual bool Redo(std::string &error) = 0;

  // Changed since it was opened or last saved.
  virtual bool IsModified() const = 0;
  // Where it was opened from, or last saved to; empty for a new document
  // that hasn't been saved yet.
  virtual const std::filesystem::path &GetPath() const = 0;
  // Writes the document to path, with these annotations replacing those
  // LoadAnnotations gave: its own path to save, another to save a copy,
  // which then becomes its path. Never leaves a half written file.
  virtual bool Save(const std::filesystem::path &path,
                    const std::vector<Annotation> &annotations,
                    std::string &error) = 0;
  // Writes the document as it is now to path, with these annotations, as
  // Save does, but as a copy on the side (a recovery copy): its path and
  // whether it has changes to save stay as they were.
  virtual bool SaveCopy(const std::filesystem::path &path,
                        const std::vector<Annotation> &annotations,
                        std::string &error) = 0;
};

} // namespace DocumentCore
