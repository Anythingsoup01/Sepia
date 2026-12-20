#include "DocumentViewer/Annotation/AnnotationStore.h"

#include <algorithm>

namespace DocumentViewer {

// Undo steps kept; each is a copy of every annotation, which are small.
static constexpr size_t MaxUndo = 200;

void AnnotationStore::Reset(
    const std::vector<DocumentCore::Annotation> &annotations, bool editable,
    std::string error) {
  m_Editable = editable;
  m_Error = std::move(error);
  m_Items.clear();
  m_Undo.clear();
  m_Redo.clear();
  m_NextId = 1;
  m_Revision = m_SavedRevision = 0;
  for (const DocumentCore::Annotation &a : annotations) {
    Annotation item;
    static_cast<DocumentCore::Annotation &>(item) = a;
    item.Id = m_NextId++;
    m_Items.push_back(std::move(item));
  }
}

std::vector<DocumentCore::Annotation> AnnotationStore::GetForSaving() const {
  return std::vector<DocumentCore::Annotation>(m_Items.begin(), m_Items.end());
}

const Annotation *AnnotationStore::Find(uint64_t id) const {
  auto it = std::find_if(m_Items.begin(), m_Items.end(),
                         [id](const Annotation &a) { return a.Id == id; });
  return it != m_Items.end() ? &*it : nullptr;
}

uint64_t AnnotationStore::Add(Annotation annotation) {
  if (!m_Editable)
    return 0;
  BeginChange(false);
  annotation.Id = m_NextId++;
  m_Items.push_back(std::move(annotation));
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
  BeginChange(false);
  *it = annotation;
}

void AnnotationStore::Remove(uint64_t id) {
  if (!m_Editable || !Find(id))
    return;
  BeginChange(false);
  std::erase_if(m_Items, [id](const Annotation &a) { return a.Id == id; });
}

void AnnotationStore::PagesMoved(const DocumentCore::PageMap &map) {
  // Recorded even when not editable: the document's undo has the step, and
  // the two histories must stay in line.
  BeginChange(true);
  std::erase_if(m_Items, [&](const Annotation &a) {
    return a.Page >= map.size() || map[a.Page] == DocumentCore::PageRemoved;
  });
  for (Annotation &a : m_Items)
    a.Page = map[a.Page];
}

void AnnotationStore::PagesRotated(const std::vector<TurnedPage> &pages,
                                   int degrees) {
  BeginChange(true);
  degrees = ((degrees % 360) + 360) % 360;
  for (const TurnedPage &turned : pages) {
    const uint32_t page = turned.Page;
    const float w = turned.Size.Width, h = turned.Size.Height;
    // Where a point on the page as shown ends up once turned clockwise.
    auto turn = [&](float x, float y) -> std::pair<float, float> {
      switch (degrees) {
      case 90:
        return {h - y, x};
      case 180:
        return {w - x, h - y};
      case 270:
        return {y, w - x};
      default:
        return {x, y};
      }
    };
    for (Annotation &a : m_Items) {
      if (a.Page != page)
        continue;
      for (DocumentCore::Rect &r : a.Rects) {
        auto [x0, y0] = turn(r.X0, r.Y0);
        auto [x1, y1] = turn(r.X1, r.Y1);
        r = {std::min(x0, x1), std::min(y0, y1), std::max(x0, x1),
             std::max(y0, y1)};
      }
      if (a.Type == AnnotationType::Note) {
        // The icon's corner turns to another corner; keeping the top left
        // corner where the old one went is close enough.
        auto [x, y] = turn(a.X, a.Y);
        a.X = x;
        a.Y = y;
      }
    }
  }
}

bool AnnotationStore::UndoIsDocumentEdit() const {
  return !m_Undo.empty() && m_Undo.back().DocumentEdit;
}

bool AnnotationStore::RedoIsDocumentEdit() const {
  return !m_Redo.empty() && m_Redo.back().DocumentEdit;
}

void AnnotationStore::Undo() {
  if (m_Undo.empty())
    return;
  Step step = std::move(m_Undo.back());
  m_Undo.pop_back();
  m_Redo.push_back({std::move(m_Items), step.DocumentEdit});
  m_Items = std::move(step.Items);
  ++m_Revision;
}

void AnnotationStore::Redo() {
  if (m_Redo.empty())
    return;
  Step step = std::move(m_Redo.back());
  m_Redo.pop_back();
  m_Undo.push_back({std::move(m_Items), step.DocumentEdit});
  m_Items = std::move(step.Items);
  ++m_Revision;
}

void AnnotationStore::ClearHistory() {
  m_Undo.clear();
  m_Redo.clear();
}

void AnnotationStore::BeginChange(bool documentEdit) {
  m_Undo.push_back({m_Items, documentEdit});
  if (m_Undo.size() > MaxUndo)
    m_Undo.erase(m_Undo.begin());
  m_Redo.clear();
  ++m_Revision;
}

} // namespace DocumentViewer
