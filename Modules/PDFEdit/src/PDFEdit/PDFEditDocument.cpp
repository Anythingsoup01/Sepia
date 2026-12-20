#include "PDFEdit/PDFEditDocument.h"

#include "DocumentCore/AnnotationFile.h"

#include <qpdf/Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAcroFormDocumentHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFWriter.hh>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

namespace PDFEdit {

using DocumentCore::PageMap;

// Undo keeps at most this many versions, and at most this many bytes of
// them; the oldest go first.
static constexpr size_t MaxUndoSteps = 50;
static constexpr size_t MaxUndoBytes = 512u * 1024u * 1024u;
// A blank page with no size to copy: US Letter, in points.
static constexpr DocumentCore::PageSize DefaultPageSize{612.0f, 792.0f};

// The pages given, without repeats or ones past the end, in order.
static std::set<uint32_t> ValidPages(const std::vector<uint32_t> &pages,
                                     uint32_t count) {
  std::set<uint32_t> valid;
  for (uint32_t page : pages)
    if (page < count)
      valid.insert(page);
  return valid;
}

std::unique_ptr<PDFEditDocument>
PDFEditDocument::Open(const std::filesystem::path &path,
                      DocumentCore::OpenError &error) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) {
    error = DocumentCore::OpenError::FileNotFound;
    return nullptr;
  }
  if (!PDF::PDFDocument::HasPDFHeader(path)) {
    error = DocumentCore::OpenError::InvalidFormat;
    return nullptr;
  }

  std::ifstream file(path, std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(file)),
                   std::istreambuf_iterator<char>());
  if (!file && !file.eof()) {
    error = DocumentCore::OpenError::Unknown;
    return nullptr;
  }
  auto bytes = std::make_shared<const std::string>(std::move(data));

  // Poppler first: it tells a password protected file from a damaged one.
  if (!PDF::PDFDocument::OpenMemory(bytes, path, error))
    return nullptr;

  std::unique_ptr<PDFEditDocument> document(new PDFEditDocument());
  document->m_Path = path;
  std::string message;
  if (!document->Load(bytes, message)) {
    error = DocumentCore::OpenError::Unsupported; // Poppler can, qpdf can't
    return nullptr;
  }
  document->m_Saved = document->m_Bytes;
  error = DocumentCore::OpenError::None;
  return document;
}

PDFEditDocument::~PDFEditDocument() = default;

bool PDFEditDocument::Load(Bytes bytes, std::string &error) {
  auto pdf = std::make_unique<QPDF>();
  pdf->setSuppressWarnings(true); // Damaged files are common; Poppler copes
  try {
    std::string name = m_Path.filename().string();
    pdf->processMemoryFile(name.c_str(), bytes->data(), bytes->size());
  } catch (const std::exception &e) {
    error = std::string("Couldn't read the PDF for editing: ") + e.what();
    return false;
  }

  DocumentCore::OpenError openError;
  auto view = PDF::PDFDocument::OpenMemory(bytes, m_Path, openError);
  if (!view) {
    error = DocumentCore::OpenErrorToString(openError);
    return false;
  }

  // The old qpdf copy reads from the old bytes, so it goes before them.
  m_Pdf = std::move(pdf);
  m_View = std::move(view);
  m_Bytes = std::move(bytes);
  return true;
}

bool PDFEditDocument::Edit(const std::function<void(QPDF &)> &edit,
                           PageMap *map, std::string &error) {
  Bytes before = m_Bytes;
  try {
    // Pages are told apart by their object numbers, which edits keep and
    // only writing renumbers, so the map is made before writing.
    std::vector<QPDFObjGen> oldPages;
    if (map)
      for (const QPDFObjectHandle &page : m_Pdf->getAllPages())
        oldPages.push_back(page.getObjGen());

    edit(*m_Pdf);

    if (map) {
      std::map<QPDFObjGen, uint32_t> newIndex;
      const std::vector<QPDFObjectHandle> &pages = m_Pdf->getAllPages();
      for (size_t i = 0; i < pages.size(); ++i)
        newIndex[pages[i].getObjGen()] = static_cast<uint32_t>(i);
      map->assign(oldPages.size(), DocumentCore::PageRemoved);
      for (size_t i = 0; i < oldPages.size(); ++i)
        if (auto it = newIndex.find(oldPages[i]); it != newIndex.end())
          (*map)[i] = it->second;
    }

    QPDFWriter writer(*m_Pdf);
    writer.setOutputMemory();
    writer.write();
    std::shared_ptr<Buffer> buffer = writer.getBufferSharedPointer();
    auto bytes = std::make_shared<const std::string>(
        reinterpret_cast<const char *>(buffer->getBuffer()), buffer->getSize());
    if (!Load(std::move(bytes), error))
      throw std::runtime_error(error);
  } catch (const std::exception &e) {
    error = e.what();
    // The qpdf copy may be half changed: start again from before.
    std::string ignored;
    Load(before, ignored);
    return false;
  }

  m_Undo.push_back(std::move(before));
  m_Redo.clear();
  TrimUndo();
  return true;
}

void PDFEditDocument::TrimUndo() {
  size_t total = 0;
  for (const Bytes &bytes : m_Undo)
    total += bytes->size();
  while (!m_Undo.empty() &&
         (m_Undo.size() > MaxUndoSteps || total > MaxUndoBytes)) {
    total -= m_Undo.front()->size();
    m_Undo.erase(m_Undo.begin());
  }
}

// ---------------------------------------------------------------------------
// Viewing

uint32_t PDFEditDocument::GetPageCount() const {
  return m_View->GetPageCount();
}

DocumentCore::PageSize PDFEditDocument::GetPageSize(uint32_t index) const {
  return m_View->GetPageSize(index);
}

bool PDFEditDocument::RenderPage(uint32_t index, float scale,
                                 DocumentCore::PageBitmap &out) {
  return m_View->RenderPage(index, scale, out);
}

bool PDFEditDocument::GetPageText(uint32_t index,
                                  std::vector<DocumentCore::TextWord> &out) {
  return m_View->GetPageText(index, out);
}

bool PDFEditDocument::LoadAnnotations(
    std::vector<DocumentCore::Annotation> &out, std::string &error) {
  return DocumentCore::AnnotationFile::Load(
      DocumentCore::AnnotationFile::For(m_Path), out, error);
}

uint32_t PDFEditDocument::GetEditFeatures() const {
  return DocumentCore::EditFeature_Highlights |
         DocumentCore::EditFeature_Notes | DocumentCore::EditFeature_Pages;
}

// ---------------------------------------------------------------------------
// Page edits

bool PDFEditDocument::DeletePages(const std::vector<uint32_t> &pages,
                                  PageMap &map, std::string &error) {
  std::set<uint32_t> doomed = ValidPages(pages, GetPageCount());
  if (doomed.empty()) {
    error = "No pages to delete";
    return false;
  }
  if (doomed.size() >= GetPageCount()) {
    error = "A document needs at least one page";
    return false;
  }
  return Edit(
      [&](QPDF &pdf) {
        QPDFPageDocumentHelper helper(pdf);
        std::vector<QPDFPageObjectHelper> all = helper.getAllPages();
        for (uint32_t page : doomed)
          helper.removePage(all[page]);
      },
      &map, error);
}

bool PDFEditDocument::RotatePages(const std::vector<uint32_t> &pages,
                                  int degrees, std::string &error) {
  std::set<uint32_t> turning = ValidPages(pages, GetPageCount());
  degrees = ((degrees % 360) + 360) % 360;
  if (degrees % 90 != 0) {
    error = "Pages can only be turned in steps of 90 degrees";
    return false;
  }
  if (turning.empty() || degrees == 0) {
    error = "No pages to rotate";
    return false;
  }
  return Edit(
      [&](QPDF &pdf) {
        QPDFPageDocumentHelper helper(pdf);
        std::vector<QPDFPageObjectHelper> all = helper.getAllPages();
        for (uint32_t page : turning)
          all[page].rotatePage(degrees, true);
      },
      nullptr, error);
}

bool PDFEditDocument::MovePages(const std::vector<uint32_t> &pages,
                                uint32_t before, PageMap &map,
                                std::string &error) {
  const uint32_t count = GetPageCount();
  std::set<uint32_t> moving = ValidPages(pages, count);
  if (moving.empty()) {
    error = "No pages to move";
    return false;
  }
  before = std::min(before, count);
  return Edit(
      [&](QPDF &pdf) {
        QPDFPageDocumentHelper helper(pdf);
        std::vector<QPDFPageObjectHelper> all = helper.getAllPages();
        // They go before the first page staying put at or after before;
        // with none, to the end.
        std::optional<uint32_t> reference;
        for (uint32_t i = before; i < count && !reference; ++i)
          if (!moving.count(i))
            reference = i;

        for (uint32_t page : moving)
          helper.removePage(all[page]);
        // Each goes just before the reference page, so they keep their order.
        for (uint32_t page : moving) {
          if (reference)
            helper.addPageAt(all[page], true, all[*reference]);
          else
            helper.addPage(all[page], false);
        }
      },
      &map, error);
}

bool PDFEditDocument::InsertBlankPages(uint32_t at, uint32_t count,
                                       DocumentCore::PageSize size,
                                       PageMap &map, std::string &error) {
  if (count == 0) {
    error = "No pages to insert";
    return false;
  }
  if (size.Width <= 0.0f || size.Height <= 0.0f)
    size = DefaultPageSize;
  const uint32_t pageCount = GetPageCount();
  at = std::min(at, pageCount);
  return Edit(
      [&](QPDF &pdf) {
        QPDFPageDocumentHelper helper(pdf);
        std::vector<QPDFPageObjectHelper> all = helper.getAllPages();
        for (uint32_t i = 0; i < count; ++i) {
          QPDFObjectHandle page = QPDFObjectHandle::newDictionary();
          page.replaceKey("/Type", QPDFObjectHandle::newName("/Page"));
          page.replaceKey("/MediaBox",
                          QPDFObjectHandle::newArray(QPDFObjectHandle::Rectangle(
                              0.0, 0.0, size.Width, size.Height)));
          page.replaceKey("/Resources", QPDFObjectHandle::newDictionary());
          page.replaceKey("/Contents", QPDFObjectHandle::newStream(&pdf, ""));
          page = pdf.makeIndirectObject(page);
          if (at < pageCount)
            helper.addPageAt(QPDFPageObjectHelper(page), true, all[at]);
          else
            helper.addPage(QPDFPageObjectHelper(page), false);
        }
      },
      &map, error);
}

bool PDFEditDocument::InsertPagesFrom(const std::filesystem::path &source,
                                      uint32_t at, PageMap &map,
                                      std::string &error) {
  // Read first, for a clearer message than one about the edit failing. It
  // must outlive the edit: pages are copied from it as the file is written.
  QPDF from;
  from.setSuppressWarnings(true);
  try {
    from.processFile(source.c_str());
  } catch (const std::exception &e) {
    error = "Couldn't read " + source.filename().string() + ": " + e.what();
    return false;
  }

  const uint32_t pageCount = GetPageCount();
  at = std::min(at, pageCount);
  return Edit(
      [&](QPDF &pdf) {
        QPDFPageDocumentHelper helper(pdf);
        std::vector<QPDFPageObjectHelper> all = helper.getAllPages();
        std::vector<QPDFPageObjectHelper> copying =
            QPDFPageDocumentHelper(from).getAllPages();
        if (copying.empty())
          throw std::runtime_error(source.filename().string() +
                                   " has no pages");

        // Form fields and links on the copied pages are tied to the other
        // file; fixCopiedAnnotations moves them over properly.
        QPDFAcroFormDocumentHelper fromForms(from);
        QPDFAcroFormDocumentHelper toForms(pdf);
        for (size_t i = 0; i < copying.size(); ++i) {
          if (at < pageCount)
            helper.addPageAt(copying[i], true, all[at]);
          else
            helper.addPage(copying[i], false);
          // The copy, not the page passed in, is what is in this file now.
          QPDFObjectHandle copy = pdf.getAllPages()[at + i];
          toForms.fixCopiedAnnotations(copy, copying[i].getObjectHandle(),
                                       fromForms);
        }
      },
      &map, error);
}

// ---------------------------------------------------------------------------
// Undo and saving

bool PDFEditDocument::Undo(std::string &error) {
  if (m_Undo.empty()) {
    error = "Nothing to undo";
    return false;
  }
  Bytes current = m_Bytes;
  if (!Load(m_Undo.back(), error))
    return false;
  m_Undo.pop_back();
  m_Redo.push_back(std::move(current));
  return true;
}

bool PDFEditDocument::Redo(std::string &error) {
  if (m_Redo.empty()) {
    error = "Nothing to redo";
    return false;
  }
  Bytes current = m_Bytes;
  if (!Load(m_Redo.back(), error))
    return false;
  m_Redo.pop_back();
  m_Undo.push_back(std::move(current));
  return true;
}

bool PDFEditDocument::Save(const std::filesystem::path &path,
                           std::string &error) {
  // A hidden temporary file in the same folder, renamed over the target, so
  // a crash or full disk never leaves half a PDF.
  std::filesystem::path temp =
      path.parent_path() / ("." + path.filename().string() + ".saving");
  {
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    file.write(m_Bytes->data(), static_cast<std::streamsize>(m_Bytes->size()));
    file.close();
    if (!file) {
      std::error_code ignored;
      std::filesystem::remove(temp, ignored);
      error = "Couldn't write " + path.string();
      return false;
    }
  }

  std::error_code ec;
  // Keep the file's permissions when saving over it.
  auto status = std::filesystem::status(path, ec);
  if (!ec && std::filesystem::exists(status))
    std::filesystem::permissions(temp, status.permissions(), ec);

  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::error_code ignored;
    std::filesystem::remove(temp, ignored);
    error = "Couldn't save " + path.string() + ": " + ec.message();
    return false;
  }

  m_Path = path;
  m_Saved = m_Bytes;
  return true;
}

bool PDFEditDocument::SaveAnnotations(
    const std::vector<DocumentCore::Annotation> &annotations,
    std::string &error) {
  // Beside the file until stage 2 writes them into the PDF.
  return DocumentCore::AnnotationFile::Save(
      DocumentCore::AnnotationFile::For(m_Path), annotations, error);
}

} // namespace PDFEdit
