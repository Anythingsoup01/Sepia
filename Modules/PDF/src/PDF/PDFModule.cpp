#include "PDF/PDFModule.h"
#include "PDF/PDFDocument.h"

#include <poppler/cpp/poppler-document.h>

#include <array>
#include <cstring>
#include <fstream>

namespace PDF {

// The PDF spec says a file starts with "%PDF-", but readers accept it
// anywhere in the first 1024 bytes, since some files have junk before it.
static constexpr size_t HeaderSearchBytes = 1024;
static constexpr std::string_view HeaderMagic = "%PDF-";

bool PDFModule::CanOpen(const std::filesystem::path &path) const {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return false;

  std::array<char, HeaderSearchBytes> buffer{};
  file.read(buffer.data(), buffer.size());
  std::string_view head(buffer.data(), static_cast<size_t>(file.gcount()));
  return head.find(HeaderMagic) != std::string_view::npos;
}

DocumentCore::OpenResult PDFModule::Open(const std::filesystem::path &path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec))
    return {nullptr, DocumentCore::OpenError::FileNotFound};

  if (!CanOpen(path))
    return {nullptr, DocumentCore::OpenError::InvalidFormat};

  // Poppler gives no reason when loading fails. The file exists and has a PDF
  // header, so the likeliest cause is a damaged file.
  std::unique_ptr<poppler::document> doc(
      poppler::document::load_from_file(path.string()));
  if (!doc)
    return {nullptr, DocumentCore::OpenError::InvalidFormat};

  if (doc->is_locked())
    return {nullptr, DocumentCore::OpenError::PasswordRequired};

  if (doc->pages() <= 0)
    return {nullptr, DocumentCore::OpenError::InvalidFormat};

  return {std::make_unique<PDFDocument>(doc.release()),
          DocumentCore::OpenError::None};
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
