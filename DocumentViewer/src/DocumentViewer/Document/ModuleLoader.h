#pragma once

#include "DocumentCore/Module.h"

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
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
  // Its recovery copy goes with it: it was saved, or its changes were let
  // go. (After a crash there's no destructor, and the copy stays.)
  ~Document();

  DocumentCore::IDocument *operator->() { return m_Document.get(); }
  DocumentCore::IDocument &Get() { return *m_Document; }
  // True when opened by an edit module.
  bool IsEditable() const { return m_Document->AsEditable() != nullptr; }
  // Empty for a new document that hasn't been saved yet.
  const std::filesystem::path &GetPath() const { return m_Path; }
  bool IsUntitled() const { return m_Path.empty(); }
  // What to call it: its file's name, or for a new one "Untitled 1".
  std::string GetName() const {
    return m_Path.empty() ? m_Untitled : m_Path.filename().string();
  }
  void SetUntitledName(std::string name) { m_Untitled = std::move(name); }
  // The format's extension, with the dot: what saving it would add.
  const std::string &GetExtension() const { return m_Extension; }
  void SetExtension(std::string extension) { m_Extension = std::move(extension); }
  // After Save As: the document now belongs to the new file.
  void SetPath(std::filesystem::path path) { m_Path = std::move(path); }

  // Autosave, kept by the owner: the recovery copy's id (empty until
  // there's one), and when the document last changed and was written.
  struct Autosave {
    std::string Id;
    uint64_t SeenVersion = 0, WrittenVersion = 0;
    // Seconds, on ImGui's clock: the last change, and the first one not
    // yet written.
    double ChangedAt = 0.0, PendingSince = 0.0;
    bool Pending = false; // Changed since written
  };
  Autosave &GetAutosave() { return m_Autosave; }
  // Removes the recovery copy, if there is one.
  void ForgetRecovery();

private:
  std::shared_ptr<LoadedModule> m_Module; // Must stay first
  std::unique_ptr<DocumentCore::IDocument> m_Document;
  std::filesystem::path m_Path;
  std::string m_Untitled = "Untitled";
  std::string m_Extension;
  Autosave m_Autosave;
};

enum class OpenMode {
  View, // The format's view module: read only
  Edit, // The format's edit module, loaded only for this
};

struct OpenDocumentResult {
  std::unique_ptr<Document> Doc; // Null on failure
  std::string Error;             // Why it failed, for the user
  bool NeedsPassword = false;    // Encrypted, and the password didn't open it
};

// Finds the module for a file by its extension, loads it the first time it is
// needed, and lets it unload when its last document closes. Each format has
// a view module and may have an edit module; which one opens a file depends
// on the OpenMode.
class ModuleLoader {
public:
  ModuleLoader();

  // password opens an encrypted document; empty for none.
  OpenDocumentResult Open(const std::filesystem::path &path,
                          OpenMode mode = OpenMode::View,
                          const std::string &password = {});

  // True while the module's library is loaded, for the debug overlay.
  bool IsLoaded(const std::string &libraryName) const;

  // One shared library, view or edit.
  struct Library {
    std::string Name;                   // "PDFModule" is libPDFModule.so
    std::weak_ptr<LoadedModule> Loaded; // Empty while unloaded
  };
  struct ModuleInfo {
    std::string Name;                    // The format: "PDF"
    std::string Label;                   // Its files: "PDF documents"
    std::vector<std::string> Extensions; // Lowercase, with the dot
    Library View;
    Library Edit; // Empty Name: the format can't be edited
    int Creates = -1; // CanCreate's answer: -1 not asked yet, 0 no, 1 yes
  };
  const std::vector<ModuleInfo> &GetModules() const { return m_Modules; }

  // True if some module opens files like path (by its extension).
  bool CanOpen(const std::filesystem::path &path) const {
    return FindModule(path) != nullptr;
  }
  // True if files like path have an edit module.
  bool CanEdit(const std::filesystem::path &path) const;
  // Whether the format's edit module makes new documents. Loads it the
  // first time, and remembers the answer.
  bool CanCreate(size_t format);
  // The format of files like path, as an index into GetModules, or -1.
  int FormatOf(const std::filesystem::path &path) const;
  // The same, by an extension with its dot (".pdf").
  int FormatOfExtension(const std::string &extension) const;

  // New documents, which a format's edit module makes. Its templates load
  // the module, which stays loaded while Module is held.
  struct TemplateList {
    std::shared_ptr<LoadedModule> Module; // Null if it couldn't be loaded
    std::vector<DocumentCore::DocumentTemplate> Templates;
    std::string Error;
  };
  TemplateList GetTemplates(size_t format);
  // Where modules keep what belongs outside documents (an e-book's
  // annotations): each module gets a folder of its own in it.
  void SetDataFolder(std::filesystem::path folder) {
    m_DataFolder = std::move(folder);
  }
  // A new document of the format, open for editing, with no path yet.
  OpenDocumentResult Create(size_t format, const DocumentCore::NewDocument &spec);

private:
  const ModuleInfo *FindModule(const std::filesystem::path &path) const;
  ModuleInfo *FindModule(const std::filesystem::path &path) {
    return const_cast<ModuleInfo *>(std::as_const(*this).FindModule(path));
  }
  std::shared_ptr<LoadedModule> Load(Library &library, std::string &error);
  std::filesystem::path FindLibrary(const std::string &fileName) const;

private:
  std::vector<ModuleInfo> m_Modules;
  std::vector<std::filesystem::path> m_SearchPaths;
  std::filesystem::path m_DataFolder;
};

} // namespace DocumentViewer
