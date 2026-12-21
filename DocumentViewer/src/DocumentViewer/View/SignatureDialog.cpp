#include "DocumentViewer/View/SignatureDialog.h"
#include "DocumentViewer/UI/FileDialog.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/ImageFile.h"
#include "DocumentViewer/UI/TextFonts.h"
#include "DocumentViewer/UI/Widgets.h"

#include "DocumentCore/Fonts.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <system_error>
#include <utility>

// stb_truetype, for typed signatures: ImGui's copy, compiled privately here.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

namespace DocumentViewer {

namespace fs = std::filesystem;

// The drawing area is three times as wide as it is high.
static constexpr float Aspect = 1.0f / 3.0f;
// Drawn signatures are rasterised this many pixels across the canvas, with
// lines this thick (in canvas widths), so they stay sharp printed at a
// signature's size.
static constexpr float RasterWidth = 1200.0f;
static constexpr float PenRadius = 0.0035f;
// Typed ones, this many pixels high.
static constexpr float TextPixels = 160.0f;
static constexpr uint32_t Inks[] = {0x1A1A1A, 0x1C3F94};

// Families that look handwritten, by words in their names; not the
// scripts of other writing systems ("Inscriptional Pahlavi", "Khitan Small
// Script") or coding fonts that happen to match.
static bool IsHandwriting(const std::string &family) {
  static const char *words[] = {
      "script",   "hand",      "brush",      "signature", "cursive",
      "dancing",  "pacifico",  "vibes",      "satisfy",   "caveat",
      "allura",   "sacramento", "zapf",      "chancery",  "z003",
      "kalam",    "marck",     "homemade",   "parisienne", "tangerine",
      "yellowtail", "cookie",  "courgette",  "kaushan",   "sofia"};
  static const char *not_[] = {"inscriptional", "khitan", "noto", "nerd",
                               "mono", "khmer", "code"};
  std::string lower = family;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  auto has = [&](const char *w) { return lower.find(w) != std::string::npos; };
  return std::any_of(std::begin(words), std::end(words), has) &&
         std::none_of(std::begin(not_), std::end(not_), has);
}

// Without a handwriting font, a book face slanted looks most like one.
static std::string SlantedFallback(const std::vector<std::string> &all) {
  for (const char *family :
       {"Cormorant Garamond", "EB Garamond", "C059", "Crimson Pro",
        "Liberation Serif", "DejaVu Serif", "Noto Serif"})
    if (std::find(all.begin(), all.end(), family) != all.end())
      return family;
  return all.empty() ? std::string() : all.front();
}

// Crops pixels to where there's ink, with a little room round it.
static void Crop(uint32_t &width, uint32_t &height,
                 std::vector<uint8_t> &pixels) {
  uint32_t x0 = width, y0 = height, x1 = 0, y1 = 0;
  for (uint32_t y = 0; y < height; ++y)
    for (uint32_t x = 0; x < width; ++x)
      if (pixels[(size_t(y) * width + x) * 4 + 3] > 8) {
        x0 = std::min(x0, x), y0 = std::min(y0, y);
        x1 = std::max(x1, x), y1 = std::max(y1, y);
      }
  if (x0 > x1) {
    width = height = 0;
    pixels.clear();
    return;
  }
  const uint32_t pad = 6;
  x0 = x0 > pad ? x0 - pad : 0, y0 = y0 > pad ? y0 - pad : 0;
  x1 = std::min(width - 1, x1 + pad), y1 = std::min(height - 1, y1 + pad);
  const uint32_t w = x1 - x0 + 1, h = y1 - y0 + 1;
  std::vector<uint8_t> out(size_t(w) * h * 4);
  for (uint32_t y = 0; y < h; ++y)
    std::memcpy(&out[size_t(y) * w * 4],
                &pixels[(size_t(y + y0) * width + x0) * 4], size_t(w) * 4);
  width = w, height = h;
  pixels = std::move(out);
}

// Ink coverage (0..255 per pixel) coloured, as RGBA.
static void Colour(const std::vector<float> &coverage, uint32_t ink,
                   std::vector<uint8_t> &pixels) {
  pixels.assign(coverage.size() * 4, 0);
  for (size_t i = 0; i < coverage.size(); ++i) {
    pixels[i * 4 + 0] = (ink >> 16) & 0xFF;
    pixels[i * 4 + 1] = (ink >> 8) & 0xFF;
    pixels[i * 4 + 2] = ink & 0xFF;
    pixels[i * 4 + 3] = static_cast<uint8_t>(
        std::clamp(coverage[i], 0.0f, 1.0f) * 255.0f + 0.5f);
  }
}

SignatureDialog::SignatureDialog(fs::path folder) : m_Folder(std::move(folder)) {}

void SignatureDialog::Open() {
  m_OpenRequested = true;
  m_PickTab = true;
  m_Error.clear();
  List();
}

void SignatureDialog::List() {
  m_Saved.clear();
  std::error_code ec;
  std::vector<std::pair<fs::file_time_type, fs::path>> found;
  for (const fs::directory_entry &entry : fs::directory_iterator(m_Folder, ec))
    if (entry.is_regular_file(ec) && entry.path().extension() == ".png")
      found.push_back({entry.last_write_time(ec), entry.path()});
  std::sort(found.begin(), found.end(),
            [](const auto &a, const auto &b) { return a.first > b.first; });
  for (auto &[time, path] : found)
    m_Saved.push_back(path);
  // Pictures of ones gone are let go.
  for (auto it = m_Textures.begin(); it != m_Textures.end();)
    it = std::find(m_Saved.begin(), m_Saved.end(), it->first) == m_Saved.end()
             ? m_Textures.erase(it)
             : std::next(it);
}

std::optional<fs::path> SignatureDialog::Draw() {
  static const char *popup = "Signatures";
  if (std::exchange(m_OpenRequested, false))
    ImGui::OpenPopup(popup);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  if (!ImGui::BeginPopupModal(popup, nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize |
                                  ImGuiWindowFlags_NoSavedSettings))
    return std::nullopt;
  const float font = ImGui::GetFontSize();
  std::optional<fs::path> chosen;

  if (m_PickTab) {
    m_Tab = m_Saved.empty() ? Tab::Draw : Tab::Saved;
    m_PickTab = false;
  }
  struct TabInfo {
    Tab Value;
    const char *Label;
  };
  static constexpr TabInfo tabs[] = {{Tab::Saved, "My Signatures"},
                                     {Tab::Draw, "Draw"},
                                     {Tab::Type, "Type"},
                                     {Tab::Picture, "Picture"}};
  for (size_t i = 0; i < std::size(tabs); ++i) {
    if (i > 0)
      ImGui::SameLine(0.0f, 2.0f);
    if (Widgets::Tab(tabs[i].Label, m_Tab == tabs[i].Value)) {
      m_Tab = tabs[i].Value;
      m_Error.clear();
    }
  }
  ImGui::Separator();
  ImGui::Spacing();

  // Every tab is the same size, so the dialog doesn't jump about.
  const ImVec2 area(font * 30.0f, font * 13.5f);
  ImGui::BeginChild("##signature-tab", area, ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar);
  switch (m_Tab) {
  case Tab::Saved:
    chosen = DrawSaved();
    break;
  case Tab::Draw:
    DrawCanvas();
    break;
  case Tab::Type:
    DrawTyped();
    break;
  case Tab::Picture:
    DrawPicture();
    break;
  }
  ImGui::EndChild();

  if (!m_Error.empty()) {
    ImGui::PushTextWrapPos(area.x);
    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", m_Error.c_str());
    ImGui::PopTextWrapPos();
  }

  // Keeping a new one, and using it; or closing.
  const float button = font * 7.0f;
  const ImGuiStyle &style = ImGui::GetStyle();
  ImGui::Spacing();
  ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x -
                       (m_Tab == Tab::Saved ? button
                                            : button * 2.0f + style.ItemSpacing.x));
  if (m_Tab != Tab::Saved) {
    bool ready = false;
    Image image;
    if (m_Tab == Tab::Draw)
      ready = !m_Strokes.empty();
    else if (m_Tab == Tab::Type)
      ready = m_Name[0] != '\0';
    else
      ready = m_Processed.Width > 0;
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button("Save and Use", ImVec2(button, 0.0f))) {
      bool made = true;
      if (m_Tab == Tab::Draw)
        image = RasterizeStrokes();
      else if (m_Tab == Tab::Type)
        made = RasterizeText(image);
      else
        image = m_Processed;
      if (made && image.Width == 0) {
        m_Error = "There's nothing to save.";
        made = false;
      }
      if (made)
        chosen = Keep(image);
      if (chosen) {
        m_Strokes.clear();
        m_Name[0] = '\0';
      }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
  }
  if (ImGui::Button("Close", ImVec2(button, 0.0f)) ||
      (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !m_Drawing))
    ImGui::CloseCurrentPopup();
  if (chosen)
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
  return chosen;
}

std::optional<fs::path> SignatureDialog::DrawSaved() {
  std::optional<fs::path> chosen;
  const float font = ImGui::GetFontSize();
  if (m_Saved.empty()) {
    ImGui::TextDisabled("No signatures yet: draw, type or add one from a "
                        "picture.");
    return chosen;
  }
  ImGui::TextDisabled("Click a signature to sign with it.");
  ImGui::Spacing();
  // Cards in two columns, each with its picture fitted in.
  const ImVec2 card(font * 14.5f, font * 4.6f);
  ImGui::BeginChild("##saved", ImVec2(0.0f, 0.0f));
  ImDrawList *draw = ImGui::GetWindowDrawList();
  for (size_t i = 0; i < m_Saved.size(); ++i) {
    const fs::path &path = m_Saved[i];
    if (i % 2 == 1)
      ImGui::SameLine();
    ImGui::PushID(static_cast<int>(i));
    const ImVec2 min = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##card", card))
      chosen = path;
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 max(min.x + card.x, min.y + card.y);
    draw->AddRectFilled(min, max, IM_COL32(255, 255, 255, 255), 4.0f);
    draw->AddRect(min, max,
                  hovered ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
                          : IM_COL32(0, 0, 0, 40),
                  4.0f, 0, hovered ? 2.0f : 1.0f);
    auto &texture = m_Textures[path];
    if (!texture)
      texture = Ferret::Texture2D::Create(path);
    if (texture && texture->GetWidth() > 0 && texture->GetHeight() > 0) {
      const float pad = font * 0.5f;
      const float w = card.x - pad * 2.0f, h = card.y - pad * 2.0f;
      const float fit = std::min(w / texture->GetWidth(), h / texture->GetHeight());
      const float iw = texture->GetWidth() * fit, ih = texture->GetHeight() * fit;
      const ImVec2 at(min.x + (card.x - iw) * 0.5f, min.y + (card.y - ih) * 0.5f);
      draw->AddImage(texture->GetImGuiTextureID(), at,
                     ImVec2(at.x + iw, at.y + ih));
    }
    // Delete, in the corner, asking first.
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(max.x - ImGui::GetFrameHeight() - 2.0f,
                                     min.y + 2.0f));
    if (Widgets::IconButton(Icons::Trash2, "Delete this signature"))
      m_ConfirmDelete = path;
    ImGui::SetCursorScreenPos(after);
    ImGui::PopID();
  }
  ImGui::EndChild();

  if (m_ConfirmDelete)
    ImGui::OpenPopup("##delete-signature");
  if (ImGui::BeginPopup("##delete-signature")) {
    ImGui::TextUnformatted("Delete this signature?");
    if (ImGui::Button("Delete")) {
      std::error_code ec;
      fs::remove(*m_ConfirmDelete, ec);
      if (ec)
        m_Error = "Couldn't delete it: " + ec.message();
      m_ConfirmDelete.reset();
      List();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Keep")) {
      m_ConfirmDelete.reset();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  } else {
    m_ConfirmDelete.reset(); // Clicked away
  }
  return chosen;
}

void SignatureDialog::DrawCanvas() {
  const float font = ImGui::GetFontSize();
  ImGui::TextDisabled("Sign with the mouse, or a pen or touchpad.");
  const float width = ImGui::GetContentRegionAvail().x;
  const ImVec2 size(width, width * Aspect);
  const ImVec2 min = ImGui::GetCursorScreenPos();
  const ImVec2 max(min.x + size.x, min.y + size.y);
  ImGui::InvisibleButton("##canvas", size);
  ImDrawList *draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(min, max, IM_COL32(255, 255, 255, 255), 4.0f);
  draw->AddRect(min, max, IM_COL32(0, 0, 0, 50), 4.0f);
  // The line to sign on.
  const float baseline = min.y + size.y * 0.72f;
  draw->AddLine(ImVec2(min.x + font, baseline), ImVec2(max.x - font, baseline),
                IM_COL32(0, 0, 0, 45), 1.0f);
  draw->AddText(ImVec2(min.x + font, baseline + 2.0f), IM_COL32(0, 0, 0, 70),
                "x");

  if (ImGui::IsItemHovered())
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const ImVec2 point(std::clamp((mouse.x - min.x) / size.x, 0.0f, 1.0f),
                     std::clamp((mouse.y - min.y) / size.x, 0.0f, Aspect));
  if (ImGui::IsItemActivated()) {
    m_Strokes.push_back({point});
    m_Drawing = true;
  } else if (m_Drawing && ImGui::IsItemActive()) {
    const ImVec2 last = m_Strokes.back().back();
    const float dx = (point.x - last.x) * size.x, dy = (point.y - last.y) * size.x;
    if (dx * dx + dy * dy >= 2.0f * 2.0f)
      m_Strokes.back().push_back(point);
  } else {
    m_Drawing = false;
  }

  const ImU32 ink = IM_COL32((m_Ink >> 16) & 0xFF, (m_Ink >> 8) & 0xFF,
                             m_Ink & 0xFF, 255);
  const float thickness = std::max(1.5f, PenRadius * 2.0f * size.x);
  for (const std::vector<ImVec2> &stroke : m_Strokes) {
    std::vector<ImVec2> points;
    for (const ImVec2 &p : stroke)
      points.push_back(ImVec2(min.x + p.x * size.x, min.y + p.y * size.x));
    if (points.size() == 1)
      draw->AddCircleFilled(points[0], thickness * 0.5f, ink);
    else
      draw->AddPolyline(points.data(), static_cast<int>(points.size()), ink,
                        ImDrawFlags_None, thickness);
    for (const ImVec2 &p : points)
      draw->AddCircleFilled(p, thickness * 0.5f, ink, 8);
  }

  ImGui::Spacing();
  for (size_t i = 0; i < std::size(Inks); ++i) {
    ImGui::PushID(static_cast<int>(i));
    if (i > 0)
      ImGui::SameLine();
    if (ImGui::RadioButton(i == 0 ? "Black" : "Blue", m_Ink == Inks[i]))
      m_Ink = Inks[i];
    ImGui::PopID();
  }
  ImGui::SameLine();
  Widgets::SameLineRightAligned(font * 5.0f);
  ImGui::BeginDisabled(m_Strokes.empty());
  if (ImGui::Button("Clear", ImVec2(font * 5.0f, 0.0f)))
    m_Strokes.clear();
  ImGui::EndDisabled();
}

SignatureDialog::Image SignatureDialog::RasterizeStrokes() const {
  Image image;
  image.Width = static_cast<uint32_t>(RasterWidth);
  image.Height = static_cast<uint32_t>(RasterWidth * Aspect);
  std::vector<float> coverage(size_t(image.Width) * image.Height, 0.0f);
  const float r = PenRadius * RasterWidth;
  // Each segment (a dot for a lone point) as a capsule, anti-aliased by
  // distance from its middle line.
  auto capsule = [&](ImVec2 a, ImVec2 b) {
    const int x0 = std::max(0, int(std::floor(std::min(a.x, b.x) - r - 1)));
    const int x1 = std::min(int(image.Width) - 1, int(std::ceil(std::max(a.x, b.x) + r + 1)));
    const int y0 = std::max(0, int(std::floor(std::min(a.y, b.y) - r - 1)));
    const int y1 = std::min(int(image.Height) - 1, int(std::ceil(std::max(a.y, b.y) + r + 1)));
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float length = dx * dx + dy * dy;
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) {
        const float px = x + 0.5f, py = y + 0.5f;
        float t = length > 0.0f ? ((px - a.x) * dx + (py - a.y) * dy) / length : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float ex = a.x + t * dx - px, ey = a.y + t * dy - py;
        const float d = std::sqrt(ex * ex + ey * ey);
        float &c = coverage[size_t(y) * image.Width + x];
        c = std::max(c, std::clamp(r + 0.5f - d, 0.0f, 1.0f));
      }
  };
  for (const std::vector<ImVec2> &stroke : m_Strokes)
    for (size_t i = 0; i < stroke.size(); ++i) {
      const ImVec2 &a = stroke[i];
      const ImVec2 &b = stroke[i + 1 < stroke.size() ? i + 1 : i];
      capsule(ImVec2(a.x * RasterWidth, a.y * RasterWidth),
              ImVec2(b.x * RasterWidth, b.y * RasterWidth));
    }
  Colour(coverage, m_Ink, image.Pixels);
  Crop(image.Width, image.Height, image.Pixels);
  return image;
}

void SignatureDialog::DrawTyped() {
  const float font = ImGui::GetFontSize();
  if (m_Families.empty()) {
    const std::vector<std::string> &all = DocumentCore::Fonts::ListFamilies();
    for (const std::string &family : all)
      if (IsHandwriting(family))
        m_Families.push_back(family);
    // Without handwriting fonts, any font, slanted.
    if (m_Families.empty()) {
      m_Families = all;
      m_Italic = true;
      m_Family = SlantedFallback(all);
    } else {
      m_Family = m_Families.front();
    }
  }
  ImGui::TextUnformatted("Your name");
  ImGui::SetNextItemWidth(-FLT_MIN);
  ImGui::InputTextWithHint("##name", "Type your name", m_Name, sizeof(m_Name));
  ImGui::SetNextItemWidth(font * 18.0f);
  if (ImGui::BeginCombo("##signature-font", m_Family.c_str())) {
    for (const std::string &family : m_Families)
      if (ImGui::Selectable(family.c_str(), family == m_Family))
        m_Family = family;
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  ImGui::Checkbox("Slanted", &m_Italic);
  for (size_t i = 0; i < std::size(Inks); ++i) {
    ImGui::PushID(static_cast<int>(i));
    if (i > 0)
      ImGui::SameLine();
    if (ImGui::RadioButton(i == 0 ? "Black" : "Blue", m_Ink == Inks[i]))
      m_Ink = Inks[i];
    ImGui::PopID();
  }

  // How it'll look, in the font itself.
  ImGui::Spacing();
  const ImVec2 min = ImGui::GetCursorScreenPos();
  // Never too small to show it (or for a font size above zero).
  const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, font * 10.0f),
                    std::max(ImGui::GetContentRegionAvail().y, font * 3.0f));
  ImDrawList *draw = ImGui::GetWindowDrawList();
  draw->AddRectFilled(min, ImVec2(min.x + size.x, min.y + size.y),
                      IM_COL32(255, 255, 255, 255), 4.0f);
  draw->AddRect(min, ImVec2(min.x + size.x, min.y + size.y),
                IM_COL32(0, 0, 0, 50), 4.0f);
  if (m_Name[0] != '\0') {
    DocumentCore::TextStyle style;
    style.Font = m_Family;
    style.Italic = m_Italic;
    ImFont *preview = TextFonts::Get(style);
    const float px = size.y * 0.55f;
    ImGui::PushFont(preview, px);
    ImVec2 text = ImGui::CalcTextSize(m_Name);
    if (text.x > size.x - font * 2.0f) {
      ImGui::PopFont();
      ImGui::PushFont(preview,
                      std::max(1.0f, px * (size.x - font * 2.0f) / text.x));
      text = ImGui::CalcTextSize(m_Name);
    }
    draw->AddText(ImVec2(min.x + (size.x - text.x) * 0.5f,
                         min.y + (size.y - text.y) * 0.5f),
                  IM_COL32((m_Ink >> 16) & 0xFF, (m_Ink >> 8) & 0xFF,
                           m_Ink & 0xFF, 255),
                  m_Name);
    ImGui::PopFont();
  }
  ImGui::Dummy(size);
}

bool SignatureDialog::RasterizeText(Image &out) {
  DocumentCore::Fonts::FontFile file;
  if (!DocumentCore::Fonts::Find(m_Family, false, m_Italic, file)) {
    m_Error = "There are no fonts to type it in.";
    return false;
  }
  std::ifstream in(file.Path, std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(in)),
                   std::istreambuf_iterator<char>());
  const auto *bytes = reinterpret_cast<const unsigned char *>(data.data());
  stbtt_fontinfo info;
  const int offset = stbtt_GetFontOffsetForIndex(bytes, file.Index & 0xFFFF);
  if (data.empty() || offset < 0 || !stbtt_InitFont(&info, bytes, offset)) {
    m_Error = "Couldn't read the font " + m_Family + ".";
    return false;
  }

  // The name's characters.
  std::vector<int> text;
  for (size_t i = 0; m_Name[i];) {
    const unsigned char c = static_cast<unsigned char>(m_Name[i]);
    int length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    int cp = length == 1 ? c : c & (0x7F >> length);
    for (int k = 1; k < length && m_Name[i + k]; ++k)
      cp = (cp << 6) | (static_cast<unsigned char>(m_Name[i + k]) & 0x3F);
    text.push_back(cp);
    i += length;
  }

  const float scale = stbtt_ScaleForPixelHeight(&info, TextPixels);
  int ascent = 0, descent = 0, gap = 0;
  stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
  // Slanted by shearing, when the font has no italic of its own.
  const float shear = m_Italic && !file.Italic ? 0.2f : 0.0f;
  float width = 0.0f;
  for (size_t i = 0; i < text.size(); ++i) {
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&info, text[i], &advance, &bearing);
    width += advance * scale;
    if (i + 1 < text.size())
      width += stbtt_GetCodepointKernAdvance(&info, text[i], text[i + 1]) * scale;
  }
  const int pad = int(TextPixels * 0.5f);
  const int w = int(std::ceil(width + shear * ascent * scale)) + pad * 2;
  const int h = int(std::ceil((ascent - descent) * scale)) + pad * 2;
  if (w <= pad * 2 || w > 20000) {
    m_Error = "That can't be typed in this font.";
    return false;
  }
  std::vector<float> coverage(size_t(w) * h, 0.0f);
  const float baseline = pad + ascent * scale;
  float x = static_cast<float>(pad);
  for (size_t i = 0; i < text.size(); ++i) {
    int x0, y0, x1, y1;
    const float shift = x - std::floor(x);
    stbtt_GetCodepointBitmapBoxSubpixel(&info, text[i], scale, scale, shift, 0,
                                        &x0, &y0, &x1, &y1);
    const int gw = x1 - x0, gh = y1 - y0;
    if (gw > 0 && gh > 0) {
      std::vector<unsigned char> glyph(size_t(gw) * gh);
      stbtt_MakeCodepointBitmapSubpixel(&info, glyph.data(), gw, gh, gw, scale,
                                        scale, shift, 0, text[i]);
      for (int gy = 0; gy < gh; ++gy)
        for (int gx = 0; gx < gw; ++gx) {
          // Rows above the baseline (y0 + gy < 0) lean right.
          const int px = int(std::floor(x)) + x0 + gx +
                         int(std::lround(-shear * float(y0 + gy)));
          const int py = int(baseline) + y0 + gy;
          if (px < 0 || px >= w || py < 0 || py >= h)
            continue;
          float &c = coverage[size_t(py) * w + px];
          c = std::max(c, glyph[size_t(gy) * gw + gx] / 255.0f);
        }
    }
    int advance = 0, bearing = 0;
    stbtt_GetCodepointHMetrics(&info, text[i], &advance, &bearing);
    x += advance * scale;
    if (i + 1 < text.size())
      x += stbtt_GetCodepointKernAdvance(&info, text[i], text[i + 1]) * scale;
  }
  out.Width = static_cast<uint32_t>(w);
  out.Height = static_cast<uint32_t>(h);
  Colour(coverage, m_Ink, out.Pixels);
  Crop(out.Width, out.Height, out.Pixels);
  return true;
}

void SignatureDialog::DrawPicture() {
  ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
  ImGui::TextDisabled("A photo or scan of your signature on white paper.");
  ImGui::PopTextWrapPos();
  if (ImGui::Button("Choose Picture...")) {
    std::string error;
    std::optional<fs::path> file =
        FileDialog::Open({{"Pictures", "png,jpg,jpeg"}}, m_PictureFolder, error);
    if (!error.empty())
      m_Error = error;
    if (file) {
      m_PictureFolder = file->parent_path();
      Image picture;
      if (ImageFile::ReadRGBA(*file, picture.Width, picture.Height,
                              picture.Pixels, m_Error)) {
        m_Picture = std::move(picture);
        m_Error.clear();
        ProcessPicture();
      }
    }
  }
  ImGui::SameLine();
  if (ImGui::Checkbox("Make the paper see-through", &m_SeeThrough) &&
      m_Picture.Width > 0)
    ProcessPicture();
  ImGui::Spacing();
  ShowPreview(m_Processed, ImGui::GetContentRegionAvail());
}

void SignatureDialog::ProcessPicture() {
  // At most this wide: a phone photo is far more than a signature needs.
  const uint32_t maxWidth = 1600;
  Image image;
  const float step = std::max(1.0f, float(m_Picture.Width) / maxWidth);
  image.Width = std::max(1u, uint32_t(m_Picture.Width / step));
  image.Height = std::max(1u, uint32_t(m_Picture.Height / step));
  image.Pixels.resize(size_t(image.Width) * image.Height * 4);
  for (uint32_t y = 0; y < image.Height; ++y)
    for (uint32_t x = 0; x < image.Width; ++x) {
      const uint32_t sx = std::min(m_Picture.Width - 1, uint32_t(x * step));
      const uint32_t sy = std::min(m_Picture.Height - 1, uint32_t(y * step));
      const uint8_t *s = &m_Picture.Pixels[(size_t(sy) * m_Picture.Width + sx) * 4];
      uint8_t *d = &image.Pixels[(size_t(y) * image.Width + x) * 4];
      std::memcpy(d, s, 4);
      if (m_SeeThrough) {
        // Light (paper) goes, dark (ink) stays, with a soft edge between.
        const float lum = (s[0] * 0.299f + s[1] * 0.587f + s[2] * 0.114f) / 255.0f;
        const float ink = std::clamp((0.86f - lum) / (0.86f - 0.55f), 0.0f, 1.0f);
        d[3] = static_cast<uint8_t>(s[3] * ink);
      }
    }
  if (m_SeeThrough)
    Crop(image.Width, image.Height, image.Pixels);
  m_Processed = std::move(image);
  m_PictureTexture.reset();
  if (m_Processed.Width > 0)
    m_PictureTexture = Ferret::Texture2D::Create(
        m_Processed.Pixels.data(), m_Processed.Width, m_Processed.Height);
  else
    m_Error = "There's no signature to see in that picture.";
}

void SignatureDialog::ShowPreview(const Image &image, ImVec2 size) {
  const ImVec2 min = ImGui::GetCursorScreenPos();
  const ImVec2 max(min.x + size.x, min.y + size.y);
  ImDrawList *draw = ImGui::GetWindowDrawList();
  // A light checkerboard, so what's see-through shows.
  draw->AddRectFilled(min, max, IM_COL32(255, 255, 255, 255), 4.0f);
  const float cell = 8.0f;
  draw->PushClipRect(min, max, true);
  for (float y = min.y; y < max.y; y += cell)
    for (float x = min.x + (int((y - min.y) / cell) % 2) * cell; x < max.x;
         x += cell * 2.0f)
      draw->AddRectFilled(ImVec2(x, y), ImVec2(x + cell, y + cell),
                          IM_COL32(0, 0, 0, 14));
  draw->PopClipRect();
  draw->AddRect(min, max, IM_COL32(0, 0, 0, 50), 4.0f);
  if (image.Width > 0 && m_PictureTexture) {
    const float pad = 8.0f;
    const float fit = std::min((size.x - pad * 2.0f) / image.Width,
                               (size.y - pad * 2.0f) / image.Height);
    const float w = image.Width * fit, h = image.Height * fit;
    const ImVec2 at(min.x + (size.x - w) * 0.5f, min.y + (size.y - h) * 0.5f);
    draw->AddImage(m_PictureTexture->GetImGuiTextureID(), at,
                   ImVec2(at.x + w, at.y + h));
  }
  ImGui::Dummy(size);
}

std::optional<fs::path> SignatureDialog::Keep(const Image &image) {
  std::error_code ec;
  fs::create_directories(m_Folder, ec);
  const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
  fs::path path = m_Folder / ("signature-" + std::to_string(stamp) + ".png");
  std::string error;
  if (!ImageFile::WriteRGBA(path, image.Width, image.Height, image.Pixels,
                            error)) {
    m_Error = error;
    return std::nullopt;
  }
  List();
  return path;
}

} // namespace DocumentViewer
