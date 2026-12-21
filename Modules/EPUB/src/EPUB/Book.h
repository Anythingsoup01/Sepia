#pragma once

#include "DocumentCore/Module.h"
#include "DocumentCore/Zip.h"

#include <map>
#include <string>
#include <vector>

typedef struct _xmlDoc xmlDoc;
typedef struct _xmlNode xmlNode;

// An EPUB's package: what's in it, the order it's read in, and its table of
// contents. Paths are as in the archive ("OEBPS/text/ch1.xhtml"); targets
// add a fragment ("OEBPS/text/ch1.xhtml#part2").
namespace EPUB {

using DocumentCore::Zip;
using DocumentCore::ZipRaw;
using DocumentCore::ZipWriter;

struct TocEntry {
  std::string Title;
  std::string Target;
  std::vector<TocEntry> Children;
};

struct SpineItem {
  std::string Path;
  std::string MediaType;
};

class Book {
public:
  bool Open(const std::filesystem::path &path, DocumentCore::OpenError &error,
            std::string &message);

  const Zip &Files() const { return m_Zip; }
  const std::vector<SpineItem> &Spine() const { return m_Spine; }
  const std::vector<TocEntry> &Contents() const { return m_Contents; }
  const std::string &Title() const { return m_Title; }
  // The book's own identifier (an ISBN, a URL, a UUID), or empty.
  const std::string &Identifier() const { return m_Identifier; }
  // Something that stays the same for this book, to keep things about it
  // under: its identifier, or failing that its title and contents' names.
  std::string Key() const;

  // For editing.
  const std::string &PackagePath() const { return m_PackagePath; }
  const std::string &NavPath() const { return m_NavPath; }
  const std::string &NcxPath() const { return m_NcxPath; }
  std::vector<SpineItem> &EditSpine() { return m_Spine; }
  std::vector<TocEntry> &EditContents() { return m_Contents; }
  void SetTitle(std::string title) { m_Title = std::move(title); }
  void SetNavPath(std::string path) { m_NavPath = std::move(path); }
  // The archive, after it's been written again.
  // The archive read from path from now on (after it was saved there).
  bool ReplaceFiles(const std::filesystem::path &path) { return m_Zip.Open(path); }

private:
  void ReadNav(const std::string &path);
  void ReadNcx(const std::string &path);

  Zip m_Zip;
  std::vector<SpineItem> m_Spine;
  std::vector<TocEntry> m_Contents;
  std::string m_Title;
  std::string m_Identifier;
  std::string m_PackagePath, m_NavPath, m_NcxPath;
};

// href, relative to the file base, as a path in the archive; a fragment is
// kept, and a web address is returned as it is.
std::string ResolvePath(const std::string &base, const std::string &href);
bool IsExternal(const std::string &href);

// An XML or XHTML document, or null. HTML's named characters (&nbsp;) are
// understood; if it isn't well formed it's read as HTML. Free with
// xmlFreeDoc.
xmlDoc *ParseMarkup(const std::string &bytes);

// Helpers for libxml2's nodes, by local name (without a namespace).
bool IsElement(const xmlNode *node, const char *name);
std::string Attribute(const xmlNode *node, const char *name);
std::string TextOf(const xmlNode *node);
const xmlNode *FirstChild(const xmlNode *node, const char *name);

} // namespace EPUB
