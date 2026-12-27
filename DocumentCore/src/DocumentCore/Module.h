#pragma once

#include "DocumentCore/Document.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace DocumentCore {

enum class OpenError {
  None = 0,
  FileNotFound,
  InvalidFormat,    // Not a file this module understands, or it is corrupt
  PasswordRequired, // Encrypted: no password given, or the wrong one
  Unsupported,      // Valid, but uses a feature the module can't handle
  Unknown,
};

const char *OpenErrorToString(OpenError error);

struct OpenResult {
  std::unique_ptr<IDocument> Document; // Null when Error is not None
  OpenError Error = OpenError::None;
  // More about what went wrong, for the user, when there's more to say than
  // Error does (which file of several couldn't be read, say). May be empty.
  std::string Message;
};

// A starting point for a new document, which an edit module offers: a
// resume, a flyer, a letter.
struct DocumentTemplate {
  std::string Id;          // The module's own name for it, for Create
  std::string Name;        // "Resume"
  std::string Description; // A line about it, for the gallery
};

// What a new document starts as: a template's pages (an empty Template is
// one blank page) on paper of the given size, or, with Sources, every page
// of those files in order (they're combined, and Template is not used).
struct NewDocument {
  std::string Template;
  PageSize Paper{612.0f, 792.0f}; // US Letter
  std::vector<std::filesystem::path> Sources;
};

// One file format (PDF, and later others). Each format has a view module,
// loaded when a file of its type is opened, and may have an edit module,
// loaded only when a document is reopened for editing. Both are their own
// shared library with the same entry points; an edit module's documents are
// IEditableDocuments (IDocument::AsEditable is not null).
class IDocumentModule {
public:
  virtual ~IDocumentModule() = default;

  // A display name, such as "PDF".
  virtual std::string_view GetName() const = 0;

  // A quick check, such as the file's first bytes. It must not parse the
  // whole file.
  virtual bool CanOpen(const std::filesystem::path &path) const = 0;

  // Reads only what is needed to know the pages and their sizes. Page
  // contents are read later, in RenderPage. password opens an encrypted
  // document (empty for none); the document keeps it, to read and save
  // itself.
  virtual OpenResult Open(const std::filesystem::path &path,
                          const std::string &password) = 0;
  OpenResult Open(const std::filesystem::path &path) { return Open(path, {}); }

  // New documents, which only edit modules make. The templates offered, in
  // the order to show them; the blank document isn't one of them.
  virtual std::vector<DocumentTemplate> GetTemplates() const { return {}; }
  // A folder of the app's for what the module keeps outside documents (an
  // e-book's annotations). Given once, right after the module is loaded;
  // it may not exist yet.
  virtual void SetDataFolder(const std::filesystem::path &folder) {
    (void)folder;
  }
  // A new document, not yet saved anywhere: its GetPath is empty until it's
  // saved, and it starts with nothing to save. It is an IEditableDocument.
  virtual OpenResult Create(const NewDocument &spec) {
    (void)spec;
    OpenResult result;
    result.Error = OpenError::Unsupported;
    result.Message = "This kind of document can't be made here";
    return result;
  }
};

} // namespace DocumentCore

// What a module's shared library exports, found with dlsym by name.
// Raise the version when the classes above change, so a module built
// against an older header is refused instead of crashing.
// 2: IDocument::GetPageText
// 3: annotations, IEditableDocument and edit modules
// 4: page edits, undo and saving in IEditableDocument
// 5: Annotation::SourceKey, annotations saved by IEditableDocument::Save
// 6: forms (GetForm, SetFieldValue)
// 7: page items (added text and pictures)
// 8: no flattening of page items
// 9: text boxes have a TextStyle: font, styles, alignment
// 10: ConvertPageText, turning a page's text into a text box
// 11: IDocument::GetLinks and GetOutline
// 12: passwords for IDocumentModule::Open
// 13: more annotation types (text marks, shapes, ink)
// 14: new documents (templates, combining files), extracting pages
// 15: SaveCopy, AddImage's width, redaction, text layers (OCR)
// 16: annotations kept by documents and anchored in flowing text, data
//     folders, IFlowText (editing text that flows: e-books)
// 17: EditFeature_Book: flowing text that isn't a book (Word documents)
// 18: EditFeature_RichText, _Tables, _Pictures, _Stories, _PageSetup, _Links,
//     _Charts, _Review and _Contents: a word processor's formatting, tables,
//     pictures, notes, headers, page setup, links, charts, comments,
//     tracked changes and tables of contents in flowing text;
//     IFlowText::ReplaceAll
// 19: EditFeature_Slides, IFlowText::GetPrompts: text on slides
// 20: DuplicatePages, GetSlideLayouts and InsertSlide
// 21: AsSlideShapes
// 22: ShapeLook; ISlideShapes' SetLook, FormatText and GetThemeColors
// 23: tables, charts and speaker notes on slides: IDocument::GetPageNotes,
//     ISlideShapes' AddTable, AddChart, GetChart, SetChart and SetNotes,
//     TableEdit::SplitCells
// 24: AsGrid: spreadsheets
// 25: AsGridEdit: changing spreadsheets' cells
// 26: rows, columns and sheets put in, taken out and moved, and cells copied,
//     filled, sorted and formatted
// 27: what's over spreadsheets' cells: IGrid's GetObjects and ScrollObject,
//     IGridEdit's objects, charts and SetPanes
#define DOCUMENT_MODULE_API_VERSION 27

#define DOCUMENT_MODULE_EXPORT extern "C" __attribute__((visibility("default")))

// uint32_t DocumentModule_GetAPIVersion();
using DocumentModuleGetAPIVersionFn = uint32_t (*)();
// DocumentCore::IDocumentModule *DocumentModule_Create();
using DocumentModuleCreateFn = DocumentCore::IDocumentModule *(*)();
// void DocumentModule_Destroy(DocumentCore::IDocumentModule *);
using DocumentModuleDestroyFn = void (*)(DocumentCore::IDocumentModule *);
