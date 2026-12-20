#include "DocumentViewer/Annotation/AnnotationStore.h"

#include <algorithm>

namespace DocumentViewer {

// Undo steps kept; each is a copy of every annotation, which are small.
static constexpr size_t MaxUndo = 200;

void AnnotationStore::Reset(
    const std::vector<DocumentCore::Annotation> &annotations, bool editable,
    std::string error, SaveFunction save) {
  m_Editable = editable;
  m_Error = std::move(error);
  m_Save = std::move(save);
  m_Items.clear();
  m_Undo.clear();
  m_Redo.clear();
  m_NextId = 1;
  for (const DocumentCore::Annotation &a : annotations) {
    Annotation item;
    static_cast<DocumentCore::Annotation &>(item) = a;
    item.Id = m_NextId++;
    m_Items.push_back(std::move(item));
  }
}

const Annotation *AnnotationStore::Find(uint64_t id) const {
  auto it = std::find_if(m_Items.begin(), m_Items.end(),
                         [id](const Annotation &a) { return a.Id == id; });
  return it != m_Items.end() ? &*it : nullptr;
}

uint64_t AnnotationStore::Add(Annotation annotation) {
  if (!m_Editable)
    return 0;
  BeginChange();
  annotation.Id = m_NextId++;
  m_Items.push_back(std::move(annotation));
  Save();
  return m_Items.back().Id;
}

void AnnotationStore::Update(const Annotation &annotation) {
  if (!m_Editable)
    return;
  auto it = std::find_if(
      m_Items.begin(), m_Items.end(),
      [&](const Annotation &a) { return a.Id == annotation.Id; });
  if (it == m_Items.end())
    return;
  BeginChange();
  *it = annotation;
  Save();
}

void AnnotationStore::Remove(uint64_t id) {
  if (!m_Editable || !Find(id))
    return;
  BeginChange();
  std::erase_if(m_Items, [id](const Annotation &a) { return a.Id == id; });
  Save();
}

void AnnotationStore::Undo() {
  if (!CanUndo())
    return;
  m_Redo.push_back(std::move(m_Items));
  m_Items = std::move(m_Undo.back());
  m_Undo.pop_back();
  Save();
}

void AnnotationStore::Redo() {
  if (!CanRedo())
    return;
  m_Undo.push_back(std::move(m_Items));
  m_Items = std::move(m_Redo.back());
  m_Redo.pop_back();
  Save();
}

void AnnotationStore::BeginChange() {
  m_Undo.push_back(m_Items);
  if (m_Undo.size() > MaxUndo)
    m_Undo.erase(m_Undo.begin());
  m_Redo.clear();
}

void AnnotationStore::Save() {
  if (!m_Save)
    return;
  // The format neutral part only: ids are the viewer's.
  std::vector<DocumentCore::Annotation> annotations(m_Items.begin(),
                                                    m_Items.end());
  m_Save(annotations);
}

} // namespace DocumentViewer
