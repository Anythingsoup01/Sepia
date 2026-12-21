#include "PDFEdit/PDFEditModule.h"
#include "PDFEdit/PDFEditDocument.h"

namespace PDFEdit {

bool PDFEditModule::CanOpen(const std::filesystem::path &path) const {
  return PDF::PDFDocument::HasPDFHeader(path);
}

DocumentCore::OpenResult PDFEditModule::Open(const std::filesystem::path &path,
                                             const std::string &password) {
  DocumentCore::OpenResult result;
  result.Document = PDFEditDocument::Open(path, result.Error, password);
  return result;
}

} // namespace PDFEdit

// The same entry points as a view module, found by the app with dlsym.
// Everything else in this library is hidden (-fvisibility=hidden).

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new PDFEdit::PDFEditModule();
}

DOCUMENT_MODULE_EXPORT void
DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
