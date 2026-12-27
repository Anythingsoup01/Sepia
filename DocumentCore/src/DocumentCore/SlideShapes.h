#pragma once

#include "DocumentCore/FlowText.h"
#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace DocumentCore {

// Something on a slide that can be picked up: a shape, a text box, a
// picture, a table... A group counts as one. Not what the slide's layout
// draws.
struct SlideShape {
  enum Kind : uint8_t {
    Shape,   // Any outline, or a text box
    Line,    // A straight line, from one corner of its box to the other
    Picture,
    Group,
    Table,
    Other,   // Charts, diagrams, embedded objects
  } Type = Shape;
  uint32_t Index = 0; // From the back to the front
  std::string Name;   // As the presentation has it ("Rectangle 4")
  Rect Box;           // Before it's turned about its middle
  float Rotation = 0; // Degrees clockwise
  // A line goes from its box's top left to its bottom right; flipped, from
  // its right (FlipH), or bottom (FlipV).
  bool FlipH = false, FlipV = false;
  bool KeepsRatio = false; // Resizing keeps its proportions, as a picture's
  bool Turns = true;       // Can be rotated
  bool Solid = false;      // A click anywhere inside is on it, not through it

  // Its text: where its lines are, on the page (each cell, for a table);
  // whether a click in its box but not on them types too, if there's
  // nothing else there; and where its text ends, to type there.
  std::vector<Rect> TextAreas;
  bool TypesAnywhere = false;
  bool HasText = false; // Any at all
  bool CanType = false;
  TextPosition TextEnd;
};

struct NewSlideShape {
  // A DrawingML outline ("rect", "ellipse", "rightArrow"...), "line",
  // "arrow" (a line with a head at its end), or "text" for a text box.
  std::string Outline = "rect";
  Rect Box;
  bool FlipH = false, FlipV = false; // Lines': as SlideShape's
};

enum class ShapeOrder : uint8_t { ToFront, Forward, Backward, ToBack };

// Shapes on slides, for an EditFeature_Slides document
// (IEditableDocument::AsSlideShapes). Read again after any edit: indices
// change. Each edit is one step of the document's history, counted by
// IFlowText::GetStepCount.
class ISlideShapes {
public:
  virtual ~ISlideShapes() = default;

  virtual void GetShapes(uint32_t page, std::vector<SlideShape> &out) = 0;
  // Puts shapes where their Box, Rotation, FlipH and FlipV now say. Text
  // that fits its box, or the other way round, is fitted again. join: part
  // of the last step, if that placed the same shapes (nudging).
  virtual bool PlaceShapes(uint32_t page, const std::vector<SlideShape> &shapes, bool join,
                           std::string &error) = 0;
  // In front of the rest; index is set to its own.
  virtual bool AddShape(uint32_t page, const NewSlideShape &shape, uint32_t &index,
                        std::string &error) = 0;
  // At its natural size, or less to fit the slide, about a point.
  virtual bool AddPicture(uint32_t page, Point centre, const std::filesystem::path &file,
                          uint32_t &index, std::string &error) = 0;
  virtual bool RemoveShapes(uint32_t page, const std::vector<uint32_t> &indices,
                            std::string &error) = 0;
  // Copies, in front of the rest and a little down and right of what
  // they're of.
  virtual bool DuplicateShapes(uint32_t page, const std::vector<uint32_t> &indices,
                               std::vector<uint32_t> &copies, std::string &error) = 0;
  // indices are set to where the shapes are now.
  virtual bool OrderShapes(uint32_t page, std::vector<uint32_t> &indices, ShapeOrder order,
                           std::string &error) = 0;
};

} // namespace DocumentCore
