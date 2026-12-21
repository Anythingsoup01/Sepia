#include "PDF/PDFModule.h"
#include "PDF/PDFDocument.h"

namespace PDF {

bool PDFModule::CanOpen(const std::filesystem::path &path) const {
  return PDFDocument::HasPDFHeader(path);
}

DocumentCore::OpenResult PDFModule::Open(const std::filesystem::path &path,
                                         const std::string &password) {
  DocumentCore::OpenResult result;
  result.Document = PDFDocument::Open(path, result.Error, password);
  return result;
}

} // namespace PDF

// The module's entry points, found by the app with dlsym. Everything else in
// this library is hidden (-fvisibility=hidden).

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new PDF::PDFModule();
}

DOCUMENT_MODULE_EXPORT void
DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
