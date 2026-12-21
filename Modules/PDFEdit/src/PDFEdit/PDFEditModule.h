#pragma once

#include "DocumentCore/Module.h"

namespace PDFEdit {

class PDFEditModule : public DocumentCore::IDocumentModule {
public:
  std::string_view GetName() const override { return "PDF (edit)"; }
  bool CanOpen(const std::filesystem::path &path) const override;
  using IDocumentModule::Open;
  DocumentCore::OpenResult Open(const std::filesystem::path &path,
                                const std::string &password) override;
  std::vector<DocumentCore::DocumentTemplate> GetTemplates() const override;
  DocumentCore::OpenResult Create(const DocumentCore::NewDocument &spec) override;
};

} // namespace PDFEdit
