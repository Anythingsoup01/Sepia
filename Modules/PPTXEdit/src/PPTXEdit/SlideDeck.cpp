// Slides added, copied, moved and deleted: the presentation's list of them,
// and the parts each is made of.
#include "PPTXEdit/SlideDeck.h"

#include "PPTXEdit/Nodes.h"

#include "DOCX/Xml.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <memory>
#include <utility>

namespace PPTXEdit {

using DOCX::Child;
using DOCX::Ns;
using DOCX::Package;

namespace {

bool Named(const xmlNode *n, const char *name) {
  return n->type == XML_ELEMENT_NODE && std::strcmp(C(n->name), name) == 0;
}

using Doc = std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)>;
Doc Parse(const std::optional<std::string> &bytes) {
  return Doc(bytes ? DOCX::Parse(*bytes) : nullptr, xmlFreeDoc);
}

// The part a relationships part is about.
std::string OwnerOf(const std::string &name) {
  const size_t at = name.rfind("_rels/");
  if (at == std::string::npos || name.size() < 5 || name.compare(name.size() - 5, 5, ".rels") != 0)
    return name;
  return name.substr(0, at) + name.substr(at + 6, name.size() - at - 11);
}

std::string TypeOf(const xmlNode *relationship) {
  const std::string type = DOCX::Plain(relationship, "Type").value_or("");
  return type.substr(type.rfind('/') + 1);
}

// Elements that are links through one of these relationships, taken out.
void DropElements(xmlDoc *doc, const std::set<std::string> &ids) {
  std::vector<xmlNode *> drop;
  std::function<void(xmlNode *)> find = [&](xmlNode *n) {
    if (n->type != XML_ELEMENT_NODE)
      return;
    if (auto id = DOCX::Attr(n, Ns::R, "id"); id && ids.count(*id)) {
      drop.push_back(n);
      return;
    }
    for (xmlNode *c = n->children; c; c = c->next)
      find(c);
  };
  find(xmlDocGetRootElement(doc));
  for (xmlNode *n : drop)
    Remove(n);
}

const xmlNode *PlaceholderOf(const xmlNode *shape) {
  for (const xmlNode *c = shape->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && std::strncmp(C(c->name), "nv", 2) == 0)
      return Child(Child(c, Ns::P, "nvPr"), Ns::P, "ph");
  return nullptr;
}

const xmlNode *TreeOf(xmlDoc *doc) {
  return doc ? Child(Child(xmlDocGetRootElement(doc), Ns::P, "cSld"), Ns::P, "spTree") : nullptr;
}

bool IsFooter(const std::string &type) { return type == "dt" || type == "ftr" || type == "sldNum"; }

} // namespace

// ---------------------------------------------------------------------------
// Parts

// target as a relationship of base's says it: "../slideLayouts/a.xml".
std::string SlideDeck::Relative(const std::string &base, const std::string &target) {
  size_t same = 0;
  for (size_t i = 0; i < base.size() && i < target.size() && base[i] == target[i]; ++i)
    if (base[i] == '/')
      same = i + 1;
  std::string out;
  for (size_t i = same; i < base.size(); ++i)
    if (base[i] == '/')
      out += "../";
  return out + target.substr(same);
}

// An id no relationship here has.
std::string SlideDeck::NewId(const xmlNode *relationships) {
  std::set<std::string> used;
  for (const xmlNode *r = relationships->children; r; r = r->next)
    if (r->type == XML_ELEMENT_NODE)
      used.insert(DOCX::Plain(r, "Id").value_or(""));
  for (size_t n = used.size() + 1;; ++n)
    if (const std::string id = "rId" + std::to_string(n); !used.count(id))
      return id;
}

std::optional<std::string> SlideDeck::Read(const std::string &part, const SlideText::Parts &parts) const {
  if (auto it = parts.find(part); it != parts.end() && it->second)
    return it->second;
  return m_Slides.Parts().Read(part);
}

std::string SlideDeck::Relate(const std::string &part, const std::string &base, const std::string &type,
                              const std::string &target, SlideText::Parts &parts) const {
  const std::string name = Package::RelsPath(part);
  const Doc rels = Parse(Read(name, parts).value_or("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/"
                                                    "2006/relationships\"/>"));
  xmlNode *list = rels ? xmlDocGetRootElement(rels.get()) : nullptr;
  if (!list)
    return {};
  const std::string id = NewId(list);
  xmlNode *rel = xmlNewChild(list, list->ns, X("Relationship"), nullptr);
  xmlSetProp(rel, X("Id"), X(id));
  xmlSetProp(rel, X("Type"), X(base + "/" + type));
  xmlSetProp(rel, X("Target"), X(Relative(part, target)));
  parts[name] = Serialize(rels.get());
  return id;
}

std::set<std::string> SlideDeck::Reached() const {
  const Package &package = m_Slides.Parts();
  std::set<std::string> seen;
  std::vector<std::string> next = {""};
  while (!next.empty()) {
    const std::string part = std::move(next.back());
    next.pop_back();
    for (const auto &[id, rel] : package.RelationshipsOf(part))
      if (!rel.External && seen.insert(rel.Target).second)
        next.push_back(rel.Target);
  }
  return seen;
}

void SlideDeck::NoteOriginal() {
  if (!std::exchange(m_Noted, true))
    m_Original = Reached();
}

void SlideDeck::Changed(std::set<std::string> &gone, std::set<std::string> &added) {
  gone.clear();
  added.clear();
  if (!m_Noted)
    return; // Only text has changed, if anything
  const std::set<std::string> now = Reached();
  const Package &package = m_Slides.Parts();
  // Parts nothing referred to in the first place are kept as they were.
  for (const std::string &name : package.Files().Names())
    if (const std::string owner = OwnerOf(name); m_Original.count(owner) && !now.count(owner))
      gone.insert(name);
  for (const auto &[name, bytes] : package.Added())
    if (!package.Files().Has(name) && now.count(OwnerOf(name)))
      added.insert(name);
}

std::string SlideDeck::ContentTypes(const std::set<std::string> &gone, const std::set<std::string> &added) {
  const Doc doc = Parse(m_Slides.Parts().Read("[Content_Types].xml"));
  xmlNode *root = doc ? xmlDocGetRootElement(doc.get()) : nullptr;
  if (!root)
    return {};
  std::vector<xmlNode *> drop;
  for (xmlNode *n = root->children; n; n = n->next)
    if (Named(n, "Override"))
      if (auto name = DOCX::Plain(n, "PartName"); name && gone.count(DOCX::ResolvePart("", *name)))
        drop.push_back(n);
  for (xmlNode *n : drop)
    Remove(n);
  // Pictures and charts' workbooks go by their extension.
  static const std::map<std::string, const char *> kinds = {
      {"png", "image/png"},
      {"jpeg", "image/jpeg"},
      {"gif", "image/gif"},
      {"bmp", "image/bmp"},
      {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"}};
  std::set<std::string> known;
  for (const xmlNode *n = root->children; n; n = n->next)
    if (Named(n, "Default")) {
      std::string e = DOCX::Plain(n, "Extension").value_or("");
      std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return std::tolower(c); });
      known.insert(e);
    }
  for (const std::string &name : added)
    if (auto kind = kinds.find(name.substr(name.rfind('.') + 1));
        kind != kinds.end() && known.insert(kind->first).second) {
      xmlNode *n = xmlNewDocNode(doc.get(), root->ns, X("Default"), nullptr);
      xmlSetProp(n, X("Extension"), X(kind->first));
      xmlSetProp(n, X("ContentType"), X(kind->second));
      if (root->children)
        xmlAddPrevSibling(root->children, n);
      else
        xmlAddChild(root, n);
    }
  for (const std::string &name : added)
    if (auto type = m_Types.find(name); type != m_Types.end()) {
      xmlNode *n = xmlNewChild(root, root->ns, X("Override"), nullptr);
      xmlSetProp(n, X("PartName"), X("/" + name));
      xmlSetProp(n, X("ContentType"), X(type->second));
    }
  return Serialize(doc.get());
}

bool SlideDeck::Shared(const std::string &type) {
  static const std::set<std::string> shared = {"slideLayout", "slideMaster", "notesMaster", "theme", "slide",
                                               "image",       "audio",       "video",       "media", "customXml",
                                               "font",        "hyperlink"};
  return shared.count(type) > 0;
}

std::string SlideDeck::NewName(const std::string &like, const SlideText::Parts &parts) {
  const size_t slash = like.rfind('/') + 1;
  size_t dot = like.rfind('.');
  if (dot == std::string::npos || dot < slash)
    dot = like.size();
  size_t stem = dot;
  while (stem > slash && std::isdigit(static_cast<unsigned char>(like[stem - 1])))
    --stem;
  const std::string before = like.substr(0, stem), after = like.substr(dot);
  long most = 0;
  auto count = [&](const std::string &name) {
    if (name.size() <= before.size() + after.size() || name.compare(0, before.size(), before) != 0 ||
        name.compare(name.size() - after.size(), after.size(), after) != 0)
      return;
    const std::string number = name.substr(before.size(), name.size() - before.size() - after.size());
    if (number.size() < 10 && std::all_of(number.begin(), number.end(), [](unsigned char c) { return std::isdigit(c); }))
      most = std::max(most, std::stol(number));
  };
  for (const std::string &name : m_Slides.Parts().Files().Names())
    count(name);
  for (const auto &[name, bytes] : m_Slides.Parts().Added())
    count(name);
  for (const auto &[name, bytes] : parts)
    count(name);
  // Nor one that's spoken for though it's not there (a damaged file): what
  // names it would find the new part.
  for (const auto &[id, rel] : m_Slides.Parts().RelationshipsOf(m_Slides.Parts().MainPart()))
    count(rel.Target);
  const Doc types = Parse(Read("[Content_Types].xml", parts));
  if (const xmlNode *root = types ? xmlDocGetRootElement(types.get()) : nullptr)
    for (const xmlNode *n = root->children; n; n = n->next)
      if (Named(n, "Override"))
        count(DOCX::ResolvePart("", DOCX::Plain(n, "PartName").value_or("")));
  return before + std::to_string(most + 1) + after;
}

std::string SlideDeck::CopyPart(const std::string &part, std::map<std::string, std::string> &copied,
                                SlideText::Parts &parts) {
  if (auto it = copied.find(part); it != copied.end())
    return it->second;
  auto bytes = Read(part, parts);
  if (!bytes)
    return part;
  const std::string name = NewName(part, parts);
  copied[part] = name;
  parts[name] = *bytes; // Its name is taken from here on

  // What kind of part it is, where its extension doesn't say.
  if (auto it = m_Types.find(part); it != m_Types.end()) {
    m_Types[name] = it->second;
  } else if (const Doc types = Parse(m_Slides.Parts().Read("[Content_Types].xml"))) {
    for (const xmlNode *n = xmlDocGetRootElement(types.get())->children; n; n = n->next)
      if (Named(n, "Override") && DOCX::ResolvePart("", DOCX::Plain(n, "PartName").value_or("")) == part)
        m_Types[name] = DOCX::Plain(n, "ContentType").value_or("");
  }

  const Doc rels = Parse(Read(Package::RelsPath(part), parts));
  if (!rels)
    return name;
  // Used by any number of slides; the copy is in the same folder, so it
  // says where they are the same way.
  std::set<std::string> dropped;
  std::vector<xmlNode *> drop;
  for (xmlNode *r = xmlDocGetRootElement(rels.get())->children; r; r = r->next) {
    if (!Named(r, "Relationship") || DOCX::Plain(r, "TargetMode").value_or("") == "External")
      continue;
    const std::string type = TypeOf(r), target = DOCX::ResolvePart(part, DOCX::Plain(r, "Target").value_or(""));
    // A conversation is about the slide it was had on.
    if (type == "comments") {
      dropped.insert(DOCX::Plain(r, "Id").value_or(""));
      drop.push_back(r);
      continue;
    }
    const auto known = copied.find(target);
    // A slide's link to itself, and its notes' to it, are the copy's.
    if (known == copied.end() && Shared(type))
      continue;
    const std::string copy = known != copied.end() ? known->second : CopyPart(target, copied, parts);
    xmlSetProp(r, X("Target"), X(Relative(name, copy)));
  }
  for (xmlNode *r : drop)
    Remove(r);
  if (!dropped.empty())
    if (const Doc own = Parse(bytes)) {
      DropElements(own.get(), dropped);
      parts[name] = Serialize(own.get());
    }
  parts[Package::RelsPath(name)] = Serialize(rels.get());
  return name;
}

// ---------------------------------------------------------------------------
// The list

void SlideDeck::DropLinks(const std::set<std::string> &going, SlideText::Parts &parts) {
  const Package &package = m_Slides.Parts();
  std::set<std::string> skip = going; // Going slides' notes go with them
  for (const std::string &slide : going)
    skip.insert(package.Related(slide, "notesSlide"));
  for (const std::string &part : Reached()) {
    if (part == package.MainPart() || skip.count(part))
      continue;
    std::set<std::string> ids;
    for (const auto &[id, rel] : package.RelationshipsOf(part))
      if (!rel.External && going.count(rel.Target))
        ids.insert(id);
    if (ids.empty())
      continue;
    if (const Doc doc = Parse(Read(part, parts))) {
      DropElements(doc.get(), ids);
      parts[part] = Serialize(doc.get());
    }
    if (const Doc rels = Parse(Read(Package::RelsPath(part), parts))) {
      std::vector<xmlNode *> drop;
      for (xmlNode *r = xmlDocGetRootElement(rels.get())->children; r; r = r->next)
        if (Named(r, "Relationship") && ids.count(DOCX::Plain(r, "Id").value_or("")))
          drop.push_back(r);
      for (xmlNode *r : drop)
        Remove(r);
      parts[Package::RelsPath(part)] = Serialize(rels.get());
    }
  }
}

bool SlideDeck::Arrange(const std::vector<Entry> &entries, SlideText::Parts &parts, std::string &error) {
  NoteOriginal();
  const std::string &main = m_Slides.Parts().MainPart();
  const Doc doc = Parse(Read(main, parts)), rels = Parse(Read(Package::RelsPath(main), parts));
  xmlNode *root = doc ? xmlDocGetRootElement(doc.get()) : nullptr;
  xmlNode *relationships = rels ? xmlDocGetRootElement(rels.get()) : nullptr;
  xmlNode *list = Child(root, Ns::P, "sldIdLst");
  if (!list || !relationships) {
    error = "The presentation's list of slides couldn't be read";
    return false;
  }

  // The list's elements and relationships, by slide.
  const uint32_t count = m_Slides.GetPageCount();
  std::vector<xmlNode *> listed(count, nullptr);
  std::vector<bool> taken(count, false);
  std::set<long> used;
  for (xmlNode *n = Child(list, Ns::P, "sldId"); n; n = DOCX::Next(n, Ns::P, "sldId")) {
    const std::string id = DOCX::Attr(n, Ns::R, "id").value_or("");
    used.insert(DOCX::Number(DOCX::Plain(n, "id")).value_or(0));
    for (uint32_t i = 0; i < count; ++i)
      if (!listed[i] && m_Slides.SlideId(i) == id) {
        listed[i] = n;
        break;
      }
  }
  auto relationship = [&](const std::string &id) -> xmlNode * {
    for (xmlNode *r = relationships->children; r; r = r->next)
      if (Named(r, "Relationship") && DOCX::Plain(r, "Id").value_or("") == id)
        return r;
    return nullptr;
  };
  if (count == 0 || std::count(listed.begin(), listed.end(), nullptr) || !relationship(m_Slides.SlideId(0))) {
    error = "The presentation's list of slides couldn't be read";
    return false;
  }

  std::vector<xmlNode *> order;
  for (const Entry &e : entries) {
    if (e.From >= 0) {
      taken[e.From] = true;
      order.push_back(listed[e.From]);
      continue;
    }
    // Made as the others are, in whichever form of the format this is.
    xmlNode *r = xmlCopyNode(relationship(m_Slides.SlideId(0)), 1);
    const std::string id = NewId(relationships);
    xmlSetProp(r, X("Id"), X(id));
    xmlSetProp(r, X("Target"), X(Relative(main, e.Part)));
    xmlAddChild(relationships, r);
    xmlNode *n = xmlNewDocNode(doc.get(), listed[0]->ns, X("sldId"), nullptr);
    // From 256 to 2147483647, past every other unless there's no room.
    long number = std::max(255L, *used.rbegin()) + 1;
    if (number > 2147483647L)
      for (number = 256; used.count(number);)
        ++number;
    used.insert(number);
    xmlSetProp(n, X("id"), X(std::to_string(number)));
    for (const xmlAttr *a = listed[0]->properties; a; a = a->next)
      if (a->ns && std::strcmp(C(a->name), "id") == 0)
        xmlSetNsProp(n, a->ns, X("id"), X(id));
    order.push_back(n);
  }

  // Slides that are going: out of the list, custom shows, and whatever
  // links to them.
  std::set<std::string> ids, going;
  for (uint32_t i = 0; i < count; ++i) {
    if (taken[i])
      continue;
    ids.insert(m_Slides.SlideId(i));
    going.insert(m_Slides.SlidePart(i));
  }
  for (uint32_t i = 0; i < count; ++i) // (One listed twice stays while it's still listed once.)
    if (taken[i]) {
      going.erase(m_Slides.SlidePart(i));
      ids.erase(m_Slides.SlideId(i));
    }

  // Sections (in an extension) list every slide's id: rebuilt in the new
  // order, new and moved slides in the section of the one before.
  std::vector<xmlNode *> sections;
  Each(root, [&](xmlNode *n) {
    if (Named(n, "section") && n->parent && Named(n->parent, "sectionLst"))
      sections.push_back(n);
  });
  if (!sections.empty()) {
    std::map<std::string, size_t> sectionOf;
    std::vector<xmlNode *> lists;
    for (size_t s = 0; s < sections.size(); ++s) {
      xmlNode *own = nullptr;
      for (xmlNode *c = sections[s]->children; c; c = c->next)
        if (Named(c, "sldIdLst"))
          own = c;
      if (!own) {
        own = xmlNewDocNode(doc.get(), sections[s]->ns, X("sldIdLst"), nullptr);
        if (sections[s]->children)
          xmlAddPrevSibling(sections[s]->children, own);
        else
          xmlAddChild(sections[s], own);
      }
      lists.push_back(own);
      while (own->children) {
        if (Named(own->children, "sldId"))
          sectionOf[DOCX::Plain(own->children, "id").value_or("")] = s;
        Remove(own->children);
      }
    }
    std::optional<size_t> last;
    std::vector<std::optional<size_t>> in(order.size());
    for (size_t k = 0; k < order.size(); ++k) {
      auto it = sectionOf.find(DOCX::Plain(order[k], "id").value_or(""));
      if (!entries[k].Placed && it != sectionOf.end())
        last = it->second;
      in[k] = last;
    }
    for (size_t k = order.size(); k-- > 0;) // At the start: the first one after's
      if (!in[k])
        in[k] = k + 1 < order.size() && in[k + 1] ? in[k + 1] : std::optional<size_t>(0);
    for (size_t k = 0; k < order.size(); ++k) {
      xmlNode *n = xmlNewDocNode(doc.get(), sections[*in[k]]->ns, X("sldId"), nullptr);
      xmlSetProp(n, X("id"), X(DOCX::Plain(order[k], "id").value_or("")));
      xmlAddChild(lists[*in[k]], n);
    }
  }

  for (xmlNode *n : listed)
    xmlUnlinkNode(n);
  for (xmlNode *n : order)
    xmlAddChild(list, n);
  Settle(list);
  for (uint32_t i = 0; i < count; ++i)
    if (!taken[i])
      xmlFreeNode(listed[i]);
  if (!ids.empty()) {
    DropElements(doc.get(), ids);
    // Custom shows left with no slides aren't allowed.
    std::vector<xmlNode *> empty;
    Each(root, [&](xmlNode *n) {
      if (DOCX::Is(n, Ns::P, "custShow") && !Child(Child(n, Ns::P, "sldLst"), Ns::P, "sld"))
        empty.push_back(n);
    });
    for (xmlNode *n : empty)
      Remove(n);
    if (xmlNode *shows = Child(root, Ns::P, "custShowLst"); shows && !Child(shows, Ns::P, "custShow"))
      Remove(shows);
    for (const std::string &id : ids)
      if (xmlNode *r = relationship(id))
        Remove(r);
    if (!going.empty())
      DropLinks(going, parts);
  }
  parts[main] = Serialize(doc.get());
  parts[Package::RelsPath(main)] = Serialize(rels.get());
  return true;
}

// ---------------------------------------------------------------------------
// Changes

bool SlideDeck::Delete(const std::vector<uint32_t> &pages, DocumentCore::PageMap &map, std::string &error) {
  const uint32_t count = m_Slides.GetPageCount();
  const std::set<uint32_t> going(pages.begin(), pages.end());
  std::vector<Entry> entries;
  map.assign(count, DocumentCore::PageRemoved);
  for (uint32_t i = 0; i < count; ++i)
    if (!going.count(i)) {
      map[i] = static_cast<uint32_t>(entries.size());
      entries.push_back({static_cast<int>(i), {}, false});
    }
  if (entries.empty()) {
    error = "A presentation needs at least one slide";
    return false;
  }
  if (entries.size() == count) {
    error = "There's no such slide to delete";
    return false;
  }
  SlideText::Parts parts;
  if (!Arrange(entries, parts, error))
    return false;
  m_Text.ChangeParts(std::move(parts));
  return true;
}

bool SlideDeck::Move(const std::vector<uint32_t> &pages, uint32_t before, DocumentCore::PageMap &map,
                     std::string &error) {
  const uint32_t count = m_Slides.GetPageCount();
  const std::set<uint32_t> moving(pages.begin(), pages.end());
  if (moving.empty() || *moving.rbegin() >= count || before > count) {
    error = "There's no such slide to move";
    return false;
  }
  std::vector<Entry> entries;
  for (uint32_t i = 0; i <= count; ++i) {
    if (i == before)
      for (uint32_t m : moving)
        entries.push_back({static_cast<int>(m), {}, true});
    if (i < count && !moving.count(i))
      entries.push_back({static_cast<int>(i), {}, false});
  }
  map.assign(count, 0);
  for (size_t k = 0; k < entries.size(); ++k)
    map[entries[k].From] = static_cast<uint32_t>(k);
  SlideText::Parts parts;
  if (!Arrange(entries, parts, error))
    return false;
  m_Text.ChangeParts(std::move(parts));
  return true;
}

bool SlideDeck::Duplicate(const std::vector<uint32_t> &pages, DocumentCore::PageMap &map, std::string &error) {
  const uint32_t count = m_Slides.GetPageCount();
  const std::set<uint32_t> which(pages.begin(), pages.end());
  if (which.empty() || *which.rbegin() >= count) {
    error = "There's no such slide to duplicate";
    return false;
  }
  SlideText::Parts parts;
  std::vector<Entry> entries;
  map.assign(count, 0);
  for (uint32_t i = 0; i < count; ++i) {
    map[i] = static_cast<uint32_t>(entries.size());
    entries.push_back({static_cast<int>(i), {}, false});
    if (i == *which.rbegin())
      for (uint32_t w : which) {
        std::map<std::string, std::string> copied;
        entries.push_back({-1, CopyPart(m_Slides.SlidePart(w), copied, parts), true});
      }
  }
  if (!Arrange(entries, parts, error))
    return false;
  m_Text.ChangeParts(std::move(parts));
  return true;
}

bool SlideDeck::Only(const std::vector<uint32_t> &pages, SlideText::Parts &parts, std::string &error) {
  std::vector<Entry> entries;
  std::set<uint32_t> had;
  for (uint32_t page : pages)
    if (page < m_Slides.GetPageCount() && had.insert(page).second)
      entries.push_back({static_cast<int>(page), {}, false});
  if (entries.empty()) {
    error = "There are no slides to save";
    return false;
  }
  return Arrange(entries, parts, error);
}

// ---------------------------------------------------------------------------
// New slides

std::vector<std::string> SlideDeck::LayoutParts(uint32_t at) {
  const Package &package = m_Slides.Parts();
  const uint32_t neighbour = at > 0 ? std::min(at, m_Slides.GetPageCount()) - 1 : 0;
  const std::string own = package.Related(m_Slides.SlidePart(neighbour), "slideLayout");
  const std::string master = own.empty() ? package.Related(package.MainPart(), "slideMaster")
                                         : package.Related(own, "slideMaster");
  std::vector<std::string> out;
  const Doc doc = Parse(package.Read(master));
  const DOCX::Relationships &rels = package.RelationshipsOf(master);
  const xmlNode *list = doc ? Child(xmlDocGetRootElement(doc.get()), Ns::P, "sldLayoutIdLst") : nullptr;
  for (const xmlNode *n = Child(list, Ns::P, "sldLayoutId"); n; n = DOCX::Next(n, Ns::P, "sldLayoutId"))
    if (auto it = rels.find(DOCX::Attr(n, Ns::R, "id").value_or("")); it != rels.end() && !it->second.External)
      out.push_back(it->second.Target);
  if (out.empty() && !own.empty())
    out.push_back(own);
  return out;
}

std::vector<std::string> SlideDeck::Layouts(uint32_t at) {
  std::vector<std::string> names;
  for (const std::string &part : LayoutParts(at)) {
    const Doc doc = Parse(m_Slides.Parts().Read(part));
    const std::string name =
        doc ? DOCX::Plain(Child(xmlDocGetRootElement(doc.get()), Ns::P, "cSld"), "name").value_or("") : "";
    names.push_back(name.empty() ? "Layout " + std::to_string(names.size() + 1) : name);
  }
  return names;
}

std::string SlideDeck::NewSlide(const std::string &layout, int neighbour, SlideText::Parts &parts) {
  const Doc from = Parse(m_Slides.Parts().Read(layout));
  const xmlNode *tree = TreeOf(from.get());
  if (!tree)
    return {};
  // The same form of the format as the layout.
  const bool strict = std::strstr(C(xmlDocGetRootElement(from.get())->ns->href), "purl.oclc.org") != nullptr;
  const std::string a = strict ? "http://purl.oclc.org/ooxml/drawingml/main"
                               : "http://schemas.openxmlformats.org/drawingml/2006/main",
                    r = strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                               : "http://schemas.openxmlformats.org/officeDocument/2006/relationships",
                    p = strict ? "http://purl.oclc.org/ooxml/presentationml/main"
                               : "http://schemas.openxmlformats.org/presentationml/2006/main";
  std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<p:sld xmlns:a=\"" + a +
                    "\" xmlns:r=\"" + r + "\" xmlns:p=\"" + p +
                    "\"><p:cSld><p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/>"
                    "</p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/>"
                    "<a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>";
  int id = 2;
  std::map<std::string, std::string> footers; // The layout's, by type: their idx
  for (const xmlNode *sp = tree->children; sp; sp = sp->next) {
    const xmlNode *ph = sp->type == XML_ELEMENT_NODE ? PlaceholderOf(sp) : nullptr;
    if (!ph)
      continue;
    const std::string type = DOCX::Plain(ph, "type").value_or("");
    if (IsFooter(type)) {
      footers[type] = DOCX::Plain(ph, "idx").value_or("");
      continue;
    }
    std::string name;
    for (const xmlNode *c = sp->children; c && name.empty(); c = c->next)
      if (const xmlNode *props = Child(c, Ns::P, "cNvPr"))
        name = DOCX::Plain(props, "name").value_or("");
    xml += "<p:sp><p:nvSpPr><p:cNvPr id=\"" + std::to_string(id++) + "\" name=\"" + Escaped(name) +
           "\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph";
    for (const char *attribute : {"type", "orient", "sz", "idx"})
      if (auto value = DOCX::Plain(ph, attribute))
        xml += std::string(" ") + attribute + "=\"" + Escaped(*value) + "\"";
    xml += "/></p:nvPr></p:nvSpPr><p:spPr/>";
    // Boxes for pictures, charts and the like hold no text.
    if (type.empty() || type == "obj" || type == "body" || type == "title" || type == "ctrTitle" || type == "subTitle")
      xml += "<p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"en-US\"/></a:p></p:txBody>";
    xml += "</p:sp>";
  }
  xml += "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>";

  // The date, footer and slide number the slide next to it has.
  const Doc made = Parse(xml), beside = Parse(m_Slides.Parts().Read(m_Slides.SlidePart(neighbour)));
  if (!made)
    return {};
  xmlNode *into = const_cast<xmlNode *>(TreeOf(made.get()));
  const xmlNode *theirs = TreeOf(beside.get());
  for (const xmlNode *sp = theirs ? theirs->children : nullptr; sp; sp = sp->next) {
    const xmlNode *ph = DOCX::Is(sp, Ns::P, "sp") ? PlaceholderOf(sp) : nullptr;
    const auto it = ph ? footers.find(DOCX::Plain(ph, "type").value_or("")) : footers.end();
    if (it == footers.end())
      continue;
    xmlNode *copy = xmlDocCopyNode(const_cast<xmlNode *>(sp), made.get(), 1);
    if (!copy)
      continue;
    xmlAddChild(into, copy);
    if (xmlNode *props = Child(Child(copy, Ns::P, "nvSpPr"), Ns::P, "cNvPr"))
      xmlSetProp(props, X("id"), X(std::to_string(id++)));
    xmlNode *own = const_cast<xmlNode *>(PlaceholderOf(copy));
    if (it->second.empty())
      xmlUnsetProp(own, X("idx"));
    else
      xmlSetProp(own, X("idx"), X(it->second));
    footers.erase(it); // Once each
  }

  const std::string part = NewName("ppt/slides/slide1.xml", parts);
  parts[part] = Serialize(made.get());
  m_Types[part] = "application/vnd.openxmlformats-officedocument.presentationml.slide+xml";
  parts[Package::RelsPath(part)] =
      "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships "
      "xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"" +
      r + "/slideLayout\" Target=\"" + Escaped(Relative(part, layout)) + "\"/></Relationships>";
  return part;
}

bool SlideDeck::Insert(uint32_t at, uint32_t count, int layout, DocumentCore::PageMap &map, std::string &error) {
  const uint32_t had = m_Slides.GetPageCount();
  at = std::min(at, had);
  const int neighbour = at > 0 ? static_cast<int>(at) - 1 : 0;
  const std::vector<std::string> layouts = LayoutParts(at);
  std::string part;
  if (layout >= 0 && layout < static_cast<int>(layouts.size())) {
    part = layouts[layout];
  } else {
    part = m_Slides.Parts().Related(m_Slides.SlidePart(neighbour), "slideLayout");
    auto typeOf = [&](const std::string &p) {
      const Doc doc = Parse(m_Slides.Parts().Read(p));
      return doc ? DOCX::Plain(xmlDocGetRootElement(doc.get()), "type").value_or("") : std::string();
    };
    if (part.empty() || (at > 0 && typeOf(part) == "title"))
      for (const std::string &other : layouts)
        if (typeOf(other) == "obj") {
          part = other;
          break;
        }
    if (part.empty() && !layouts.empty())
      part = layouts.front();
  }
  SlideText::Parts parts;
  std::vector<Entry> entries;
  map.assign(had, 0);
  for (uint32_t i = 0; i <= had; ++i) {
    if (i == at)
      for (uint32_t k = 0; k < count; ++k) {
        const std::string made = part.empty() ? std::string() : NewSlide(part, neighbour, parts);
        if (made.empty()) {
          error = "The presentation has no layout to make a slide from";
          return false;
        }
        entries.push_back({-1, made, true});
      }
    if (i < had) {
      map[i] = static_cast<uint32_t>(entries.size());
      entries.push_back({static_cast<int>(i), {}, false});
    }
  }
  if (!Arrange(entries, parts, error))
    return false;
  m_Text.ChangeParts(std::move(parts));
  return true;
}

} // namespace PPTXEdit
