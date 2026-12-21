#include "PDF/PDFDocument.h"
#include "PDF/PDFAnnotations.h"
#include "PDF/PDFLinks.h"

#include "DocumentCore/AnnotationFile.h"

#include <poppler/cpp/poppler-document.h>
#include <poppler/cpp/poppler-image.h>
#include <poppler/cpp/poppler-page-renderer.h>
#include <poppler/cpp/poppler-page.h>

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFWriter.hh>

#include <array>
#include <fstream>
#include <string_view>
#include <utility>

namespace PDF {

// The size the page is shown at: its crop box, turned by its /Rotate entry.
// page_rect gives the box before rotation, while render_page applies it, so
// sideways pages swap width and height here to match the rendered image.
static DocumentCore::PageSize GetDisplaySize(const poppler::page &page) {
  poppler::rectf box = page.page_rect(poppler::crop_box);
  DocumentCore::PageSize size{static_cast<float>(box.width()),
                              static_cast<float>(box.height())};

  switch (page.orientation()) {
  case poppler::page::landscape: // 90 degrees
  case poppler::page::seascape:  // 270 degrees
    std::swap(size.Width, size.Height);
    break;
  default:
    break;
  }
  return size;
}

// The PDF spec says a file starts with "%PDF-", but readers accept it
// anywhere in the first 1024 bytes, since some files have junk before it.
static constexpr size_t HeaderSearchBytes = 1024;
static constexpr std::string_view HeaderMagic = "%PDF-";

bool PDFDocument::HasPDFHeader(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return false;

  std::array<char, HeaderSearchBytes> buffer{};
  file.read(buffer.data(), buffer.size());
  std::string_view head(buffer.data(), static_cast<size_t>(file.gcount()));
  return head.find(HeaderMagic) != std::string_view::npos;
}

// Checks a document Poppler loaded; null if it can't be shown.
static std::unique_ptr<poppler::document>
CheckLoaded(std::unique_ptr<poppler::document> doc,
            DocumentCore::OpenError &error) {
  // Poppler gives no reason when loading fails. The data has a PDF header,
  // so the likeliest cause is a damaged file.
  if (!doc) {
    error = DocumentCore::OpenError::InvalidFormat;
    return nullptr;
  }
  if (doc->is_locked()) {
    error = DocumentCore::OpenError::PasswordRequired;
    return nullptr;
  }
  if (doc->pages() <= 0) {
    error = DocumentCore::OpenError::InvalidFormat;
    return nullptr;
  }
  error = DocumentCore::OpenError::None;
  return doc;
}

std::unique_ptr<PDFDocument>
PDFDocument::OpenMemory(std::shared_ptr<const std::string> data,
                        const std::filesystem::path &path,
                        DocumentCore::OpenError &error,
                        const std::string &password) {
  std::string_view head(*data);
  if (head.substr(0, HeaderSearchBytes).find(HeaderMagic) ==
      std::string_view::npos) {
    error = DocumentCore::OpenError::InvalidFormat;
    return nullptr;
  }
  // Poppler doesn't copy raw data, so the document keeps data alive.
  // Poppler tries the password as the owner's and as the user's.
  std::unique_ptr<poppler::document> doc(poppler::document::load_from_raw_data(
      data->data(), static_cast<int>(data->size()), password, password));
  doc = CheckLoaded(std::move(doc), error);
  if (!doc)
    return nullptr;
  auto document = std::make_unique<PDFDocument>(doc.release(), path, data);
  document->m_Bytes = std::move(data);
  document->m_Password = password;
  return document;
}

std::unique_ptr<PDFDocument>
PDFDocument::Open(const std::filesystem::path &path,
                  DocumentCore::OpenError &error, const std::string &password) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) {
    error = DocumentCore::OpenError::FileNotFound;
    return nullptr;
  }
  if (!HasPDFHeader(path)) {
    error = DocumentCore::OpenError::InvalidFormat;
    return nullptr;
  }

  std::unique_ptr<poppler::document> doc(
      poppler::document::load_from_file(path.string(), password, password));
  doc = CheckLoaded(std::move(doc), error);
  if (!doc)
    return nullptr;

  // Highlights and notes in the file are drawn by the viewer, not Poppler,
  // so it can show what they say and hide them: they're read out, and the
  // pages shown from a copy without them. A file without any is shown
  // straight from disk, as before.
  std::vector<DocumentCore::Annotation> annotations;
  if (auto copy = TakeAnnotations(path, password, annotations)) {
    // The copy is written without the encryption: it's only in memory.
    DocumentCore::OpenError copyError;
    if (auto document = OpenMemory(std::move(copy), path, copyError)) {
      document->m_FileAnnotations = std::move(annotations);
      error = DocumentCore::OpenError::None;
      return document;
    }
  }
  auto document = std::make_unique<PDFDocument>(doc.release(), path);
  document->m_Password = password;
  return document;
}

std::shared_ptr<const std::string>
PDFDocument::TakeAnnotations(const std::filesystem::path &path,
                             const std::string &password,
                             std::vector<DocumentCore::Annotation> &out) {
  try {
    // qpdf reads objects as they're asked for, so looking costs the pages'
    // annotation lists, not the file.
    QPDF pdf;
    pdf.setSuppressWarnings(true);
    pdf.processFile(path.string().c_str(),
                    password.empty() ? nullptr : password.c_str());
    std::vector<Annotations::Source> sources;
    if (Annotations::Extract(pdf, out, sources) == 0)
      return nullptr;
    for (DocumentCore::Annotation &a : out)
      a.SourceKey = 0; // Means nothing outside the edit module
    QPDFWriter writer(pdf);
    writer.setOutputMemory();
    writer.setPreserveEncryption(false);
    writer.write();
    std::shared_ptr<Buffer> buffer = writer.getBufferSharedPointer();
    return std::make_shared<const std::string>(
        reinterpret_cast<const char *>(buffer->getBuffer()), buffer->getSize());
  } catch (const std::exception &) {
    // Poppler can read it, qpdf can't: Poppler draws them, as before.
    out.clear();
    return nullptr;
  }
}

PDFDocument::PDFDocument(poppler::document *doc, std::filesystem::path path,
                         std::shared_ptr<const void> keepAlive)
    : m_KeepAlive(std::move(keepAlive)), m_Document(doc),
      m_Path(std::move(path)) {
  int count = m_Document->pages();
  m_PageSizes.resize(count > 0 ? count : 0);

  for (int i = 0; i < count; ++i) {
    std::unique_ptr<poppler::page> page(m_Document->create_page(i));
    if (page)
      m_PageSizes[i] = GetDisplaySize(*page);
  }
}

PDFDocument::~PDFDocument() = default;

uint32_t PDFDocument::GetPageCount() const {
  return static_cast<uint32_t>(m_PageSizes.size());
}

DocumentCore::PageSize PDFDocument::GetPageSize(uint32_t index) const {
  if (index >= m_PageSizes.size())
    return {};
  return m_PageSizes[index];
}

bool PDFDocument::RenderPage(uint32_t index, float scale,
                             DocumentCore::PageBitmap &out) {
  out.Reset();
  if (index >= m_PageSizes.size() || scale <= 0.0f)
    return false;

  std::unique_ptr<poppler::page> page(
      m_Document->create_page(static_cast<int>(index)));
  if (!page)
    return false;

  poppler::page_renderer renderer;
  renderer.set_render_hint(poppler::page_renderer::antialiasing);
  renderer.set_render_hint(poppler::page_renderer::text_antialiasing);
  renderer.set_image_format(poppler::image::format_argb32);
  renderer.set_paper_color(0xFFFFFFFF); // Opaque white

  // Poppler measures resolution in DPI; scale 1.0 is 72 DPI (1 pixel/point).
  double dpi = 72.0 * scale;
  poppler::image image = renderer.render_page(page.get(), dpi, dpi);
  if (!image.is_valid() || image.width() <= 0 || image.height() <= 0)
    return false;

  // format_argb32 stores each pixel as a native endian 32 bit 0xAARRGGBB,
  // which is B, G, R, A in memory on little endian machines. Ferret wants
  // R, G, B, A. Rows can be padded, so step by bytes_per_row.
  uint32_t width = static_cast<uint32_t>(image.width());
  uint32_t height = static_cast<uint32_t>(image.height());
  out.Allocate(width, height);

  const auto *src = reinterpret_cast<const uint8_t *>(image.const_data());
  const size_t srcStride = static_cast<size_t>(image.bytes_per_row());
  uint8_t *dst = out.Pixels.data();

  for (uint32_t y = 0; y < height; ++y) {
    const uint32_t *row =
        reinterpret_cast<const uint32_t *>(src + y * srcStride);
    for (uint32_t x = 0; x < width; ++x) {
      uint32_t argb = row[x];
      *dst++ = static_cast<uint8_t>(argb >> 16); // R
      *dst++ = static_cast<uint8_t>(argb >> 8);  // G
      *dst++ = static_cast<uint8_t>(argb);       // B
      *dst++ = static_cast<uint8_t>(argb >> 24); // A
    }
  }
  return true;
}

bool PDFDocument::GetPageText(uint32_t index,
                              std::vector<DocumentCore::TextWord> &out) {
  out.clear();
  if (index >= m_PageSizes.size())
    return false;

  std::unique_ptr<poppler::page> page(
      m_Document->create_page(static_cast<int>(index)));
  if (!page)
    return false;

  // text_list lays the page out at 72 DPI with its rotation applied, from the
  // crop box's top left: the same points and orientation render_page uses.
  std::vector<poppler::text_box> boxes = page->text_list();
  out.reserve(boxes.size());
  for (const poppler::text_box &box : boxes) {
    poppler::rectf r = box.bbox();
    DocumentCore::TextWord word;
    word.Box = {static_cast<float>(r.left()), static_cast<float>(r.top()),
                static_cast<float>(r.right()), static_cast<float>(r.bottom())};
    if (word.Box.Width() <= 0.0f || word.Box.Height() <= 0.0f)
      continue;

    poppler::byte_array utf8 = box.text().to_utf8();
    while (!utf8.empty() && utf8.back() == '\0')
      utf8.pop_back();
    word.Text.assign(utf8.begin(), utf8.end());
    word.SpaceAfter = box.has_space_after();
    out.push_back(std::move(word));
  }
  return true;
}

void PDFDocument::ReadNavigation() {
  if (std::exchange(m_NavigationRead, true))
    return;
  try {
    QPDF pdf;
    pdf.setSuppressWarnings(true);
    const char *password = m_Password.empty() ? nullptr : m_Password.c_str();
    if (m_Bytes)
      pdf.processMemoryFile(m_Path.filename().string().c_str(),
                            m_Bytes->data(), m_Bytes->size(), password);
    else
      pdf.processFile(m_Path.string().c_str(), password);
    Links::ReadLinks(pdf, m_Links);
    Links::ReadOutline(pdf, m_Outline);
  } catch (const std::exception &) {
    // Poppler can show it, qpdf can't read it: no links or contents.
    m_Links.clear();
    m_Outline.clear();
  }
}

bool PDFDocument::GetLinks(std::vector<DocumentCore::PageLink> &out) {
  ReadNavigation();
  out = m_Links;
  return true;
}

bool PDFDocument::GetOutline(std::vector<DocumentCore::OutlineItem> &out) {
  ReadNavigation();
  out = m_Outline;
  return true;
}

bool PDFDocument::LoadAnnotations(std::vector<DocumentCore::Annotation> &out,
                                  std::string &error) {
  // Those in the file, then any kept beside it.
  std::vector<DocumentCore::Annotation> sidecar;
  bool loaded = DocumentCore::AnnotationFile::Load(
      DocumentCore::AnnotationFile::For(m_Path), sidecar, error);
  out = m_FileAnnotations;
  out.insert(out.end(), sidecar.begin(), sidecar.end());
  return loaded;
}

} // namespace PDF
