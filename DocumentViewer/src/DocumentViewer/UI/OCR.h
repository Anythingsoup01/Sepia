#pragma once

#include "DocumentCore/Document.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// Text recognition with Tesseract, when it's installed: its library is
// loaded at run time, so the app works (without OCR) when it isn't.
namespace DocumentViewer::OCR {

// Whether Tesseract's library can be loaded; why not, if it can't.
bool IsAvailable(std::string *why = nullptr);

// The languages installed (tessdata's *.traineddata), as Tesseract names
// them ("eng", "deu", ...), sorted; and where they were found.
std::vector<std::string> ListLanguages();
// A language's name for people, for the common ones: "eng" is "English".
std::string LanguageName(const std::string &code);

// One recogniser, for one thread at a time. Pages are recognised one at a
// time, from a greyscale bitmap.
class Engine {
public:
  // language as ListLanguages gives, or several joined by '+'.
  static std::unique_ptr<Engine> Create(const std::string &language,
                                        std::string &error);
  ~Engine();

  // The words in a page, given as 8 bit grey pixels, rows top down, at dpi
  // dots per inch. Boxes are in pixels. cancel is checked as it goes.
  bool Recognize(const std::vector<uint8_t> &grey, uint32_t width,
                 uint32_t height, int dpi, std::vector<DocumentCore::TextWord> &out,
                 std::string &error);

private:
  Engine() = default;
  void *m_Api = nullptr;
};

} // namespace DocumentViewer::OCR
