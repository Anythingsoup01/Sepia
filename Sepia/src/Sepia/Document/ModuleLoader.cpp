#include "Sepia/Document/ModuleLoader.h"
#include "Sepia/Document/Recovery.h"

#include "Ferret/Core/Log.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <dlfcn.h>

namespace Sepia {

// ---------------------------------------------------------------------------
// LoadedModule

LoadedModule::LoadedModule(void *handle, DocumentCore::IDocumentModule *module,
                           DocumentModuleDestroyFn destroy,
                           std::filesystem::path path)
    : m_Handle(handle), m_Module(module), m_Destroy(destroy),
      m_Path(std::move(path)) {}

Document::~Document() { ForgetRecovery(); }

void Document::ForgetRecovery() {
  if (!m_Autosave.Id.empty())
    Recovery::Remove(m_Autosave.Id);
  m_Autosave = {};
}

LoadedModule::~LoadedModule() {
  // The module object was made by the library's own code, so the library
  // destroys it, before it is unloaded.
  m_Destroy(m_Module);
  dlclose(m_Handle);
  FE_CLI_INFO("Unloaded module {}", m_Path.string());
}

// ---------------------------------------------------------------------------
// Document

Document::Document(std::shared_ptr<LoadedModule> module,
                   std::unique_ptr<DocumentCore::IDocument> document,
                   std::filesystem::path path)
    : m_Module(std::move(module)), m_Document(std::move(document)),
      m_Path(std::move(path)) {}

// ---------------------------------------------------------------------------
// ModuleLoader

static std::filesystem::path GetExecutableDir() {
  std::error_code ec;
  auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::filesystem::current_path() : exe.parent_path();
}

static std::string ToLower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return text;
}

ModuleLoader::ModuleLoader() {
  // Which module opens which files. Only this table is known up front: a
  // module's library is not touched until a matching file is opened.
  m_Modules.push_back({"PDF", "PDF documents", {".pdf"}, {"PDFModule", {}},
                       {"PDFEditModule", {}}});
  m_Modules.push_back({"Pictures",
                       "Pictures",
                       {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".tga",
                        ".tif", ".tiff", ".webp", ".heic", ".heif", ".avif",
                        ".svg"},
                       {"ImageModule", {}},
                       {}});
  m_Modules.push_back(
      {"EPUB", "E-books", {".epub"}, {"EPUBModule", {}},
       {"EPUBEditModule", {}}});
  m_Modules.push_back({"Word",
                       "Word documents",
                       {".docx", ".docm", ".dotx", ".dotm"},
                       {"DOCXModule", {}},
                       {"DOCXEditModule", {}}});
  m_Modules.push_back({"PowerPoint",
                       "PowerPoint presentations",
                       {".pptx", ".pptm", ".potx", ".potm", ".ppsx", ".ppsm"},
                       {"PPTXModule", {}},
                       {"PPTXEditModule", {}}});
  m_Modules.push_back({"Excel",
                       "Excel spreadsheets",
                       {".xlsx", ".xlsm", ".xltx", ".xltm"},
                       {"XLSXModule", {}},
                       {"XLSXEditModule", {}}});

  // Where to look for module libraries, in order:
  //  1. SEPIA_MODULE_PATH, colon separated, to test other builds
  //  2. modules/ next to the executable, for an installed app
  //  3. next to the executable
  //  4. the build tree: build/Sepia/../Modules/<Name>/
  if (const char *env = std::getenv("SEPIA_MODULE_PATH")) {
    std::string paths = env;
    size_t start = 0;
    while (start <= paths.size()) {
      size_t end = paths.find(':', start);
      if (end == std::string::npos)
        end = paths.size();
      if (end > start)
        m_SearchPaths.emplace_back(paths.substr(start, end - start));
      start = end + 1;
    }
  }

  std::filesystem::path exeDir = GetExecutableDir();
  m_SearchPaths.push_back(exeDir / "modules");
  m_SearchPaths.push_back(exeDir);

  std::error_code ec;
  std::filesystem::path buildModules = exeDir.parent_path() / "Modules";
  if (std::filesystem::is_directory(buildModules, ec)) {
    for (const auto &entry :
         std::filesystem::directory_iterator(buildModules, ec)) {
      if (entry.is_directory(ec))
        m_SearchPaths.push_back(entry.path());
    }
  }
}

std::filesystem::path
ModuleLoader::FindLibrary(const std::string &fileName) const {
  std::error_code ec;
  for (const auto &dir : m_SearchPaths) {
    std::filesystem::path candidate = dir / fileName;
    if (std::filesystem::is_regular_file(candidate, ec))
      return candidate;
  }
  return {};
}

std::shared_ptr<LoadedModule> ModuleLoader::Load(Library &library,
                                                 std::string &error) {
  // Already loaded by another open document: share it.
  if (auto loaded = library.Loaded.lock())
    return loaded;

  std::string fileName = "lib" + library.Name + ".so";
  std::filesystem::path path = FindLibrary(fileName);
  if (path.empty()) {
    error = "Couldn't find " + fileName;
    return nullptr;
  }

  // RTLD_LOCAL keeps the module's symbols (and Poppler's) out of the global
  // namespace, so modules can't clash with each other or with the app.
  void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    error = "Couldn't load " + path.string() + ": " + dlerror();
    return nullptr;
  }

  auto getVersion = reinterpret_cast<DocumentModuleGetAPIVersionFn>(
      dlsym(handle, "DocumentModule_GetAPIVersion"));
  auto create = reinterpret_cast<DocumentModuleCreateFn>(
      dlsym(handle, "DocumentModule_Create"));
  auto destroy = reinterpret_cast<DocumentModuleDestroyFn>(
      dlsym(handle, "DocumentModule_Destroy"));

  if (!getVersion || !create || !destroy) {
    error = path.string() + " is not a document module";
    dlclose(handle);
    return nullptr;
  }

  if (uint32_t version = getVersion(); version != DOCUMENT_MODULE_API_VERSION) {
    error = path.string() + " was built for module API version " +
            std::to_string(version) + ", expected " +
            std::to_string(DOCUMENT_MODULE_API_VERSION);
    dlclose(handle);
    return nullptr;
  }

  DocumentCore::IDocumentModule *module = create();
  if (!module) {
    error = path.string() + " failed to start";
    dlclose(handle);
    return nullptr;
  }

  // A view module and its edit module share a folder: the format's.
  if (!m_DataFolder.empty()) {
    for (const ModuleInfo &info : m_Modules)
      if (&info.View == &library || &info.Edit == &library) {
        std::string folder;
        for (char c : info.Name)
          folder += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        module->SetDataFolder(m_DataFolder / folder);
      }
  }
  FE_CLI_INFO("Loaded module {}", path.string());
  auto loaded = std::make_shared<LoadedModule>(handle, module, destroy, path);
  library.Loaded = loaded;
  return loaded;
}

const ModuleLoader::ModuleInfo *
ModuleLoader::FindModule(const std::filesystem::path &path) const {
  std::string extension = ToLower(path.extension().string());
  for (const ModuleInfo &info : m_Modules)
    if (std::find(info.Extensions.begin(), info.Extensions.end(), extension) !=
        info.Extensions.end())
      return &info;
  return nullptr;
}

int ModuleLoader::FormatOf(const std::filesystem::path &path) const {
  return FormatOfExtension(path.extension().string());
}

int ModuleLoader::FormatOfExtension(const std::string &extension) const {
  std::string lower = ToLower(extension);
  for (size_t i = 0; i < m_Modules.size(); ++i)
    if (std::find(m_Modules[i].Extensions.begin(), m_Modules[i].Extensions.end(),
                  lower) != m_Modules[i].Extensions.end())
      return static_cast<int>(i);
  return -1;
}

bool ModuleLoader::CanCreate(size_t format) {
  if (format >= m_Modules.size() || m_Modules[format].Edit.Name.empty())
    return false;
  int &creates = m_Modules[format].Creates;
  if (creates < 0) {
    // Asked for a blank one: a module that can't make documents says so
    // straight away, and one that can makes a page of nothing.
    std::string error;
    std::shared_ptr<LoadedModule> module = Load(m_Modules[format].Edit, error);
    DocumentCore::NewDocument spec;
    creates = module && module->Get().Create(spec).Error !=
                            DocumentCore::OpenError::Unsupported
                  ? 1
                  : 0;
  }
  return creates == 1;
}

ModuleLoader::TemplateList ModuleLoader::GetTemplates(size_t format) {
  TemplateList list;
  if (format >= m_Modules.size() || m_Modules[format].Edit.Name.empty()) {
    list.Error = "This kind of document can't be made here";
    return list;
  }
  list.Module = Load(m_Modules[format].Edit, list.Error);
  if (list.Module)
    list.Templates = list.Module->Get().GetTemplates();
  return list;
}

OpenDocumentResult ModuleLoader::Create(size_t format,
                                        const DocumentCore::NewDocument &spec) {
  if (format >= m_Modules.size() || m_Modules[format].Edit.Name.empty())
    return {nullptr, "This kind of document can't be made here"};
  std::string error;
  std::shared_ptr<LoadedModule> module = Load(m_Modules[format].Edit, error);
  if (!module)
    return {nullptr, error};
  DocumentCore::OpenResult result = module->Get().Create(spec);
  if (!result.Document)
    return {nullptr, !result.Message.empty()
                         ? result.Message
                         : DocumentCore::OpenErrorToString(result.Error)};
  if (!result.Document->AsEditable()) {
    result.Document.reset();
    return {nullptr, module->GetPath().string() + " is not an edit module"};
  }
  auto document = std::make_unique<Document>(std::move(module),
                                             std::move(result.Document),
                                             std::filesystem::path());
  document->SetExtension(m_Modules[format].Extensions.front());
  return {std::move(document), {}};
}

bool ModuleLoader::CanEdit(const std::filesystem::path &path) const {
  const ModuleInfo *info = FindModule(path);
  return info && !info->Edit.Name.empty();
}

OpenDocumentResult ModuleLoader::Open(const std::filesystem::path &path,
                                      OpenMode mode,
                                      const std::string &password) {
  ModuleInfo *info = FindModule(path);
  if (!info) {
    std::string extension = ToLower(path.extension().string());
    return {nullptr, "No module opens " +
                         (extension.empty() ? "files without an extension"
                                            : extension + " files")};
  }

  Library &library = mode == OpenMode::Edit ? info->Edit : info->View;
  if (library.Name.empty())
    return {nullptr, "This kind of document can't be edited"};

  std::string error;
  std::shared_ptr<LoadedModule> module = Load(library, error);
  if (!module)
    return {nullptr, error};

  // If this fails, module goes out of scope here, and the library unloads
  // again unless another document still uses it.
  DocumentCore::OpenResult result = module->Get().Open(path, password);
  if (!result.Document)
    return {nullptr,
            !result.Message.empty()
                ? result.Message
                : DocumentCore::OpenErrorToString(result.Error),
            result.Error == DocumentCore::OpenError::PasswordRequired};

  if (mode == OpenMode::Edit && !result.Document->AsEditable()) {
    // Destroy the document while its library is surely still loaded.
    result.Document.reset();
    return {nullptr, module->GetPath().string() + " is not an edit module"};
  }

  auto document = std::make_unique<Document>(std::move(module),
                                             std::move(result.Document), path);
  document->SetExtension(ToLower(path.extension().string()));
  return {std::move(document), {}};
}

bool ModuleLoader::IsLoaded(const std::string &libraryName) const {
  for (const auto &info : m_Modules) {
    if (info.View.Name == libraryName)
      return !info.View.Loaded.expired();
    if (info.Edit.Name == libraryName)
      return !info.Edit.Loaded.expired();
  }
  return false;
}

} // namespace Sepia
