#pragma once

#include "Sepia/Document/ModuleLoader.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Ferret {
class Texture2D;
}

namespace Sepia {

// Paper for new documents. Letter or A4 to start with, from the locale.
enum class Paper { Letter, A4 };
DocumentCore::PageSize PaperSize(Paper paper);
// Letter where the locale's paper is (the US, Canada, Mexico...), else A4.
Paper LocalePaper();

// The page for starting a new document: for each format that can make
// documents, a blank one and its module's templates, as cards with a
// picture of their first page. Shown in place of the start page.
class TemplateGallery {
public:
  struct Action {
    enum Kind { None, Back, Create } Type = None;
    size_t Format = 0;
    std::string Template; // Empty: blank
  };

  // Loads the modules' template lists. Their pictures are made a few at a
  // time as the page is drawn.
  void Open(ModuleLoader &loader);
  // Lets the modules go (they unload unless a document uses them).
  void Close();
  bool IsOpen() const { return m_Open; }

  Paper &GetPaper() { return m_Paper; }

  // Draws in the space left in the current window.
  Action Draw(ModuleLoader &loader);

private:
  struct Card {
    std::string Id; // Empty: blank
    std::string Name, Description;
    std::shared_ptr<Ferret::Texture2D> Picture;
    DocumentCore::PageSize Size{0.0f, 0.0f}; // Its first page, once made
    bool Tried = false; // Made, or failed to
  };
  struct Format {
    size_t Index = 0;
    std::string Name;
    std::shared_ptr<LoadedModule> Module;
    std::string Error;
    std::vector<Card> Cards;
  };
  // Makes one card's picture, if one is still missing. True if it did.
  bool MakeOnePicture(ModuleLoader &loader);

  bool m_Open = false;
  Paper m_Paper = Paper::Letter;
  Paper m_PicturesPaper = Paper::Letter; // What the pictures show
  std::vector<Format> m_Formats;
};

} // namespace Sepia
