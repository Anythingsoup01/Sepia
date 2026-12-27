#include "PPTXEdit/PPTXEditDocument.h"
#include "PPTXEdit/PPTXTemplates.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <set>

namespace PPTXEdit {

using DocumentCore::OpenError;

std::unique_ptr<PPTXEditDocument> PPTXEditDocument::Open(const std::filesystem::path &path,
                                                         OpenError &error, std::string &message) {
  std::unique_ptr<PPTXEditDocument> doc(new PPTXEditDocument());
  doc->m_Slides = PPTX::PPTXDocument::Open(path, error, message);
  if (!doc->m_Slides)
    return nullptr;
  doc->m_Text = std::make_unique<SlideText>(*doc->m_Slides);
  doc->m_Deck = std::make_unique<SlideDeck>(*doc->m_Slides, *doc->m_Text);
  doc->m_Shapes = std::make_unique<SlideShapes>(*doc->m_Slides, *doc->m_Text, *doc->m_Deck);
  doc->m_Path = path;
  return doc;
}

std::unique_ptr<PPTXEditDocument> PPTXEditDocument::Create(const DocumentCore::NewDocument &spec,
                                                           OpenError &error,
                                                           std::string &message) {
  if (!spec.Sources.empty()) {
    error = OpenError::Unsupported;
    message = "Presentations can't be combined yet";
    return nullptr;
  }
  const std::string bytes = Templates::Build(spec.Template);
  // Written to a file of its own and opened as any presentation is. The
  // file goes straight away: what reads it keeps it open.
  std::error_code ec;
  std::string name =
      (std::filesystem::temp_directory_path(ec) / "sepia-new-XXXXXX.pptx").string();
  const int fd = mkstemps(name.data(), 5);
  if (fd < 0) {
    error = OpenError::Unknown;
    message = "A new presentation couldn't be made: there's nowhere to write it";
    return nullptr;
  }
  const bool written =
      write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
  close(fd);
  std::unique_ptr<PPTXEditDocument> doc;
  if (written)
    doc = Open(name, error, message);
  std::filesystem::remove(name, ec);
  if (!doc) {
    if (error == OpenError::None)
      error = OpenError::Unknown;
    if (message.empty())
      message = "A new presentation couldn't be made";
    return nullptr;
  }
  doc->m_Path.clear();
  return doc;
}

bool PPTXEditDocument::ExtractPages(const std::vector<DocumentCore::PageGroup> &groups,
                                    const std::vector<DocumentCore::Annotation> &annotations,
                                    std::string &error) {
  (void)annotations;
  for (const DocumentCore::PageGroup &group : groups) {
    // The presentation with only those slides, for as long as it takes to
    // write it.
    SlideText::Parts parts;
    if (!m_Deck->Only(group.Pages, parts, error))
      return false;
    m_Text->Exchange(parts);
    const bool written = Write(group.Path, error);
    m_Text->Exchange(parts);
    if (!written)
      return false;
  }
  return true;
}

bool PPTXEditDocument::Write(const std::filesystem::path &path, std::string &error) const {
  DocumentCore::ZipWriter zip;
  // The file it came from is kept open: a new presentation's is gone from
  // the disk straight away, and saving over it still reads the one that
  // was opened. (Changed parts stay in memory after saving, so undo can go
  // back past it.)
  const DOCX::Package &package = m_Slides->Parts();
  // What only deleted slides used goes with them, and what new slides
  // brought is added.
  std::set<std::string> gone, added;
  m_Deck->Changed(gone, added);
  for (const std::string &name : package.Files().Names()) {
    if (gone.count(name))
      continue;
    if (name == "[Content_Types].xml" && (!gone.empty() || !added.empty())) {
      zip.Add(name, m_Deck->ContentTypes(gone, added));
      continue;
    }
    if (auto changed = package.Added().find(name); changed != package.Added().end()) {
      zip.Add(name, changed->second);
      continue;
    }
    DocumentCore::ZipRaw raw;
    if (!package.Files().Raw(name, raw)) {
      error = "Part of the presentation couldn't be read: " + name;
      return false;
    }
    zip.AddRaw(name, raw);
  }
  for (const std::string &name : added)
    zip.Add(name, package.Added().at(name));
  std::string bytes;
  if (!zip.Finish(bytes)) {
    error = "The presentation is too big to save";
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

DocumentCore::OpenResult PPTXEditModule::Open(const std::filesystem::path &path,
                                              const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document = PPTXEditDocument::Open(path, result.Error, result.Message);
  if (!result.Document && result.Error == OpenError::None)
    result.Error = OpenError::Unknown;
  return result;
}

std::vector<DocumentCore::DocumentTemplate> PPTXEditModule::GetTemplates() const {
  return Templates::List();
}

DocumentCore::OpenResult PPTXEditModule::Create(const DocumentCore::NewDocument &spec) {
  DocumentCore::OpenResult result;
  result.Document = PPTXEditDocument::Create(spec, result.Error, result.Message);
  return result;
}

} // namespace PPTXEdit

// The same entry points as a view module, found by the app with dlsym.
// Everything else in this library is hidden (-fvisibility=hidden).

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new PPTXEdit::PPTXEditModule();
}

DOCUMENT_MODULE_EXPORT void DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
