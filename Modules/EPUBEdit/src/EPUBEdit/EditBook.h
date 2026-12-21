#pragma once

#include "EPUB/EPUBDocument.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

typedef struct _xmlDoc xmlDoc;
typedef struct _xmlNode xmlNode;

// An e-book opened for editing. Its XHTML files are kept parsed, and they
// are what's edited: each change is made to a chapter's document, which is
// then read again and laid out again. Saving writes the changed files back
// into the archive; everything else in it is copied as it was.
namespace EPUBEdit {

using DocumentCore::TextPosition;

class EditBook : public EPUB::EPUBDocument {
public:
  static std::unique_ptr<EditBook> Open(const std::filesystem::path &path,
                                        const std::filesystem::path &dataFolder,
                                        DocumentCore::OpenError &error,
                                        std::string &message);
  ~EditBook() override;

  // IFlowText's, without the interface (see EPUBEditDocument).
  bool PositionAt(uint32_t page, DocumentCore::Point point, TextPosition &out);
  bool CaretAt(TextPosition at, uint32_t &page, DocumentCore::Rect &caret);
  TextPosition Move(TextPosition from, DocumentCore::CaretMove move, float x);
  void Rects(TextPosition from, TextPosition to,
             std::vector<DocumentCore::PageRect> &out);
  std::string GetText(TextPosition from, TextPosition to);
  DocumentCore::FlowStyle StyleAt(TextPosition at);
  bool Replace(TextPosition from, TextPosition to, const std::string &text,
               bool typing, TextPosition &caret, bool &newStep, std::string &error);
  bool SetParagraphKind(TextPosition from, TextPosition to,
                        DocumentCore::ParagraphKind kind, std::string &error);
  bool SetAlignment(TextPosition from, TextPosition to,
                    DocumentCore::TextAlign align, std::string &error);
  bool SetBold(TextPosition from, TextPosition to, bool bold, std::string &error) {
    return SetEmphasis(from, to, true, bold, error);
  }
  bool SetItalic(TextPosition from, TextPosition to, bool italic,
                 std::string &error) {
    return SetEmphasis(from, to, false, italic, error);
  }
  bool StartChapter(TextPosition at, std::string &error);
  bool Clean(DocumentCore::Cleanup what, size_t &changed, std::string &error);
  DocumentCore::BookInfo GetInfo();
  bool SetInfo(const DocumentCore::BookInfo &info, std::string &error);

  uint64_t GetStepCount() const { return m_Steps; }
  bool CanUndo() const { return !m_Undo.empty(); }
  bool CanRedo() const { return !m_Redo.empty(); }
  bool Undo(std::string &error);
  bool Redo(std::string &error);
  bool IsModified() const { return TopId() != m_SavedId; }
  const std::filesystem::path &GetPath() const { return m_Path; }
  // copy: the book stays as it is, with its path, and still modified.
  bool Save(const std::filesystem::path &path,
            const std::vector<DocumentCore::Annotation> &annotations, bool copy,
            std::string &error);

protected:
  EditBook() = default;
  bool ReadChapters(std::string &message) override;

private:
  // ---- Files
  std::optional<std::string> ReadFile(const std::string &path) const;
  xmlDoc *DocAt(const std::string &path); // Parsed, kept; null if it can't be
  xmlDoc *ChapterDoc(uint32_t c);
  EPUB::Chapter ReadChapterNow(uint32_t c);
  bool IsMarkup(const EPUB::SpineItem &item) const;
  // The chapter read again and laid out again; Reindex after.
  void Refresh(uint32_t c);
  void RefreshAll();
  std::string OpfFolder() const;

  // ---- Undo
  struct Step {
    uint64_t Id = 0;
    bool Typing = false;
    // What each was before: a copy of a document (null if it didn't
    // exist), a changed file's bytes (nothing if it wasn't changed).
    std::map<std::string, xmlDoc *> Docs;
    std::map<std::string, std::optional<std::string>> Files;
    // The spine, contents, title and files taken out, if they changed.
    bool Structure = false;
    std::vector<EPUB::SpineItem> Spine;
    std::vector<EPUB::TocEntry> Contents;
    std::string Title, NavPath;
    std::set<std::string> Removed;
  };
  uint64_t TopId() const { return m_Undo.empty() ? 0 : m_Undo.back().Id; }
  // Starts a step, or carries on the last if it was typing too.
  Step &Begin(bool typing, bool &newStep);
  void Touch(const std::string &path);     // Before changing a document
  void TouchFile(const std::string &path); // Before changing another file
  void TouchStructure();                   // Before the spine or contents
  void Commit(bool newStep);
  void Abandon(bool newStep);              // Undoes a step that failed
  // Swaps the step's state with the book's: undoes it, or redoes it.
  void Exchange(Step &step);
  static void FreeStep(Step &step);

  // ---- Text in documents (EditText.cpp)
  struct DomPoint {
    xmlNode *Text = nullptr; // A text node
    size_t Offset = 0;       // Into its content
  };
  uint32_t LeadOf(const EPUB::Block &block) const { return block.Lead; }
  // Where an offset into a block is in its document; a text node is made
  // there if there isn't one.
  // offset is moved to where that is, if it was in text made up here (the
  // gap between table cells).
  bool PointAt(EPUB::Block &block, uint32_t &offset, DomPoint &out);
  // An empty paragraph made a blank line (a <br/> in it), as a word
  // processor shows one; an empty one would vanish from the page.
  void KeepBlankLine(xmlNode *element);
  // The block made the whole of an element of its own (a <p> around it).
  void Normalize(EPUB::Block &block);
  void DeleteInBlock(EPUB::Block &block, uint32_t from, uint32_t to,
                     std::vector<xmlNode *> &freed);
  void RemoveBlock(EPUB::Block &block, std::vector<xmlNode *> &freed);
  // b's content moved to the end of a's; b's element goes.
  void JoinBlocks(EPUB::Block &a, EPUB::Block &b, std::vector<xmlNode *> &freed,
                  const std::string &between = {});
  // Splits block at offset; the second half's element is returned.
  xmlNode *SplitBlock(EPUB::Block &block, uint32_t offset);
  // Deletes from..to: in one chapter, joining the paragraphs either side.
  void DeleteRange(Spot from, Spot to);
  bool JoinChapters(uint32_t c, std::string &error);
  // Links to the places moved go to where they are now; the documents
  // changed are returned, to read again.
  std::set<std::string> RetargetLinks(const std::map<std::string, std::string> &moved);
  void RefreshPaths(const std::set<std::string> &paths);
  bool SetEmphasis(TextPosition from, TextPosition to, bool bold, bool on,
                   std::string &error);
  DocumentCore::ParagraphKind KindOf(const EPUB::Block &block) const;
  // Paragraphs from..to touch, as spots of their starts.
  std::vector<Spot> ParagraphsIn(TextPosition from, TextPosition to) const;

  // ---- The package (EditPackage.cpp)
  xmlDoc *Opf() { return DocAt(m_Book.PackagePath()); }
  xmlNode *Metadata();
  xmlNode *ManifestItemFor(const std::string &path);
  std::string NewFilePath(const std::string &beside, const std::string &extension);
  std::string NewManifestId(const std::string &base);
  size_t JoinBrokenLines(std::string &error);
  size_t PlainFonts();
  size_t RebuildContents(std::string &error);
  std::string Serialize(xmlDoc *doc);

  std::filesystem::path m_Path;
  std::map<std::string, xmlDoc *> m_Docs; // By path in the archive
  std::map<std::string, std::string> m_Overlay; // Changed files' bytes
  std::set<std::string> m_Removed;              // Files taken out
  std::set<std::string> m_Dirty;                // Documents to write
  std::vector<Step> m_Undo, m_Redo;
  uint64_t m_NextId = 1, m_SavedId = 0;
  bool m_Typing = false; // The last step was typing, and nothing since
  uint64_t m_Steps = 0;  // New steps made
};

} // namespace EPUBEdit
