#pragma once

#include "DOCX/DOCXDocument.h"

#include "DocumentCore/FlowText.h"

#include <cstdint>
#include <filesystem>
#include <map>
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
    return SetEmphasis(from, to, "b", bold, error);
  }
  bool SetItalic(TextPosition from, TextPosition to, bool italic, std::string &error) {
    return SetEmphasis(from, to, "i", italic, error);
  }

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
  void Commit(bool newStep);
  void Abandon(bool newStep); // Undoes a step that failed or changed nothing
  void Exchange(Step &step);  // Swaps the step's parts with the document's
  static void FreeStep(Step &step);

  // ---- Positions
  uint32_t Count() const { return static_cast<uint32_t>(m_Editable.size()); }
  DOCX::Paragraph &Para(uint32_t k) { return m_Body.Paragraphs[m_Editable[k]]; }
  const DOCX::Paragraph &Para(uint32_t k) const { return m_Body.Paragraphs[m_Editable[k]]; }
  TextPosition Clamp(TextPosition at) const;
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
  bool SetEmphasis(TextPosition from, TextPosition to, const char *property, bool on,
                   std::string &error);
  // The paragraphs' elements from..to touch, once each, in order.
  std::vector<xmlNode *> ElementsIn(TextPosition from, TextPosition to);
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
  std::vector<Step> m_Undo, m_Redo;
  uint64_t m_NextId = 1, m_SavedId = 0;
  bool m_Typing = false; // The last step was typing, and nothing since
  uint64_t m_Steps = 0;
};

} // namespace DOCXEdit
