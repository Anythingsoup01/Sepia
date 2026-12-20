#pragma once

#include "DocumentCore/Document.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentCore {

// What an editable document lets the user do, as bit flags. The viewer offers
// only the tools for the features a document has.
enum EditFeature : uint32_t {
  EditFeature_Highlights = 1 << 0,
  EditFeature_Notes = 1 << 1,
};

// A document opened by a format's edit module. Format specific editing lives
// behind this interface, so the viewer and the view modules never carry it.
//
// The same one thread at a time rule as IDocument applies to every call.
class IEditableDocument : public IDocument {
public:
  IEditableDocument *AsEditable() override { return this; }

  // EditFeature flags. Fixed for the document's lifetime.
  virtual uint32_t GetEditFeatures() const = 0;

  // Stores every annotation, replacing what was stored. Returns false, with
  // error set, if they couldn't be saved.
  virtual bool SaveAnnotations(const std::vector<Annotation> &annotations,
                               std::string &error) = 0;
};

} // namespace DocumentCore
