// Comments and tracked changes, as Word keeps them. A tracked insertion is
// runs in a w:ins, a deletion runs in a w:del with their text in
// w:delText; a paragraph's mark inserted or deleted is a w:ins or w:del in
// its w:pPr/w:rPr; changed formatting keeps the old in a w:rPrChange (or
// w:pPrChange...). Accepting or rejecting one makes it plain text, or takes
// it away. A comment is a w:comment in the comments part, and in the text
// a w:commentRangeStart, a w:commentRangeEnd and a run with a
// w:commentReference, all with its w:id.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <functional>
#include <set>

namespace DOCXEdit {

using DocumentCore::FlowChange;
using DocumentCore::FlowComment;
using DOCX::Paragraph;
using DOCX::RevisionKind;
using DOCX::SourceKind;

namespace {

const std::string TrackOpen = "\xEE\x80\x90", TrackClose = "\xEE\x80\x91";

xmlNode *Around(xmlNode *n, const xmlNode *paragraph, std::initializer_list<const char *> names) {
  for (xmlNode *a = n ? n->parent : nullptr; a && a != paragraph; a = a->parent)
    for (const char *name : names)
      if (Wml::Is(a, name))
        return a;
  return nullptr;
}

xmlNode *PreviousElement(xmlNode *n) {
  for (xmlNode *c = n ? n->prev : nullptr; c; c = c->prev)
    if (c->type == XML_ELEMENT_NODE)
      return c;
  return nullptr;
}

bool IsChange(const xmlNode *n) {
  if (!n || n->type != XML_ELEMENT_NODE)
    return false;
  if (Wml::Is(n, "ins") || Wml::Is(n, "del") || Wml::Is(n, "moveFrom") || Wml::Is(n, "moveTo"))
    return true;
  const char *name = reinterpret_cast<const char *>(n->name);
  const size_t length = std::strlen(name);
  return length > 6 && !std::strcmp(name + length - 6, "Change") && Wml::Is(n, name);
}

void Strip(xmlNode *t, const std::string &marker) {
  std::string content = Wml::TextOf(t);
  for (size_t at; (at = content.find(marker)) != std::string::npos;)
    content.erase(at, marker.size());
  Wml::SetText(t, content);
}

std::string Escape(const std::string &s) {
  std::string out;
  for (char c : s) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default:
      if (static_cast<unsigned char>(c) >= 0x20 || c == '\t')
        out += c;
    }
  }
  return out;
}

// What Word says a comment's author's initials are.
std::string Initials(const std::string &author) {
  std::string out;
  bool start = true;
  for (char c : author) {
    if (c == ' ' || c == '-' || c == '.') {
      start = true;
    } else if (start) {
      out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      start = false;
    }
  }
  return out.substr(0, 4);
}

// A comment's paragraphs (a line each), the first with its mark.
std::string CommentParagraphs(const std::string &text, const std::string &textStyle,
                              const std::string &markStyle) {
  std::string xml;
  size_t start = 0;
  bool first = true;
  while (true) {
    const size_t end = text.find('\n', start);
    const std::string line = text.substr(start, end == std::string::npos ? end : end - start);
    xml += "<w:p><w:pPr><w:pStyle w:val=\"" + textStyle + "\"/></w:pPr>";
    if (first)
      xml += "<w:r><w:rPr><w:rStyle w:val=\"" + markStyle + "\"/></w:rPr><w:annotationRef/></w:r>";
    if (!line.empty()) {
      // Tabs are elements of their own.
      xml += "<w:r>";
      size_t a = 0;
      while (true) {
        const size_t tab = line.find('\t', a);
        const std::string piece = line.substr(a, tab == std::string::npos ? tab : tab - a);
        if (!piece.empty())
          xml += "<w:t xml:space=\"preserve\">" + Escape(piece) + "</w:t>";
        if (tab == std::string::npos)
          break;
        xml += "<w:tab/>";
        a = tab + 1;
      }
      xml += "</w:r>";
    }
    xml += "</w:p>";
    first = false;
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
  return xml;
}

} // namespace

// ---------------------------------------------------------------------------
// Marks

long EditDocument::NextId() {
  if (m_NextMarkId == 0) {
    long most = 0;
    std::vector<xmlNode *> stack;
    for (const auto &[name, doc] : m_Docs)
      if (doc && xmlDocGetRootElement(doc))
        stack.push_back(xmlDocGetRootElement(doc));
    while (!stack.empty()) {
      xmlNode *n = stack.back();
      stack.pop_back();
      if (n->properties) {
        const std::string id = Wml::Val(n, "id");
        if (!id.empty())
          most = std::max(most, std::atol(id.c_str()));
      }
      for (xmlNode *c = n->children; c; c = c->next)
        if (c->type == XML_ELEMENT_NODE)
          stack.push_back(c);
    }
    m_NextMarkId = most + 1;
  }
  return m_NextMarkId++;
}

std::string EditDocument::Now() const {
  const std::time_t now = std::time(nullptr);
  std::tm utc{};
  gmtime_r(&now, &utc);
  char buf[32];
  std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &utc);
  return buf;
}

void EditDocument::Stamp(xmlNode *n, bool change) {
  if (!n)
    return;
  Wml::SetVal(n, std::to_string(NextId()), "id");
  if (change) {
    Wml::SetVal(n, m_Author, "author");
    Wml::SetVal(n, Now(), "date");
  }
}

void EditDocument::WrapTracked(xmlNode *paragraph) {
  for (int guard = 0; guard < 10000; ++guard) {
    xmlNode *t = Wml::FindText(paragraph, TrackOpen);
    if (!t)
      return;
    xmlNode *run = t->parent;
    xmlNode *close = nullptr;
    for (xmlNode *c = t; c; c = c->next)
      if (Wml::Is(c, "t") && Wml::TextOf(c).find(TrackClose) != std::string::npos) {
        close = c;
        break;
      }
    // Typed into this author's insertion: it's in it already.
    xmlNode *ins = Around(t, paragraph, {"ins", "moveTo"});
    if (!Wml::Is(run, "r") || !close || (ins && Wml::Val(ins, "author") == m_Author)) {
      Strip(t, TrackOpen);
      if (close)
        Strip(close, TrackClose);
      std::vector<xmlNode *> empty;
      if (Wml::TextOf(t).empty())
        empty.push_back(t);
      if (close && close != t && Wml::TextOf(close).empty())
        empty.push_back(close);
      for (xmlNode *n : empty) {
        xmlNode *parent = n->parent;
        Wml::Remove(n);
        Wml::RemoveEmptyAround(parent, paragraph);
      }
      continue;
    }
    // The text around split off: the insertion's w:t (and tabs) alone.
    std::string content = Wml::TextOf(t);
    const size_t at = content.find(TrackOpen);
    xmlNode *first = t;
    if (at > 0) {
      xmlNode *second = xmlDocCopyNode(t, t->doc, 2);
      Wml::SetText(second, content.substr(at));
      Wml::SetText(t, content.substr(0, at));
      Wml::InsertAfter(second, t);
      if (close == t)
        close = second;
      first = second;
    }
    content = Wml::TextOf(close);
    const size_t end = content.find(TrackClose) + TrackClose.size();
    if (end < content.size()) {
      xmlNode *rest = xmlDocCopyNode(close, close->doc, 2);
      Wml::SetText(rest, content.substr(end));
      Wml::SetText(close, content.substr(0, end));
      Wml::InsertAfter(rest, close);
    }
    Strip(first, TrackOpen);
    Strip(close, TrackClose);
    // Then the run, so the insertion has one of its own.
    xmlNode *own = Wml::HasContentBefore(first) ? Wml::SplitElement(run, first) : run;
    if (xmlNode *next = Wml::NextElement(close))
      Wml::SplitElement(own, next);
    {
      std::vector<xmlNode *> empty;
      if (Wml::TextOf(first).empty())
        empty.push_back(first);
      if (close != first && Wml::TextOf(close).empty())
        empty.push_back(close);
      for (xmlNode *n : empty)
        Wml::Remove(n);
    }
    if (!Wml::FirstElement(own) || Wml::IsEmpty(own)) {
      Wml::Remove(own);
      continue;
    }
    // In someone else's insertion: it's split around this one.
    if (ins && own->parent == ins) {
      xmlNode *piece = Wml::HasContentBefore(own) ? Wml::SplitElement(ins, own) : ins;
      if (xmlNode *next = Wml::NextElement(own)) {
        xmlNode *rest = Wml::SplitElement(piece, next);
        Stamp(rest, false);
      }
      Stamp(piece);
      continue;
    }
    // Beside this author's insertion: in it; or in one of its own.
    xmlNode *previous = PreviousElement(own);
    if (Wml::Is(previous, "ins") && Wml::Val(previous, "author") == m_Author) {
      Wml::Append(own, previous);
      continue;
    }
    xmlNode *made = Wml::New(paragraph, "ins");
    Stamp(made);
    Wml::InsertBefore(made, own);
    Wml::Append(own, made);
  }
}

void EditDocument::MarkDeletedNode(xmlNode *child, xmlNode *paragraph) {
  if (!child)
    return;
  xmlNode *run = child->parent;
  if (!Wml::Is(run, "r") || Around(child, paragraph, {"del", "moveFrom"}))
    return;
  if (xmlNode *next = Wml::NextElement(child))
    Wml::SplitElement(run, next);
  xmlNode *own = Wml::HasContentBefore(child) ? Wml::SplitElement(run, child) : run;
  for (xmlNode *c = own->children; c; c = c->next)
    if (Wml::Is(c, "instrText"))
      xmlNodeSetName(c, reinterpret_cast<const xmlChar *>("delInstrText"));
  // With this author's deletion beside it (just made), or one of its own.
  xmlNode *next = Wml::NextElement(own);
  if (Wml::Is(next, "del") && Wml::Val(next, "author") == m_Author) {
    if (xmlNode *first = next->children)
      Wml::InsertBefore(own, first);
    else
      Wml::Append(own, next);
    return;
  }
  xmlNode *previous = PreviousElement(own);
  if (Wml::Is(previous, "del") && Wml::Val(previous, "author") == m_Author) {
    Wml::Append(own, previous);
    return;
  }
  xmlNode *del = Wml::New(paragraph, "del");
  Stamp(del);
  Wml::InsertBefore(del, own);
  Wml::Append(own, del);
}

void EditDocument::MarkDeleted(Paragraph &p, uint32_t from, uint32_t to) {
  // From the end, so what comes before is where the sources say.
  for (auto it = p.Sources.rbegin(); it != p.Sources.rend(); ++it) {
    const DOCX::Source &s = *it;
    if (s.End <= from || s.Start >= to || Around(s.Node, p.Element, {"del", "moveFrom"}))
      continue;
    // This author's own insertion just goes.
    xmlNode *ins = Around(s.Node, p.Element, {"ins", "moveTo"});
    if (ins && Wml::Val(ins, "author") == m_Author) {
      m_Plain = true;
      DeleteIn(p, std::max(from, s.Start), std::min(to, s.End));
      m_Plain = false;
      continue;
    }
    if (s.Kind == SourceKind::Text) {
      if (!Wml::Is(s.Node, "t"))
        continue;
      xmlNode *t = s.Node;
      const std::string content = Wml::TextOf(t);
      const size_t lo = std::min<size_t>(std::max(from, s.Start) - s.Start, content.size());
      const size_t hi = std::min<size_t>(std::min(to, s.End) - s.Start, content.size());
      if (lo >= hi)
        continue;
      if (hi < content.size()) {
        xmlNode *rest = xmlDocCopyNode(t, t->doc, 2);
        Wml::SetText(rest, content.substr(hi));
        Wml::InsertAfter(rest, t);
      }
      xmlNode *target = t;
      if (lo > 0) {
        target = xmlDocCopyNode(t, t->doc, 2);
        Wml::SetText(target, content.substr(lo, hi - lo));
        Wml::InsertAfter(target, t);
        Wml::SetText(t, content.substr(0, lo));
      } else {
        Wml::SetText(t, content.substr(0, hi));
      }
      xmlNodeSetName(target, reinterpret_cast<const xmlChar *>("delText"));
      MarkDeletedNode(target, p.Element);
    } else if (s.Start >= from && s.End <= to && Wml::Is(s.Node, "sdt")) {
      // A page number: what it holds, deleted, in it.
      xmlNode *content = Wml::Child(s.Node, "sdtContent");
      if (!content || Around(Wml::FirstElement(content), p.Element, {"del", "moveFrom"}))
        continue;
      std::vector<xmlNode *> stack{content};
      while (!stack.empty()) {
        xmlNode *n = stack.back();
        stack.pop_back();
        for (xmlNode *c = Wml::FirstElement(n); c; c = Wml::NextElement(c)) {
          if (Wml::Is(c, "t"))
            xmlNodeSetName(c, reinterpret_cast<const xmlChar *>("delText"));
          else if (Wml::Is(c, "instrText"))
            xmlNodeSetName(c, reinterpret_cast<const xmlChar *>("delInstrText"));
          else
            stack.push_back(c);
        }
      }
      xmlNode *del = Wml::New(p.Element, "del");
      Stamp(del);
      for (xmlNode *c = content->children; c;) {
        xmlNode *next = c->next;
        Wml::Append(c, del);
        c = next;
      }
      Wml::Append(del, content);
    } else if (s.Start >= from && s.End <= to) {
      MarkDeletedNode(Wml::RunChildOf(s.Node, p.Element), p.Element);
    }
  }
}

void EditDocument::MarkParagraph(xmlNode *paragraph, bool inserted) {
  if (!Wml::Is(paragraph, "p"))
    return;
  xmlNode *pPr = Wml::Properties(paragraph, true);
  xmlNode *rPr = Wml::Property(pPr, "rPr");
  if (!inserted)
    if (xmlNode *ins = Wml::Child(rPr, "ins"))
      if (Wml::Val(ins, "author") == m_Author) {
        // A paragraph this author made: one with the next again.
        Wml::Remove(ins);
        xmlNode *next = Wml::NextElement(paragraph);
        if (Wml::Is(next, "p"))
          JoinElements(paragraph, next, false);
        return;
      }
  const char *kind = inserted ? "ins" : "del";
  if (Wml::Child(rPr, kind))
    return;
  xmlNode *mark = Wml::New(paragraph, kind);
  Stamp(mark);
  // First in the mark's properties, an insertion before a deletion.
  if (xmlNode *ins = Wml::Child(rPr, "ins"); ins && !inserted)
    Wml::InsertAfter(mark, ins);
  else if (rPr->children)
    Wml::InsertBefore(mark, rPr->children);
  else
    Wml::Append(mark, rPr);
}

// ---------------------------------------------------------------------------
// Changes

bool EditDocument::GetChanges(std::vector<FlowChange> &out) {
  out.clear();
  for (uint32_t k = 0; k < Count(); ++k) {
    const Paragraph &p = Para(k);
    for (const DOCX::Revision &r : p.Changes) {
      FlowChange c;
      c.From = {k, r.Start};
      c.To = {k, r.End};
      switch (r.Kind) {
      case RevisionKind::Inserted: c.Kind = DocumentCore::ChangeKind::Insertion; break;
      case RevisionKind::Deleted: c.Kind = DocumentCore::ChangeKind::Deletion; break;
      case RevisionKind::Formatted:
      case RevisionKind::ParagraphFormatted: c.Kind = DocumentCore::ChangeKind::Formatting; break;
      default: c.Kind = DocumentCore::ChangeKind::Paragraph; break;
      }
      if (r.Author < m_Body.Authors.size())
        c.Author = m_Body.Authors[r.Author];
      c.Date = r.Date;
      out.push_back(std::move(c));
    }
  }
  return true;
}

bool EditDocument::SetTrackChanges(bool on, const std::string &author, std::string &error) {
  if (!author.empty())
    m_Author = author;
  if (on == m_Tracking)
    return true;
  bool newStep = false;
  Begin(false, newStep);
  const std::string part = PartFor(
      "settings", "settings",
      "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml", error);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  if (!root) {
    Abandon(newStep);
    if (error.empty())
      error = "Changes can't be tracked in this document";
    return false;
  }
  Touch(part);
  xmlNode *track = Wml::Child(root, "trackRevisions");
  if (on && !track) {
    // In its place among the settings: after these.
    static const std::set<std::string> before = {
        "writeProtection", "view", "zoom", "removePersonalInformation", "removeDateAndTime",
        "doNotDisplayPageBoundaries", "displayBackgroundShape", "printPostScriptOverText",
        "printFractionalCharacterWidth", "printFormsData", "embedTrueTypeFonts",
        "embedSystemFonts", "saveSubsetFonts", "saveFormsData", "mirrorMargins",
        "alignBordersAndEdges", "bordersDoNotSurroundHeader", "bordersDoNotSurroundFooter",
        "gutterAtTop", "hideSpellingErrors", "hideGrammaticalErrors", "activeWritingStyle",
        "proofState", "formsDesign", "attachedTemplate", "linkStyles", "stylePaneFormatFilter",
        "stylePaneSortMethod", "documentType", "mailMerge", "revisionView"};
    xmlNode *after = nullptr;
    for (xmlNode *c = Wml::FirstElement(root); c; c = Wml::NextElement(c))
      if (before.count(reinterpret_cast<const char *>(c->name)))
        after = c;
    xmlNode *made = Wml::New(root, "trackRevisions");
    if (after)
      Wml::InsertAfter(made, after);
    else if (xmlNode *first = Wml::FirstElement(root))
      Wml::InsertBefore(made, first);
    else
      Wml::Append(made, root);
  } else if (!on && track) {
    Wml::Remove(track);
  }
  Commit(newStep);
  return true;
}

bool EditDocument::Resolve(xmlNode *n, bool accept) {
  xmlNode *parent = n->parent;
  if (!parent)
    return false;
  const bool ins = Wml::Is(n, "ins") || Wml::Is(n, "moveTo");
  const bool del = Wml::Is(n, "del") || Wml::Is(n, "moveFrom");
  if ((ins || del) && Wml::Is(parent, "rPr")) {
    xmlNode *owner = parent->parent;
    Wml::Remove(n);
    // A paragraph's mark: rejecting its insertion or accepting its deletion
    // joins it to the next.
    if (Wml::Is(owner, "pPr") && ins != accept) {
      xmlNode *p = owner->parent;
      xmlNode *next = Wml::NextElement(p);
      if (Wml::Is(p, "p") && Wml::Is(next, "p"))
        JoinElements(p, next, false);
    }
    return true;
  }
  if ((ins || del) && Wml::Is(parent, "trPr")) {
    xmlNode *row = parent->parent;
    if (ins != accept && Wml::Is(row, "tr"))
      Wml::Remove(row);
    else
      Wml::Remove(n);
    return true;
  }
  if (ins || del) {
    if (ins == accept) {
      // Kept: plain text again.
      if (del) {
        std::function<void(xmlNode *)> rename = [&](xmlNode *e) {
          for (xmlNode *c = e->children; c; c = c->next) {
            if (Wml::Is(c, "delText"))
              xmlNodeSetName(c, reinterpret_cast<const xmlChar *>("t"));
            else if (Wml::Is(c, "delInstrText"))
              xmlNodeSetName(c, reinterpret_cast<const xmlChar *>("instrText"));
            rename(c);
          }
        };
        rename(n);
      }
      for (xmlNode *c = n->children; c;) {
        xmlNode *next = c->next;
        Wml::InsertBefore(c, n);
        c = next;
      }
    }
    Wml::Remove(n);
    return true;
  }
  if (!IsChange(n))
    return false;
  if (!accept) {
    // The properties as they were: the old ones in place of the new, but
    // for what they don't cover (a paragraph's mark and section, a
    // section's headers, a run's own change marks).
    const bool para = Wml::Is(parent, "pPr"), run = Wml::Is(parent, "rPr"),
               section = Wml::Is(parent, "sectPr");
    auto kept = [&](xmlNode *c) {
      return (para && (Wml::Is(c, "rPr") || Wml::Is(c, "sectPr"))) ||
             (section && (Wml::Is(c, "headerReference") || Wml::Is(c, "footerReference"))) ||
             (run && (Wml::Is(c, "ins") || Wml::Is(c, "del") || Wml::Is(c, "moveFrom") ||
                      Wml::Is(c, "moveTo")));
    };
    for (xmlNode *c = parent->children; c;) {
      xmlNode *next = c->next;
      if (c != n && c->type == XML_ELEMENT_NODE && !kept(c))
        Wml::Remove(c);
      c = next;
    }
    xmlNode *firstKept = nullptr;
    for (xmlNode *c = parent->children; c && !firstKept; c = c->next)
      if (c->type == XML_ELEMENT_NODE && c != n && !(run && kept(c)))
        firstKept = c;
    // A run's change marks come first; the rest go before what's kept.
    if (run)
      firstKept = n;
    if (xmlNode *old = Wml::FirstElement(n))
      for (xmlNode *c = old->children; c;) {
        xmlNode *next = c->next;
        if (c->type == XML_ELEMENT_NODE)
          Wml::InsertBefore(c, firstKept ? firstKept : n);
        c = next;
      }
  }
  Wml::Remove(n);
  return true;
}

bool EditDocument::ResolveChanges(TextPosition from, TextPosition to, bool accept, bool all,
                                  uint32_t &count, std::string &error) {
  count = 0;
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  std::vector<std::pair<std::string, xmlNode *>> found; // In document order
  auto collect = [&](const std::string &part, xmlNode *top, const std::set<xmlNode *> *only) {
    std::function<void(xmlNode *)> walk = [&](xmlNode *n) {
      for (xmlNode *c = n->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
          continue;
        if (IsChange(c) && (!only || only->count(c)))
          found.push_back({part, c});
        walk(c);
      }
    };
    walk(top);
  };
  if (all) {
    for (const auto &[name, doc] : m_Docs) {
      xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
      if (Wml::Is(root, "document") || Wml::Is(root, "hdr") || Wml::Is(root, "ftr") ||
          Wml::Is(root, "footnotes") || Wml::Is(root, "endnotes") || Wml::Is(root, "comments"))
        collect(name, root, nullptr);
    }
  } else {
    Order(from, to);
    std::set<xmlNode *> wanted;
    std::vector<xmlNode *> elements;
    for (uint32_t k = from.Paragraph; k <= to.Paragraph && k < Count(); ++k) {
      const Paragraph &p = Para(k);
      const uint32_t lo = k == from.Paragraph ? from.Offset : 0;
      const uint32_t hi = k == to.Paragraph ? to.Offset : static_cast<uint32_t>(p.Text.size());
      for (const DOCX::Revision &r : p.Changes) {
        const bool hit = from == to ? r.Start <= lo && lo <= r.End
                                    : (r.Start < hi && r.End > lo) ||
                                          (r.Start == r.End && r.Start >= lo && r.Start <= hi);
        if (hit && r.Node)
          wanted.insert(r.Node);
      }
      if (p.Element && std::find(elements.begin(), elements.end(), p.Element) == elements.end())
        elements.push_back(p.Element);
    }
    for (xmlNode *e : elements) {
      if (IsChange(e) && wanted.count(e))
        found.push_back({PartOf(e), e});
      collect(PartOf(e), e, &wanted);
    }
  }
  if (found.empty()) {
    error = all ? "There are no tracked changes" : "There's no tracked change there";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  std::set<std::string> parts;
  for (const auto &[part, node] : found)
    if (parts.insert(part).second)
      Touch(part);
  m_LayoutAll = true;
  // From the end: what's in a change before the change.
  for (auto it = found.rbegin(); it != found.rend(); ++it)
    if (Resolve(it->second, accept))
      ++count;
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Comments

std::vector<int64_t> EditDocument::EditableOf() {
  std::vector<int64_t> out(m_Body.Paragraphs.size(), -1);
  for (uint32_t k = 0; k < m_Editable.size(); ++k)
    if (m_Editable[k] < out.size())
      out[m_Editable[k]] = k;
  return out;
}

bool EditDocument::GetComments(std::vector<FlowComment> &out) {
  out.clear();
  const std::vector<int64_t> editable = EditableOf();
  for (uint32_t i = 0; i < m_Body.Comments.size(); ++i) {
    const DOCX::Comment &c = m_Body.Comments[i];
    if (!c.Placed || c.FromPara >= editable.size() || c.ToPara >= editable.size() ||
        editable[c.FromPara] < 0 || editable[c.ToPara] < 0)
      continue;
    FlowComment f;
    f.Index = i;
    f.Author = c.Author;
    f.Initials = c.Initials;
    f.Date = c.Date;
    f.Text = c.Text;
    f.From = {static_cast<uint32_t>(editable[c.FromPara]), c.FromOffset};
    f.To = {static_cast<uint32_t>(editable[c.ToPara]), c.ToOffset};
    out.push_back(std::move(f));
  }
  std::stable_sort(out.begin(), out.end(),
                   [](const FlowComment &a, const FlowComment &b) { return a.From < b.From; });
  return true;
}

bool EditDocument::AddComment(TextPosition from, TextPosition to, const std::string &text,
                              const std::string &author, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  bool newStep = false;
  Begin(false, newStep);
  const std::string part = PartFor(
      "comments", "comments",
      "application/vnd.openxmlformats-officedocument.wordprocessingml.comments+xml", error);
  xmlDoc *doc = part.empty() ? nullptr : Doc(part);
  xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  if (!root) {
    Abandon(newStep);
    if (error.empty())
      error = "This document can't have comments";
    return false;
  }
  Touch(part);
  long id = 0;
  for (xmlNode *c = Wml::FirstElement(root); c; c = Wml::NextElement(c))
    if (Wml::Is(c, "comment"))
      id = std::max(id, std::atol(Wml::Val(c, "id").c_str()) + 1);
  const std::string normal = DefaultParagraphStyle();
  const std::string textStyle = EnsureStyle(
      "annotation text", "paragraph", "CommentText",
      (normal.empty() ? std::string() : "<w:basedOn w:val=\"" + normal + "\"/>") +
          "<w:pPr><w:spacing w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
          "<w:rPr><w:sz w:val=\"20\"/><w:szCs w:val=\"20\"/></w:rPr>");
  const std::string markStyle = EnsureStyle("annotation reference", "character", "CommentReference",
                                            "<w:rPr><w:sz w:val=\"16\"/><w:szCs w:val=\"16\"/></w:rPr>");
  const std::string who = author.empty() ? m_Author : author;
  const std::string ids = std::to_string(id);
  const std::vector<xmlNode *> comment = Elements(
      root, "<w:comment w:id=\"" + ids + "\" w:author=\"" + Escape(who) + "\" w:date=\"" + Now() +
                "\" w:initials=\"" + Escape(Initials(who)) + "\">" +
                CommentParagraphs(text, textStyle, markStyle) + "</w:comment>");
  if (comment.empty()) {
    Abandon(newStep);
    error = "The comment couldn't be made";
    return false;
  }
  Wml::Append(comment.front(), root);
  xmlReconciliateNs(doc, comment.front());

  // Its marks in the text, which aren't tracked changes.
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  const bool tracking = m_Tracking;
  m_Tracking = false;
  auto place = [&](TextPosition at, const std::vector<xmlNode *> &nodes) {
    Paragraph &p = Para(at.Paragraph);
    InsertAt(p, at.Offset, Wml::Marker());
    xmlNode *first = nodes.front();
    if (!Wml::ReplaceMarker(p.Element, first)) {
      for (xmlNode *n : nodes)
        xmlFreeNode(n);
      return false;
    }
    // Between runs, not in one.
    xmlNode *run = first->parent;
    if (Wml::Is(run, "r")) {
      if (xmlNode *next = Wml::NextElement(first))
        Wml::SplitElement(run, next);
      xmlNode *own = Wml::HasContentBefore(first) ? Wml::SplitElement(run, first) : run;
      Wml::InsertBefore(first, own);
      Wml::Remove(own);
    }
    xmlNode *last = first;
    for (size_t i = 1; i < nodes.size(); ++i) {
      Wml::InsertAfter(nodes[i], last);
      last = nodes[i];
    }
    return true;
  };
  xmlNode *element = Para(to.Paragraph).Element;
  std::vector<xmlNode *> end = Elements(
      element, "<w:commentRangeEnd w:id=\"" + ids + "\"/><w:r><w:rPr><w:rStyle w:val=\"" +
                   markStyle + "\"/></w:rPr><w:commentReference w:id=\"" + ids + "\"/></w:r>");
  std::vector<xmlNode *> start = Elements(element, "<w:commentRangeStart w:id=\"" + ids + "\"/>");
  bool ok = end.size() == 2 && start.size() == 1;
  if (ok && from == to) {
    start.insert(start.end(), end.begin(), end.end());
    ok = place(from, start);
  } else if (ok) {
    ok = place(to, end) && place(from, start);
  }
  m_Tracking = tracking;
  if (!ok) {
    Abandon(newStep);
    error = "A comment can't go there";
    return false;
  }
  m_LayoutAll = true;
  Commit(newStep);
  return true;
}

bool EditDocument::SetCommentText(uint32_t index, const std::string &text, std::string &error) {
  if (index >= m_Body.Comments.size() || !m_Body.Comments[index].Node) {
    error = "There's no such comment";
    return false;
  }
  xmlNode *node = m_Body.Comments[index].Node;
  // The styles its first paragraph has, kept.
  std::string textStyle = "CommentText", markStyle = "CommentReference";
  if (xmlNode *p = Wml::Child(node, "p")) {
    if (xmlNode *style = Wml::Child(Wml::Child(p, "pPr"), "pStyle"))
      textStyle = Wml::Val(style);
    for (xmlNode *r = Wml::Child(p, "r"); r; r = Wml::NextElement(r))
      if (Wml::Child(r, "annotationRef"))
        if (xmlNode *style = Wml::Child(Wml::Child(r, "rPr"), "rStyle"))
          markStyle = Wml::Val(style);
  }
  const std::vector<xmlNode *> paragraphs =
      Elements(node, CommentParagraphs(text, textStyle, markStyle));
  bool newStep = false;
  Begin(false, newStep);
  Touch(PartOf(node));
  for (xmlNode *c = node->children; c;) {
    xmlNode *next = c->next;
    Wml::Remove(c);
    c = next;
  }
  for (xmlNode *p : paragraphs)
    Wml::Append(p, node);
  m_LayoutAll = true;
  Commit(newStep);
  return true;
}

bool EditDocument::DeleteComment(uint32_t index, std::string &error) {
  if (index >= m_Body.Comments.size() || !m_Body.Comments[index].Node) {
    error = "There's no such comment";
    return false;
  }
  xmlNode *node = m_Body.Comments[index].Node;
  const std::string id = m_Body.Comments[index].Id;
  bool newStep = false;
  Begin(false, newStep);
  // Its marks, wherever they are.
  for (const auto &[name, doc] : m_Docs) {
    xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
    if (!(Wml::Is(root, "document") || Wml::Is(root, "hdr") || Wml::Is(root, "ftr") ||
          Wml::Is(root, "footnotes") || Wml::Is(root, "endnotes")))
      continue;
    std::vector<xmlNode *> marks;
    std::function<void(xmlNode *)> walk = [&](xmlNode *n) {
      for (xmlNode *c = n->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
          continue;
        if ((Wml::Is(c, "commentRangeStart") || Wml::Is(c, "commentRangeEnd") ||
             Wml::Is(c, "commentReference")) &&
            Wml::Val(c, "id") == id)
          marks.push_back(c);
        else
          walk(c);
      }
    };
    walk(root);
    if (marks.empty())
      continue;
    Touch(name);
    for (xmlNode *m : marks) {
      xmlNode *parent = m->parent;
      Wml::Remove(m);
      if (Wml::Is(parent, "r") && Wml::IsEmpty(parent))
        Wml::Remove(parent);
    }
  }
  Touch(PartOf(node));
  Wml::Remove(node);
  m_LayoutAll = true;
  Commit(newStep);
  return true;
}

} // namespace DOCXEdit
