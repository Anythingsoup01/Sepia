#include "DocumentViewer/UI/TextFonts.h"

#include "DocumentCore/Fonts.h"

#include <imgui.h>

#include <fstream>
#include <map>
#include <string>
#include <tuple>

namespace DocumentViewer::TextFonts {

// As the app's text: merging needs a reference size.
static constexpr float BaseSize = 13.0f;

static ImFont *Load(const DocumentCore::Fonts::FontFile &file) {
  std::ifstream in(file.Path, std::ios::binary | std::ios::ate);
  if (!in)
    return nullptr;
  std::streamsize size = in.tellg();
  if (size <= 0 || size > (256 << 20))
    return nullptr;
  in.seekg(0);
  void *data = IM_ALLOC(static_cast<size_t>(size));
  if (!in.read(static_cast<char *>(data), size)) {
    IM_FREE(data);
    return nullptr;
  }
  ImFontAtlas *atlas = ImGui::GetIO().Fonts;
  ImFontConfig config;
  config.FontNo = static_cast<ImU32>(file.Index & 0xFFFF);
  config.SizePixels = BaseSize;
  // The atlas owns data from here, and frees it if the font won't load.
  ImFont *font = atlas->AddFontFromMemoryTTF(data, static_cast<int>(size),
                                             BaseSize, &config);
  if (!font)
    return nullptr;
  ImFontConfig fallback;
  fallback.MergeMode = true;
  fallback.SizePixels = BaseSize;
  atlas->AddFontDefaultVector(&fallback);
  return font;
}

ImFont *Get(const DocumentCore::TextStyle &style) {
  // Style to file, then file to font: several styles can share a face.
  static std::map<std::tuple<std::string, bool, bool>, std::string> files;
  static std::map<std::string, ImFont *> fonts; // Null: couldn't load
  auto key = std::make_tuple(style.Font, style.Bold, style.Italic);
  auto file = files.find(key);
  if (file == files.end()) {
    DocumentCore::Fonts::FontFile found;
    std::string id;
    if (DocumentCore::Fonts::Find(style.Font, style.Bold, style.Italic, found)) {
      id = found.Path.string() + "#" + std::to_string(found.Index);
      if (!fonts.count(id))
        fonts[id] = Load(found);
    }
    file = files.emplace(key, id).first;
  }
  auto font = fonts.find(file->second);
  return font == fonts.end() ? nullptr : font->second;
}

} // namespace DocumentViewer::TextFonts
