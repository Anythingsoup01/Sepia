#pragma once

#include "DocumentCore/Document.h"
#include "DocumentCore/Form.h"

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
  EditFeature_Pages = 1 << 2, // Delete, rotate, move and insert pages
  EditFeature_Forms = 1 << 3, // Fill in form fields
};

// Where each page went after a page edit: map[old index] is its new index,
// or PageRemoved. New pages (inserted ones) have no entry.
inline constexpr uint32_t PageRemoved = UINT32_MAX;
using PageMap = std::vector<uint32_t>;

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

  // The document's form, for an EditFeature_Forms document. Read again after
  // any edit: indices and boxes may change.
  virtual void GetForm(std::vector<FormField> &fields,
                       std::vector<FormWidget> &widgets) = 0;
  // Sets a field's value, as one undo step: text, a choice's OptionValue, or
  // for check boxes and radio buttons a widget's OnValue, or "Off". Pages
  // keep their count and sizes; only what's drawn on them changes.
  virtual bool SetFieldValue(uint32_t field, const std::string &value,
                             std::string &error) = 0;

  // Undoes and redoes page edits and field values.
  virtual bool CanUndo() const = 0;
  virtual bool CanRedo() const = 0;
  virtual bool Undo(std::string &error) = 0;
  virtual bool Redo(std::string &error) = 0;

  // Changed since it was opened or last saved.
  virtual bool IsModified() const = 0;
  // Where it was opened from, or last saved to.
  virtual const std::filesystem::path &GetPath() const = 0;
  // Writes the document to path, with these annotations replacing those
  // LoadAnnotations gave: its own path to save, another to save a copy,
  // which then becomes its path. Never leaves a half written file.
  virtual bool Save(const std::filesystem::path &path,
                    const std::vector<Annotation> &annotations,
                    std::string &error) = 0;
};

} // namespace DocumentCore
