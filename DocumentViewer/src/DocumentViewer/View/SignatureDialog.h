#pragma once

#include "Ferret/Renderer/Texture.h"

#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace DocumentViewer {

// Making and choosing signatures, for the Sign tool. A signature is drawn
// with the mouse, typed in a handwriting font, or taken from a picture (a
// scan or photo, its paper made see-through), and kept as a transparent
// PNG in folder for next time.
class SignatureDialog {
public:
  explicit SignatureDialog(std::filesystem::path folder);

  void Open();
  // Draws the dialog while it's open (call every frame); the chosen
  // signature's picture, once.
  std::optional<std::filesystem::path> Draw();

private:
  enum class Tab { Saved, Draw, Type, Picture };
  // A finished signature: RGBA pixels, cropped to the ink.
  struct Image {
    uint32_t Width = 0, Height = 0;
    std::vector<uint8_t> Pixels;
  };

  void List(); // Reads the folder
  std::optional<std::filesystem::path> DrawSaved();
  void DrawCanvas();
  void DrawTyped();
  void DrawPicture();
  // Saves image in the folder; its path, or nothing (m_Error says why).
  std::optional<std::filesystem::path> Keep(const Image &image);
  Image RasterizeStrokes() const;
  bool RasterizeText(Image &out);
  void ProcessPicture();
  void ShowPreview(const Image &image, ImVec2 size);

private:
  std::filesystem::path m_Folder;
  bool m_OpenRequested = false;
  Tab m_Tab = Tab::Saved;
  bool m_PickTab = true; // Choose the tab on opening
  std::string m_Error;

  std::vector<std::filesystem::path> m_Saved; // Newest first
  std::map<std::filesystem::path, Ferret::Ref<Ferret::Texture2D>> m_Textures;
  std::optional<std::filesystem::path> m_ConfirmDelete;

  uint32_t m_Ink = 0x1A1A1A; // Black, or a blue: 0x1C3F94
  // Drawn: strokes in canvas widths (x 0..1, y 0..Aspect)
  std::vector<std::vector<ImVec2>> m_Strokes;
  bool m_Drawing = false;
  // Typed
  char m_Name[128] = {};
  std::string m_Family;
  std::vector<std::string> m_Families; // Handwriting ones first
  bool m_Italic = false;
  // A picture, as read, and as it'll be kept
  std::filesystem::path m_PictureFolder;
  Image m_Picture, m_Processed;
  bool m_SeeThrough = true;
  Ferret::Ref<Ferret::Texture2D> m_PictureTexture;
};

} // namespace DocumentViewer
