#include "DocumentViewer/View/StartPage.h"
#include "DocumentViewer/UI/Formats.h"
#include "DocumentViewer/UI/IconFont.h"
#include "DocumentViewer/UI/Widgets.h"

#include "Ferret/Renderer/Texture.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cfloat>
#include <chrono>
#include <ctime>
#include <system_error>
#include <vector>

namespace DocumentViewer {

namespace fs = std::filesystem;

// "Just now", "5 minutes ago", ... then the date.
static std::string WhenOpened(int64_t opened) {
  if (opened <= 0)
    return "";
  const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
  const int64_t ago = std::max<int64_t>(0, now - opened);
  auto plural = [](int64_t n, const char *unit) {
    return std::to_string(n) + " " + unit + (n == 1 ? "" : "s") + " ago";
  };
  if (ago < 60)
    return "Just now";
  if (ago < 3600)
    return plural(ago / 60, "minute");
  if (ago < 86400)
    return plural(ago / 3600, "hour");
  if (ago < 2 * 86400)
    return "Yesterday";
  if (ago < 7 * 86400)
    return plural(ago / 86400, "day");
  std::time_t t = static_cast<std::time_t>(opened);
  std::tm local{};
  localtime_r(&t, &local);
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%e %b %Y", &local);
  std::string date = buffer;
  date.erase(0, date.find_first_not_of(' '));
  return date;
}

// text, cut short with "..." to fit width.
static std::string Fit(const std::string &text, float width) {
  if (ImGui::CalcTextSize(text.c_str()).x <= width)
    return text;
  std::string cut = text;
  while (!cut.empty()) {
    // Back off one whole UTF-8 character.
    do
      cut.pop_back();
    while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
    if (ImGui::CalcTextSize((cut + "...").c_str()).x <= width)
      return cut + "...";
  }
  return "...";
}

static std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return s;
}

Ferret::Texture2D *StartPage::Thumbnail(const RecentDocuments &recent,
                                        const fs::path &path) {
  if (m_ThumbnailVersion != recent.GetThumbnailVersion()) {
    m_Thumbnails.clear(); // Some were written again
    m_ThumbnailVersion = recent.GetThumbnailVersion();
  }
  const std::string key = path.string();
  auto it = m_Thumbnails.find(key);
  if (it == m_Thumbnails.end()) {
    std::shared_ptr<Ferret::Texture2D> texture;
    fs::path file = recent.ThumbnailPath(path);
    std::error_code ec;
    if (!file.empty() && fs::exists(file, ec))
      texture = Ferret::Texture2D::Create(file);
    it = m_Thumbnails.emplace(key, texture).first;
  }
  return it->second.get();
}

StartPage::Action StartPage::Draw(
    RecentDocuments &recent,
    const std::function<bool(const fs::path &)> &canEdit) {
  Action action;
  const float font = ImGui::GetFontSize();
  const float cardWidth = std::round(font * 11.5f);
  const float thumbHeight = std::round(cardWidth * 1.25f);
  const float cardHeight = thumbHeight + font * 3.2f;
  const float gap = font * 1.2f;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(gap * 2.0f, gap));
  ImGui::BeginChild("##start", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar();
  const float available = ImGui::GetContentRegionAvail().x;
  const int columns = std::max(1, static_cast<int>((available + gap) / (cardWidth + gap)));
  const float gridWidth = columns * cardWidth + (columns - 1) * gap;
  const float left = ImGui::GetCursorPosX() + std::max(0.0f, (available - gridWidth) * 0.5f);
  const std::vector<RecentDocuments::Entry> &entries = recent.GetEntries();

  // Heading, search and Open.
  ImGui::Dummy(ImVec2(0, font * 0.5f));
  ImGui::SetCursorPosX(left);
  ImGui::PushFont(nullptr, font * 1.6f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Recent documents");
  ImGui::PopFont();
  const float searchWidth = font * 14.0f;
  auto buttonWidth = [&](const char *label) {
    return font * Widgets::IconScale + ImGui::CalcTextSize(label).x +
           Widgets::ToolbarPadding.x * 2.0f + 6.0f;
  };
  const float openWidth = buttonWidth("New...") + buttonWidth("Open...") + 8.0f;
  ImGui::SameLine();
  ImGui::SetCursorPosX(left + std::max(0.0f, gridWidth - searchWidth - openWidth - 8.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  ImGui::SetNextItemWidth(searchWidth);
  const std::string hint = std::string(Icons::Search) + "  Search";
  ImGui::InputTextWithHint("##recent-search", hint.c_str(), m_Search, sizeof(m_Search));
  ImGui::SameLine(0.0f, 8.0f);
  if (Widgets::IconLabelButton(Icons::FilePlusCorner, "New...",
                               "Start a new document, blank or from a template "
                               "(Ctrl+N)"))
    action.Type = Action::New;
  ImGui::SameLine(0.0f, 8.0f);
  if (Widgets::IconLabelButton(Icons::FolderOpen, "Open...", "Open a document (Ctrl+O)"))
    action.Type = Action::OpenDialog;
  ImGui::PopStyleVar();

  if (entries.empty()) {
    // Nothing yet: a hint where the cards will be.
    ImGui::Dummy(ImVec2(0, font * 6.0f));
    const char *lines[] = {"No recent documents",
                           "Documents you open will show up here. You can "
                           "also drop a file on the window, or start a new "
                           "one with New."};
    ImGui::PushFont(nullptr, font * 3.0f);
    float w = ImGui::CalcTextSize(Icons::FileText).x;
    ImGui::SetCursorPosX(left + (gridWidth - w) * 0.5f);
    ImGui::TextDisabled("%s", Icons::FileText);
    ImGui::PopFont();
    for (const char *line : lines) {
      w = ImGui::CalcTextSize(line).x;
      ImGui::SetCursorPosX(left + (gridWidth - w) * 0.5f);
      ImGui::TextDisabled("%s", line);
    }
    ImGui::EndChild();
    return action;
  }

  // Formats there are, as chips to show one at a time.
  std::vector<std::pair<Formats::Format, int>> formats;
  for (const auto &e : entries) {
    Formats::Format f = Formats::Of(e.Path);
    auto it = std::find_if(formats.begin(), formats.end(),
                           [&](auto &p) { return p.first.Badge == f.Badge; });
    if (it == formats.end())
      formats.push_back({f, 1});
    else
      ++it->second;
  }
  if (!m_Format.empty() &&
      std::none_of(formats.begin(), formats.end(),
                   [&](auto &p) { return p.first.Badge == m_Format; }))
    m_Format.clear();
  ImGui::Dummy(ImVec2(0, font * 0.3f));
  ImGui::SetCursorPosX(left);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, font);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(font * 0.8f, font * 0.25f));
  auto chip = [&](const std::string &label, uint32_t color, bool on) {
    ImGui::PushStyleColor(ImGuiCol_Button, on ? Widgets::ToImColor(color, 255)
                                              : Widgets::ToImColor(color, 40));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Widgets::ToImColor(color, on ? 230 : 90));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Widgets::ToImColor(color, 255));
    ImGui::PushStyleColor(ImGuiCol_Text, on ? IM_COL32_WHITE : ImGui::GetColorU32(ImGuiCol_Text));
    bool clicked = ImGui::Button(label.c_str());
    ImGui::PopStyleColor(4);
    return clicked;
  };
  if (chip("All  " + std::to_string(entries.size()), 0x868E96, m_Format.empty()))
    m_Format.clear();
  for (const auto &[format, count] : formats) {
    ImGui::SameLine(0.0f, 6.0f);
    if (chip(format.Badge + "  " + std::to_string(count), format.Color,
             m_Format == format.Badge))
      m_Format = m_Format == format.Badge ? std::string() : format.Badge;
    ImGui::SetItemTooltip("%s", format.Name.c_str());
  }
  ImGui::PopStyleVar(2);
  ImGui::Dummy(ImVec2(0, font * 0.6f));

  // The cards.
  const std::string search = Lower(m_Search);
  ImDrawList *draw = ImGui::GetWindowDrawList();
  int shown = 0;
  fs::path remove;
  for (const RecentDocuments::Entry &entry : entries) {
    const Formats::Format format = Formats::Of(entry.Path);
    const std::string name = entry.Path.filename().string();
    if (!m_Format.empty() && format.Badge != m_Format)
      continue;
    if (!search.empty() && Lower(entry.Path.string()).find(search) == std::string::npos)
      continue;
    std::error_code ec;
    const bool missing = !fs::exists(entry.Path, ec);

    if (shown % columns == 0)
      ImGui::SetCursorPosX(left);
    else
      ImGui::SameLine(0.0f, gap);
    ++shown;
    ImGui::PushID(entry.Path.string().c_str());
    ImGui::InvisibleButton("##card", ImVec2(cardWidth, cardHeight));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
        (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter))) {
      if (missing) {
        m_Missing = entry.Path;
        ImGui::OpenPopup("##missing");
      } else {
        action = {Action::Open, entry.Path};
      }
    }
    if (ImGui::BeginPopupContextItem("##card-menu")) {
      if (ImGui::MenuItem("Open", nullptr, false, !missing))
        action = {Action::Open, entry.Path};
      if (ImGui::MenuItem("Open for Editing", nullptr, false,
                          !missing && canEdit(entry.Path)))
        action = {Action::OpenForEditing, entry.Path};
      ImGui::Separator();
      if (ImGui::MenuItem("Copy Path"))
        ImGui::SetClipboardText(entry.Path.string().c_str());
      if (ImGui::MenuItem("Remove from List"))
        remove = entry.Path;
      ImGui::EndPopup();
    }
    if (hovered) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      ImGui::SetItemTooltip("%s\n%s%s\nOpened %s", entry.Path.string().c_str(),
                            format.Name.c_str(),
                            missing ? " (the file is no longer there)" : "",
                            Lower(WhenOpened(entry.Opened)).c_str());
    }

    // Card, then the page's picture (or the format's colour) in it.
    const float rounding = font * 0.4f;
    if (hovered || ImGui::IsItemActive())
      draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.5f), rounding);
    const float pad = font * 0.6f;
    ImVec2 tMin(min.x + pad, min.y + pad), tMax(max.x - pad, min.y + thumbHeight);
    const ImU32 fade = missing ? IM_COL32(255, 255, 255, 90) : IM_COL32_WHITE;
    Ferret::Texture2D *picture = Thumbnail(recent, entry.Path);
    if (picture && picture->GetWidth() > 0 && picture->GetHeight() > 0) {
      // Fit, standing on the bottom edge, with a shadow.
      float w = tMax.x - tMin.x, h = tMax.y - tMin.y;
      float aspect = float(picture->GetWidth()) / float(picture->GetHeight());
      float pw = std::min(w, h * aspect), ph = pw / aspect;
      ImVec2 pMin(std::round(tMin.x + (w - pw) * 0.5f), std::round(tMax.y - ph));
      ImVec2 pMax(pMin.x + pw, tMax.y);
      draw->AddRectFilled(ImVec2(pMin.x + 2, pMin.y + 3), ImVec2(pMax.x + 2, pMax.y + 3),
                          IM_COL32(0, 0, 0, 70), 2.0f);
      draw->AddImage(picture->GetImGuiTextureID(), pMin, pMax, ImVec2(0, 0),
                     ImVec2(1, 1), fade);
      draw->AddRect(pMin, pMax, IM_COL32(0, 0, 0, 40));
    } else {
      draw->AddRectFilled(tMin, tMax, Widgets::ToImColor(format.Color, missing ? 20 : 45),
                          rounding);
      float size = font * 3.5f;
      ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, Icons::FileText);
      draw->AddText(ImGui::GetFont(), size,
                    ImVec2(std::round((tMin.x + tMax.x - extent.x) * 0.5f),
                           std::round((tMin.y + tMax.y - extent.y) * 0.5f)),
                    Widgets::ToImColor(format.Color, missing ? 90 : 220), Icons::FileText);
    }
    // The format's badge, at the picture's bottom left.
    {
      ImVec2 text = ImGui::CalcTextSize(format.Badge.c_str());
      ImVec2 bMin(tMin.x + 4.0f, tMax.y - text.y - 8.0f);
      ImVec2 bMax(bMin.x + text.x + 10.0f, tMax.y - 4.0f);
      draw->AddRectFilled(bMin, bMax, Widgets::ToImColor(format.Color, missing ? 120 : 255), 3.0f);
      draw->AddText(ImVec2(bMin.x + 5.0f, bMin.y + 2.0f), IM_COL32_WHITE, format.Badge.c_str());
    }
    if (missing) {
      const char *label = "Missing";
      ImVec2 text = ImGui::CalcTextSize(label);
      draw->AddText(ImVec2(std::round((tMin.x + tMax.x - text.x) * 0.5f), tMin.y + 6.0f),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
    }
    // Name, and when it was opened.
    const float textWidth = cardWidth - pad * 2.0f;
    ImVec2 line(min.x + pad, min.y + thumbHeight + font * 0.5f);
    draw->AddText(line, ImGui::GetColorU32(missing ? ImGuiCol_TextDisabled : ImGuiCol_Text),
                  Fit(name, textWidth).c_str());
    std::string details = WhenOpened(entry.Opened);
    if (entry.Pages > 0)
      details = std::to_string(entry.Pages) + (entry.Pages == 1 ? " page" : " pages") +
                (details.empty() ? "" : "  " + details);
    line.y += font * 1.35f;
    draw->AddText(line, ImGui::GetColorU32(ImGuiCol_TextDisabled), Fit(details, textWidth).c_str());
    ImGui::PopID();
    if (shown % columns == 0)
      ImGui::Dummy(ImVec2(0, gap * 0.5f));
  }
  if (shown == 0) {
    ImGui::SetCursorPosX(left);
    ImGui::TextDisabled("No documents match.");
  }

  // A card for a file that's gone.
  if (ImGui::BeginPopup("##missing")) {
    ImGui::Text("%s is no longer there.", m_Missing.filename().string().c_str());
    ImGui::TextDisabled("%s", m_Missing.parent_path().string().c_str());
    ImGui::Spacing();
    if (ImGui::Button("Remove from List")) {
      remove = m_Missing;
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Keep"))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  if (!remove.empty()) {
    recent.Remove(remove);
    m_Thumbnails.erase(remove.string());
  }

  // Clear the list, below it.
  ImGui::Dummy(ImVec2(0, gap));
  ImGui::SetCursorPosX(left);
  if (ImGui::SmallButton("Clear List"))
    ImGui::OpenPopup("##clear");
  if (ImGui::BeginPopup("##clear")) {
    ImGui::TextUnformatted("Forget every recent document?");
    ImGui::TextDisabled("The files themselves stay where they are.");
    if (ImGui::Button("Clear")) {
      recent.Clear();
      m_Thumbnails.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
      ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  ImGui::EndChild();
  return action;
}

} // namespace DocumentViewer
