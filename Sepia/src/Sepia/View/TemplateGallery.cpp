#include "Sepia/View/TemplateGallery.h"
#include "Sepia/UI/IconFont.h"
#include "Sepia/UI/Widgets.h"

#include "Ferret/Renderer/Texture.h"

#include <imgui.h>

#include <langinfo.h>
#include <locale.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace Sepia {

DocumentCore::PageSize PaperSize(Paper paper) {
  return paper == Paper::A4 ? DocumentCore::PageSize{595.28f, 841.89f}
                            : DocumentCore::PageSize{612.0f, 792.0f};
}

Paper LocalePaper() {
  // glibc gives the locale's paper height in millimetres: 279 for Letter.
  Paper paper = Paper::A4;
  if (locale_t locale = newlocale(LC_PAPER_MASK, "", nullptr)) {
    const auto height = static_cast<int>(
        reinterpret_cast<intptr_t>(nl_langinfo_l(_NL_PAPER_HEIGHT, locale)));
    if (height == 279)
      paper = Paper::Letter;
    freelocale(locale);
  }
  return paper;
}

void TemplateGallery::Open(ModuleLoader &loader) {
  m_Open = true;
  if (!m_Formats.empty())
    return;
  const auto &modules = loader.GetModules();
  for (size_t i = 0; i < modules.size(); ++i) {
    if (modules[i].Edit.Name.empty())
      continue;
    Format format;
    format.Index = i;
    format.Name = modules[i].Name;
    if (!loader.CanCreate(i))
      continue;
    ModuleLoader::TemplateList list = loader.GetTemplates(i);
    format.Module = list.Module;
    format.Error = list.Error;
    format.Cards.push_back({"", "Blank", "An empty page", nullptr, false});
    for (const DocumentCore::DocumentTemplate &t : list.Templates)
      format.Cards.push_back({t.Id, t.Name, t.Description, nullptr, false});
    m_Formats.push_back(std::move(format));
  }
}

void TemplateGallery::Close() {
  m_Open = false;
  m_Formats.clear(); // The pictures and the modules go
}

bool TemplateGallery::MakeOnePicture(ModuleLoader &loader) {
  if (m_PicturesPaper != m_Paper) {
    for (Format &format : m_Formats)
      for (Card &card : format.Cards)
        card.Tried = false; // Keep the old picture until the new one's made
    m_PicturesPaper = m_Paper;
  }
  for (Format &format : m_Formats) {
    if (!format.Module)
      continue;
    for (Card &card : format.Cards) {
      if (card.Tried)
        continue;
      card.Tried = true;
      DocumentCore::NewDocument spec;
      spec.Template = card.Id;
      spec.Paper = PaperSize(m_Paper);
      OpenDocumentResult made = loader.Create(format.Index, spec);
      if (!made.Doc || made.Doc->Get().GetPageCount() == 0)
        return true;
      DocumentCore::IDocument &document = made.Doc->Get();
      DocumentCore::PageSize size = document.GetPageSize(0);
      card.Size = size;
      // Twice what the card shows, for sharp high DPI screens.
      float scale = std::min(320.0f / std::max(size.Width, 1.0f),
                             420.0f / std::max(size.Height, 1.0f));
      DocumentCore::PageBitmap bitmap;
      if (document.RenderPage(0, scale, bitmap) && bitmap.IsValid())
        card.Picture = Ferret::Texture2D::Create(bitmap.Pixels.data(),
                                                 bitmap.Width, bitmap.Height);
      return true;
    }
  }
  return false;
}

TemplateGallery::Action TemplateGallery::Draw(ModuleLoader &loader) {
  Action action;
  // One picture a frame, so the page shows straight away and fills in.
  MakeOnePicture(loader);

  const float font = ImGui::GetFontSize();
  const float cardWidth = std::round(font * 11.5f);
  const float thumbHeight = std::round(cardWidth * 1.3f);
  const float cardHeight = thumbHeight + font * 3.4f;
  const float gap = font * 1.2f;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(gap * 2.0f, gap));
  ImGui::BeginChild("##templates", ImVec2(0, 0),
                    ImGuiChildFlags_AlwaysUseWindowPadding);
  ImGui::PopStyleVar();
  const float available = ImGui::GetContentRegionAvail().x;
  const int columns =
      std::max(1, static_cast<int>((available + gap) / (cardWidth + gap)));
  const float gridWidth = columns * cardWidth + (columns - 1) * gap;
  const float left =
      ImGui::GetCursorPosX() + std::max(0.0f, (available - gridWidth) * 0.5f);

  // Back, the heading, and the paper at the right.
  ImGui::Dummy(ImVec2(0, font * 0.5f));
  ImGui::SetCursorPosX(left);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Widgets::ToolbarPadding);
  if (Widgets::IconButton(Icons::ArrowLeft, "Back (Esc)") ||
      (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
       ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
    action.Type = Action::Back;
  ImGui::SameLine(0.0f, 8.0f);
  ImGui::PushFont(nullptr, font * 1.6f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("New document");
  ImGui::PopFont();
  const char *papers[] = {"Letter (8.5 x 11 in)", "A4 (210 x 297 mm)"};
  // Wide enough for the longest name, with its arrow.
  float paperWidth = 0.0f;
  for (const char *name : papers)
    paperWidth = std::max(paperWidth, ImGui::CalcTextSize(name).x);
  paperWidth += ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
  ImGui::SameLine();
  ImGui::SetCursorPosX(left + std::max(0.0f, gridWidth - paperWidth -
                                                 ImGui::CalcTextSize("Paper").x -
                                                 8.0f));
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("Paper");
  ImGui::SameLine(0.0f, 8.0f);
  ImGui::SetNextItemWidth(paperWidth);
  int paper = static_cast<int>(m_Paper);
  if (ImGui::Combo("##paper", &paper, papers, IM_ARRAYSIZE(papers)))
    m_Paper = static_cast<Paper>(paper);
  ImGui::PopStyleVar();

  if (m_Formats.empty()) {
    ImGui::Dummy(ImVec2(0, font));
    ImGui::SetCursorPosX(left);
    ImGui::TextDisabled("None of the formats here can make new documents.");
  }

  ImDrawList *draw = ImGui::GetWindowDrawList();
  for (const Format &format : m_Formats) {
    ImGui::Dummy(ImVec2(0, font * 0.8f));
    ImGui::SetCursorPosX(left);
    ImGui::PushFont(nullptr, font * 1.15f);
    ImGui::TextUnformatted(format.Name.c_str());
    ImGui::PopFont();
    if (!format.Module) {
      ImGui::SetCursorPosX(left);
      ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", format.Error.c_str());
      continue;
    }
    ImGui::Dummy(ImVec2(0, font * 0.3f));

    int shown = 0;
    for (const Card &card : format.Cards) {
      if (shown % columns == 0)
        ImGui::SetCursorPosX(left);
      else
        ImGui::SameLine(0.0f, gap);
      ++shown;
      ImGui::PushID((format.Name + "/" + card.Id).c_str());
      ImGui::InvisibleButton("##card", ImVec2(cardWidth, cardHeight));
      const bool hovered = ImGui::IsItemHovered();
      if (ImGui::IsItemClicked(ImGuiMouseButton_Left) ||
          (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter)))
        action = {Action::Create, format.Index, card.Id};
      if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetItemTooltip("%s", card.Description.c_str());
      }
      const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
      const float rounding = font * 0.4f;
      if (hovered || ImGui::IsItemActive())
        draw->AddRectFilled(min, max,
                            ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.5f),
                            rounding);
      const float pad = font * 0.6f;
      const ImVec2 tMin(min.x + pad, min.y + pad);
      const ImVec2 tMax(max.x - pad, min.y + thumbHeight);
      // The page standing on the bottom edge, with a shadow; or, until its
      // picture is made, a page's outline.
      DocumentCore::PageSize size = PaperSize(m_Paper);
      float aspect = size.Width / size.Height;
      if (card.Picture && card.Picture->GetHeight() > 0)
        aspect = float(card.Picture->GetWidth()) / float(card.Picture->GetHeight());
      const float w = tMax.x - tMin.x, h = tMax.y - tMin.y;
      const float pw = std::min(w, h * aspect), ph = pw / aspect;
      const ImVec2 pMin(std::round(tMin.x + (w - pw) * 0.5f),
                        std::round(tMax.y - ph));
      const ImVec2 pMax(pMin.x + pw, tMax.y);
      draw->AddRectFilled(ImVec2(pMin.x + 2, pMin.y + 3),
                          ImVec2(pMax.x + 2, pMax.y + 3), IM_COL32(0, 0, 0, 70),
                          2.0f);
      draw->AddRectFilled(pMin, pMax, IM_COL32_WHITE);
      if (card.Picture)
        draw->AddImage(card.Picture->GetImGuiTextureID(), pMin, pMax);
      else if (card.Id.empty()) {
        // Blank needs no picture: a plus in the middle says what it is.
        const float plus = font * 3.0f;
        ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(plus, FLT_MAX, 0.0f,
                                                        Icons::FilePlus);
        draw->AddText(ImGui::GetFont(), plus,
                      ImVec2(std::round((pMin.x + pMax.x - extent.x) * 0.5f),
                             std::round((pMin.y + pMax.y - extent.y) * 0.5f)),
                      IM_COL32(150, 150, 150, 255), Icons::FilePlus);
      }
      draw->AddRect(pMin, pMax, IM_COL32(0, 0, 0, 40));

      ImVec2 line(min.x + pad, min.y + thumbHeight + font * 0.5f);
      draw->AddText(line, ImGui::GetColorU32(ImGuiCol_Text), card.Name.c_str());
      line.y += font * 1.35f;
      const char *paperName = m_Paper == Paper::A4 ? "A4" : "Letter";
      const bool sideways = aspect > 1.0f;
      std::string details =
          std::string(paperName) + (sideways ? ", sideways" : "");
      // A page that isn't the paper (slides are always their own size)
      // says what it is instead.
      if (card.Size.Width > 0 && card.Size.Height > 0) {
        const float shortSide = std::min(card.Size.Width, card.Size.Height),
                    longSide = std::max(card.Size.Width, card.Size.Height);
        const float paperShort = std::min(size.Width, size.Height),
                    paperLong = std::max(size.Width, size.Height);
        if (std::fabs(shortSide - paperShort) > 2.0f ||
            std::fabs(longSide - paperLong) > 2.0f) {
          const float ratio = card.Size.Width / card.Size.Height;
          char inches[64];
          std::snprintf(inches, sizeof inches, "%.4g x %.4g in",
                        card.Size.Width / 72.0f, card.Size.Height / 72.0f);
          details = std::fabs(ratio - 16.0f / 9.0f) < 0.01f ? "Widescreen, 16:9"
                    : std::fabs(ratio - 4.0f / 3.0f) < 0.01f ? "Standard, 4:3"
                                                             : inches;
        }
      }
      draw->AddText(line, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                    details.c_str());
      ImGui::PopID();
      if (shown % columns == 0)
        ImGui::Dummy(ImVec2(0, gap * 0.5f));
    }
    if (shown % columns != 0)
      ImGui::Dummy(ImVec2(0, gap * 0.5f));
  }
  ImGui::Dummy(ImVec2(0, gap));
  ImGui::EndChild();
  return action;
}

} // namespace Sepia
