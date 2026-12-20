#include "DocumentCore/AnnotationFile.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace DocumentCore::AnnotationFile {

using json = nlohmann::json;

// Raised when the format changes in a way older builds can't read.
static constexpr int FileVersion = 1;

static std::string ColorToString(uint32_t rgb) {
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "#%06X", rgb & 0xFFFFFFu);
  return buffer;
}

static uint32_t ColorFromString(const std::string &text) {
  if (text.size() == 7 && text[0] == '#') {
    char *end = nullptr;
    unsigned long value = std::strtoul(text.c_str() + 1, &end, 16);
    if (end && *end == '\0')
      return static_cast<uint32_t>(value);
  }
  return 0xFFE066; // Yellow
}

// Positions to a hundredth of a point, far finer than can be seen, so the
// file reads 90.17 rather than 90.16899871826172.
static double Round(float value) {
  return std::round(static_cast<double>(value) * 100.0) / 100.0;
}

std::filesystem::path For(const std::filesystem::path &document) {
  std::filesystem::path file = document;
  file += ".annotations.json";
  return file;
}

bool Load(const std::filesystem::path &file, std::vector<Annotation> &out,
          std::string &error) {
  out.clear();
  std::error_code ec;
  if (!std::filesystem::exists(file, ec))
    return true;

  try {
    std::ifstream stream(file);
    if (!stream)
      throw std::runtime_error("can't open it");
    const json root = json::parse(stream);
    if (root.value("version", 0) > FileVersion)
      throw std::runtime_error("made by a newer version of DocumentViewer");

    for (const json &node : root.value("annotations", json::array())) {
      Annotation a;
      std::string type = node.value("type", "");
      if (type == "highlight")
        a.Type = AnnotationType::Highlight;
      else if (type == "note")
        a.Type = AnnotationType::Note;
      else
        continue; // A kind this build doesn't know

      a.Page = node.value("page", 0u);
      a.Color = ColorFromString(node.value("color", ""));
      a.Text = node.value("text", "");

      if (a.Type == AnnotationType::Highlight) {
        a.Quote = node.value("quote", "");
        for (const json &r : node.value("rects", json::array())) {
          if (r.is_array() && r.size() == 4)
            a.Rects.push_back({r[0].get<float>(), r[1].get<float>(),
                               r[2].get<float>(), r[3].get<float>()});
        }
        if (a.Rects.empty())
          continue;
      } else {
        const json position = node.value("position", json::array());
        if (!position.is_array() || position.size() != 2)
          continue;
        a.X = position[0].get<float>();
        a.Y = position[1].get<float>();
      }
      out.push_back(std::move(a));
    }
  } catch (const std::exception &e) {
    out.clear();
    error = "Couldn't read " + file.filename().string() + " (" + e.what() + ")";
    return false;
  }
  return true;
}

bool Save(const std::filesystem::path &file,
          const std::vector<Annotation> &annotations, std::string &error) {
  std::error_code ec;
  if (annotations.empty()) {
    std::filesystem::remove(file, ec);
    if (ec) {
      error = "Couldn't remove " + file.string() + ": " + ec.message();
      return false;
    }
    return true;
  }

  json list = json::array();
  for (const Annotation &a : annotations) {
    json node;
    bool highlight = a.Type == AnnotationType::Highlight;
    node["type"] = highlight ? "highlight" : "note";
    node["page"] = a.Page;
    node["color"] = ColorToString(a.Color);
    if (highlight) {
      json rects = json::array();
      for (const Rect &r : a.Rects)
        rects.push_back({Round(r.X0), Round(r.Y0), Round(r.X1), Round(r.Y1)});
      node["rects"] = std::move(rects);
      if (!a.Quote.empty())
        node["quote"] = a.Quote;
    } else {
      node["position"] = {Round(a.X), Round(a.Y)};
    }
    if (!a.Text.empty())
      node["text"] = a.Text;
    list.push_back(std::move(node));
  }
  json root = {{"version", FileVersion}, {"annotations", std::move(list)}};

  std::filesystem::path temp = file;
  temp += ".tmp";
  {
    std::ofstream stream(temp, std::ios::trunc);
    // Bad UTF-8 (from a damaged PDF's text) is replaced, not an exception.
    stream << root.dump(2, ' ', false, json::error_handler_t::replace)
           << '\n';
    if (!stream) {
      error = "Couldn't write " + temp.string();
      return false;
    }
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    error = "Couldn't save " + file.string() + ": " + ec.message();
    return false;
  }
  return true;
}

} // namespace DocumentCore::AnnotationFile
