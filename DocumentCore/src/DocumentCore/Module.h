#pragma once

#include "DocumentCore/Document.h"

#include <filesystem>
#include <memory>
#include <string_view>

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
#define DOCUMENT_MODULE_API_VERSION 13

#define DOCUMENT_MODULE_EXPORT extern "C" __attribute__((visibility("default")))

// uint32_t DocumentModule_GetAPIVersion();
using DocumentModuleGetAPIVersionFn = uint32_t (*)();
// DocumentCore::IDocumentModule *DocumentModule_Create();
using DocumentModuleCreateFn = DocumentCore::IDocumentModule *(*)();
// void DocumentModule_Destroy(DocumentCore::IDocumentModule *);
using DocumentModuleDestroyFn = void (*)(DocumentCore::IDocumentModule *);
