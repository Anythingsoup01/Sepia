#include "DOCX/Package.h"

#include "DOCX/Xml.h"

#include <cctype>
#include <cstring>
#include <fstream>
#include <vector>

namespace DOCX {

using DocumentCore::OpenError;

std::string ResolvePart(const std::string &base, const std::string &target) {
  std::string joined;
  if (!target.empty() && target[0] == '/') {
    joined = target.substr(1);
  } else {
    const size_t slash = base.rfind('/');
    joined = (slash == std::string::npos ? "" : base.substr(0, slash + 1)) + target;
  }
  std::vector<std::string> parts;
  size_t from = 0;
  while (from <= joined.size()) {
    size_t to = joined.find('/', from);
    if (to == std::string::npos)
      to = joined.size();
    const std::string part = joined.substr(from, to - from);
    if (part == "..") {
      if (!parts.empty())
        parts.pop_back();
    } else if (!part.empty() && part != ".") {
      parts.push_back(part);
    }
    from = to + 1;
  }
  std::string out;
  for (const std::string &part : parts)
    out += (out.empty() ? "" : "/") + part;
  // Percent escapes ("my%20picture.png") as the characters.
  std::string decoded;
  for (size_t i = 0; i < out.size(); ++i) {
    if (out[i] == '%' && i + 2 < out.size() && std::isxdigit(static_cast<unsigned char>(out[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(out[i + 2]))) {
      decoded += static_cast<char>(std::stoi(out.substr(i + 1, 2), nullptr, 16));
      i += 2;
    } else {
      decoded += out[i];
    }
  }
  return decoded;
}

// The relationships file of a part: "word/document.xml" has
// "word/_rels/document.xml.rels"; the package's own is "_rels/.rels".
std::string Package::RelsPath(const std::string &part) {
  const size_t slash = part.rfind('/');
  if (slash == std::string::npos)
    return "_rels/" + part + ".rels";
  return part.substr(0, slash + 1) + "_rels/" + part.substr(slash + 1) + ".rels";
}

ParsedPart::ParsedPart(const Package &package, const std::string &part) {
  if (part.empty())
    return;
  if (package.KeepsParsed()) {
    m_Doc = package.Kept(part);
    return;
  }
  if (auto bytes = package.Read(part)) {
    m_Doc = Parse(*bytes);
    m_Owned = m_Doc != nullptr;
  }
}

ParsedPart::~ParsedPart() {
  if (m_Owned)
    xmlFreeDoc(m_Doc);
}

static Relationships ReadRelationships(const Package &package, const std::string &relsPath,
                                       const std::string &base) {
  Relationships out;
  ParsedPart parsed(package, relsPath);
  xmlDoc *doc = parsed.Doc();
  if (!doc)
    return out;
  for (xmlNode *r = xmlDocGetRootElement(doc)->children; r; r = r->next) {
    if (r->type != XML_ELEMENT_NODE ||
        std::strcmp(reinterpret_cast<const char *>(r->name), "Relationship") != 0)
      continue;
    auto id = Plain(r, "Id");
    auto type = Plain(r, "Type");
    auto target = Plain(r, "Target");
    if (!id || !type || !target)
      continue;
    Relationship rel;
    const size_t slash = type->rfind('/');
    rel.Type = slash == std::string::npos ? *type : type->substr(slash + 1);
    auto mode = Plain(r, "TargetMode");
    rel.External = mode && *mode == "External";
    rel.Target = rel.External ? *target : ResolvePart(base, *target);
    out[*id] = rel;
  }
  return out;
}

static bool StartsWith(const std::filesystem::path &path, const char *magic, size_t n) {
  std::ifstream in(path, std::ios::binary);
  char head[8] = {};
  in.read(head, static_cast<std::streamsize>(n));
  return static_cast<size_t>(in.gcount()) == n && std::memcmp(head, magic, n) == 0;
}

bool Package::Open(const std::filesystem::path &path, OpenError &error,
                   std::string &message, const std::string &kind,
                   const std::string &fallback) {
  std::error_code ec;
  m_Added.clear();
  if (!std::filesystem::exists(path, ec)) {
    error = OpenError::FileNotFound;
    return false;
  }
  // Office keeps a password-protected document in an OLE compound file, as
  // the old binary formats (.doc, .ppt) are.
  if (StartsWith(path, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) {
    error = OpenError::Unsupported;
    message = "This document is password-protected or in the old " + kind +
              " format, which Sepia can't open yet.";
    return false;
  }
  if (!m_Zip.Open(path)) {
    error = OpenError::InvalidFormat;
    message = std::string("This isn't ") + (kind == "Excel" ? "an " : "a ") + kind + " document, or it is damaged.";
    return false;
  }
  for (const auto &[id, rel] : ReadRelationships(*this, "_rels/.rels", ""))
    if (rel.Type == "officeDocument" && !rel.External && m_Zip.Has(rel.Target)) {
      m_Main = rel.Target;
      break;
    }
  if (m_Main.empty() && m_Zip.Has(fallback))
    m_Main = fallback;
  if (m_Main.empty()) {
    error = OpenError::InvalidFormat;
    message = "This file has no " + kind + " document in it.";
    return false;
  }
  return true;
}

const Relationships &Package::RelationshipsOf(const std::string &part) const {
  auto it = m_Relationships.find(part);
  if (it != m_Relationships.end())
    return it->second;
  return m_Relationships[part] = ReadRelationships(*this, RelsPath(part), part);
}

std::string Package::Related(const std::string &part, const std::string &type) const {
  for (const auto &[id, rel] : RelationshipsOf(part))
    if (rel.Type == type && !rel.External)
      return rel.Target;
  return {};
}

} // namespace DOCX
