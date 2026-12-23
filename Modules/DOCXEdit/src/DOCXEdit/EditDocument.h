#pragma once

#include "DOCX/DOCXDocument.h"

#include "DocumentCore/FlowText.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// A Word document opened for editing. Its XML parts are kept parsed, and
// they are what's edited: each change is made to them in place (nothing
// is written again from Sepia's own idea of the document), then the
// document is read again and laid out again. Saving writes the changed
// parts back into the package; every other part is copied byte for byte.
//
// The text edited is the main story: its paragraphs, those in its tables
// too, in order. A position's paragraph counts through them.
namespace DOCXEdit {

using DocumentCore::TextPosition;

class EditDocument : public DOCX::DOCXDocument {
public:
  static std::unique_ptr<EditDocument> Open(const std::filesystem::path &path,
                                            DocumentCore::OpenError &error,
                                            std::string &message);
  // A new document from a template (see Templates::Build), not saved
  // anywhere yet: its path is empty, and it has nothing to save.
  static std::unique_ptr<EditDocument> Create(const DocumentCore::NewDocument &spec,
                                              DocumentCore::OpenError &error,
                                              std::string &message);
  ~EditDocument() override;

  // IFlowText's, without the interface (see DOCXEditDocument).
  bool PositionAt(uint32_t page, DocumentCore::Point point, TextPosition &out);
  bool CaretAt(TextPosition at, uint32_t &page, DocumentCore::Rect &caret);
  TextPosition Move(TextPosition from, DocumentCore::CaretMove move, float x);
  void Rects(TextPosition from, TextPosition to, std::vector<DocumentCore::PageRect> &out);
  std::string GetText(TextPosition from, TextPosition to);
  DocumentCore::FlowStyle StyleAt(TextPosition at);
  bool Replace(TextPosition from, TextPosition to, const std::string &text, bool typing,
               TextPosition &caret, bool &newStep, std::string &error);
  bool SetParagraphKind(TextPosition from, TextPosition to, DocumentCore::ParagraphKind kind,
                        std::string &error);
  bool SetAlignment(TextPosition from, TextPosition to, DocumentCore::TextAlign align,
                    std::string &error);
  bool SetBold(TextPosition from, TextPosition to, bool bold, std::string &error) {
    DocumentCore::TextFormat format;
    format.Set = DocumentCore::TextFormat::SetBold;
    format.Bold = bold;
    return SetTextFormat(from, to, format, error);
  }
  bool SetItalic(TextPosition from, TextPosition to, bool italic, std::string &error) {
    DocumentCore::TextFormat format;
    format.Set = DocumentCore::TextFormat::SetItalic;
    format.Italic = italic;
    return SetTextFormat(from, to, format, error);
  }

  // Formatting (EditFormat.cpp).
  bool SetTextFormat(TextPosition from, TextPosition to, const DocumentCore::TextFormat &format,
                     std::string &error);
  bool ClearFormatting(TextPosition from, TextPosition to, std::string &error);
  std::vector<std::string> ParagraphStyles();
  bool SetParagraphStyle(TextPosition from, TextPosition to, const std::string &style,
                         std::string &error);
  bool SetParagraphFormat(TextPosition from, TextPosition to,
                          const DocumentCore::ParagraphFormat &format, std::string &error);
  bool ChangeIndent(TextPosition from, TextPosition to, int steps, std::string &error);
  bool InsertBreak(TextPosition from, TextPosition to, DocumentCore::FlowBreak what,
                   TextPosition &caret, std::string &error);

  // Tables (EditTable.cpp).
  bool TableAt(TextPosition at, DocumentCore::TableCell &out);
  bool CellText(TextPosition at, int step, TextPosition &start, TextPosition &end);
  bool InsertTable(TextPosition at, uint32_t rows, uint32_t columns, TextPosition &caret,
                   std::string &error);
  bool EditTable(TextPosition from, TextPosition to, DocumentCore::TableEdit what,
                 TextPosition &caret, std::string &error);
  bool SetCellShading(TextPosition from, TextPosition to, std::optional<uint32_t> color,
                      std::string &error);

  // Pictures (EditPicture.cpp).
  bool InsertPicture(TextPosition from, TextPosition to, const std::string &path,
                     TextPosition &caret, std::string &error);
  bool PictureAt(TextPosition at, float &width, float &height);
  bool SetPictureSize(TextPosition at, float width, float height, std::string &error);

  // Notes, headers and footers, fields (EditNotes.cpp).
  bool InsertNote(TextPosition at, bool endnote, TextPosition &caret, std::string &error);
  bool DeleteNote(TextPosition at, bool onlyEmpty, TextPosition &caret, std::string &error);
  void ShowBreaks(bool on) { m_ShowBreaks = on; }
  bool GoToHeader(TextPosition at, bool footer, TextPosition &caret, std::string &error);
  bool InsertField(TextPosition from, TextPosition to, DocumentCore::FlowField what,
                   TextPosition &caret, std::string &error);
  void ShowSection(uint32_t section);
  // Charts (EditChart.cpp).
  bool InsertChart(TextPosition from, TextPosition to, DocumentCore::ChartType type,
                   TextPosition &caret, std::string &error);
  bool ChartAt(TextPosition at, DocumentCore::ChartData &out);
  bool SetChartData(TextPosition at, const DocumentCore::ChartData &data, std::string &error);
  // The chart part the drawing at a position shows, or empty.
  std::string ChartPartAt(TextPosition at);
  long NextDrawingId(); // For a new drawing's wp:docPr
  // Links and replacing (EditLinks.cpp).
  bool LinkAt(TextPosition at, std::string &target, TextPosition &start, TextPosition &end);
  bool SetLink(TextPosition from, TextPosition to, const std::string &target, std::string &error);
  bool ReplaceAll(const std::string &find, const std::string &with, bool matchCase,
                  uint32_t &count, std::string &error);
  // Page setup and section breaks (EditSection.cpp).
  bool GetPageSetup(TextPosition at, DocumentCore::PageSetup &out);
  bool SetPageSetup(TextPosition from, TextPosition to, bool everywhere,
                    const DocumentCore::PageSetup &setup, std::string &error);
  bool InsertSectionBreak(TextPosition from, TextPosition to, bool continuous,
                          TextPosition &caret, std::string &error);
  // The body's w:sectPr elements, a section's each, in order.
  std::vector<xmlNode *> SectionElements();
  // copyFrom: a header (or footer) part whose content (and pictures' links)
  // the new one starts with; empty for one empty paragraph.
  xmlNode *MakeHeader(uint32_t section, bool footer, int kind, std::string &error,
                      const std::string &copyFrom = {});
  std::vector<uint32_t> StoryParagraphs(int32_t story) const;
  void PageNumbersOf(uint32_t section, DocumentCore::PageSetup &out) const;
  void AddPageNumber(xmlNode *root, bool footer, DocumentCore::TextAlign align,
                     DocumentCore::PageNumberText text);
  bool SetSetting(const char *name, bool on, std::string &error);
  void FillPageNumber(xmlNode *sdt, DocumentCore::PageNumberText text);

  // Comments and tracked changes (EditReview.cpp).
public:
  bool GetChanges(std::vector<DocumentCore::FlowChange> &out);
  bool IsTrackingChanges() const { return m_Tracking; }
  bool SetTrackChanges(bool on, const std::string &author, std::string &error);
  bool ResolveChanges(TextPosition from, TextPosition to, bool accept, bool all, uint32_t &count,
                      std::string &error);
  bool GetComments(std::vector<DocumentCore::FlowComment> &out);
  bool AddComment(TextPosition from, TextPosition to, const std::string &text,
                  const std::string &author, std::string &error);
  bool SetCommentText(uint32_t index, const std::string &text, std::string &error);
  bool DeleteComment(uint32_t index, std::string &error);
  // Tables of contents (EditContents.cpp).
  bool InsertContents(TextPosition at, TextPosition &caret, std::string &error);
  bool UpdateContents(uint32_t &count, std::string &error);

private:
  // A new w:id (and, for a change, its author and date) on n.
  void Stamp(xmlNode *n, bool change = true);
  long NextId();
  std::string Now() const;
  // Text put in between TrackOpen and TrackClose wrapped in a w:ins.
  void WrapTracked(xmlNode *paragraph);
  void MarkDeleted(DOCX::Paragraph &p, uint32_t from, uint32_t to);
  void MarkDeletedNode(xmlNode *child, xmlNode *paragraph); // A run's child
  void MarkParagraph(xmlNode *paragraph, bool inserted);    // Its mark
  bool Resolve(xmlNode *n, bool accept);
  std::vector<int64_t> EditableOf(); // Each body paragraph's in m_Editable, or -1
  // Each TOC field's result made again; numbers: the pages it shows.
  bool BuildContents(uint32_t &count, std::string &numbers, std::string &error);
  void SettleContents(std::string numbers);
  std::map<uint32_t, std::string> PageNumbers(); // Body paragraph to its page, as shown
  static std::vector<xmlNode *> Elements(xmlNode *near, const std::string &xml);
  bool m_Tracking = false; // Edits are tracked changes
  bool m_Plain = false;    // Inside an edit that's being tracked: made plainly
  std::string m_Author = "Sepia";
  long m_NextMarkId = 0;
public:

  uint64_t GetStepCount() const { return m_Steps; }
  bool CanUndo() const { return !m_Undo.empty(); }
  bool CanRedo() const { return !m_Redo.empty(); }
  bool Undo(std::string &error);
  bool Redo(std::string &error);
  bool IsModified() const { return TopId() != m_SavedId; }
  const std::filesystem::path &GetPath() const { return m_Path; }
  // copy: the document stays as it is, with its path, and still modified.
  bool Save(const std::filesystem::path &path, bool copy, std::string &error);

private:
  EditDocument() = default;

  // ---- Parts
  xmlDoc *Doc(const std::string &part); // Kept; parsed the first time
  // Read again and laid out again, after the parts changed.
  void Refresh();
  const std::string &MainPart() const { return m_Package.MainPart(); }

  // ---- Undo
  struct Step {
    uint64_t Id = 0;
    bool Typing = false;
    // Each part changed, as it was before (null: it didn't exist).
    std::map<std::string, xmlDoc *> Docs;
  };
  uint64_t TopId() const { return m_Undo.empty() ? 0 : m_Undo.back().Id; }
  // Starts a step, or carries on the last if it was typing too.
  Step &Begin(bool typing, bool &newStep);
  void Touch(const std::string &part); // Before changing a part
  // Before changing the paragraphs from..to: the parts they're in.
  void TouchFor(TextPosition from, TextPosition to);
  // The part a paragraph's XML is in ("word/header1.xml").
  std::string PartOf(const xmlNode *element) const;
  void Commit(bool newStep);
  void DropOrphanNotes(); // Notes whose marks this step deleted
  void Abandon(bool newStep); // Undoes a step that failed or changed nothing
  void Exchange(Step &step);  // Swaps the step's parts with the document's
  static void FreeStep(Step &step);

  // ---- Positions
  uint32_t Count() const { return static_cast<uint32_t>(m_Editable.size()); }
  DOCX::Paragraph &Para(uint32_t k) { return m_Body.Paragraphs[m_Editable[k]]; }
  const DOCX::Paragraph &Para(uint32_t k) const { return m_Body.Paragraphs[m_Editable[k]]; }
  TextPosition Clamp(TextPosition at) const;
  // A range in order and clamped, and inside one story: what's past the
  // end of from's story is left out.
  void Order(TextPosition &from, TextPosition &to) const;
  // The stories edited: the main one, then headers, footers, notes and
  // text boxes. The first and one past the last paragraph of k's.
  uint32_t StoryStart(uint32_t k) const;
  uint32_t StoryEnd(uint32_t k) const;
  void FindEditable(); // m_Editable and m_Stories, after reading
  TextPosition MoveIn(TextPosition from, DocumentCore::CaretMove move, float x); // Move's, before page numbers
  // Where a byte of an editable paragraph is on the pages.
  struct Where {
    uint32_t Page = 0;
    const Placed *Item = nullptr;
    int Line = 0;
    float X = 0, Top = 0, Bottom = 0;
  };
  bool Locate(uint32_t k, uint32_t offset, Where &out);
  // An item's line: its start and end, without the space it wrapped at.
  void LineEnds(uint32_t model, int line, uint32_t &start, uint32_t &end);
  TextPosition OnLine(uint32_t k, int line, bool last, float x);

  // ---- Editing the XML (EditText.cpp)
  // Puts text (no paragraph breaks) at an offset of a paragraph. before:
  // only what's before the offset is still the paragraph's (the rest was
  // split off), so the text goes at the end of what's left.
  void InsertAt(DOCX::Paragraph &p, uint32_t offset, const std::string &text,
                bool before = false);
  // Puts text at the start of a paragraph's element.
  void InsertAtStart(xmlNode *element, const std::string &text);
  void DeleteIn(DOCX::Paragraph &p, uint32_t from, uint32_t to);
  void DeleteRange(TextPosition from, TextPosition to);
  // Splits a paragraph's element at an offset; the second half's element.
  xmlNode *SplitAt(uint32_t k, uint32_t offset);
  // The run formatting a paragraph made here starts with.
  xmlNode *RunPropertiesAt(const DOCX::Paragraph &p, uint32_t offset);
  void JoinElements(xmlNode *first, xmlNode *second, bool takeSecond);
  // Puts each piece of text from..to (its w:t, tab, break or object) in a
  // run of its own, and calls change with the run's properties (made if it
  // had none) and how the text looks now; true from change if it changed
  // them. A paragraph covered to its end has its mark's properties passed
  // too, with run null. Properties left empty are taken out. True if any
  // changed. The step is the caller's.
  using RunChange = std::function<bool(xmlNode *run, xmlNode *properties, const DOCX::Span &now)>;
  bool ForEachRun(TextPosition from, TextPosition to, const RunChange &change);
  static bool ApplyFormat(xmlNode *properties, const DOCX::Span &now,
                          const DocumentCore::TextFormat &format);
  // The name a style is shown by ("heading 1" is "Heading 1").
  static std::string DisplayName(const std::string &name);
  // The paragraphs' elements from..to touch, once each, in order.
  std::vector<xmlNode *> ElementsIn(TextPosition from, TextPosition to);
  // A relationship from a part to a target (relative to the part's folder)
  // of a kind ("image", "hyperlink"); its id. The relationships part is
  // made if there's none.
  std::string AddRelationship(const std::string &part, const std::string &kind,
                              const std::string &target, bool external = false);
  // [Content_Types].xml says what files with an extension are.
  void AddDefaultType(const std::string &extension, const std::string &contentType);
  // The w:drawing (or mc:AlternateContent) the picture character at is.
  xmlNode *PictureNode(TextPosition at);
  // A style's id, by its name and type ("footnote text", "paragraph"); made
  // from inner (its properties' XML) with the id given if it's missing.
  std::string EnsureStyle(const std::string &name, const std::string &type,
                          const std::string &id, const std::string &inner);
  // The styles part, made (with "Normal") if the document has none.
  std::string StylesPart(std::string &error);
  // Word's "Table Grid" style's id, made if the document hasn't got it.
  std::string TableGridStyle(std::string &error);
  // Where the paragraph element (or the first paragraph in a cell or
  // table) starts, or its last piece ends; {0, 0} if it isn't edited.
  TextPosition StartOf(xmlNode *element);
  TextPosition EndOf(xmlNode *element);
  // The width text has at paragraph k (twips): its page's, or its cell's.
  long TextWidth(uint32_t k);
  // The width inside the cell n is in, or else paragraph k's page's.
  long WidthAround(xmlNode *n, uint32_t k);
  // Styles and lists, made if the document hasn't got them.
  std::string StyleNamed(const std::string &name, DocumentCore::ParagraphKind kind,
                         std::string &error);
  std::string StyleName(const std::string &id);
  std::string DefaultParagraphStyle();
  std::string NextStyle(const std::string &id);
  std::string ListFor(bool bullets, uint32_t k, std::string &error);
  std::string NumberingPart(std::string &error);
  std::string PartFor(const std::string &kind, const char *root, const char *contentType,
                      std::string &error);

  std::filesystem::path m_Path;
  // What an edit changed, for Refresh to lay out again (the rest keeps
  // its layout): the paragraph elements it touched, those it removed, or
  // everything.
  std::set<xmlNode *> m_Changed;
  std::vector<xmlNode *> m_Removed;
  bool m_LayoutAll = false;
  std::map<std::string, xmlDoc *> m_Docs; // Parts kept parsed (null: none such)
  std::set<std::string> m_Dirty;          // Parts to write
  std::vector<uint32_t> m_Editable;       // Each editable paragraph's index in m_Body
  std::vector<uint32_t> m_Stories;        // Where each story starts in m_Editable
  uint32_t m_HintPage = 0; // Last clicked: a header's caret is on it, of all its pages
  std::vector<Step> m_Undo, m_Redo;
  uint64_t m_NextId = 1, m_SavedId = 0;
  bool m_Typing = false; // The last step was typing, and nothing since
  // Formatting chosen with nothing selected: what's typed there next has it.
  struct Pending {
    TextPosition At;
    DocumentCore::TextFormat Format;
  };
  std::optional<Pending> m_Pending;
  uint64_t m_Steps = 0;
};

} // namespace DOCXEdit
