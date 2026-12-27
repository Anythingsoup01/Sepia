#pragma once

#include "DocumentCore/SlideShapes.h"
#include "PPTX/PPTXDocument.h"
#include "PPTXEdit/Nodes.h"
#include "PPTXEdit/SlideDeck.h"
#include "PPTXEdit/SlideText.h"

#include <set>
#include <string>
#include <vector>

namespace PPTXEdit {

// The shapes on slides: moved, turned, resized, added, copied, deleted and
// put in front of one another, in the slide's XML in place. Steps in
// SlideText's history, with the parts pictures and copied charts bring.
class SlideShapes : public DocumentCore::ISlideShapes {
public:
  SlideShapes(PPTX::PPTXDocument &slides, SlideText &text, SlideDeck &deck);

  void GetShapes(uint32_t page, std::vector<DocumentCore::SlideShape> &out) override;
  bool PlaceShapes(uint32_t page, const std::vector<DocumentCore::SlideShape> &shapes, bool join,
                   std::string &error) override;
  bool AddShape(uint32_t page, const DocumentCore::NewSlideShape &shape, uint32_t &index,
                std::string &error) override;
  bool AddPicture(uint32_t page, DocumentCore::Point centre, const std::filesystem::path &file,
                  uint32_t &index, std::string &error) override;
  // SlideInsert.cpp
  bool AddTable(uint32_t page, uint32_t rows, uint32_t columns, uint32_t &index, std::string &error) override;
  bool AddChart(uint32_t page, DocumentCore::ChartType type, uint32_t &index, std::string &error) override;
  bool GetChart(uint32_t page, uint32_t index, DocumentCore::ChartData &out) override;
  bool SetChart(uint32_t page, uint32_t index, const DocumentCore::ChartData &data, std::string &error) override;
  // SlideNotes.cpp
  bool SetNotes(uint32_t page, const std::string &text, bool join, std::string &error) override;
  bool RemoveShapes(uint32_t page, const std::vector<uint32_t> &indices, std::string &error) override;
  bool DuplicateShapes(uint32_t page, const std::vector<uint32_t> &indices, std::vector<uint32_t> &copies,
                       std::string &error) override;
  bool OrderShapes(uint32_t page, std::vector<uint32_t> &indices, DocumentCore::ShapeOrder order,
                   std::string &error) override;
  bool SetLook(uint32_t page, const std::vector<uint32_t> &indices, const DocumentCore::ShapeLook &look,
               std::string &error) override;
  bool FormatText(uint32_t page, const std::vector<uint32_t> &indices, const TextEdit &edit,
                  std::string &error) override;
  std::vector<uint32_t> GetThemeColors(uint32_t page) override;

private:
  // One shape's look changed, or those in a group; false if none of it was.
  bool Paint(uint32_t page, xmlNode *shape, const DocumentCore::ShapeLook &look, const Palette &theme);
  // Those shapes, in order; false (with error) if any isn't there.
  bool Find(uint32_t page, const std::vector<uint32_t> &indices, std::vector<PPTX::PlacedShape> &all,
            std::set<uint32_t> &which, std::string &error);
  // The slide's tree of shapes.
  xmlNode *TreeOf(uint32_t page);
  // An id no shape on the slide has.
  long NewShapeId(uint32_t page);
  // xml (one p: element) put in front of everything.
  xmlNode *PutIn(uint32_t page, const std::string &xml);
  // Where a new table or chart (kind "tbl" or "chart") goes: into the place
  // of an empty placeholder for one, whose element Instead is, or in the
  // middle of the slide with this share of its size.
  struct Room {
    double X = 0, Y = 0, W = 0, H = 0;
    xmlNode *Instead = nullptr;
    uint32_t Index = 0; // Instead's
  };
  Room RoomFor(uint32_t page, const std::string &kind, double across, double down);
  // A p:graphicFrame holding data put there; its index.
  bool PutFrame(uint32_t page, const Room &room, const std::string &name, const std::string &data, uint32_t &index);
  // The chart part a frame shows, or empty.
  std::string ChartPart(uint32_t page, const xmlNode *frame);
  // Makes a presentation's master for notes pages, which each goes by; its
  // part, or empty.
  std::string NewNotesMaster(const std::string &relationships, bool strict, SlideText::Parts &parts);
  // The slide's namespaces, for xml put in it: ISO's strict ones or the
  // usual.
  std::string Declarations(uint32_t page, std::string *relationships = nullptr);

  PPTX::PPTXDocument &m_Slides;
  SlideText &m_Text;
  SlideDeck &m_Deck;
};

} // namespace PPTXEdit
