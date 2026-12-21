// The view module's entry points, found by the app with dlsym. Everything
// else in the library is hidden (-fvisibility=hidden). The edit module,
// which builds on EPUBDocument, has its own.
#include "EPUB/EPUBDocument.h"

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new EPUB::EPUBModule();
}

DOCUMENT_MODULE_EXPORT void
DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
