#include "DocumentViewer/Document/ModuleLoader.h"

#include "Ferret/Core/Log.h"

#include <algorithm>
#include <cstdlib>
#include <dlfcn.h>

namespace DocumentViewer {

// ---------------------------------------------------------------------------
// LoadedModule

LoadedModule::LoadedModule(void *handle, DocumentCore::IDocumentModule *module,
                           DocumentModuleDestroyFn destroy,
                           std::filesystem::path path)
    : m_Handle(handle), m_Module(module), m_Destroy(destroy),
      m_Path(std::move(path)) {}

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
  m_Modules.push_back({"PDFModule", {".pdf"}, {}});

  // Where to look for module libraries, in order:
  //  1. DOCUMENTVIEWER_MODULE_PATH, colon separated, to test other builds
  //  2. modules/ next to the executable, for an installed app
  //  3. next to the executable
  //  4. the build tree: build/DocumentViewer/../Modules/<Name>/
  if (const char *env = std::getenv("DOCUMENTVIEWER_MODULE_PATH")) {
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

std::shared_ptr<LoadedModule> ModuleLoader::Load(ModuleInfo &info,
                                                 std::string &error) {
  // Already loaded by another open document: share it.
  if (auto loaded = info.Loaded.lock())
    return loaded;

  std::string fileName = "lib" + info.LibraryName + ".so";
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

  FE_CLI_INFO("Loaded module {}", path.string());
  auto loaded = std::make_shared<LoadedModule>(handle, module, destroy, path);
  info.Loaded = loaded;
  return loaded;
}

OpenDocumentResult ModuleLoader::Open(const std::filesystem::path &path) {
  std::string extension = ToLower(path.extension().string());

  auto it = std::find_if(m_Modules.begin(), m_Modules.end(),
                         [&](const ModuleInfo &info) {
                           return std::find(info.Extensions.begin(),
                                            info.Extensions.end(),
                                            extension) != info.Extensions.end();
                         });
  if (it == m_Modules.end())
    return {nullptr, "No module opens " +
                         (extension.empty() ? "files without an extension"
                                            : extension + " files")};

  std::string error;
  std::shared_ptr<LoadedModule> module = Load(*it, error);
  if (!module)
    return {nullptr, error};

  // If this fails, module goes out of scope here, and the library unloads
  // again unless another document still uses it.
  DocumentCore::OpenResult result = module->Get().Open(path);
  if (!result.Document)
    return {nullptr, DocumentCore::OpenErrorToString(result.Error)};

  return {std::make_unique<Document>(std::move(module),
                                     std::move(result.Document), path),
          {}};
}

bool ModuleLoader::IsLoaded(const std::string &libraryName) const {
  for (const auto &info : m_Modules)
    if (info.LibraryName == libraryName)
      return !info.Loaded.expired();
  return false;
}

} // namespace DocumentViewer
