#include "DOCXEdit/DOCXEditDocument.h"
#include "DOCXEdit/DOCXTemplates.h"

namespace DOCXEdit {

DocumentCore::OpenResult DOCXEditModule::Open(const std::filesystem::path &path,
                                              const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  auto doc = EditDocument::Open(path, result.Error, result.Message);
  if (doc)
    result.Document = std::make_unique<DOCXEditDocument>(std::move(doc));
  else if (result.Error == DocumentCore::OpenError::None)
    result.Error = DocumentCore::OpenError::Unknown;
  return result;
}

std::vector<DocumentCore::DocumentTemplate> DOCXEditModule::GetTemplates() const {
  return Templates::List();
}

DocumentCore::OpenResult DOCXEditModule::Create(const DocumentCore::NewDocument &spec) {
  DocumentCore::OpenResult result;
  auto doc = EditDocument::Create(spec, result.Error, result.Message);
  if (doc)
    result.Document = std::make_unique<DOCXEditDocument>(std::move(doc));
  return result;
}

} // namespace DOCXEdit

// The same entry points as a view module, found by the app with dlsym.
// Everything else in this library is hidden (-fvisibility=hidden).

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new DOCXEdit::DOCXEditModule();
}

DOCUMENT_MODULE_EXPORT void
DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
