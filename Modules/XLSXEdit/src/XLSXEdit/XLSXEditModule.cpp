#include "XLSXEdit/XLSXEditDocument.h"
#include "XLSXEdit/BookWriter.h"
#include "XLSXEdit/XLSXTemplates.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <map>
#include <set>

namespace XLSXEdit {

using DocumentCore::OpenError;

std::unique_ptr<XLSXEditDocument> XLSXEditDocument::Open(const std::filesystem::path &path,
                                                         OpenError &error, std::string &message) {
  std::unique_ptr<XLSXEditDocument> doc(new XLSXEditDocument());
  doc->m_Book = XLSX::XLSXDocument::Open(path, error, message);
  if (!doc->m_Book)
    return nullptr;
  doc->m_Cells = std::make_unique<CellEdit>(*doc->m_Book);
  doc->m_Path = path;
  return doc;
}

std::unique_ptr<XLSXEditDocument> XLSXEditDocument::Create(const DocumentCore::NewDocument &spec,
                                                           OpenError &error,
                                                           std::string &message) {
  if (!spec.Sources.empty()) {
    error = OpenError::Unsupported;
    message = "Workbooks can't be combined yet";
    return nullptr;
  }
  const std::string bytes = Templates::Build(spec.Template, spec.Paper);
  // Written to a file of its own and opened as any workbook is. The
  // file goes straight away: what reads it keeps it open.
  std::error_code ec;
  std::string name =
      (std::filesystem::temp_directory_path(ec) / "sepia-new-XXXXXX.xlsx").string();
  const int fd = mkstemps(name.data(), 5);
  if (fd < 0) {
    error = OpenError::Unknown;
    message = "A new workbook couldn't be made: there's nowhere to write it";
    return nullptr;
  }
  const bool written =
      write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
  close(fd);
  std::unique_ptr<XLSXEditDocument> doc;
  if (written)
    doc = Open(name, error, message);
  std::filesystem::remove(name, ec);
  if (!doc) {
    if (error == OpenError::None)
      error = OpenError::Unknown;
    if (message.empty())
      message = "A new workbook couldn't be made";
    return nullptr;
  }
  doc->m_Path.clear();
  return doc;
}

bool XLSXEditDocument::Write(const std::filesystem::path &path, std::string &error) const {
  DocumentCore::ZipWriter zip;
  // The file it came from is kept open: a new workbook's is gone from
  // the disk straight away, and saving over it still reads the one that
  // was opened. (Changed parts stay in memory after saving, so undo can go
  // back past it.)
  const DOCX::Package &package = m_Book->Book().Package;
  ChangedParts changed;
  if (!ChangesOf(*m_Cells, path, changed, error))
    return false;
  // (Names are the same whatever their capitals.)
  auto low = [](std::string name) {
    for (char &c : name)
      c = g_ascii_tolower(c);
    return name;
  };
  std::map<std::string, std::string> names;
  for (const auto &[name, part] : changed.Parts)
    names[low(name)] = name;
  std::set<std::string> gone;
  for (const std::string &name : changed.Gone)
    gone.insert(low(name));
  for (const std::string &name : package.Files().Names()) {
    if (gone.count(low(name)))
      continue;
    const auto known = names.find(low(name));
    if (const auto part = known == names.end() ? changed.Parts.end() : changed.Parts.find(known->second); part != changed.Parts.end()) {
      zip.Add(name, part->second);
      changed.Parts.erase(part);
      continue;
    }
    DocumentCore::ZipRaw raw;
    if (!package.Files().Raw(name, raw)) {
      error = "Part of the workbook couldn't be read: " + name;
      return false;
    }
    zip.AddRaw(name, raw);
  }
  for (const auto &[name, part] : changed.Parts) // New ones
    zip.Add(name, part);
  std::string bytes;
  if (!zip.Finish(bytes)) {
    error = "The workbook is too big to save";
    return false;
  }
  std::filesystem::path temporary = path;
  temporary += ".sepia-saving";
  const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) {
    error = "Couldn't write " + path.string();
    return false;
  }
  size_t done = 0;
  while (done < bytes.size()) {
    const ssize_t n = ::write(fd, bytes.data() + done, bytes.size() - done);
    if (n <= 0)
      break;
    done += static_cast<size_t>(n);
  }
  const bool ok = done == bytes.size() && fsync(fd) == 0;
  close(fd);
  std::error_code ec;
  if (ok)
    std::filesystem::rename(temporary, path, ec);
  if (!ok || ec) {
    std::filesystem::remove(temporary, ec);
    error = "Couldn't write " + path.string();
    return false;
  }
  return true;
}

DocumentCore::OpenResult XLSXEditModule::Open(const std::filesystem::path &path,
                                              const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document = XLSXEditDocument::Open(path, result.Error, result.Message);
  if (!result.Document && result.Error == OpenError::None)
    result.Error = OpenError::Unknown;
  return result;
}

std::vector<DocumentCore::DocumentTemplate> XLSXEditModule::GetTemplates() const {
  return Templates::List();
}

DocumentCore::OpenResult XLSXEditModule::Create(const DocumentCore::NewDocument &spec) {
  DocumentCore::OpenResult result;
  result.Document = XLSXEditDocument::Create(spec, result.Error, result.Message);
  return result;
}

} // namespace XLSXEdit

// The same entry points as a view module, found by the app with dlsym.
// Everything else in this library is hidden (-fvisibility=hidden).

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new XLSXEdit::XLSXEditModule();
}

DOCUMENT_MODULE_EXPORT void DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
