#pragma once

#include "DocumentCore/Edit.h"
#include "PPTX/PPTXDocument.h"
#include "PPTXEdit/SlideText.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace PPTXEdit {

// Which slides a presentation has, and their order: adding, copying,
// moving and deleting them. Each works out the parts to change (the list of
// slides in presentation.xml, its relationships, the slides' own parts) and
// hands them to SlideText, whose history they're a step in.
//
// Deleted slides' parts are only left out when the presentation is saved
// (Changed), with everything nothing else uses, so undo has them.
class SlideDeck {
public:
  SlideDeck(PPTX::PPTXDocument &slides, SlideText &text) : m_Slides(slides), m_Text(text) {}

  bool Delete(const std::vector<uint32_t> &pages, DocumentCore::PageMap &map, std::string &error);
  bool Move(const std::vector<uint32_t> &pages, uint32_t before, DocumentCore::PageMap &map,
            std::string &error);
  bool Duplicate(const std::vector<uint32_t> &pages, DocumentCore::PageMap &map, std::string &error);
  // The layouts a slide at a place can have: its neighbour's master's.
  std::vector<std::string> Layouts(uint32_t at);
  // New slides of a layout (-1: the one before's, or after a title slide
  // the one for content), with its boxes, empty.
  bool Insert(uint32_t at, uint32_t count, int layout, DocumentCore::PageMap &map, std::string &error);
  // The parts to change for a presentation of only these slides.
  bool Only(const std::vector<uint32_t> &pages, SlideText::Parts &parts, std::string &error);

  // For saving: the file's parts to leave out, and new ones to write.
  void Changed(std::set<std::string> &gone, std::set<std::string> &added);
  // [Content_Types].xml without the one and with the other.
  std::string ContentTypes(const std::set<std::string> &gone, const std::set<std::string> &added);

  // For what puts parts in and takes them out of slides (SlideShapes).
  void NoteOriginal(); // Before the first such change
  std::optional<std::string> Read(const std::string &part, const SlideText::Parts &parts) const;
  // A name for a new part like another's, with a number none has.
  std::string NewName(const std::string &like, const SlideText::Parts &parts);
  // A part copied with what belongs to it alone (charts, their data,
  // notes); pictures, layouts and the like are shared.
  std::string CopyPart(const std::string &part, std::map<std::string, std::string> &copied,
                       SlideText::Parts &parts);
  // What kind of part a new one is, where its extension doesn't say.
  void SetType(const std::string &part, const std::string &type) { m_Types[part] = type; }
  // A relationship from a part to another; its id, or empty if there can't
  // be one. base is the namespace relationships' types are in ("http://…
  // /relationships"), type which it is ("image").
  std::string Relate(const std::string &part, const std::string &base, const std::string &type,
                     const std::string &target, SlideText::Parts &parts) const;
  // Whether parts related this way can be more than one part's.
  static bool Shared(const std::string &type);
  static std::string Relative(const std::string &base, const std::string &target);
  static std::string NewId(const xmlNode *relationships);

private:
  // A slide as the presentation is to list it.
  struct Entry {
    int From = -1;     // Its index now; -1 for a new one
    std::string Part;  // A new one's
    bool Placed = false; // Moved or new: in the section of the one before it
  };
  // Lists entries as the presentation's slides.
  bool Arrange(const std::vector<Entry> &entries, SlideText::Parts &parts, std::string &error);
  // Links to parts that are going, taken out of what has them.
  void DropLinks(const std::set<std::string> &going, SlideText::Parts &parts);

  std::vector<std::string> LayoutParts(uint32_t at);
  std::string NewSlide(const std::string &layout, int neighbour, SlideText::Parts &parts);

  // Every part something refers to, from the package's own relationships.
  std::set<std::string> Reached() const;

  PPTX::PPTXDocument &m_Slides;
  SlideText &m_Text;
  bool m_Noted = false;
  std::set<std::string> m_Original;          // What was reached in the file
  std::map<std::string, std::string> m_Types; // New parts' content types
};

} // namespace PPTXEdit
