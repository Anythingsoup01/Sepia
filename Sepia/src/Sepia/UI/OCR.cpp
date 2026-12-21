#include "Sepia/UI/OCR.h"

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <mutex>
#include <system_error>

namespace Sepia::OCR {

namespace fs = std::filesystem;

// Tesseract's C API, as much of it as is used.
namespace {
using Api = void;
using ResultIterator = void;
using PageIterator = void;
enum Level { RIL_BLOCK, RIL_PARA, RIL_TEXTLINE, RIL_WORD, RIL_SYMBOL };

struct Library {
  void *Handle = nullptr;
  std::string Error;
  Api *(*Create)() = nullptr;
  void (*Delete)(Api *) = nullptr;
  void (*End)(Api *) = nullptr;
  int (*Init3)(Api *, const char *datapath, const char *language) = nullptr;
  void (*SetPageSegMode)(Api *, int mode) = nullptr;
  void (*SetImage)(Api *, const unsigned char *data, int width, int height,
                   int bytesPerPixel, int bytesPerLine) = nullptr;
  void (*SetSourceResolution)(Api *, int ppi) = nullptr;
  int (*Recognize)(Api *, void *monitor) = nullptr;
  ResultIterator *(*GetIterator)(Api *) = nullptr;
  void (*Clear)(Api *) = nullptr;
  void (*IteratorDelete)(ResultIterator *) = nullptr;
  int (*IteratorNext)(ResultIterator *, int level) = nullptr;
  char *(*IteratorGetUTF8Text)(const ResultIterator *, int level) = nullptr;
  const PageIterator *(*IteratorGetPageIteratorConst)(const ResultIterator *) =
      nullptr;
  int (*PageIteratorBoundingBox)(const PageIterator *, int level, int *left,
                                 int *top, int *right, int *bottom) = nullptr;
  int (*PageIteratorIsAtBeginningOf)(const PageIterator *, int level) = nullptr;
  void (*DeleteText)(const char *) = nullptr;
};

template <typename T> bool Load(void *handle, T &out, const char *name) {
  out = reinterpret_cast<T>(dlsym(handle, name));
  return out != nullptr;
}

Library &GetLibrary() {
  static Library library;
  static std::once_flag once;
  std::call_once(once, [] {
    // Tesseract 5.5 and newer name the library by its minor version too.
    for (const char *name : {"libtesseract.so.5", "libtesseract.so.5.5",
                             "libtesseract.so.4", "libtesseract.so"}) {
      library.Handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
      if (library.Handle)
        break;
    }
    if (!library.Handle) {
      library.Error = "Tesseract isn't installed: install it (on Arch, the "
                      "tesseract and tesseract-data-eng packages; on Ubuntu, "
                      "tesseract-ocr) to recognize text.";
      return;
    }
    void *h = library.Handle;
    const bool ok =
        Load(h, library.Create, "TessBaseAPICreate") &&
        Load(h, library.Delete, "TessBaseAPIDelete") &&
        Load(h, library.End, "TessBaseAPIEnd") &&
        Load(h, library.Init3, "TessBaseAPIInit3") &&
        Load(h, library.SetPageSegMode, "TessBaseAPISetPageSegMode") &&
        Load(h, library.SetImage, "TessBaseAPISetImage") &&
        Load(h, library.SetSourceResolution, "TessBaseAPISetSourceResolution") &&
        Load(h, library.Recognize, "TessBaseAPIRecognize") &&
        Load(h, library.GetIterator, "TessBaseAPIGetIterator") &&
        Load(h, library.Clear, "TessBaseAPIClear") &&
        Load(h, library.IteratorDelete, "TessResultIteratorDelete") &&
        Load(h, library.IteratorNext, "TessResultIteratorNext") &&
        Load(h, library.IteratorGetUTF8Text, "TessResultIteratorGetUTF8Text") &&
        Load(h, library.IteratorGetPageIteratorConst,
             "TessResultIteratorGetPageIteratorConst") &&
        Load(h, library.PageIteratorBoundingBox, "TessPageIteratorBoundingBox") &&
        Load(h, library.PageIteratorIsAtBeginningOf,
             "TessPageIteratorIsAtBeginningOf") &&
        Load(h, library.DeleteText, "TessDeleteText");
    if (!ok) {
      library.Error = "The installed Tesseract is a version this app can't use.";
      dlclose(library.Handle);
      library.Handle = nullptr;
    }
  });
  return library;
}

// Where traineddata files are: TESSDATA_PREFIX, then the usual places.
std::vector<fs::path> DataFolders() {
  std::vector<fs::path> folders;
  if (const char *prefix = std::getenv("TESSDATA_PREFIX"); prefix && *prefix) {
    folders.push_back(fs::path(prefix));
    folders.push_back(fs::path(prefix) / "tessdata");
  }
  for (const char *path :
       {"/usr/share/tessdata", "/usr/share/tesseract-ocr/5/tessdata",
        "/usr/share/tesseract-ocr/4.00/tessdata", "/usr/local/share/tessdata",
        "/usr/share/tesseract/tessdata"})
    folders.push_back(path);
  return folders;
}

// The folder with a language's data.
fs::path FolderFor(const std::string &language) {
  const std::string first = language.substr(0, language.find('+'));
  std::error_code ec;
  for (const fs::path &folder : DataFolders())
    if (fs::exists(folder / (first + ".traineddata"), ec))
      return folder;
  return {};
}
} // namespace

bool IsAvailable(std::string *why) {
  Library &library = GetLibrary();
  if (why)
    *why = library.Error;
  return library.Handle != nullptr;
}

std::vector<std::string> ListLanguages() {
  std::vector<std::string> languages;
  std::error_code ec;
  for (const fs::path &folder : DataFolders())
    for (const fs::directory_entry &entry : fs::directory_iterator(folder, ec)) {
      const fs::path &path = entry.path();
      if (path.extension() != ".traineddata")
        continue;
      const std::string name = path.stem().string();
      // "osd" finds orientation, not text.
      if (name != "osd" && name != "equ" &&
          std::find(languages.begin(), languages.end(), name) == languages.end())
        languages.push_back(name);
    }
  std::sort(languages.begin(), languages.end());
  return languages;
}

std::string LanguageName(const std::string &code) {
  static const std::map<std::string, std::string> names = {
      {"eng", "English"},    {"deu", "German"},     {"fra", "French"},
      {"spa", "Spanish"},    {"ita", "Italian"},    {"por", "Portuguese"},
      {"nld", "Dutch"},      {"swe", "Swedish"},    {"nor", "Norwegian"},
      {"dan", "Danish"},     {"fin", "Finnish"},    {"pol", "Polish"},
      {"ces", "Czech"},      {"slk", "Slovak"},     {"hun", "Hungarian"},
      {"ron", "Romanian"},   {"rus", "Russian"},    {"ukr", "Ukrainian"},
      {"ell", "Greek"},      {"tur", "Turkish"},    {"ara", "Arabic"},
      {"heb", "Hebrew"},     {"hin", "Hindi"},      {"jpn", "Japanese"},
      {"kor", "Korean"},     {"chi_sim", "Chinese (Simplified)"},
      {"chi_tra", "Chinese (Traditional)"},         {"vie", "Vietnamese"},
      {"tha", "Thai"},       {"ind", "Indonesian"}, {"cat", "Catalan"},
      {"lat", "Latin"},
  };
  auto it = names.find(code);
  return it != names.end() ? it->second : code;
}

std::unique_ptr<Engine> Engine::Create(const std::string &language,
                                       std::string &error) {
  Library &library = GetLibrary();
  if (!library.Handle) {
    error = library.Error;
    return nullptr;
  }
  const fs::path folder = FolderFor(language);
  if (folder.empty()) {
    error = "The language data for " + LanguageName(language) +
            " isn't installed.";
    return nullptr;
  }
  std::unique_ptr<Engine> engine(new Engine());
  engine->m_Api = library.Create();
  if (!engine->m_Api ||
      library.Init3(engine->m_Api, folder.c_str(), language.c_str()) != 0) {
    error = "Tesseract couldn't start with " + LanguageName(language) + ".";
    return nullptr;
  }
  // Fully automatic page layout: columns, blocks, lines.
  library.SetPageSegMode(engine->m_Api, 3);
  return engine;
}

Engine::~Engine() {
  if (!m_Api)
    return;
  Library &library = GetLibrary();
  library.End(m_Api);
  library.Delete(m_Api);
}

bool Engine::Recognize(const std::vector<uint8_t> &grey, uint32_t width,
                       uint32_t height, int dpi,
                       std::vector<DocumentCore::TextWord> &out,
                       std::string &error) {
  Library &library = GetLibrary();
  library.SetImage(m_Api, grey.data(), static_cast<int>(width),
                   static_cast<int>(height), 1, static_cast<int>(width));
  library.SetSourceResolution(m_Api, dpi);
  if (library.Recognize(m_Api, nullptr) != 0) {
    error = "Tesseract couldn't read the page.";
    library.Clear(m_Api);
    return false;
  }
  ResultIterator *it = library.GetIterator(m_Api);
  if (it) {
    do {
      const PageIterator *page = library.IteratorGetPageIteratorConst(it);
      int left, top, right, bottom;
      if (!library.PageIteratorBoundingBox(page, RIL_WORD, &left, &top, &right,
                                           &bottom))
        continue;
      char *text = library.IteratorGetUTF8Text(it, RIL_WORD);
      if (!text)
        continue;
      DocumentCore::TextWord word;
      word.Text = text;
      library.DeleteText(text);
      // Trimmed: Tesseract leaves no spaces in words, but just in case.
      while (!word.Text.empty() && word.Text.back() == ' ')
        word.Text.pop_back();
      if (word.Text.empty())
        continue;
      word.Box = {float(left), float(top), float(right), float(bottom)};
      // Words on the same line have spaces between them.
      if (!out.empty())
        out.back().SpaceAfter =
            !library.PageIteratorIsAtBeginningOf(page, RIL_TEXTLINE);
      out.push_back(std::move(word));
    } while (library.IteratorNext(it, RIL_WORD));
    library.IteratorDelete(it);
  }
  library.Clear(m_Api);
  return true;
}

} // namespace Sepia::OCR
