#pragma once

#include "DocumentCore/Module.h"
#include "DocumentCore/Zip.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>

// An Office Open XML package: a zip of XML parts, tied together by
// relationships. A part's relationships say which other parts it uses (the
// document's styles, its pictures) and which web addresses it links to.
namespace DOCX {

struct Relationship {
  std::string Type;   // The last part of its type: "styles", "image"
  std::string Target; // A part's path in the package, or a web address
  bool External = false;
};

// One part's relationships, by id ("rId5").
using Relationships = std::map<std::string, Relationship>;

class Package {
public:
  // Opens a Word document's package and finds its main part. Fails with
  // a message for files that aren't one, and for password-protected
  // documents (which aren't zips at all).
  bool Open(const std::filesystem::path &path, DocumentCore::OpenError &error,
            std::string &message);

  const DocumentCore::Zip &Files() const { return m_Zip; }
  std::optional<std::string> Read(const std::string &part) const {
    return m_Zip.Read(part);
  }

  // The document's main part ("word/document.xml").
  const std::string &MainPart() const { return m_Main; }
  // A part's relationships, read once.
  const Relationships &RelationshipsOf(const std::string &part) const;
  // The first part related to part with the given type, or "".
  std::string Related(const std::string &part, const std::string &type) const;

private:
  DocumentCore::Zip m_Zip;
  std::string m_Main;
  mutable std::map<std::string, Relationships> m_Relationships;
};

// The path of target, relative to the part base, as a part's path.
std::string ResolvePart(const std::string &base, const std::string &target);

} // namespace DOCX
