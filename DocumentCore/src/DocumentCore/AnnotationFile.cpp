#include "DocumentCore/AnnotationFile.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <utility>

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

// Each type's name in the file. Older builds skip names they don't know.
static constexpr std::pair<AnnotationType, const char *> TypeNames[] = {
    {AnnotationType::Highlight, "highlight"},
    {AnnotationType::Note, "note"},
    {AnnotationType::Underline, "underline"},
    {AnnotationType::StrikeOut, "strikeout"},
    {AnnotationType::Squiggly, "squiggly"},
    {AnnotationType::Rectangle, "rectangle"},
    {AnnotationType::Ellipse, "ellipse"},
    {AnnotationType::Line, "line"},
    {AnnotationType::Ink, "ink"},
};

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
      const std::string type = node.value("type", "");
      bool known = false;
      for (auto [value, name] : TypeNames)
        if (type == name) {
          a.Type = value;
          known = true;
        }
      if (!known)
        continue; // A kind this build doesn't know

      a.Page = node.value("page", 0u);
      a.Color = ColorFromString(node.value("color", ""));
      a.Text = node.value("text", "");

      a.Width = node.value("width", 0.0f);
      a.Arrow = node.value("arrow", false);
      for (const json &r : node.value("rects", json::array())) {
        if (r.is_array() && r.size() == 4)
          a.Rects.push_back({r[0].get<float>(), r[1].get<float>(),
                             r[2].get<float>(), r[3].get<float>()});
      }
      // Strokes: [[x, y, x, y, ...], ...]
      for (const json &s : node.value("strokes", json::array())) {
        std::vector<Point> stroke;
        if (s.is_array())
          for (size_t i = 0; i + 1 < s.size(); i += 2)
            stroke.push_back({s[i].get<float>(), s[i + 1].get<float>()});
        if (stroke.size() >= 2)
          a.Strokes.push_back(std::move(stroke));
      }

      if (IsTextMarkup(a.Type) || a.Type == AnnotationType::Rectangle ||
          a.Type == AnnotationType::Ellipse) {
        a.Quote = node.value("quote", "");
        if (a.Rects.empty())
          continue;
      } else if (a.Type == AnnotationType::Line ||
                 a.Type == AnnotationType::Ink) {
        if (a.Strokes.empty())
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
    for (auto [value, name] : TypeNames)
      if (a.Type == value)
        node["type"] = name;
    node["page"] = a.Page;
    node["color"] = ColorToString(a.Color);
    if (a.Type == AnnotationType::Note) {
      node["position"] = {Round(a.X), Round(a.Y)};
    } else {
      if (!a.Rects.empty()) {
        json rects = json::array();
        for (const Rect &r : a.Rects)
          rects.push_back({Round(r.X0), Round(r.Y0), Round(r.X1), Round(r.Y1)});
        node["rects"] = std::move(rects);
      }
      if (!a.Strokes.empty()) {
        json strokes = json::array();
        for (const std::vector<Point> &stroke : a.Strokes) {
          json points = json::array();
          for (const Point &p : stroke) {
            points.push_back(Round(p.X));
            points.push_back(Round(p.Y));
          }
          strokes.push_back(std::move(points));
        }
        node["strokes"] = std::move(strokes);
      }
      if (!a.Quote.empty())
        node["quote"] = a.Quote;
      if (IsShape(a.Type))
        node["width"] = Round(a.Width);
      if (a.Arrow)
        node["arrow"] = true;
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
