#include "EPUBEdit/EPUBEditDocument.h"

namespace EPUBEdit {

DocumentCore::OpenResult EPUBEditModule::Open(const std::filesystem::path &path,
                                              const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  auto book = EditBook::Open(path, m_DataFolder, result.Error, result.Message);
  if (book)
    result.Document = std::make_unique<EPUBEditDocument>(std::move(book));
  return result;
}

} // namespace EPUBEdit

// The same entry points as a view module, found by the app with dlsym.
// Everything else in this library is hidden (-fvisibility=hidden).

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new EPUBEdit::EPUBEditModule();
}

DOCUMENT_MODULE_EXPORT void
DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
