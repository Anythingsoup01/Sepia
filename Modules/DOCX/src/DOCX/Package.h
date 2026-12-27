#pragma once

#include "DocumentCore/Module.h"
#include "DocumentCore/Zip.h"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>

// An Office Open XML package: a zip of XML parts, tied together by
// relationships. A part's relationships say which other parts it uses (the
// document's styles, its pictures) and which web addresses it links to.
typedef struct _xmlDoc xmlDoc;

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
  // Opens a document's package and finds its main part. Fails with a
  // message for files that aren't one, and for password-protected
  // documents (which aren't zips at all). kind names the format in those
  // messages ("Word", "PowerPoint"); fallback is the main part's usual
  // name, for packages that don't say which it is.
  bool Open(const std::filesystem::path &path, DocumentCore::OpenError &error,
            std::string &message, const std::string &kind = "Word",
            const std::string &fallback = "word/document.xml");

  const DocumentCore::Zip &Files() const { return m_Zip; }
  std::optional<std::string> Read(const std::string &part) const {
    if (auto it = m_Added.find(part); it != m_Added.end())
      return it->second;
    return m_Zip.Read(part);
  }
  // For an editor: a part that isn't in the archive yet (a picture put in),
  // read from here on until the package is opened again.
  void Add(const std::string &part, std::string bytes) { m_Added[part] = std::move(bytes); }
  // Taken out again: the archive's own, if it has one, is read from now on.
  void Remove(const std::string &part) { m_Added.erase(part); }
  const std::map<std::string, std::string> &Added() const { return m_Added; }

  // The document's main part ("word/document.xml").
  const std::string &MainPart() const { return m_Main; }
  // A part's relationships, read once.
  const Relationships &RelationshipsOf(const std::string &part) const;
  // The first part related to part with the given type, or "".
  std::string Related(const std::string &part, const std::string &type) const;
  // The relationships file of a part: "word/_rels/document.xml.rels".
  static std::string RelsPath(const std::string &part);

  // For an editor: its parts, parsed once and kept (by part name), which
  // are read from then on instead of the archive. kept returns the part's
  // document, parsing and keeping it the first time, or null if there's
  // no such part; readers don't free it.
  void KeepParsed(std::function<xmlDoc *(const std::string &part)> kept) {
    m_Kept = std::move(kept);
  }
  bool KeepsParsed() const { return static_cast<bool>(m_Kept); }
  xmlDoc *Kept(const std::string &part) const { return m_Kept ? m_Kept(part) : nullptr; }
  // Read again, after an editor changed relationships.
  void ForgetRelationships() { m_Relationships.clear(); }

private:
  DocumentCore::Zip m_Zip;
  std::string m_Main;
  mutable std::map<std::string, Relationships> m_Relationships;
  std::function<xmlDoc *(const std::string &part)> m_Kept;
  std::map<std::string, std::string> m_Added;
};

// A part's XML, for reading: an editor's kept document, or parsed now and
// freed when this goes. Null if there's no such part, or it isn't XML.
class ParsedPart {
public:
  ParsedPart(const Package &package, const std::string &part);
  ~ParsedPart();
  ParsedPart(const ParsedPart &) = delete;
  ParsedPart &operator=(const ParsedPart &) = delete;
  xmlDoc *Doc() const { return m_Doc; }
  explicit operator bool() const { return m_Doc != nullptr; }
  // Kept by the reader from now on (as long as what it read is used).
  xmlDoc *Release() {
    m_Owned = false;
    return m_Doc;
  }
  bool Owned() const { return m_Owned; }

private:
  xmlDoc *m_Doc = nullptr;
  bool m_Owned = false;
};

// The path of target, relative to the part base, as a part's path.
std::string ResolvePart(const std::string &base, const std::string &target);

} // namespace DOCX
