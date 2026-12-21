#include "PDFEdit/PDFEditDocument.h"
#include "PDF/PDFLinks.h"
#include "PDFEdit/PDFForms.h"
#include "PDFEdit/PDFPageItems.h"
#include "PDFEdit/PDFPageText.h"
#include "PDFEdit/PDFRedact.h"
#include "PDFEdit/PDFTextLayer.h"
#include "PDFEdit/PDFTemplates.h"
#include "PDFEdit/PDFText.h"

#include "DocumentCore/Fonts.h"

#include "DocumentCore/AnnotationFile.h"

#include <qpdf/Buffer.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAcroFormDocumentHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/QPDFExc.hh>
#include <qpdf/QPDFWriter.hh>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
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

// Appends pages of from (by index, in the order given) to the end of to,
// moving their form fields and links over properly. from must outlive
// writing to: pages are copied from it as the file is written.
static void CopyPages(QPDF &to, QPDF &from,
                      const std::vector<uint32_t> &pages) {
  QPDFPageDocumentHelper helper(to);
  std::vector<QPDFPageObjectHelper> copying =
      QPDFPageDocumentHelper(from).getAllPages();
  QPDFAcroFormDocumentHelper fromForms(from);
  QPDFAcroFormDocumentHelper toForms(to);
  for (uint32_t page : pages) {
    if (page >= copying.size())
      throw std::runtime_error("That page no longer exists.");
    helper.addPage(copying[page], false);
    // The copy, not the page passed in, is what is in this file now.
    QPDFObjectHandle copy = to.getAllPages().back();
    toForms.fixCopiedAnnotations(copy, copying[page].getObjectHandle(),
                                 fromForms);
  }
}

// Writes bytes to path through a hidden temporary file in the same folder,
// renamed over it, so a crash or full disk never leaves half a file. A file
// already there keeps its permissions.
static bool WriteFile(const std::filesystem::path &path,
                      const std::string &bytes, std::string &error) {
  std::filesystem::path temp =
      path.parent_path() / ("." + path.filename().string() + ".saving");
  {
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (!file) {
      std::error_code ignored;
      std::filesystem::remove(temp, ignored);
      error = "Couldn't write " + path.string();
      return false;
    }
  }

  std::error_code ec;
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
  return true;
}

std::unique_ptr<PDFEditDocument>
PDFEditDocument::Create(const DocumentCore::NewDocument &spec,
                        DocumentCore::OpenError &error, std::string &message) {
  Bytes bytes;
  try {
    // The files combined are read before the new document, so they outlive
    // it: its pages are copied from them as it's written.
    std::vector<std::unique_ptr<QPDF>> sources;
    QPDF pdf;
    pdf.setSuppressWarnings(true);
    pdf.emptyPDF();
    if (!spec.Sources.empty()) {
      for (const std::filesystem::path &path : spec.Sources) {
        auto from = std::make_unique<QPDF>();
        from->setSuppressWarnings(true);
        const std::string name = path.filename().string();
        try {
          from->processFile(path.c_str());
        } catch (const QPDFExc &e) {
          error = e.getErrorCode() == qpdf_e_password
                      ? DocumentCore::OpenError::PasswordRequired
                      : DocumentCore::OpenError::InvalidFormat;
          message = e.getErrorCode() == qpdf_e_password
                        ? name + " is protected by a password, so it can't "
                                 "be combined."
                        : "Couldn't read " + name + ": " + e.what();
          return nullptr;
        } catch (const std::exception &e) {
          std::error_code ec;
          error = std::filesystem::exists(path, ec)
                      ? DocumentCore::OpenError::Unknown
                      : DocumentCore::OpenError::FileNotFound;
          message = error == DocumentCore::OpenError::FileNotFound
                        ? name + " is no longer there."
                        : "Couldn't read " + name + ": " + e.what();
          return nullptr;
        }
        std::vector<uint32_t> all(from->getAllPages().size());
        std::iota(all.begin(), all.end(), 0u);
        if (all.empty()) {
          error = DocumentCore::OpenError::InvalidFormat;
          message = name + " has no pages.";
          return nullptr;
        }
        CopyPages(pdf, *from, all);
        sources.push_back(std::move(from));
      }
    } else {
      Templates::Build(pdf, spec.Template, spec.Paper);
    }
    bytes = Write(pdf);
  } catch (const std::exception &e) {
    error = DocumentCore::OpenError::Unknown;
    message = std::string("Couldn't make the document: ") + e.what();
    return nullptr;
  }

  std::unique_ptr<PDFEditDocument> document(new PDFEditDocument());
  if (!document->Load(bytes, message)) {
    error = DocumentCore::OpenError::Unknown;
    return nullptr;
  }
  // The combined files' highlights and notes come too.
  document->LoadAnnotationsOnOpen(false);
  // A template starts with nothing to save, as in office suites. Files
  // combined are work that closing would lose, so they start unsaved.
  if (spec.Sources.empty())
    document->m_Saved = document->m_Bytes;
  error = DocumentCore::OpenError::None;
  return document;
}

std::unique_ptr<PDFEditDocument>
PDFEditDocument::Open(const std::filesystem::path &path,
                      DocumentCore::OpenError &error,
                      const std::string &password) {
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
  if (!PDF::PDFDocument::OpenMemory(bytes, path, error, password))
    return nullptr;

  std::unique_ptr<PDFEditDocument> document(new PDFEditDocument());
  document->m_Path = path;
  document->m_Password = password;
  std::string message;
  if (!document->Load(bytes, message)) {
    error = DocumentCore::OpenError::Unsupported; // Poppler can, qpdf can't
    return nullptr;
  }
  document->LoadAnnotationsOnOpen();
  document->m_Saved = document->m_Bytes;
  error = DocumentCore::OpenError::None;
  return document;
}

PDFEditDocument::Bytes PDFEditDocument::Write(QPDF &pdf) {
  QPDFWriter writer(pdf);
  writer.setOutputMemory();
  writer.write();
  std::shared_ptr<Buffer> buffer = writer.getBufferSharedPointer();
  return std::make_shared<const std::string>(
      reinterpret_cast<const char *>(buffer->getBuffer()), buffer->getSize());
}

void PDFEditDocument::LoadAnnotationsOnOpen(bool sidecar) {
  // Not an edit: the working copy starts without them, as if saved so.
  try {
    if (PDF::Annotations::Extract(*m_Pdf, m_Annotations, m_Sources) > 0) {
      std::string error;
      if (!Load(Write(*m_Pdf), error))
        throw std::runtime_error(error);
    }
  } catch (const std::exception &) {
    // Leave them in the PDF, drawn but not editable, rather than lose them.
    m_Annotations.clear();
    m_Sources.clear();
    std::string ignored;
    Load(m_Bytes, ignored);
  }
  FillQuotes();
  if (!sidecar)
    return;

  std::vector<DocumentCore::Annotation> fromSidecar;
  if (!DocumentCore::AnnotationFile::Load(
          DocumentCore::AnnotationFile::For(m_Path), fromSidecar,
          m_SidecarError)) {
    m_SidecarError += ". Its annotations aren't shown, and the file is kept.";
    return;
  }
  m_SidecarPending = !fromSidecar.empty();
  for (DocumentCore::Annotation &a : fromSidecar) {
    a.SourceKey = 0; // New to the PDF
    m_Annotations.push_back(std::move(a));
  }
}

void PDFEditDocument::FillQuotes() {
  std::map<uint32_t, std::vector<DocumentCore::TextWord>> text;
  for (DocumentCore::Annotation &a : m_Annotations) {
    if (!DocumentCore::IsTextMarkup(a.Type) || !a.Quote.empty())
      continue;
    auto it = text.find(a.Page);
    if (it == text.end()) {
      it = text.emplace(a.Page, std::vector<DocumentCore::TextWord>()).first;
      m_View->GetPageText(a.Page, it->second);
    }
    // Words whose middle is under the highlight.
    for (const DocumentCore::TextWord &word : it->second) {
      float x = (word.Box.X0 + word.Box.X1) * 0.5f;
      float y = (word.Box.Y0 + word.Box.Y1) * 0.5f;
      bool under = std::any_of(
          a.Rects.begin(), a.Rects.end(),
          [&](const DocumentCore::Rect &r) { return r.Contains(x, y); });
      if (under)
        a.Quote += (a.Quote.empty() ? "" : " ") + word.Text;
    }
  }
}

PDFEditDocument::~PDFEditDocument() = default;

bool PDFEditDocument::Load(Bytes bytes, std::string &error) {
  auto pdf = std::make_unique<QPDF>();
  pdf->setSuppressWarnings(true); // Damaged files are common; Poppler copes
  try {
    std::string name = m_Path.filename().string();
    pdf->processMemoryFile(name.c_str(), bytes->data(), bytes->size(),
                           m_Password.empty() ? nullptr : m_Password.c_str());
  } catch (const std::exception &e) {
    error = std::string("Couldn't read the PDF for editing: ") + e.what();
    return false;
  }

  DocumentCore::OpenError openError;
  auto view = PDF::PDFDocument::OpenMemory(bytes, m_Path, openError, m_Password);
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

    if (!Load(Write(*m_Pdf), error))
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

// From the working copy, which always matches the pages shown.
bool PDFEditDocument::GetLinks(std::vector<DocumentCore::PageLink> &out) {
  try {
    PDF::Links::ReadLinks(*m_Pdf, out);
  } catch (const std::exception &) {
    out.clear();
  }
  return true;
}

bool PDFEditDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  try {
    PDF::Links::ReadOutline(*m_Pdf, out);
  } catch (const std::exception &) {
    out.clear();
  }
  return true;
}

bool PDFEditDocument::LoadAnnotations(
    std::vector<DocumentCore::Annotation> &out, std::string &error) {
  out = m_Annotations;
  // A sidecar that couldn't be read is a warning: the PDF's own are here.
  error = m_SidecarError;
  return true;
}

uint32_t PDFEditDocument::GetEditFeatures() const {
  return DocumentCore::EditFeature_Highlights |
         DocumentCore::EditFeature_Notes | DocumentCore::EditFeature_Pages |
         DocumentCore::EditFeature_Forms | DocumentCore::EditFeature_PageItems |
         DocumentCore::EditFeature_PageText | DocumentCore::EditFeature_Markup |
         DocumentCore::EditFeature_Shapes | DocumentCore::EditFeature_Redaction |
         DocumentCore::EditFeature_TextLayer;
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

void PDFEditDocument::GetForm(std::vector<DocumentCore::FormField> &fields,
                              std::vector<DocumentCore::FormWidget> &widgets) {
  try {
    Forms::Read(*m_Pdf, fields, widgets);
  } catch (const std::exception &) {
    // A broken form: shown as Poppler draws it, but not fillable.
    fields.clear();
    widgets.clear();
  }
}

bool PDFEditDocument::SetFieldValue(uint32_t field, const std::string &value,
                                    std::string &error) {
  return Edit([&](QPDF &pdf) { Forms::SetValue(pdf, field, value); }, nullptr,
              error);
}

void PDFEditDocument::GetPageItems(std::vector<DocumentCore::PageItem> &items) {
  try {
    PageItems::List(*m_Pdf, items);
  } catch (const std::exception &) {
    items.clear();
  }
}

bool PDFEditDocument::AddText(const DocumentCore::PageItem &item,
                              std::string &error) {
  return Edit([&](QPDF &pdf) { PageItems::AddText(pdf, item); }, nullptr,
              error);
}

bool PDFEditDocument::AddImage(uint32_t page, float x, float y,
                               const std::filesystem::path &file, float width,
                               std::string &error) {
  // Read before the edit, so a missing file is a plain error.
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    error = "Couldn't open " + file.filename().string() + ".";
    return false;
  }
  std::string bytes((std::istreambuf_iterator<char>(in)),
                    std::istreambuf_iterator<char>());
  return Edit(
      [&](QPDF &pdf) { PageItems::AddImage(pdf, page, x, y, bytes, width); },
      nullptr, error);
}

bool PDFEditDocument::ApplyRedactions(
    const std::vector<DocumentCore::Redaction> &redactions, uint32_t color,
    std::string &error) {
  return Edit([&](QPDF &pdf) { Redact::Apply(pdf, redactions, color); },
              nullptr, error);
}

bool PDFEditDocument::AddTextLayers(
    const std::vector<DocumentCore::PageWords> &pages, std::string &error) {
  return Edit([&](QPDF &pdf) { TextLayer::Add(pdf, pages); }, nullptr, error);
}

bool PDFEditDocument::UpdatePageItem(uint32_t index,
                                     const DocumentCore::PageItem &item,
                                     std::string &error) {
  return Edit([&](QPDF &pdf) { PageItems::Update(pdf, index, item); },
              nullptr, error);
}

bool PDFEditDocument::ConvertPageText(
    uint32_t page, const std::vector<DocumentCore::Rect> &words,
    const std::string &text, DocumentCore::TextAlign align, uint32_t &index,
    std::string &error) {
  if (words.empty()) {
    error = "There's no text there.";
    return false;
  }
  bool ok = Edit(
      [&](QPDF &pdf) {
        PageText::Removed removed = PageText::Remove(pdf, page, words);
        if (removed.Glyphs == 0)
          throw std::runtime_error(
              "This text can't be edited: it isn't part of the page's own "
              "text (it may be inside a drawing or a picture).");

        DocumentCore::PageItem item;
        item.Type = DocumentCore::PageItemType::Text;
        item.Page = page;
        item.Text = text;
        std::string family;
        bool bold = false, italic = false;
        PageText::DescribeFont(removed.Font, family, bold, italic);
        DocumentCore::Fonts::FontFile file;
        item.Style.Font = DocumentCore::Fonts::Find(family, bold, italic, file)
                              ? file.Family
                              : family;
        item.Style.Bold = bold;
        item.Style.Italic = italic;
        item.Style.Size =
            static_cast<float>(std::round(removed.Size * 10.0) / 10.0);
        item.Style.Color = removed.Color;
        item.Style.Align = align;

        // The first line's baseline where the text's was, and the box as
        // wide as the text: left aligned, with room for a wider font;
        // otherwise exactly, so its edges stay where they were.
        DocumentCore::Rect bounds = words.front();
        for (const DocumentCore::Rect &w : words) {
          bounds.X0 = std::min(bounds.X0, w.X0);
          bounds.X1 = std::max(bounds.X1, w.X1);
        }
        const float pad = static_cast<float>(PageItems::TextPadding);
        const float ascent = static_cast<float>(Text::Ascent(item.Style));
        item.Box.X0 = std::min(bounds.X0, removed.BaselineX) - pad;
        item.Box.Y0 = removed.BaselineY - ascent - pad;
        item.Box.X1 = bounds.X1 + pad;
        if (align == DocumentCore::TextAlign::Left)
          item.Box.X1 += item.Style.Size * 0.5f;
        item.Box.Y1 = item.Box.Y0 + 1.0f; // Grows to fit
        PageItems::AddText(pdf, item);
      },
      nullptr, error);
  if (!ok)
    return false;
  // It went last on its page.
  std::vector<DocumentCore::PageItem> items;
  GetPageItems(items);
  for (uint32_t i = 0; i < items.size(); ++i)
    if (items[i].Page == page)
      index = i;
  return true;
}

bool PDFEditDocument::RemovePageItem(uint32_t index, std::string &error) {
  return Edit([&](QPDF &pdf) { PageItems::Remove(pdf, index); }, nullptr,
              error);
}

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

PDFEditDocument::Bytes PDFEditDocument::WithAnnotations(
    const std::vector<DocumentCore::Annotation> &annotations) {
  // A copy made for writing: the working copy stays without them, as the
  // viewer draws them.
  QPDF pdf;
  pdf.setSuppressWarnings(true);
  std::string name = m_Path.empty() ? "untitled.pdf" : m_Path.filename().string();
  pdf.processMemoryFile(name.c_str(), m_Bytes->data(), m_Bytes->size(),
                        m_Password.empty() ? nullptr : m_Password.c_str());
  PDF::Annotations::Write(pdf, annotations, m_Sources);
  return Write(pdf);
}

bool PDFEditDocument::ExtractPages(
    const std::vector<DocumentCore::PageGroup> &groups,
    const std::vector<DocumentCore::Annotation> &annotations,
    std::string &error) {
  if (groups.empty()) {
    error = "No pages to extract";
    return false;
  }
  const uint32_t count = GetPageCount();
  for (const DocumentCore::PageGroup &group : groups) {
    if (group.Pages.empty() || group.Path.empty()) {
      error = "No pages to extract";
      return false;
    }
    for (uint32_t page : group.Pages)
      if (page >= count) {
        error = "That page no longer exists.";
        return false;
      }
  }

  try {
    // Read once, with the annotations in, and copied from for each file.
    Bytes withAnnotations = WithAnnotations(annotations);
    QPDF source;
    source.setSuppressWarnings(true);
    source.processMemoryFile("source.pdf", withAnnotations->data(),
                             withAnnotations->size(),
                             m_Password.empty() ? nullptr : m_Password.c_str());
    for (const DocumentCore::PageGroup &group : groups) {
      QPDF pdf;
      pdf.setSuppressWarnings(true);
      pdf.emptyPDF();
      CopyPages(pdf, source, group.Pages);
      QPDFWriter writer(pdf);
      writer.setOutputMemory();
      // Pages from a protected document stay protected, with the same
      // password.
      if (!m_Password.empty())
        writer.copyEncryptionParameters(source);
      writer.write();
      std::shared_ptr<Buffer> buffer = writer.getBufferSharedPointer();
      std::string bytes(reinterpret_cast<const char *>(buffer->getBuffer()),
                        buffer->getSize());
      if (!WriteFile(group.Path, bytes, error))
        return false;
    }
  } catch (const std::exception &e) {
    error = std::string("Couldn't extract the pages: ") + e.what();
    return false;
  }
  return true;
}

bool PDFEditDocument::SaveCopy(
    const std::filesystem::path &path,
    const std::vector<DocumentCore::Annotation> &annotations,
    std::string &error) {
  Bytes bytes;
  try {
    bytes = WithAnnotations(annotations);
  } catch (const std::exception &e) {
    error = std::string("Couldn't write the annotations: ") + e.what();
    return false;
  }
  return WriteFile(path, *bytes, error);
}

bool PDFEditDocument::Save(
    const std::filesystem::path &path,
    const std::vector<DocumentCore::Annotation> &annotations,
    std::string &error) {
  Bytes bytes;
  try {
    bytes = WithAnnotations(annotations);
  } catch (const std::exception &e) {
    error = std::string("Couldn't write the annotations: ") + e.what();
    return false;
  }
  if (!WriteFile(path, *bytes, error))
    return false;

  // The file now holds every annotation, so a sidecar beside it would draw
  // them twice in view mode. One that couldn't be read is kept, unless this
  // is a copy elsewhere.
  bool sameFile = path == m_Path;
  if (!sameFile || m_SidecarError.empty()) {
    std::error_code ignored;
    std::filesystem::remove(DocumentCore::AnnotationFile::For(path), ignored);
  }
  m_SidecarPending = false;
  m_Path = path;
  m_Saved = m_Bytes;
  return true;
}

} // namespace PDFEdit
