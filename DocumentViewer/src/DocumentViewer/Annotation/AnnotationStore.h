#pragma once

#include "DocumentViewer/Annotation/Annotation.h"

#include <functional>
#include <string>
#include <vector>

namespace DocumentViewer {

// The open document's highlights and notes, with undo. It doesn't know where
// they are kept: the document loads them, and every change is handed to the
// save function, which passes them back to the document's edit module.
class AnnotationStore {
public:
  using SaveFunction =
      std::function<void(const std::vector<DocumentCore::Annotation> &)>;

  // Replaces everything, including undo. editable is false for a document
  // opened for viewing, or if its annotations couldn't be read (so they are
  // never overwritten); error says why, if anything went wrong.
  void Reset(const std::vector<DocumentCore::Annotation> &annotations,
             bool editable, std::string error, SaveFunction save);
  void Clear() { Reset({}, false, {}, {}); }

  bool CanEdit() const { return m_Editable; }
  // Why loading or the last save failed; empty when all is well.
  const std::string &GetError() const { return m_Error; }
  void SetError(std::string error) { m_Error = std::move(error); }

  const std::vector<Annotation> &GetAll() const { return m_Items; }
  const Annotation *Find(uint64_t id) const;

  // Each of these is one undo step. They do nothing unless CanEdit.
  uint64_t Add(Annotation annotation); // Returns the new id, or 0
  void Update(const Annotation &annotation); // Matched by Id
  void Remove(uint64_t id);

  bool CanUndo() const { return m_Editable && !m_Undo.empty(); }
  bool CanRedo() const { return m_Editable && !m_Redo.empty(); }
  void Undo();
  void Redo();

private:
  void BeginChange(); // Records the state before a change, for undo
  void Save();

private:
  bool m_Editable = false;
  std::string m_Error;
  SaveFunction m_Save;

  std::vector<Annotation> m_Items;
  uint64_t m_NextId = 1;

  std::vector<std::vector<Annotation>> m_Undo; // Oldest first
  std::vector<std::vector<Annotation>> m_Redo;
};

} // namespace DocumentViewer
