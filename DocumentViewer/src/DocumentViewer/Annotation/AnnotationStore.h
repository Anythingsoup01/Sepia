#pragma once

#include "DocumentViewer/Annotation/Annotation.h"

#include "DocumentCore/Edit.h"

#include <string>
#include <vector>

namespace DocumentViewer {

// The open document's highlights and notes, and the one undo history for
// everything edited in it. Changes stay here until the document is saved;
// the document loads them and its edit module stores them.
//
// A page edit (deleting, moving, rotating pages) moves annotations with
// their pages, and is one undo step with that change. Undoing it here also
// means undoing it in the document: Undo and Redo say when.
class AnnotationStore {
public:
  // Replaces everything, including undo. editable is false for a document
  // opened for viewing, or if its annotations couldn't be read (so they are
  // never overwritten); error says why, if anything went wrong.
  void Reset(const std::vector<DocumentCore::Annotation> &annotations,
             bool editable, std::string error);
  void Clear() { Reset({}, false, {}); }

  bool CanEdit() const { return m_Editable; }
  // Why loading or saving failed; empty when all is well.
  const std::string &GetError() const { return m_Error; }
  void SetError(std::string error) { m_Error = std::move(error); }

  const std::vector<Annotation> &GetAll() const { return m_Items; }
  // The format neutral part, to save.
  std::vector<DocumentCore::Annotation> GetForSaving() const;
  const Annotation *Find(uint64_t id) const;

  // Changed since loading or MarkSaved.
  bool IsModified() const { return m_Revision != m_SavedRevision; }
  void MarkSaved() { m_SavedRevision = m_Revision; }

  // Each of these is one undo step. They do nothing unless CanEdit.
  uint64_t Add(Annotation annotation); // Returns the new id, or 0
  // One step for them all; returns their new ids.
  std::vector<uint64_t> AddAll(std::vector<Annotation> annotations);
  void Update(const Annotation &annotation); // Matched by Id
  void Remove(uint64_t id);

  // Records a page edit the document has just made, as one undo step, and
  // moves annotations with their pages: those on removed pages go.
  void PagesMoved(const DocumentCore::PageMap &map);
  // Records pages the document has just turned, as one undo step, turning
  // their annotations with them. Each page comes with its size as shown
  // before turning; degrees is a multiple of 90, clockwise.
  struct TurnedPage {
    uint32_t Page = 0;
    DocumentCore::PageSize Size;
  };
  void PagesRotated(const std::vector<TurnedPage> &pages, int degrees);

  // Page edit steps are kept even when annotations can't be edited.
  // A change to what's drawn on pages (a form field's value), which leaves
  // annotations alone but is a step in the same history.
  void ContentEdited() { BeginChange(StepKind::Content); }
  // The same, taking annotations away in that step (the ones a redaction
  // removed from the pages with what was under them).
  void ContentEdited(const std::vector<uint64_t> &removed);

  // Where annotations are on the pages now, after the document laid its
  // pages out again (text that flows): placed is GetForSaving's list, in
  // the same order, with new places. Not a change: no undo step, nothing
  // to save.
  void Relocate(const std::vector<DocumentCore::Annotation> &placed);

  // Goes up with every change, undo or redo.
  uint64_t GetRevision() const { return m_Revision; }

  bool CanUndo() const { return !m_Undo.empty(); }
  bool CanRedo() const { return !m_Redo.empty(); }
  // What the next step was. Anything but Annotations is a document edit,
  // which the document must undo (or redo) too, before Undo (or Redo) here.
  enum class StepKind : uint8_t {
    Annotations, // Only here
    Pages,       // Pages added, removed, moved or turned
    Content,     // Pages kept, what's on them changed
  };
  StepKind UndoKind() const;
  StepKind RedoKind() const;
  void Undo();
  void Redo();
  // Forgets undo and redo, when the document can no longer follow them.
  void ClearHistory();

private:
  struct Step {
    std::vector<Annotation> Items; // As they were before the step
    StepKind Kind = StepKind::Annotations;
  };
  void BeginChange(StepKind kind);

private:
  bool m_Editable = false;
  std::string m_Error;

  std::vector<Annotation> m_Items;
  uint64_t m_NextId = 1;
  // Goes up with every change, undo or redo; saved state is a revision.
  uint64_t m_Revision = 0;
  uint64_t m_SavedRevision = 0;

  std::vector<Step> m_Undo; // Oldest first
  std::vector<Step> m_Redo;
};

} // namespace DocumentViewer
