#pragma once

#include "DocumentCore/FlowText.h"
#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace DocumentCore {

enum class LineDash : uint8_t { Solid, Dots, Dashes, DashDot, LongDashes };
enum class TextAnchor : uint8_t { Top, Middle, Bottom };

// How a shape is painted; as a change to one, only what Set names.
struct ShapeLook {
  enum Field : uint32_t {
    SetFill = 1 << 0,
    SetOpacity = 1 << 1,
    SetLine = 1 << 2,
    SetLineWidth = 1 << 3,
    SetDash = 1 << 4,
    SetArrowStart = 1 << 5, // Lines' only
    SetArrowEnd = 1 << 6,
    SetAnchor = 1 << 7,
  };
  uint32_t Set = 0;
  std::optional<uint32_t> Fill; // 0xRRGGBB; none: not filled
  float Opacity = 1.0f;         // The fill's, 0 to 1
  std::optional<uint32_t> Line; // None: no outline
  float LineWidth = 1.0f;       // Points
  LineDash Dash = LineDash::Solid;
  bool ArrowStart = false, ArrowEnd = false;
  TextAnchor Anchor = TextAnchor::Top; // Where its text sits
};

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
    Chart,
    Other,   // Diagrams, embedded objects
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
  // Text in it that FormatText changes (a table's and a group's too), and
  // where the first of it starts.
  bool CanFormatText = false;
  TextPosition TextStart;

  // How it's painted (a group: the first shape in it), and what of that
  // can be changed.
  ShapeLook Look;
  bool OtherFill = false; // A gradient, picture or pattern: not in Look
  bool CanFill = false, CanOutline = false;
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
  // A table of empty cells, or a chart with made-up data to change: in an
  // empty box the slide's layout has for one, if there is one, or else in
  // the middle.
  virtual bool AddTable(uint32_t page, uint32_t rows, uint32_t columns, uint32_t &index,
                        std::string &error) = 0;
  virtual bool AddChart(uint32_t page, ChartType type, uint32_t &index, std::string &error) = 0;
  // What a chart shows (false if it's not one that can be read), and
  // changing it.
  virtual bool GetChart(uint32_t page, uint32_t index, ChartData &out) = 0;
  virtual bool SetChart(uint32_t page, uint32_t index, const ChartData &data, std::string &error) = 0;
  virtual bool RemoveShapes(uint32_t page, const std::vector<uint32_t> &indices,
                            std::string &error) = 0;
  // Copies, in front of the rest and a little down and right of what
  // they're of.
  virtual bool DuplicateShapes(uint32_t page, const std::vector<uint32_t> &indices,
                               std::vector<uint32_t> &copies, std::string &error) = 0;
  // indices are set to where the shapes are now.
  virtual bool OrderShapes(uint32_t page, std::vector<uint32_t> &indices, ShapeOrder order,
                           std::string &error) = 0;
  // Changes how shapes are painted; those that can't be that way (a
  // picture's fill, a table) are left alone.
  virtual bool SetLook(uint32_t page, const std::vector<uint32_t> &indices, const ShapeLook &look,
                       std::string &error) = 0;
  // edit done to all the text in shapes, a stretch at a time, as one step.
  using TextEdit = std::function<bool(IFlowText &, TextPosition from, TextPosition to, std::string &error)>;
  virtual bool FormatText(uint32_t page, const std::vector<uint32_t> &indices, const TextEdit &edit,
                          std::string &error) = 0;
  // The slide's theme's colours, to offer. One given back as a shape's or
  // text's colour follows the theme.
  virtual std::vector<uint32_t> GetThemeColors(uint32_t page) = 0;
  // A slide's speaker notes (IDocument::GetPageNotes) made text; what's the
  // same in them keeps its look. join: part of the last step, if that was
  // the same slide's notes (typing).
  virtual bool SetNotes(uint32_t page, const std::string &text, bool join, std::string &error) = 0;
};

} // namespace DocumentCore
