#include "EPUB/Book.h"

#include <libxml/HTMLparser.h>
#include <libxml/parser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace EPUB {

using DocumentCore::OpenError;

// ---------------------------------------------------------------------------
// Markup

static void AppendUtf8(std::string &out, uint32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

// HTML 4's named characters, which is what XHTML 1.1 books can use, sorted
// by name.
static const struct {
  const char *Name;
  uint32_t Code;
} Named[] = {
    {"AElig", 0xC6}, {"Aacute", 0xC1}, {"Acirc", 0xC2}, {"Agrave", 0xC0},
    {"Alpha", 0x391}, {"Aring", 0xC5}, {"Atilde", 0xC3}, {"Auml", 0xC4},
    {"Beta", 0x392}, {"Ccedil", 0xC7}, {"Chi", 0x3A7}, {"Dagger", 0x2021},
    {"Delta", 0x394}, {"ETH", 0xD0}, {"Eacute", 0xC9}, {"Ecirc", 0xCA},
    {"Egrave", 0xC8}, {"Epsilon", 0x395}, {"Eta", 0x397}, {"Euml", 0xCB},
    {"Gamma", 0x393}, {"Iacute", 0xCD}, {"Icirc", 0xCE}, {"Igrave", 0xCC},
    {"Iota", 0x399}, {"Iuml", 0xCF}, {"Kappa", 0x39A}, {"Lambda", 0x39B},
    {"Mu", 0x39C}, {"Ntilde", 0xD1}, {"Nu", 0x39D}, {"OElig", 0x152},
    {"Oacute", 0xD3}, {"Ocirc", 0xD4}, {"Ograve", 0xD2}, {"Omega", 0x3A9},
    {"Omicron", 0x39F}, {"Oslash", 0xD8}, {"Otilde", 0xD5}, {"Ouml", 0xD6},
    {"Phi", 0x3A6}, {"Pi", 0x3A0}, {"Prime", 0x2033}, {"Psi", 0x3A8},
    {"Rho", 0x3A1}, {"Scaron", 0x160}, {"Sigma", 0x3A3}, {"THORN", 0xDE},
    {"Tau", 0x3A4}, {"Theta", 0x398}, {"Uacute", 0xDA}, {"Ucirc", 0xDB},
    {"Ugrave", 0xD9}, {"Upsilon", 0x3A5}, {"Uuml", 0xDC}, {"Xi", 0x39E},
    {"Yacute", 0xDD}, {"Yuml", 0x178}, {"Zeta", 0x396}, {"aacute", 0xE1},
    {"acirc", 0xE2}, {"acute", 0xB4}, {"aelig", 0xE6}, {"agrave", 0xE0},
    {"alefsym", 0x2135}, {"alpha", 0x3B1}, {"amp", 0x26}, {"and", 0x2227},
    {"ang", 0x2220}, {"aring", 0xE5}, {"asymp", 0x2248}, {"atilde", 0xE3},
    {"auml", 0xE4}, {"bdquo", 0x201E}, {"beta", 0x3B2}, {"brvbar", 0xA6},
    {"bull", 0x2022}, {"cap", 0x2229}, {"ccedil", 0xE7}, {"cedil", 0xB8},
    {"cent", 0xA2}, {"chi", 0x3C7}, {"circ", 0x2C6}, {"clubs", 0x2663},
    {"cong", 0x2245}, {"copy", 0xA9}, {"crarr", 0x21B5}, {"cup", 0x222A},
    {"curren", 0xA4}, {"dArr", 0x21D3}, {"dagger", 0x2020}, {"darr", 0x2193},
    {"deg", 0xB0}, {"delta", 0x3B4}, {"diams", 0x2666}, {"divide", 0xF7},
    {"eacute", 0xE9}, {"ecirc", 0xEA}, {"egrave", 0xE8}, {"empty", 0x2205},
    {"emsp", 0x2003}, {"ensp", 0x2002}, {"epsilon", 0x3B5}, {"equiv", 0x2261},
    {"eta", 0x3B7}, {"eth", 0xF0}, {"euml", 0xEB}, {"euro", 0x20AC},
    {"exist", 0x2203}, {"fnof", 0x192}, {"forall", 0x2200}, {"frac12", 0xBD},
    {"frac14", 0xBC}, {"frac34", 0xBE}, {"frasl", 0x2044}, {"gamma", 0x3B3},
    {"ge", 0x2265}, {"gt", 0x3E}, {"hArr", 0x21D4}, {"harr", 0x2194},
    {"hearts", 0x2665}, {"hellip", 0x2026}, {"iacute", 0xED}, {"icirc", 0xEE},
    {"iexcl", 0xA1}, {"igrave", 0xEC}, {"image", 0x2111}, {"infin", 0x221E},
    {"int", 0x222B}, {"iota", 0x3B9}, {"iquest", 0xBF}, {"isin", 0x2208},
    {"iuml", 0xEF}, {"kappa", 0x3BA}, {"lArr", 0x21D0}, {"lambda", 0x3BB},
    {"lang", 0x2329}, {"laquo", 0xAB}, {"larr", 0x2190}, {"lceil", 0x2308},
    {"ldquo", 0x201C}, {"le", 0x2264}, {"lfloor", 0x230A}, {"lowast", 0x2217},
    {"loz", 0x25CA}, {"lrm", 0x200E}, {"lsaquo", 0x2039}, {"lsquo", 0x2018},
    {"lt", 0x3C}, {"macr", 0xAF}, {"mdash", 0x2014}, {"micro", 0xB5},
    {"middot", 0xB7}, {"minus", 0x2212}, {"mu", 0x3BC}, {"nabla", 0x2207},
    {"nbsp", 0xA0}, {"ndash", 0x2013}, {"ne", 0x2260}, {"ni", 0x220B},
    {"not", 0xAC}, {"notin", 0x2209}, {"nsub", 0x2284}, {"ntilde", 0xF1},
    {"nu", 0x3BD}, {"oacute", 0xF3}, {"ocirc", 0xF4}, {"oelig", 0x153},
    {"ograve", 0xF2}, {"oline", 0x203E}, {"omega", 0x3C9}, {"omicron", 0x3BF},
    {"oplus", 0x2295}, {"or", 0x2228}, {"ordf", 0xAA}, {"ordm", 0xBA},
    {"oslash", 0xF8}, {"otilde", 0xF5}, {"otimes", 0x2297}, {"ouml", 0xF6},
    {"para", 0xB6}, {"part", 0x2202}, {"permil", 0x2030}, {"perp", 0x22A5},
    {"phi", 0x3C6}, {"pi", 0x3C0}, {"piv", 0x3D6}, {"plusmn", 0xB1},
    {"pound", 0xA3}, {"prime", 0x2032}, {"prod", 0x220F}, {"prop", 0x221D},
    {"psi", 0x3C8}, {"quot", 0x22}, {"rArr", 0x21D2}, {"radic", 0x221A},
    {"rang", 0x232A}, {"raquo", 0xBB}, {"rarr", 0x2192}, {"rceil", 0x2309},
    {"rdquo", 0x201D}, {"real", 0x211C}, {"reg", 0xAE}, {"rfloor", 0x230B},
    {"rho", 0x3C1}, {"rlm", 0x200F}, {"rsaquo", 0x203A}, {"rsquo", 0x2019},
    {"sbquo", 0x201A}, {"scaron", 0x161}, {"sdot", 0x22C5}, {"sect", 0xA7},
    {"shy", 0xAD}, {"sigma", 0x3C3}, {"sigmaf", 0x3C2}, {"sim", 0x223C},
    {"spades", 0x2660}, {"sub", 0x2282}, {"sube", 0x2286}, {"sum", 0x2211},
    {"sup", 0x2283}, {"sup1", 0xB9}, {"sup2", 0xB2}, {"sup3", 0xB3},
    {"supe", 0x2287}, {"szlig", 0xDF}, {"tau", 0x3C4}, {"there4", 0x2234},
    {"theta", 0x3B8}, {"thetasym", 0x3D1}, {"thinsp", 0x2009}, {"thorn", 0xFE},
    {"tilde", 0x2DC}, {"times", 0xD7}, {"trade", 0x2122}, {"uArr", 0x21D1},
    {"uacute", 0xFA}, {"uarr", 0x2191}, {"ucirc", 0xFB}, {"ugrave", 0xF9},
    {"uml", 0xA8}, {"upsih", 0x3D2}, {"upsilon", 0x3C5}, {"uuml", 0xFC},
    {"weierp", 0x2118}, {"xi", 0x3BE}, {"yacute", 0xFD}, {"yen", 0xA5},
    {"yuml", 0xFF}, {"zeta", 0x3B6}, {"zwj", 0x200D}, {"zwnj", 0x200C},
};

static uint32_t NamedCharacter(const std::string &name) {
  auto it = std::lower_bound(std::begin(Named), std::end(Named), name,
                             [](const auto &entry, const std::string &key) {
                               return std::strcmp(entry.Name, key.c_str()) < 0;
                             });
  return it != std::end(Named) && name == it->Name ? it->Code : 0;
}

// XML knows only five named characters; XHTML books use HTML's (&nbsp;,
// &mdash;) and rely on a DTD nobody loads. They're written as numbers.
static std::string ReplaceEntities(const std::string &in) {
  std::string out;
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '&') {
      size_t end = i + 1;
      while (end < in.size() && end - i < 32 &&
             std::isalnum(static_cast<unsigned char>(in[end])))
        ++end;
      if (end < in.size() && in[end] == ';' && end > i + 1) {
        const std::string name = in.substr(i + 1, end - i - 1);
        if (name != "amp" && name != "lt" && name != "gt" && name != "quot" &&
            name != "apos") {
          if (const uint32_t c = NamedCharacter(name)) {
            AppendUtf8(out, c);
            i = end;
            continue;
          }
        }
      }
    }
    out += in[i];
  }
  return out;
}

xmlDoc *ParseMarkup(const std::string &bytes) {
  const std::string text = ReplaceEntities(bytes);
  // No network, and no entities expanded from DTDs.
  const int quiet = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING;
  xmlDoc *doc = xmlReadMemory(text.data(), static_cast<int>(text.size()), nullptr,
                              nullptr, quiet);
  if (doc && xmlDocGetRootElement(doc))
    return doc;
  if (doc)
    xmlFreeDoc(doc);
  // EPUB's text is UTF-8: without this, HTML is taken to be Latin-1.
  return htmlReadMemory(text.data(), static_cast<int>(text.size()), nullptr,
                        "UTF-8",
                        HTML_PARSE_RECOVER | HTML_PARSE_NONET | HTML_PARSE_NOERROR |
                            HTML_PARSE_NOWARNING);
}

bool IsElement(const xmlNode *node, const char *name) {
  return node && node->type == XML_ELEMENT_NODE &&
         xmlStrcasecmp(node->name, reinterpret_cast<const xmlChar *>(name)) == 0;
}

std::string Attribute(const xmlNode *node, const char *name) {
  // Matches with any namespace: xlink:href, epub:type.
  for (const xmlAttr *a = node ? node->properties : nullptr; a; a = a->next)
    if (xmlStrcasecmp(a->name, reinterpret_cast<const xmlChar *>(name)) == 0) {
      xmlChar *value = xmlNodeGetContent(reinterpret_cast<const xmlNode *>(a));
      std::string out = value ? reinterpret_cast<const char *>(value) : "";
      xmlFree(value);
      return out;
    }
  return {};
}

std::string TextOf(const xmlNode *node) {
  xmlChar *value = xmlNodeGetContent(node);
  std::string raw = value ? reinterpret_cast<const char *>(value) : "";
  xmlFree(value);
  // White space collapsed.
  std::string out;
  bool space = false;
  for (char c : raw) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      space = !out.empty();
    } else {
      if (space)
        out += ' ';
      space = false;
      out += c;
    }
  }
  return out;
}

const xmlNode *FirstChild(const xmlNode *node, const char *name) {
  for (const xmlNode *c = node ? node->children : nullptr; c; c = c->next)
    if (IsElement(c, name))
      return c;
  return nullptr;
}

// Depth-first, the first element named name.
static const xmlNode *Find(const xmlNode *node, const char *name) {
  for (const xmlNode *c = node; c; c = c->next) {
    if (IsElement(c, name))
      return c;
    if (const xmlNode *found = Find(c->children, name))
      return found;
  }
  return nullptr;
}

// ---------------------------------------------------------------------------
// Paths

bool IsExternal(const std::string &href) {
  // A scheme: letters, then a colon, before any slash.
  for (size_t i = 0; i < href.size(); ++i) {
    const char c = href[i];
    if (c == ':')
      return i > 0;
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '+' && c != '-' &&
        c != '.')
      return false;
  }
  return false;
}

static std::string PercentDecode(const std::string &s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() &&
        std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

std::string ResolvePath(const std::string &base, const std::string &href) {
  if (IsExternal(href))
    return href;
  std::string path = href, fragment;
  const size_t hash = path.find('#');
  if (hash != std::string::npos) {
    fragment = path.substr(hash);
    path = path.substr(0, hash);
  }
  if (path.empty())
    return base + fragment;
  path = PercentDecode(path);
  std::string joined;
  if (path[0] == '/') {
    joined = path.substr(1);
  } else {
    const size_t slash = base.rfind('/');
    joined = (slash == std::string::npos ? "" : base.substr(0, slash + 1)) + path;
  }
  // "." and ".." taken out.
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
  return out + fragment;
}

// ---------------------------------------------------------------------------
// The package

namespace {
struct Doc {
  xmlDoc *Handle = nullptr;
  explicit Doc(const std::string &bytes) : Handle(ParseMarkup(bytes)) {}
  ~Doc() {
    if (Handle)
      xmlFreeDoc(Handle);
  }
  const xmlNode *Root() const { return Handle ? xmlDocGetRootElement(Handle) : nullptr; }
};
} // namespace

// Encryption a reader can see through: fonts scrambled so they can't be
// copied out. Anything else is DRM.
static bool IsFontObfuscation(const std::string &algorithm) {
  return algorithm == "http://www.idpf.org/2008/embedding" ||
         algorithm == "http://ns.adobe.com/pdf/enc#RC";
}

bool Book::Open(const std::filesystem::path &path, OpenError &error,
                std::string &message) {
  if (!std::filesystem::is_regular_file(path)) {
    error = OpenError::FileNotFound;
    return false;
  }
  error = OpenError::InvalidFormat;
  if (!m_Zip.Open(path)) {
    message = "It isn't an e-book, or it's damaged";
    return false;
  }
  if (auto encryption = m_Zip.Read("META-INF/encryption.xml")) {
    Doc doc(*encryption);
    for (const xmlNode *data = doc.Root() ? doc.Root()->children : nullptr; data;
         data = data->next) {
      const xmlNode *method = FirstChild(data, "EncryptionMethod");
      if (method && !IsFontObfuscation(Attribute(method, "Algorithm"))) {
        error = OpenError::Unsupported;
        message = "The e-book is copy protected (DRM), so it can only be read in "
                  "the app it was bought for";
        return false;
      }
    }
  }

  auto container = m_Zip.Read("META-INF/container.xml");
  std::string opfPath;
  if (container) {
    Doc doc(*container);
    if (const xmlNode *rootfile = Find(doc.Root(), "rootfile"))
      opfPath = Attribute(rootfile, "full-path");
  }
  auto opf = opfPath.empty() ? std::nullopt : m_Zip.Read(opfPath);
  if (!opf) {
    message = "The e-book is damaged: it has no list of its contents";
    return false;
  }
  Doc package(*opf);
  const xmlNode *root = package.Root();
  const std::string uniqueId = Attribute(root, "unique-identifier");
  if (const xmlNode *metadata = FirstChild(root, "metadata")) {
    if (const xmlNode *title = FirstChild(metadata, "title"))
      m_Title = TextOf(title);
    // The identifier the package names as its own, or the first.
    for (const xmlNode *c = metadata->children; c; c = c->next)
      if (IsElement(c, "identifier") &&
          (m_Identifier.empty() || (!uniqueId.empty() && Attribute(c, "id") == uniqueId)))
        m_Identifier = TextOf(c);
  }

  struct Item {
    std::string Path, MediaType, Properties;
  };
  std::map<std::string, Item> manifest;
  std::string navPath;
  if (const xmlNode *list = FirstChild(root, "manifest"))
    for (const xmlNode *item = list->children; item; item = item->next) {
      if (!IsElement(item, "item"))
        continue;
      Item entry{ResolvePath(opfPath, Attribute(item, "href")),
                 Attribute(item, "media-type"), Attribute(item, "properties")};
      if (entry.Properties.find("nav") != std::string::npos)
        navPath = entry.Path;
      manifest[Attribute(item, "id")] = entry;
    }

  std::string ncxPath;
  if (const xmlNode *spine = FirstChild(root, "spine")) {
    const std::string toc = Attribute(spine, "toc");
    if (manifest.count(toc))
      ncxPath = manifest[toc].Path;
    for (const xmlNode *ref = spine->children; ref; ref = ref->next) {
      if (!IsElement(ref, "itemref"))
        continue;
      auto it = manifest.find(Attribute(ref, "idref"));
      if (it == manifest.end() || !m_Zip.Has(it->second.Path))
        continue;
      m_Spine.push_back({it->second.Path, it->second.MediaType});
    }
  }
  if (ncxPath.empty())
    for (const auto &[id, item] : manifest)
      if (item.MediaType == "application/x-dtbncx+xml")
        ncxPath = item.Path;
  if (m_Spine.empty()) {
    message = "The e-book has nothing in it to read";
    return false;
  }
  m_PackagePath = opfPath;
  m_NavPath = navPath;
  m_NcxPath = ncxPath;
  if (!navPath.empty())
    ReadNav(navPath);
  if (m_Contents.empty() && !ncxPath.empty())
    ReadNcx(ncxPath);
  error = OpenError::None;
  return true;
}

std::string Book::Key() const {
  if (!m_Identifier.empty())
    return "id:" + m_Identifier;
  std::string key = "title:" + m_Title;
  for (const SpineItem &item : m_Spine)
    key += "|" + item.Path;
  return key;
}

// EPUB 3: an XHTML page with <nav epub:type="toc"><ol><li><a href>...
static void ReadNavList(const xmlNode *ol, const std::string &base,
                        std::vector<TocEntry> &out, int depth) {
  if (depth > 32)
    return;
  for (const xmlNode *li = ol ? ol->children : nullptr; li; li = li->next) {
    if (!IsElement(li, "li"))
      continue;
    TocEntry entry;
    for (const xmlNode *c = li->children; c; c = c->next) {
      if (IsElement(c, "a")) {
        entry.Title = TextOf(c);
        entry.Target = ResolvePath(base, Attribute(c, "href"));
      } else if (IsElement(c, "span") && entry.Title.empty()) {
        entry.Title = TextOf(c);
      } else if (IsElement(c, "ol")) {
        ReadNavList(c, base, entry.Children, depth + 1);
      }
    }
    if (!entry.Title.empty() || !entry.Children.empty())
      out.push_back(std::move(entry));
  }
}

static const xmlNode *FindTocNav(const xmlNode *node) {
  for (const xmlNode *c = node; c; c = c->next) {
    if (IsElement(c, "nav") && Attribute(c, "type") == "toc")
      return c;
    if (const xmlNode *found = FindTocNav(c->children))
      return found;
  }
  return nullptr;
}

void Book::ReadNav(const std::string &path) {
  auto bytes = m_Zip.Read(path);
  if (!bytes)
    return;
  Doc doc(*bytes);
  const xmlNode *nav = FindTocNav(doc.Root());
  if (!nav)
    nav = Find(doc.Root(), "nav");
  if (nav)
    ReadNavList(Find(nav->children, "ol"), path, m_Contents, 0);
}

// EPUB 2: <navMap><navPoint><navLabel><text>, <content src>, nested.
static void ReadNavPoints(const xmlNode *parent, const std::string &base,
                          std::vector<TocEntry> &out, int depth) {
  if (depth > 32)
    return;
  for (const xmlNode *point = parent->children; point; point = point->next) {
    if (!IsElement(point, "navPoint"))
      continue;
    TocEntry entry;
    if (const xmlNode *label = FirstChild(point, "navLabel"))
      entry.Title = TextOf(label);
    if (const xmlNode *content = FirstChild(point, "content"))
      entry.Target = ResolvePath(base, Attribute(content, "src"));
    ReadNavPoints(point, base, entry.Children, depth + 1);
    out.push_back(std::move(entry));
  }
}

void Book::ReadNcx(const std::string &path) {
  auto bytes = m_Zip.Read(path);
  if (!bytes)
    return;
  Doc doc(*bytes);
  if (const xmlNode *map = Find(doc.Root(), "navMap"))
    ReadNavPoints(map, path, m_Contents, 0);
}

} // namespace EPUB
