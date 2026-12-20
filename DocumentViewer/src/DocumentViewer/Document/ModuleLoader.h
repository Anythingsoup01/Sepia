#pragma once

#include "DocumentCore/Module.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace DocumentViewer {

// A module's shared library while it is loaded. Destroying it destroys the
// module object and unloads the library, so it must outlive every document
// the module made. Documents keep it alive through a shared_ptr.
class LoadedModule {
public:
  LoadedModule(void *handle, DocumentCore::IDocumentModule *module,
               DocumentModuleDestroyFn destroy, std::filesystem::path path);
  ~LoadedModule();
  LoadedModule(const LoadedModule &) = delete;
  LoadedModule &operator=(const LoadedModule &) = delete;

  DocumentCore::IDocumentModule &Get() { return *m_Module; }
  const std::filesystem::path &GetPath() const { return m_Path; }

private:
  void *m_Handle;
  DocumentCore::IDocumentModule *m_Module;
  DocumentModuleDestroyFn m_Destroy;
  std::filesystem::path m_Path;
};

// An open document, with the module it came from. Members are destroyed in
// reverse order, so the document always goes before its module.
class Document {
public:
  Document(std::shared_ptr<LoadedModule> module,
           std::unique_ptr<DocumentCore::IDocument> document,
           std::filesystem::path path);

  DocumentCore::IDocument *operator->() { return m_Document.get(); }
  DocumentCore::IDocument &Get() { return *m_Document; }
  const std::filesystem::path &GetPath() const { return m_Path; }

private:
  std::shared_ptr<LoadedModule> m_Module; // Must stay first
  std::unique_ptr<DocumentCore::IDocument> m_Document;
  std::filesystem::path m_Path;
};

struct OpenDocumentResult {
  std::unique_ptr<Document> Doc; // Null on failure
  std::string Error;             // Why it failed, for the user
};

// Finds the module for a file by its extension, loads it the first time it is
// needed, and lets it unload when its last document closes.
class ModuleLoader {
public:
  ModuleLoader();

  OpenDocumentResult Open(const std::filesystem::path &path);

  // True while the module's library is loaded, for the debug overlay.
  bool IsLoaded(const std::string &libraryName) const;

  struct ModuleInfo {
    std::string LibraryName;             // "PDFModule" is libPDFModule.so
    std::vector<std::string> Extensions; // Lowercase, with the dot
    std::weak_ptr<LoadedModule> Loaded;  // Empty while unloaded
  };
  const std::vector<ModuleInfo> &GetModules() const { return m_Modules; }

private:
  std::shared_ptr<LoadedModule> Load(ModuleInfo &info, std::string &error);
  std::filesystem::path FindLibrary(const std::string &fileName) const;

private:
  std::vector<ModuleInfo> m_Modules;
  std::vector<std::filesystem::path> m_SearchPaths;
};

} // namespace DocumentViewer
