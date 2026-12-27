#pragma once

#include "DocumentCore/FlowText.h"
#include "PPTX/PPTXDocument.h"
#include "PPTXEdit/Nodes.h"

#include <libxml/tree.h>

#include <list>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace PPTXEdit {

// The text on a presentation's slides, for editing. Every text box, shape
// and table cell with text is a story of its own: paragraphs are counted
// through them all, slide by slide, but moving the caret, selecting and
// deleting stay in one.
//
// Edits change the slide's XML in place, so whatever Sepia doesn't know
// about stays as it was, and the slide's new bytes are given to the
// document to draw and save from. Undo puts the bytes of the parts a step
// changed back. Changes to which slides there are (SlideDeck's) are steps
// in the same history.
//
// SlideText.cpp finds positions and moves the caret; SlideEdit.cpp makes
// the changes, and undoes them; SlideTable.cpp changes tables.
class SlideText : public DocumentCore::IFlowText {
public:
  using Position = DocumentCore::TextPosition;

  explicit SlideText(PPTX::PPTXDocument &slides);
  ~SlideText() override = default;

  bool PositionAt(uint32_t page, DocumentCore::Point point, Position &out) override;
  bool CaretAt(Position at, uint32_t &page, DocumentCore::Rect &caret) override;
  Position Move(Position from, DocumentCore::CaretMove move, float x) override;
  void RangeRects(Position from, Position to, std::vector<DocumentCore::PageRect> &out) override;
  std::string GetText(Position from, Position to) override;
  DocumentCore::FlowStyle StyleAt(Position at) override;
  void GetPrompts(uint32_t page, std::vector<DocumentCore::FlowPrompt> &out) override;

  bool Replace(Position from, Position to, const std::string &text, bool typing, Position &caret,
               bool &newStep, std::string &error) override;
  bool ReplaceAll(const std::string &find, const std::string &with, bool matchCase, uint32_t &count,
                  std::string &error) override;
  bool InsertBreak(Position from, Position to, DocumentCore::FlowBreak what, Position &caret,
                   std::string &error) override;
  bool SetParagraphKind(Position from, Position to, DocumentCore::ParagraphKind kind,
                        std::string &error) override;
  bool SetAlignment(Position from, Position to, DocumentCore::TextAlign align,
                    std::string &error) override;
  bool ChangeIndent(Position from, Position to, int steps, std::string &error) override;
  bool SetBold(Position from, Position to, bool bold, std::string &error) override;
  bool SetItalic(Position from, Position to, bool italic, std::string &error) override;
  bool SetTextFormat(Position from, Position to, const DocumentCore::TextFormat &format,
                     std::string &error) override;
  bool ClearFormatting(Position from, Position to, std::string &error) override;
  bool SetParagraphFormat(Position from, Position to, const DocumentCore::ParagraphFormat &format,
                          std::string &error) override;

  // A book's: slides have none of these.
  bool StartChapter(Position, std::string &error) override { return BooksOnly(error); }
  bool Clean(DocumentCore::Cleanup, size_t &changed, std::string &error) override {
    changed = 0;
    return BooksOnly(error);
  }
  DocumentCore::BookInfo GetInfo() override { return {}; }
  bool SetInfo(const DocumentCore::BookInfo &, std::string &error) override {
    return BooksOnly(error);
  }

  // Parts of the presentation changed, as one step: which slides there are.
  // Nothing for a part means it's as it was in the file, or isn't there.
  using Parts = std::map<std::string, std::optional<std::string>>;
  // what and join are as ChangeSlide's.
  void ChangeParts(Parts parts, const std::string &what = {}, bool join = false);
  // Puts parts in place of what's there, which parts has afterwards;
  // twice changes nothing. Not a step.
  void Exchange(Parts &parts);

  // A slide's XML, changed in place by something else (SlideShapes), as a
  // step, with other parts it needs changed. what says which change it
  // was: one that says the same can join the last step.
  void ChangeSlide(uint32_t slide, Parts others, const std::string &what = {}, bool join = false);
  // How a body's text (its txBody) fitted its box, to fit it again after a
  // change. resized: its box is what changed.
  struct Fitting {
    bool Known = false;
    bool Grows = false; // Its box is as tall as it is
    double Total = 0;
  };
  Fitting FitOf(uint32_t slide, const xmlNode *body);
  void FitAgain(uint32_t slide, const xmlNode *body, const Fitting &before, bool resized);
  // Where shapes' text is: each body's lines, on the page, and its end.
  struct TextPlace {
    const xmlNode *Body = nullptr;
    DocumentCore::Rect Lines, Box;
    bool Empty = true;
    Position Start, End;
  };
  std::vector<TextPlace> PlacesOf(uint32_t slide);
  // The changes edit makes, as one step.
  bool AsOneStep(const std::function<bool()> &edit);

  // A text body's text (all its paragraphs) made text, a line to a
  // paragraph, changing as little as does it, so what's the same keeps its
  // look. False if it was the same. Any body: a slide's notes too.
  static bool ChangeBody(xmlNode *body, uint32_t slide, const std::string &text);
  // One paragraph left, with nothing in it, that looks as the first did.
  static void EmptyBody(xmlNode *body, uint32_t slide);

  // Tables (SlideTable.cpp). With the ends of a selection in two cells of
  // one, everything here is done to the cells in the rectangle they make.
  bool TableAt(Position at, DocumentCore::TableCell &out) override;
  bool CellText(Position at, int step, Position &start, Position &end) override;
  bool EditTable(Position from, Position to, DocumentCore::TableEdit what, Position &caret,
                 std::string &error) override;
  bool SetCellShading(Position from, Position to, std::optional<uint32_t> color, std::string &error) override;
  // A table's rows made as tall as their text needs, and its frame as big
  // as its rows and columns: as they're drawn.
  void FitTable(uint32_t slide, xmlNode *table);
  // Deletes a table's frame and what only it used (SlideShapes').
  std::function<bool(uint32_t slide, xmlNode *frame, std::string &error)> RemoveFrame;

  uint64_t GetStepCount() const override { return m_StepCount; }

  bool CanUndo() const { return !m_Undo.empty(); }
  bool CanRedo() const { return !m_Redo.empty(); }
  bool Undo(std::string &error);
  bool Redo(std::string &error);
  bool IsModified() const { return m_State != m_Saved; }
  void MarkSaved() {
    m_Saved = m_State;
    m_Typing = false;
    m_What.clear();
  }

private:
  static bool BooksOnly(std::string &error) {
    error = "A presentation has no chapters or book details";
    return false;
  }

  // ---------------------------------------------------------------------
  // Finding (SlideText.cpp)

  // A slide's paragraphs: their text, and which body each is in.
  struct Index {
    uint32_t Slide = 0;
    std::vector<std::string> Texts;
    std::vector<uint32_t> Body;       // By paragraph
    std::vector<uint32_t> BodyStart;  // By body: its first paragraph; one more at the end
  };
  // A slide's text laid out, by paragraph.
  struct View {
    uint32_t Slide = 0;
    std::vector<PPTX::LaidBody> Bodies;
    // Which of Bodies, and which paragraph of it; -1 if it isn't drawn.
    std::vector<std::pair<int, int>> Paragraphs;
  };
  const Index &IndexOf(uint32_t slide);
  const View &ViewOf(uint32_t slide);
  void Forget(uint32_t slide); // Its index and layout, after a change
  void Recount(uint32_t slide);
  void CountAll();

  uint32_t Total() const { return m_Starts.back(); }
  uint32_t SlideOf(uint32_t paragraph) const;
  // Put inside the text, on a character and outside any field.
  Position Clamp(Position at, bool forward = false);
  // The first and last paragraphs of the story paragraph is in.
  std::pair<uint32_t, uint32_t> StoryOf(uint32_t paragraph);
  // from before to, both in from's story; false if there's no text at all.
  bool Order(Position &from, Position &to);
  const std::string &TextOf(uint32_t paragraph);
  using Stretch = std::pair<Position, Position>;
  // The text of each cell in the rectangle from and to make, when they're
  // in different cells of a table; nothing otherwise.
  std::vector<Stretch> CellsBetween(Position from, Position to);
  // Those, or from..to put in order; nothing if there's no text.
  std::vector<Stretch> StretchesOf(Position from, Position to);
  // The table cell (a:tc) a paragraph is in, or null.
  xmlNode *CellOf(uint32_t paragraph);
  Stretch TextIn(uint32_t slide, const xmlNode *cell);
  // Its layout, or null if it isn't drawn.
  const PPTX::LaidParagraph *LaidOf(uint32_t paragraph, const PPTX::LaidBody **body = nullptr);
  // The start of the character (or word) after or before offset.
  uint32_t Step(uint32_t paragraph, uint32_t offset, bool forward, bool word);
  // The place on a line nearest x (the layout's space).
  static uint32_t OffsetOn(const PPTX::LaidParagraph &p, int line, double x);

  // ---------------------------------------------------------------------
  // Changing (SlideEdit.cpp)

  struct Undone {
    Parts Was;           // What each part it changed was
    bool Deck = false;   // Which slides there are changed
    uint64_t State = 0; // The document's state on the step's other side
    bool Typing = false;
  };
  // Text from an offset in one paragraph to one in another (or the same) of
  // a body replaced: where what was put in ends, counted from the first.
  static Position ReplaceIn(xmlNode *first, uint32_t from, xmlNode *last, uint32_t to, uint32_t slide,
                            const std::string &text, const DocumentCore::TextFormat *format, const Palette &theme);
  // The a:p a paragraph is now.
  xmlNode *Element(uint32_t paragraph);
  Fitting FitOf(uint32_t slide, uint32_t body);
  void FitAgain(uint32_t slide, uint32_t body, const Fitting &before, bool resized = false);
  // The changed slides' XML handed over, as one step (or part of the one
  // before, for typing that goes on).
  bool Finish(const std::vector<uint32_t> &slides, bool typing, bool join, bool &newStep,
              std::string &error);
  void Swap(Undone &step);
  // Every paragraph from..to touches changed by change, as a step.
  template <typename F>
  bool EachParagraph(Position from, Position to, std::string &error, F &&change);
  // Every run (its a:rPr) of from..to changed.
  template <typename F> bool EachRun(Position from, Position to, std::string &error, F &&change);

  PPTX::PPTXDocument &m_Slides;
  std::vector<uint32_t> m_Starts; // By slide: its first paragraph; one more at the end
  std::map<std::string, uint32_t> m_Counts; // Slides' paragraphs, by part
  std::list<Index> m_Indexes;     // Most recent first
  std::list<View> m_Views;

  std::vector<Undone> m_Undo, m_Redo;
  uint64_t m_StepCount = 0;
  uint64_t m_State = 0, m_Saved = 0, m_NextState = 1;
  bool m_Typing = false;  // The last change was typing
  Position m_TypingAt;    // Where it left the caret
  bool m_Grouping = false, m_Grouped = false; // AsOneStep: in it, with a step made
  // How what's typed at a place next looks (SetTextFormat with nothing
  // selected), until the caret goes elsewhere.
  struct Pending {
    Position At;
    DocumentCore::TextFormat Format;
  };
  std::optional<Pending> m_Pending;
  std::string m_What;     // What ChangeSlide's last change was, if that was the last
};

} // namespace PPTXEdit
