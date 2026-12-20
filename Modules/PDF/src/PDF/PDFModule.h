#pragma once

#include "DocumentCore/Module.h"

namespace PDF {

class PDFModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "PDF"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  DocumentCore::OpenResult Open(const std::filesystem::path &path) override;
};

} // namespace PDF
