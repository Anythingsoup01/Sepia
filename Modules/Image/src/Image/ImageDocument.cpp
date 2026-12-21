#include "Image/ImageDocument.h"

#include <cairo.h>
#include <libheif/heif.h>
#include <librsvg/rsvg.h>
#include <tiffio.h>
#include <webp/decode.h>
#include <webp/demux.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_LINEAR
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace Image {

using DocumentCore::OpenError;

// Points per pixel: 96 pixels to the inch.
static constexpr float PointsPerPixel = 72.0f / 96.0f;
// Bigger pictures aren't opened: decoding one would take gigabytes.
static constexpr uint64_t MaxPixels = 400'000'000ull;
// Pages decoded and kept, so zooming doesn't decode again.
static constexpr size_t KeepPages = 2;
// The size an SVG without one of its own is shown at.
static constexpr double DefaultSvgSize = 512.0;

// ---------------------------------------------------------------------------
// TIFF from memory

namespace {
struct MemoryFile {
  const std::string *Bytes = nullptr;
  toff_t At = 0;
};

tsize_t TiffRead(thandle_t h, tdata_t buffer, tsize_t size) {
  auto *f = static_cast<MemoryFile *>(h);
  const toff_t left = f->Bytes->size() > f->At ? f->Bytes->size() - f->At : 0;
  const tsize_t n = static_cast<tsize_t>(std::min<toff_t>(left, size));
  std::memcpy(buffer, f->Bytes->data() + f->At, n);
  f->At += n;
  return n;
}
tsize_t TiffWrite(thandle_t, tdata_t, tsize_t) { return 0; }
toff_t TiffSeek(thandle_t h, toff_t offset, int whence) {
  auto *f = static_cast<MemoryFile *>(h);
  const toff_t size = f->Bytes->size();
  toff_t to = whence == SEEK_SET   ? offset
              : whence == SEEK_CUR ? f->At + offset
                                   : size + offset;
  f->At = to;
  return to;
}
int TiffClose(thandle_t) { return 0; }
toff_t TiffSize(thandle_t h) { return static_cast<MemoryFile *>(h)->Bytes->size(); }
int TiffMap(thandle_t, tdata_t *, toff_t *) { return 0; }
void TiffUnmap(thandle_t, tdata_t, toff_t) {}

// libtiff's messages go nowhere: problems come back as errors.
void TiffQuiet(const char *, const char *, va_list) {}

struct Tiff {
  MemoryFile File;
  TIFF *Handle = nullptr;
  explicit Tiff(const std::string &bytes) {
    File.Bytes = &bytes;
    TIFFSetErrorHandler(TiffQuiet);
    TIFFSetWarningHandler(TiffQuiet);
    Handle = TIFFClientOpen("picture", "rm", &File, TiffRead, TiffWrite,
                            TiffSeek, TiffClose, TiffSize, TiffMap, TiffUnmap);
  }
  ~Tiff() {
    if (Handle)
      TIFFClose(Handle);
  }
};
} // namespace

// ---------------------------------------------------------------------------

static bool ReadFile(const std::filesystem::path &path, std::string &out) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

std::unique_ptr<ImageDocument>
ImageDocument::Open(const std::filesystem::path &path, OpenError &error,
                    std::string &message) {
  std::unique_ptr<ImageDocument> doc(new ImageDocument());
  if (!ReadFile(path, doc->m_Bytes)) {
    error = OpenError::FileNotFound;
    return nullptr;
  }
  const std::string &bytes = doc->m_Bytes;
  doc->m_Kind = Sniff(bytes);
  // TGA has no magic number: stb knows it by its header.
  if (doc->m_Kind == Kind::Unknown) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (ext == ".tga")
      doc->m_Kind = Kind::Stb;
  }

  auto add = [&](uint64_t w, uint64_t h) {
    if (w == 0 || h == 0 || w * h > MaxPixels)
      return false;
    doc->m_Pages.push_back({uint32_t(w), uint32_t(h)});
    return true;
  };

  switch (doc->m_Kind) {
  case Kind::Stb: {
    int w = 0, h = 0, n = 0;
    if (!stbi_info_from_memory(reinterpret_cast<const stbi_uc *>(bytes.data()),
                               static_cast<int>(bytes.size()), &w, &h, &n))
      break;
    doc->m_Orientation = JpegOrientation(bytes);
    if (doc->m_Orientation >= 5)
      std::swap(w, h);
    add(w, h);
    break;
  }
  case Kind::Tiff: {
    Tiff tiff(bytes);
    if (!tiff.Handle)
      break;
    do {
      uint32_t w = 0, h = 0;
      TIFFGetField(tiff.Handle, TIFFTAG_IMAGEWIDTH, &w);
      TIFFGetField(tiff.Handle, TIFFTAG_IMAGELENGTH, &h);
      // Pages turned on their side say so.
      uint16_t orientation = ORIENTATION_TOPLEFT;
      TIFFGetFieldDefaulted(tiff.Handle, TIFFTAG_ORIENTATION, &orientation);
      if (orientation >= ORIENTATION_LEFTTOP)
        std::swap(w, h);
      if (!add(w, h))
        break;
    } while (TIFFReadDirectory(tiff.Handle) && doc->m_Pages.size() < 10000);
    break;
  }
  case Kind::WebP: {
    int w = 0, h = 0;
    if (WebPGetInfo(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size(),
                    &w, &h))
      add(w, h);
    break;
  }
  case Kind::Heif: {
    heif_context *context = heif_context_alloc();
    doc->m_Heif = context;
    heif_error e = heif_context_read_from_memory_without_copy(
        context, bytes.data(), bytes.size(), nullptr);
    heif_image_handle *handle = nullptr;
    if (e.code == heif_error_Ok &&
        heif_context_get_primary_image_handle(context, &handle).code ==
            heif_error_Ok) {
      add(heif_image_handle_get_width(handle), heif_image_handle_get_height(handle));
      heif_image_handle_release(handle);
    }
    break;
  }
  case Kind::Svg: {
    GError *gerror = nullptr;
    RsvgHandle *handle = rsvg_handle_new_from_data(
        reinterpret_cast<const guint8 *>(bytes.data()), bytes.size(), &gerror);
    if (gerror)
      g_error_free(gerror);
    if (!handle)
      break;
    doc->m_Svg = handle;
    double w = 0, h = 0;
    if (!rsvg_handle_get_intrinsic_size_in_pixels(handle, &w, &h) || w <= 0 ||
        h <= 0) {
      // Only a viewBox: its shape, at a sensible size.
      gboolean hasWidth, hasHeight, hasBox;
      RsvgLength lw, lh;
      RsvgRectangle box;
      rsvg_handle_get_intrinsic_dimensions(handle, &hasWidth, &lw, &hasHeight,
                                           &lh, &hasBox, &box);
      if (hasBox && box.width > 0 && box.height > 0) {
        const double fit = DefaultSvgSize / std::max(box.width, box.height);
        w = box.width * fit, h = box.height * fit;
      } else {
        w = h = DefaultSvgSize;
      }
    }
    add(static_cast<uint64_t>(std::ceil(w)), static_cast<uint64_t>(std::ceil(h)));
    break;
  }
  case Kind::Unknown:
    break;
  }

  if (doc->m_Pages.empty()) {
    error = OpenError::InvalidFormat;
    message = "It isn't a picture this app can read, or it's damaged";
    return nullptr;
  }
  // Decoding the first page now finds a damaged file while it can still say
  // so; it's kept, so it costs nothing later.
  if (doc->m_Kind != Kind::Svg && !doc->Decode(0)) {
    error = OpenError::InvalidFormat;
    message = "The picture is damaged";
    return nullptr;
  }
  return doc;
}

ImageDocument::~ImageDocument() {
  if (m_Heif)
    heif_context_free(static_cast<heif_context *>(m_Heif));
  if (m_Svg)
    g_object_unref(m_Svg);
}

DocumentCore::PageSize ImageDocument::GetPageSize(uint32_t index) const {
  if (index >= m_Pages.size())
    return {};
  return {m_Pages[index].Width * PointsPerPixel,
          m_Pages[index].Height * PointsPerPixel};
}

const Pixels *ImageDocument::Decode(uint32_t index) {
  for (size_t i = 0; i < m_Kept.size(); ++i)
    if (m_Kept[i].Index == index) {
      if (i > 0)
        std::rotate(m_Kept.begin(), m_Kept.begin() + i, m_Kept.begin() + i + 1);
      return &m_Kept.front().Picture;
    }
  Kept kept;
  kept.Index = index;
  if (!DecodeInto(index, kept.Picture))
    return nullptr;
  m_Kept.insert(m_Kept.begin(), std::move(kept));
  if (m_Kept.size() > KeepPages)
    m_Kept.pop_back();
  return &m_Kept.front().Picture;
}

bool ImageDocument::DecodeInto(uint32_t index, Pixels &out) {
  const auto *data = reinterpret_cast<const uint8_t *>(m_Bytes.data());
  switch (m_Kind) {
  case Kind::Stb: {
    int w = 0, h = 0, n = 0;
    stbi_uc *pixels = stbi_load_from_memory(data, static_cast<int>(m_Bytes.size()),
                                            &w, &h, &n, 4);
    if (!pixels)
      return false;
    out.Width = w, out.Height = h;
    out.Data.assign(pixels, pixels + size_t(w) * h * 4);
    stbi_image_free(pixels);
    Orient(out, m_Orientation);
    return true;
  }
  case Kind::Tiff: {
    Tiff tiff(m_Bytes);
    if (!tiff.Handle || !TIFFSetDirectory(tiff.Handle, static_cast<tdir_t>(index)))
      return false;
    uint32_t w = 0, h = 0;
    TIFFGetField(tiff.Handle, TIFFTAG_IMAGEWIDTH, &w);
    TIFFGetField(tiff.Handle, TIFFTAG_IMAGELENGTH, &h);
    if (w == 0 || h == 0 || uint64_t(w) * h > MaxPixels)
      return false;
    std::vector<uint32_t> raster(size_t(w) * h);
    if (!TIFFReadRGBAImageOriented(tiff.Handle, w, h, raster.data(),
                                   ORIENTATION_TOPLEFT, 0))
      return false;
    out.Width = w, out.Height = h;
    out.Data.resize(raster.size() * 4);
    for (size_t i = 0; i < raster.size(); ++i) {
      out.Data[i * 4 + 0] = TIFFGetR(raster[i]);
      out.Data[i * 4 + 1] = TIFFGetG(raster[i]);
      out.Data[i * 4 + 2] = TIFFGetB(raster[i]);
      out.Data[i * 4 + 3] = TIFFGetA(raster[i]);
    }
    // Pages stored on their side, turned as they say.
    uint16_t orientation = ORIENTATION_TOPLEFT;
    TIFFGetFieldDefaulted(tiff.Handle, TIFFTAG_ORIENTATION, &orientation);
    if (orientation >= ORIENTATION_LEFTTOP)
      Orient(out, orientation);
    return true;
  }
  case Kind::WebP: {
    int w = 0, h = 0;
    if (uint8_t *pixels = WebPDecodeRGBA(data, m_Bytes.size(), &w, &h)) {
      out.Width = w, out.Height = h;
      out.Data.assign(pixels, pixels + size_t(w) * h * 4);
      WebPFree(pixels);
      return true;
    }
    // An animation: its first frame, as GIFs show.
    WebPData webp{data, m_Bytes.size()};
    WebPAnimDecoderOptions options;
    if (!WebPAnimDecoderOptionsInit(&options))
      return false;
    options.color_mode = MODE_RGBA;
    WebPAnimDecoder *decoder = WebPAnimDecoderNew(&webp, &options);
    if (!decoder)
      return false;
    WebPAnimInfo info;
    uint8_t *frame = nullptr;
    int timestamp = 0;
    const bool ok = WebPAnimDecoderGetInfo(decoder, &info) &&
                    WebPAnimDecoderGetNext(decoder, &frame, &timestamp) && frame &&
                    uint64_t(info.canvas_width) * info.canvas_height <= MaxPixels;
    if (ok) {
      out.Width = info.canvas_width, out.Height = info.canvas_height;
      out.Data.assign(frame, frame + size_t(out.Width) * out.Height * 4);
    }
    WebPAnimDecoderDelete(decoder);
    return ok;
  }
  case Kind::Heif: {
    auto *context = static_cast<heif_context *>(m_Heif);
    heif_image_handle *handle = nullptr;
    if (heif_context_get_primary_image_handle(context, &handle).code !=
        heif_error_Ok)
      return false;
    heif_image *image = nullptr;
    heif_error e = heif_decode_image(handle, &image, heif_colorspace_RGB,
                                     heif_chroma_interleaved_RGBA, nullptr);
    heif_image_handle_release(handle);
    if (e.code != heif_error_Ok || !image)
      return false;
    int stride = 0;
    const uint8_t *plane =
        heif_image_get_plane_readonly(image, heif_channel_interleaved, &stride);
    const int w = heif_image_get_width(image, heif_channel_interleaved);
    const int h = heif_image_get_height(image, heif_channel_interleaved);
    bool ok = plane && w > 0 && h > 0;
    if (ok) {
      out.Width = w, out.Height = h;
      out.Data.resize(size_t(w) * h * 4);
      for (int y = 0; y < h; ++y)
        std::memcpy(&out.Data[size_t(y) * w * 4], plane + size_t(y) * stride,
                    size_t(w) * 4);
    }
    heif_image_release(image);
    return ok;
  }
  default:
    return false;
  }
}

bool ImageDocument::RenderSvg(uint32_t width, uint32_t height,
                              std::vector<uint8_t> &out) {
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, int(width), int(height));
  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surface);
    return false;
  }
  cairo_t *cr = cairo_create(surface);
  RsvgRectangle viewport{0, 0, double(width), double(height)};
  GError *gerror = nullptr;
  const bool ok = rsvg_handle_render_document(static_cast<RsvgHandle *>(m_Svg),
                                              cr, &viewport, &gerror);
  if (gerror)
    g_error_free(gerror);
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  // Cairo's pixels are premultiplied 0xAARRGGBB words.
  const uint8_t *data = cairo_image_surface_get_data(surface);
  const int stride = cairo_image_surface_get_stride(surface);
  out.resize(size_t(width) * height * 4);
  for (uint32_t y = 0; y < height; ++y) {
    const auto *row = reinterpret_cast<const uint32_t *>(data + size_t(y) * stride);
    for (uint32_t x = 0; x < width; ++x) {
      const uint32_t p = row[x];
      const uint32_t a = p >> 24;
      uint8_t *d = &out[(size_t(y) * width + x) * 4];
      auto un = [&](uint32_t c) {
        return static_cast<uint8_t>(a ? std::min(255u, (c * 255 + a / 2) / a) : 0);
      };
      d[0] = un((p >> 16) & 0xFF), d[1] = un((p >> 8) & 0xFF), d[2] = un(p & 0xFF);
      d[3] = static_cast<uint8_t>(a);
    }
  }
  cairo_surface_destroy(surface);
  return ok;
}

bool ImageDocument::RenderPage(uint32_t index, float scale,
                               DocumentCore::PageBitmap &out) {
  out.Reset();
  if (index >= m_Pages.size() || scale <= 0.0f)
    return false;
  const DocumentCore::PageSize size = GetPageSize(index);
  const uint32_t w = std::max(1u, uint32_t(std::lround(size.Width * scale)));
  const uint32_t h = std::max(1u, uint32_t(std::lround(size.Height * scale)));
  // The checkerboard behind see-through parts, about 8 screen pixels a cell.
  const uint32_t cell = std::max(2u, uint32_t(std::lround(6.0f * scale)));
  if (m_Kind == Kind::Svg) {
    if (!RenderSvg(w, h, out.Pixels))
      return false;
    Flatten(w, h, out.Pixels, cell);
  } else {
    const Pixels *picture = Decode(index);
    if (!picture)
      return false;
    Draw(*picture, w, h, out.Pixels, cell);
  }
  out.Width = w;
  out.Height = h;
  return true;
}

// ---------------------------------------------------------------------------

bool ImageModule::CanOpen(const std::filesystem::path &path) const {
  std::ifstream in(path, std::ios::binary);
  std::string head(4096, '\0');
  in.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(in.gcount()));
  std::string ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  return Sniff(head) != Kind::Unknown || ext == ".tga";
}

DocumentCore::OpenResult ImageModule::Open(const std::filesystem::path &path,
                                           const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document = ImageDocument::Open(path, result.Error, result.Message);
  return result;
}

} // namespace Image

DOCUMENT_MODULE_EXPORT uint32_t DocumentModule_GetAPIVersion() {
  return DOCUMENT_MODULE_API_VERSION;
}

DOCUMENT_MODULE_EXPORT DocumentCore::IDocumentModule *DocumentModule_Create() {
  return new Image::ImageModule();
}

DOCUMENT_MODULE_EXPORT void
DocumentModule_Destroy(DocumentCore::IDocumentModule *module) {
  delete module;
}
