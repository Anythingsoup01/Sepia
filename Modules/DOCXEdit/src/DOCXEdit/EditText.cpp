// Edits to the text, made to the document's XML in place: text put into the
// w:t it continues, runs split where formatting changes, paragraphs split
// and joined as Word does it. Each edit finds what to change through the
// paragraphs' sources (where their text came from), as read before it;
// changes are made from the end of what they touch, so what comes before
// is still where the sources say.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace DOCXEdit {

using DocumentCore::ParagraphKind;
using DocumentCore::TextAlign;
using DOCX::Paragraph;
using DOCX::Source;
using DOCX::SourceKind;

static const char *StrictWord = "http://purl.oclc.org/ooxml/wordprocessingml/main";

static bool IsStrict(const xmlNode *n) {
  return n && n->ns && n->ns->href &&
         !std::strcmp(reinterpret_cast<const char *>(n->ns->href), StrictWord);
}

static std::vector<std::string> SplitOn(const std::string &text, char c) {
  std::vector<std::string> out(1);
  for (char ch : text) {
    if (ch == c)
      out.emplace_back();
    else if (ch != '\r')
      out.back() += ch;
  }
  return out;
}

// Text as w:t elements, with a w:tab for each tab.
static std::vector<xmlNode *> Nodes(xmlNode *near, const std::string &text) {
  std::vector<xmlNode *> out;
  const std::vector<std::string> pieces = SplitOn(text, '\t');
  for (size_t i = 0; i < pieces.size(); ++i) {
    if (i > 0)
      out.push_back(Wml::New(near, "tab"));
    if (!pieces[i].empty())
      out.push_back(Wml::NewText(near, pieces[i]));
  }
  return out;
}

static void InsertAllAfter(const std::vector<xmlNode *> &nodes, xmlNode *after) {
  for (xmlNode *n : nodes) {
    Wml::InsertAfter(n, after);
    after = n;
  }
}

static void InsertAllBefore(const std::vector<xmlNode *> &nodes, xmlNode *before) {
  for (xmlNode *n : nodes)
    Wml::InsertBefore(n, before);
}

static bool IsNoteMark(const xmlNode *n) {
  return Wml::Is(n, "footnoteReference") || Wml::Is(n, "endnoteReference");
}

xmlNode *EditDocument::RunPropertiesAt(const Paragraph &p, uint32_t offset) {
  (void)offset;
  // The paragraph mark's formatting, without its change tracking.
  xmlNode *pPr = Wml::Child(p.Element, "pPr");
  xmlNode *mark = Wml::Child(pPr, "rPr");
  if (!mark)
    return nullptr;
  xmlNode *copy = xmlDocCopyNode(mark, mark->doc, 1);
  for (const char *name : {"ins", "del", "moveFrom", "moveTo", "rPrChange"})
    Wml::RemoveProperty(copy, name);
  return copy;
}

// A new run with these properties (or none) holding nodes.
static xmlNode *NewRun(xmlNode *near, xmlNode *properties, const std::vector<xmlNode *> &nodes) {
  xmlNode *r = Wml::New(near, "r");
  if (properties)
    Wml::Append(properties, r);
  for (xmlNode *n : nodes)
    Wml::Append(n, r);
  return r;
}

// The next (or previous) element after n in document order, inside within.
static xmlNode *Step(xmlNode *n, const xmlNode *within, bool forward) {
  if (forward) {
    if (xmlNode *c = Wml::FirstElement(n))
      return c;
    for (; n && n != within; n = n->parent)
      if (xmlNode *next = Wml::NextElement(n))
        return next;
    return nullptr;
  }
  if (n == within)
    return nullptr;
  xmlNode *prev = n->prev;
  while (prev && prev->type != XML_ELEMENT_NODE)
    prev = prev->prev;
  if (!prev)
    return n->parent == within ? nullptr : n->parent;
  while (xmlNode *last = prev->last) {
    xmlNode *e = last;
    while (e && e->type != XML_ELEMENT_NODE)
      e = e->prev;
    if (!e)
      break;
    prev = e;
  }
  return prev;
}

// If text t is a field's result (Word works it out again: what's typed into
// it would go), where the field ends: its w:fldChar end, or its
// w:fldSimple; its start, if start.
static xmlNode *FieldAround(xmlNode *t, xmlNode *paragraph, bool start) {
  for (xmlNode *a = t->parent; a && a != paragraph; a = a->parent)
    if (Wml::Is(a, "fldSimple"))
      return a;
  // A result is after the field's separate mark, with no end before it.
  bool inResult = false;
  for (xmlNode *n = Step(t, paragraph, false); n; n = Step(n, paragraph, false)) {
    if (!Wml::Is(n, "fldChar"))
      continue;
    const std::string type = Wml::Val(n, "fldCharType");
    if (type == "end")
      return nullptr;
    if (type == "separate")
      inResult = true;
    if (type == "begin") {
      if (inResult && start)
        return n;
      break;
    }
  }
  if (!inResult)
    return nullptr;
  int depth = 0;
  for (xmlNode *n = Step(t, paragraph, true); n; n = Step(n, paragraph, true)) {
    if (!Wml::Is(n, "fldChar"))
      continue;
    const std::string type = Wml::Val(n, "fldCharType");
    if (type == "begin")
      ++depth;
    if (type == "end" && depth-- == 0)
      return start ? nullptr : n;
  }
  return nullptr;
}

// Text a tracked insertion is put in with, so it can be found and wrapped
// in a w:ins wherever it went.
static const std::string TrackOpen = "\xEE\x80\x90", TrackClose = "\xEE\x80\x91";

// The w:del (or w:moveFrom) n is in, below paragraph.
static xmlNode *DeletedAround(xmlNode *n, const xmlNode *paragraph) {
  for (xmlNode *a = n ? n->parent : nullptr; a && a != paragraph; a = a->parent)
    if (Wml::Is(a, "del") || Wml::Is(a, "moveFrom"))
      return a;
  return nullptr;
}

void EditDocument::InsertAt(Paragraph &p, uint32_t offset, const std::string &text, bool before) {
  if (text.empty() || !p.Element)
    return;
  if (m_Tracking && !m_Plain) {
    m_Plain = true;
    InsertAt(p, offset, TrackOpen + text + TrackClose, before);
    m_Plain = false;
    WrapTracked(p.Element);
    return;
  }
  // Text continues the run before it, as in Word; at the start of a run
  // with nothing before it, that run.
  const Source *into = nullptr, *startOf = nullptr, *afterObject = nullptr, *beforeObject = nullptr;
  const Source *deletedEnd = nullptr, *deletedStart = nullptr, *deletedIn = nullptr;
  for (const Source &s : p.Sources) {
    // Deleted text isn't continued: what's typed goes beside it.
    if (DeletedAround(s.Node, p.Element)) {
      if (s.End == offset)
        deletedEnd = &s;
      if (s.Start == offset && !deletedStart)
        deletedStart = &s;
      if (s.Start < offset && offset < s.End)
        deletedIn = &s;
      continue;
    }
    if (s.Kind == SourceKind::Text && s.Start < offset && offset <= s.End)
      into = &s;
    if (s.Kind == SourceKind::Text && s.Start == offset && !startOf && !before)
      startOf = &s;
    if (s.Kind != SourceKind::Text && s.End == offset)
      afterObject = &s;
    if (s.Kind != SourceKind::Text && s.Start == offset && !beforeObject && !before)
      beforeObject = &s;
  }
  if (!into)
    into = startOf;
  if (!into && !afterObject && (deletedEnd || deletedStart || deletedIn)) {
    const Source *s = deletedIn ? deletedIn : deletedEnd ? deletedEnd : deletedStart;
    xmlNode *child = Wml::RunChildOf(s->Node, p.Element);
    xmlNode *run = child ? child->parent : nullptr;
    xmlNode *props = Wml::Is(run, "r") ? Wml::Child(run, "rPr") : nullptr;
    props = props ? xmlDocCopyNode(props, props->doc, 1) : nullptr;
    xmlNode *made = NewRun(p.Element, props, Nodes(p.Element, text));
    xmlNode *del = DeletedAround(s->Node, p.Element);
    if (deletedIn && s->Kind == SourceKind::Text) {
      const std::string content = Wml::TextOf(s->Node);
      const size_t at = std::min<size_t>(offset - s->Start, content.size());
      xmlNode *second = xmlDocCopyNode(s->Node, s->Node->doc, 2);
      Wml::SetText(second, content.substr(at));
      Wml::SetText(s->Node, content.substr(0, at));
      Wml::InsertAfter(second, s->Node);
      xmlNode *piece = Wml::SplitBefore(second, del->parent);
      Stamp(piece, false);
      Wml::InsertBefore(made, piece);
    } else if (s == deletedEnd || deletedIn) {
      Wml::InsertAfter(made, del);
    } else {
      Wml::InsertBefore(made, del);
    }
    return;
  }
  // Beside a page number (a content control, in the paragraph itself): a
  // run of its own there, in the number's look to start with.
  if (!into && ((afterObject && Wml::Is(afterObject->Node, "sdt")) ||
                (beforeObject && Wml::Is(beforeObject->Node, "sdt")))) {
    const bool after = afterObject && Wml::Is(afterObject->Node, "sdt");
    xmlNode *sdt = after ? afterObject->Node : beforeObject->Node;
    xmlNode *props = nullptr;
    std::vector<xmlNode *> stack{Wml::Child(sdt, "sdtContent")};
    while (!stack.empty() && !props) {
      xmlNode *n = stack.back();
      stack.pop_back();
      for (xmlNode *c = n ? Wml::FirstElement(n) : nullptr; c && !props; c = Wml::NextElement(c))
        if (Wml::Is(c, "r"))
          props = Wml::Child(c, "rPr");
        else
          stack.push_back(c);
    }
    props = props ? xmlDocCopyNode(props, props->doc, 1) : nullptr;
    xmlNode *made = NewRun(p.Element, props, Nodes(p.Element, text));
    if (after)
      Wml::InsertAfter(made, sdt);
    else
      Wml::InsertBefore(made, sdt);
    return;
  }
  // At the end of a link: after it, as in Word, out of its style.
  if (into && offset == into->End && Wml::Is(into->Node, "t") && !Wml::NextElement(into->Node)) {
    xmlNode *run = into->Node->parent;
    xmlNode *link = Wml::Is(run, "r") ? run->parent : nullptr;
    if (Wml::Is(link, "hyperlink") && !Wml::NextElement(run)) {
      xmlNode *props = Wml::Child(run, "rPr");
      props = props ? xmlDocCopyNode(props, props->doc, 1) : nullptr;
      if (props)
        if (xmlNode *style = Wml::Child(props, "rStyle")) {
          std::string name = Wml::Val(style);
          std::transform(name.begin(), name.end(), name.begin(), ::tolower);
          if (name.find("link") != std::string::npos)
            Wml::Remove(style);
        }
      if (props && !props->children) {
        xmlFreeNode(props);
        props = nullptr;
      }
      Wml::InsertAfter(NewRun(p.Element, props, Nodes(p.Element, text)), link);
      return;
    }
  }
  // At the end (or start) of a field's result: after (or before) the field.
  if (into && (offset == into->End || offset == into->Start))
    if (xmlNode *edge = FieldAround(into->Node, p.Element, offset == into->Start)) {
      xmlNode *run = into->Node->parent;
      xmlNode *props = Wml::Is(run, "r") ? Wml::Child(run, "rPr") : nullptr;
      props = props ? xmlDocCopyNode(props, props->doc, 1) : nullptr;
      xmlNode *made = NewRun(p.Element, props, Nodes(p.Element, text));
      xmlNode *place = Wml::Is(edge, "fldSimple") ? edge : edge->parent;
      if (!Wml::Is(place, "r") && !Wml::Is(place, "fldSimple"))
        place = edge;
      if (offset == into->End) {
        // After the end mark: its run split there if more follows in it.
        if (Wml::Is(place, "r"))
          if (xmlNode *next = Wml::NextElement(edge))
            Wml::SplitElement(place, next);
        Wml::InsertAfter(made, place);
      } else {
        if (Wml::Is(place, "r") && Wml::HasContentBefore(edge))
          place = Wml::SplitElement(place, edge);
        Wml::InsertBefore(made, place);
      }
      return;
    }
  if (into) {
    xmlNode *t = into->Node;
    std::string content = Wml::TextOf(t);
    const size_t at = std::min<size_t>(offset - into->Start, content.size());
    if (text.find('\t') == std::string::npos) {
      content.insert(at, text);
      Wml::SetText(t, content);
      return;
    }
    // Tabs are elements of their own: the text is split around them.
    const std::vector<std::string> pieces = SplitOn(text, '\t');
    const std::string rest = content.substr(at);
    Wml::SetText(t, content.substr(0, at) + pieces.front());
    std::vector<xmlNode *> nodes;
    for (size_t i = 1; i < pieces.size(); ++i) {
      nodes.push_back(Wml::New(t, "tab"));
      const std::string piece = pieces[i] + (i + 1 == pieces.size() ? rest : "");
      if (!piece.empty())
        nodes.push_back(Wml::NewText(t, piece));
    }
    InsertAllAfter(nodes, t);
    if (Wml::TextOf(t).empty())
      Wml::Remove(t);
    return;
  }
  if (afterObject) {
    xmlNode *a = Wml::RunChildOf(afterObject->Node, p.Element);
    xmlNode *run = a->parent;
    if (IsNoteMark(a) && Wml::Is(run, "r")) {
      // Not in the note mark's style: a run of its own after it.
      xmlNode *props = Wml::Child(run, "rPr");
      props = props ? xmlDocCopyNode(props, props->doc, 1) : nullptr;
      if (props) {
        Wml::RemoveProperty(props, "rStyle");
        Wml::RemoveProperty(props, "vertAlign");
      }
      Wml::InsertAfter(NewRun(run, props, Nodes(run, text)), run);
      return;
    }
    InsertAllAfter(Nodes(a, text), a);
    return;
  }
  if (beforeObject) {
    xmlNode *b = Wml::RunChildOf(beforeObject->Node, p.Element);
    InsertAllBefore(Nodes(b, text), b);
    return;
  }
  // Nothing to join: a run of its own, in the paragraph mark's formatting.
  if (p.BreakBefore) {
    xmlNode *br = Wml::RunChildOf(p.BreakBefore, p.Element);
    InsertAllAfter(Nodes(br, text), br);
    return;
  }
  xmlNode *run = NewRun(p.Element, RunPropertiesAt(p, offset), Nodes(p.Element, text));
  if (before) {
    Wml::Append(run, p.Element);
    return;
  }
  xmlNode *first = nullptr;
  for (xmlNode *c = p.Element->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && !Wml::Is(c, "pPr")) {
      first = c;
      break;
    }
  if (first)
    Wml::InsertBefore(run, first);
  else
    Wml::Append(run, p.Element);
}

// The first thing in a run in element, outside deleted text.
static xmlNode *FirstRunContent(xmlNode *element) {
  for (xmlNode *c = element->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE || Wml::Is(c, "pPr") || Wml::Is(c, "rPr") ||
        Wml::Is(c, "del") || Wml::Is(c, "moveFrom"))
      continue;
    if (Wml::Is(element, "r"))
      return c;
    if (xmlNode *found = FirstRunContent(c))
      return found;
  }
  return nullptr;
}

void EditDocument::InsertAtStart(xmlNode *element, const std::string &text) {
  if (text.empty())
    return;
  if (m_Tracking && !m_Plain) {
    m_Plain = true;
    InsertAtStart(element, TrackOpen + text + TrackClose);
    m_Plain = false;
    WrapTracked(element);
    return;
  }
  xmlNode *first = FirstRunContent(element);
  if (first && Wml::Is(first, "t") && text.find('\t') == std::string::npos) {
    Wml::SetText(first, text + Wml::TextOf(first));
    return;
  }
  if (first) {
    InsertAllBefore(Nodes(first, text), first);
    return;
  }
  Paragraph shell;
  shell.Element = element;
  Wml::Append(NewRun(element, RunPropertiesAt(shell, 0), Nodes(element, text)), element);
}

void EditDocument::DeleteIn(Paragraph &p, uint32_t from, uint32_t to) {
  from = std::max(from, p.Lead);
  to = std::min<uint32_t>(to, static_cast<uint32_t>(p.Text.size()));
  if (from >= to || !p.Element)
    return;
  if (m_Tracking && !m_Plain) {
    MarkDeleted(p, from, to);
    return;
  }
  std::vector<xmlNode *> gone;
  for (const Source &s : p.Sources) {
    if (s.End <= from || s.Start >= to)
      continue;
    if (s.Kind == SourceKind::Text) {
      std::string content = Wml::TextOf(s.Node);
      const size_t lo = std::min<size_t>(std::max(from, s.Start) - s.Start, content.size());
      const size_t hi = std::min<size_t>(std::min(to, s.End) - s.Start, content.size());
      content.erase(lo, hi - lo);
      if (content.empty())
        gone.push_back(s.Node);
      else
        Wml::SetText(s.Node, content);
    } else if (s.Start >= from && s.End <= to) {
      gone.push_back(Wml::RunChildOf(s.Node, p.Element));
    }
  }
  for (xmlNode *n : gone) {
    xmlNode *parent = n->parent;
    Wml::Remove(n);
    Wml::RemoveEmptyAround(parent, p.Element);
  }
}

void EditDocument::JoinElements(xmlNode *first, xmlNode *second, bool takeSecond) {
  xmlNode *pPr1 = Wml::Child(first, "pPr");
  xmlNode *pPr2 = Wml::Child(second, "pPr");
  // The section a paragraph ends goes on with what it joins.
  auto moveSection = [](xmlNode *from, xmlNode *to) {
    xmlNode *section = Wml::Child(from, "sectPr");
    if (!section)
      return;
    Wml::RemoveProperty(to, "sectPr");
    xmlNode *place = Wml::Property(to, "sectPr");
    Wml::InsertBefore(section, place);
    Wml::Remove(place);
  };
  if (takeSecond) {
    // An empty paragraph joined to the next takes its formatting.
    xmlNode *section = pPr1 ? Wml::Child(pPr1, "sectPr") : nullptr;
    if (section)
      xmlUnlinkNode(section);
    if (pPr1)
      Wml::Remove(pPr1);
    if (pPr2) {
      if (xmlNode *firstChild = first->children)
        Wml::InsertBefore(pPr2, firstChild);
      else
        Wml::Append(pPr2, first);
    }
    if (section) {
      xmlNode *pr = Wml::Properties(first, true);
      if (!Wml::Child(pr, "sectPr")) {
        xmlNode *place = Wml::Property(pr, "sectPr");
        Wml::InsertBefore(section, place);
        Wml::Remove(place);
      } else {
        xmlFreeNode(section);
      }
    }
  } else if (pPr2) {
    if (Wml::Child(pPr2, "sectPr"))
      moveSection(pPr2, Wml::Properties(first, true));
  }
  for (xmlNode *c = second->children; c;) {
    xmlNode *next = c->next;
    if (!Wml::Is(c, "pPr"))
      Wml::Append(c, first);
    c = next;
  }
  Wml::Remove(second);
}

void EditDocument::DeleteRange(TextPosition from, TextPosition to) {
  if (!(from < to))
    return;
  if (m_Tracking && !m_Plain) {
    // Text marked deleted, and the marks of paragraphs it ends; nothing
    // joined until the change is accepted.
    for (uint32_t k = to.Paragraph + 1; k-- > from.Paragraph;) {
      Paragraph &p = Para(k);
      DeleteIn(p, k == from.Paragraph ? from.Offset : 0,
               k == to.Paragraph ? to.Offset : static_cast<uint32_t>(p.Text.size()));
      if (k > from.Paragraph && p.BreakBefore && p.Element == Para(k - 1).Element)
        MarkDeletedNode(Wml::RunChildOf(p.BreakBefore, p.Element), p.Element);
      if (k < to.Paragraph && p.Element && Para(k + 1).Element != p.Element)
        MarkParagraph(p.Element, false);
    }
    return;
  }
  if (from.Paragraph == to.Paragraph) {
    DeleteIn(Para(from.Paragraph), from.Offset, to.Offset);
    return;
  }
  Paragraph &first = Para(from.Paragraph), &last = Para(to.Paragraph);
  const bool firstEmptied = from.Offset <= first.Lead && !first.BreakBefore;
  // The end of the last paragraph first, then the start of the first.
  DeleteIn(last, last.Lead, to.Offset);
  xmlNode *e1 = first.Element, *e2 = last.Element;
  auto removeBreak = [&](Paragraph &p) {
    if (!p.BreakBefore)
      return;
    xmlNode *br = Wml::RunChildOf(p.BreakBefore, p.Element);
    xmlNode *parent = br->parent;
    Wml::Remove(br);
    Wml::RemoveEmptyAround(parent, p.Element);
    p.BreakBefore = nullptr;
  };
  if (e1 == e2) {
    // Pieces of one paragraph (split by page breaks): one again.
    removeBreak(last);
    for (uint32_t k = to.Paragraph - 1; k > from.Paragraph; --k) {
      DeleteIn(Para(k), 0, static_cast<uint32_t>(Para(k).Text.size()));
      removeBreak(Para(k));
    }
    DeleteIn(first, from.Offset, static_cast<uint32_t>(first.Text.size()));
    return;
  }
  const bool siblings = e1 && e2 && e1->parent == e2->parent;
  if (siblings)
    removeBreak(last);
  for (uint32_t k = to.Paragraph - 1; k > from.Paragraph; --k) {
    Paragraph &p = Para(k);
    if (!siblings || p.Element == e1 || p.Element == e2) {
      DeleteIn(p, 0, static_cast<uint32_t>(p.Text.size()));
      if (siblings)
        removeBreak(p);
    }
  }
  DeleteIn(first, from.Offset, static_cast<uint32_t>(first.Text.size()));
  // Paragraphs in different places (one in a table, one not) stay apart.
  if (!siblings)
    return;
  // What's between them goes, tables too; then they're one paragraph.
  for (xmlNode *n = e1->next; n && n != e2;) {
    xmlNode *next = n->next;
    if (Wml::Is(n, "p") || Wml::Is(n, "tbl") || Wml::Is(n, "sdt") || Wml::Is(n, "customXml") ||
        Wml::Is(n, "altChunk"))
      Wml::Remove(n);
    n = next;
  }
  JoinElements(e1, e2, firstEmptied);
}

xmlNode *EditDocument::SplitAt(uint32_t k, uint32_t offset) {
  Paragraph &p = Para(k);
  xmlNode *e = p.Element;
  xmlNode *point = nullptr;
  for (const Source &s : p.Sources) {
    if (s.Kind == SourceKind::Text && s.Start < offset && offset < s.End &&
        Wml::Is(s.Node, "t")) {
      // In a w:t: split in two, the second half in a w:t of its own.
      const std::string content = Wml::TextOf(s.Node);
      const size_t at = std::min<size_t>(offset - s.Start, content.size());
      xmlNode *second = xmlDocCopyNode(s.Node, s.Node->doc, 2);
      Wml::SetText(second, content.substr(at));
      Wml::SetText(s.Node, content.substr(0, at));
      Wml::InsertAfter(second, s.Node);
      point = second;
      break;
    }
    if (s.Start >= offset || s.End > offset) {
      point = Wml::RunChildOf(s.Node, e);
      break;
    }
  }
  // At the end of a piece a page break ends: before the break.
  if (!point && k + 1 < Count() && Para(k + 1).Element == e && Para(k + 1).BreakBefore)
    point = Wml::RunChildOf(Para(k + 1).BreakBefore, e);
  xmlNode *second;
  if (point) {
    second = Wml::SplitBefore(point, e->parent);
  } else {
    second = Wml::Shell(e);
    Wml::InsertAfter(second, e);
  }
  // A section ends with the last of the two.
  if (xmlNode *pPr = Wml::Child(e, "pPr"))
    Wml::RemoveProperty(pPr, "sectPr");
  // A new paragraph after a heading is in the style that follows it.
  if (Wml::IsEmpty(second)) {
    xmlNode *pr = Wml::Properties(second, false);
    std::string style = Wml::Val(Wml::Child(pr, "pStyle"));
    const std::string normal = DefaultParagraphStyle();
    if (style.empty())
      style = normal;
    const std::string next = NextStyle(style);
    if (!next.empty() && next != style) {
      pr = Wml::Properties(second, true);
      if (next == normal) {
        Wml::RemoveProperty(pr, "pStyle");
      } else {
        Wml::SetVal(Wml::Property(pr, "pStyle"), next);
      }
      Wml::RemoveProperty(pr, "numPr");
    }
  }
  return second;
}

bool EditDocument::Replace(TextPosition from, TextPosition to, const std::string &text, bool typing,
                           TextPosition &caret, bool &newStep, std::string &error) {
  newStep = false;
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  caret = from;
  if (from == to && text.empty())
    return true;
  // Formatting chosen here, with nothing selected, is what's typed has.
  std::optional<Pending> pending = std::exchange(m_Pending, std::nullopt);
  if (pending && (from != to || pending->At != from))
    pending.reset();
  // Tracked, what's replaced stays (deleted) and the text goes after it;
  // only this author's own insertions in it really go.
  uint32_t ownRemoved = 0;
  if (m_Tracking)
    for (const DOCX::Revision &r : Para(to.Paragraph).Changes) {
      const uint32_t lo = std::max(r.Start, from.Paragraph == to.Paragraph ? from.Offset : 0u);
      const uint32_t hi = std::min(r.End, to.Offset);
      if (r.Kind == DOCX::RevisionKind::Inserted && hi > lo && r.Author < m_Body.Authors.size() &&
          m_Body.Authors[r.Author] == m_Author)
        ownRemoved += hi - lo;
    }
  const TextPosition trackedAt = {to.Paragraph, to.Offset - std::min(ownRemoved, to.Offset)};
  Begin(typing, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  const std::vector<std::string> lines = SplitOn(text, '\n');
  if (lines.size() == 1) {
    InsertAt(Para(to.Paragraph), to.Offset, lines.front());
  } else {
    // A paragraph break: the paragraph split, the last line at the start
    // of its second half, the lines between paragraphs of their own, and
    // the first at the end of the first half.
    Paragraph &p = Para(to.Paragraph);
    xmlNode *first = p.Element;
    xmlNode *second = SplitAt(to.Paragraph, to.Offset);
    InsertAtStart(second, lines.back());
    xmlNode *previous = first;
    for (size_t i = 1; i + 1 < lines.size(); ++i) {
      xmlNode *between = Wml::Shell(second);
      if (xmlNode *pPr = Wml::Child(between, "pPr"))
        Wml::RemoveProperty(pPr, "sectPr");
      if (!lines[i].empty()) {
        const std::string line = m_Tracking ? TrackOpen + lines[i] + TrackClose : lines[i];
        Wml::Append(NewRun(between, RunPropertiesAt(p, to.Offset), Nodes(between, line)), between);
      }
      Wml::InsertAfter(between, previous);
      if (m_Tracking) {
        WrapTracked(between);
        MarkParagraph(between, true);
      }
      previous = between;
    }
    if (m_Tracking)
      MarkParagraph(first, true);
    InsertAt(p, to.Offset, lines.front(), true);
  }
  DeleteRange(from, to);
  Commit(newStep);
  if (m_Tracking && from != to && !text.empty()) {
    if (lines.size() == 1) {
      caret = Clamp({trackedAt.Paragraph, trackedAt.Offset + static_cast<uint32_t>(lines.front().size())});
    } else {
      const uint32_t k = trackedAt.Paragraph + static_cast<uint32_t>(lines.size() - 1);
      caret = k < Count() ? Clamp({k, Para(k).Lead + static_cast<uint32_t>(lines.back().size())})
                          : Clamp({k, 0});
    }
  } else if (lines.size() == 1) {
    caret = Clamp({from.Paragraph, from.Offset + static_cast<uint32_t>(lines.front().size())});
  } else {
    const uint32_t k = from.Paragraph + static_cast<uint32_t>(lines.size() - 1);
    caret = k < Count() ? Clamp({k, Para(k).Lead + static_cast<uint32_t>(lines.back().size())})
                        : Clamp({k, 0});
  }
  if (pending && from < caret) {
    // In the same step, now the text is there to format.
    TouchFor(from, caret);
    Wml::WatchRemoved(&m_Removed);
    for (xmlNode *e : ElementsIn(from, caret))
      m_Changed.insert(e);
    ForEachRun(from, caret, [&](xmlNode *, xmlNode *props, const DOCX::Span &now) {
      return ApplyFormat(props, now, pending->Format);
    });
    Refresh();
  }
  return true;
}

std::vector<xmlNode *> EditDocument::ElementsIn(TextPosition from, TextPosition to) {
  std::vector<xmlNode *> out;
  if (m_Editable.empty())
    return out;
  Order(from, to);
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    xmlNode *e = Para(k).Element;
    if (e && std::find(out.begin(), out.end(), e) == out.end())
      out.push_back(e);
  }
  return out;
}

bool EditDocument::SetAlignment(TextPosition from, TextPosition to, TextAlign align,
                                std::string &error) {
  const std::vector<xmlNode *> elements = ElementsIn(from, to);
  if (elements.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  m_Changed.insert(elements.begin(), elements.end());
  for (xmlNode *e : elements) {
    const bool strict = IsStrict(e);
    const char *value = align == TextAlign::Center  ? "center"
                        : align == TextAlign::Right ? (strict ? "end" : "right")
                        : align == TextAlign::Justify ? "both"
                                                      : (strict ? "start" : "left");
    Wml::SetVal(Wml::Property(Wml::Properties(e, true), "jc"), value);
  }
  Commit(newStep);
  return true;
}

bool EditDocument::SetParagraphKind(TextPosition from, TextPosition to, ParagraphKind kind,
                                    std::string &error) {
  const std::vector<xmlNode *> elements = ElementsIn(from, to);
  if (elements.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  if (kind == ParagraphKind::Other)
    return true;
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  m_Changed.insert(elements.begin(), elements.end());
  std::string style, list;
  const bool listKind = kind == ParagraphKind::Bullet || kind == ParagraphKind::Numbered;
  switch (kind) {
  case ParagraphKind::Heading1: style = StyleNamed("heading 1", kind, error); break;
  case ParagraphKind::Heading2: style = StyleNamed("heading 2", kind, error); break;
  case ParagraphKind::Heading3: style = StyleNamed("heading 3", kind, error); break;
  case ParagraphKind::Quote: style = StyleNamed("quote", kind, error); break;
  case ParagraphKind::Bullet:
  case ParagraphKind::Numbered:
    list = ListFor(kind == ParagraphKind::Bullet, std::min(from, to).Paragraph, error);
    if (list.empty()) {
      Abandon(newStep);
      return false;
    }
    style = StyleNamed("list paragraph", kind, error);
    break;
  default: break;
  }
  if (!error.empty()) {
    Abandon(newStep);
    return false;
  }
  for (xmlNode *e : elements) {
    xmlNode *props = Wml::Properties(e, true);
    if (listKind) {
      // The list, at the level it was at if it was in one.
      xmlNode *numPr = Wml::Property(props, "numPr");
      std::string level = Wml::Val(Wml::Child(numPr, "ilvl"));
      if (level.empty())
        level = "0";
      while (numPr->children) {
        xmlNode *c = numPr->children;
        Wml::Remove(c);
      }
      xmlNode *ilvl = Wml::New(numPr, "ilvl");
      Wml::SetVal(ilvl, level);
      Wml::Append(ilvl, numPr);
      xmlNode *numId = Wml::New(numPr, "numId");
      Wml::SetVal(numId, list);
      Wml::Append(numId, numPr);
    } else {
      Wml::RemoveProperty(props, "numPr");
    }
    if (style.empty())
      Wml::RemoveProperty(props, "pStyle");
    else
      Wml::SetVal(Wml::Property(props, "pStyle"), style);
  }
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Styles and lists

static std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), ::tolower);
  return s;
}

std::string EditDocument::StyleName(const std::string &id) {
  xmlDoc *doc = Doc(m_Package.Related(MainPart(), "styles"));
  if (!doc || id.empty())
    return {};
  for (xmlNode *s = Wml::FirstElement(xmlDocGetRootElement(doc)); s; s = Wml::NextElement(s))
    if (Wml::Is(s, "style") && Wml::Val(s, "styleId") == id)
      return Wml::Val(Wml::Child(s, "name"));
  return {};
}

std::string EditDocument::DefaultParagraphStyle() {
  xmlDoc *doc = Doc(m_Package.Related(MainPart(), "styles"));
  if (!doc)
    return {};
  for (xmlNode *s = Wml::FirstElement(xmlDocGetRootElement(doc)); s; s = Wml::NextElement(s))
    if (Wml::Is(s, "style") && Wml::Val(s, "type") == "paragraph") {
      const std::string d = Wml::Val(s, "default");
      if (d == "1" || d == "true" || d == "on")
        return Wml::Val(s, "styleId");
    }
  return {};
}

std::string EditDocument::NextStyle(const std::string &id) {
  xmlDoc *doc = Doc(m_Package.Related(MainPart(), "styles"));
  if (!doc || id.empty())
    return {};
  for (xmlNode *s = Wml::FirstElement(xmlDocGetRootElement(doc)); s; s = Wml::NextElement(s))
    if (Wml::Is(s, "style") && Wml::Val(s, "styleId") == id)
      return Wml::Val(Wml::Child(s, "next"));
  return {};
}

// Word's own styles for what the app calls a heading or a quotation, as
// Word 2013 and later make them.
static const char *StyleXml(ParagraphKind kind, const std::string &name) {
  if (name == "list paragraph")
    return "<w:pPr><w:ind w:left=\"720\"/><w:contextualSpacing/></w:pPr>";
  switch (kind) {
  case ParagraphKind::Heading1:
    return "<w:pPr><w:keepNext/><w:keepLines/><w:spacing w:before=\"240\" w:after=\"0\"/>"
           "<w:outlineLvl w:val=\"0\"/></w:pPr><w:rPr><w:rFonts w:asciiTheme=\"majorHAnsi\" "
           "w:eastAsiaTheme=\"majorEastAsia\" w:hAnsiTheme=\"majorHAnsi\" "
           "w:cstheme=\"majorBidi\"/><w:color w:val=\"2F5496\"/><w:sz w:val=\"32\"/>"
           "<w:szCs w:val=\"32\"/></w:rPr>";
  case ParagraphKind::Heading2:
    return "<w:pPr><w:keepNext/><w:keepLines/><w:spacing w:before=\"40\" w:after=\"0\"/>"
           "<w:outlineLvl w:val=\"1\"/></w:pPr><w:rPr><w:rFonts w:asciiTheme=\"majorHAnsi\" "
           "w:eastAsiaTheme=\"majorEastAsia\" w:hAnsiTheme=\"majorHAnsi\" "
           "w:cstheme=\"majorBidi\"/><w:color w:val=\"2F5496\"/><w:sz w:val=\"26\"/>"
           "<w:szCs w:val=\"26\"/></w:rPr>";
  case ParagraphKind::Heading3:
    return "<w:pPr><w:keepNext/><w:keepLines/><w:spacing w:before=\"40\" w:after=\"0\"/>"
           "<w:outlineLvl w:val=\"2\"/></w:pPr><w:rPr><w:rFonts w:asciiTheme=\"majorHAnsi\" "
           "w:eastAsiaTheme=\"majorEastAsia\" w:hAnsiTheme=\"majorHAnsi\" "
           "w:cstheme=\"majorBidi\"/><w:color w:val=\"1F3763\"/><w:sz w:val=\"24\"/>"
           "<w:szCs w:val=\"24\"/></w:rPr>";
  default:
    return "<w:pPr><w:spacing w:before=\"200\" w:after=\"160\"/><w:ind w:left=\"864\" "
           "w:right=\"864\"/><w:jc w:val=\"center\"/></w:pPr><w:rPr><w:i/><w:iCs/>"
           "<w:color w:val=\"404040\"/></w:rPr>";
  }
}

std::string EditDocument::StylesPart(std::string &error) {
  std::string part = m_Package.Related(MainPart(), "styles");
  xmlDoc *doc = Doc(part);
  if (!doc) {
    // A document with no styles at all: the part made, with Word's own
    // "Normal" as its default.
    part = PartFor("styles", "styles",
                   "application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml",
                   error);
    if (part.empty())
      return {};
    doc = Doc(part);
    xmlNode *top = xmlDocGetRootElement(doc);
    const std::string href = reinterpret_cast<const char *>(top->ns->href);
    const std::string xml = "<w:x xmlns:w=\"" + href + "\"><w:style w:type=\"paragraph\" "
                            "w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/>"
                            "<w:qFormat/></w:style></w:x>";
    if (xmlDoc *tmp = xmlReadMemory(xml.c_str(), static_cast<int>(xml.size()), nullptr, nullptr,
                                    XML_PARSE_NONET)) {
      xmlNode *normal = xmlDocCopyNode(Wml::FirstElement(xmlDocGetRootElement(tmp)), doc, 1);
      xmlFreeDoc(tmp);
      Wml::Append(normal, top);
    }
  }
  return part;
}

std::string EditDocument::StyleNamed(const std::string &name, ParagraphKind kind,
                                     std::string &error) {
  const std::string part = StylesPart(error);
  if (part.empty())
    return {};
  xmlDoc *doc = Doc(part);
  xmlNode *root = xmlDocGetRootElement(doc);
  std::set<std::string> ids;
  for (xmlNode *s = Wml::FirstElement(root); s; s = Wml::NextElement(s)) {
    if (!Wml::Is(s, "style"))
      continue;
    ids.insert(Wml::Val(s, "styleId"));
    if (Wml::Val(s, "type") == "paragraph" && Lower(Wml::Val(Wml::Child(s, "name"))) == name)
      return Wml::Val(s, "styleId");
  }
  // Not there: made, as Word would.
  std::string id;
  for (const char *c = name.c_str(); *c; ++c)
    if (*c != ' ')
      id += static_cast<char>(c == name.c_str() || c[-1] == ' ' ? std::toupper(*c) : *c);
  while (ids.count(id))
    id += "1";
  const std::string normal = DefaultParagraphStyle();
  const std::string display = name == "quote" ? "Quote" : name == "list paragraph" ? "List Paragraph" : name;
  std::string xml = "<w:style w:type=\"paragraph\" w:styleId=\"" + id + "\"><w:name w:val=\"" + display + "\"/>";
  if (!normal.empty())
    xml += "<w:basedOn w:val=\"" + normal + "\"/><w:next w:val=\"" + normal + "\"/>";
  xml += "<w:uiPriority w:val=\"" + std::string(kind == ParagraphKind::Quote ? "29" : name == "list paragraph" ? "34" : "9") +
         "\"/><w:qFormat/>" + StyleXml(kind, name) + "</w:style>";
  const std::string wrapped = "<w:x xmlns:w=\"" + std::string(reinterpret_cast<const char *>(root->ns->href)) + "\">" + xml + "</w:x>";
  xmlDoc *tmp = xmlReadMemory(wrapped.c_str(), static_cast<int>(wrapped.size()), nullptr, nullptr,
                              XML_PARSE_NONET);
  if (!tmp) {
    error = "A style for it couldn't be made";
    return {};
  }
  Touch(part);
  xmlNode *style = xmlDocCopyNode(Wml::FirstElement(xmlDocGetRootElement(tmp)), doc, 1);
  xmlFreeDoc(tmp);
  Wml::Append(style, root);
  xmlReconciliateNs(doc, style);
  return id;
}

// One of the document's parts (styles, numbering), made beside it if it
// has none: a relationship to it from the document (and the relationships
// part itself if there's none), and its type in [Content_Types].xml.
std::string EditDocument::PartFor(const std::string &kind, const char *root,
                                  const char *contentType, std::string &error) {
  std::string part = m_Package.Related(MainPart(), kind);
  if (!part.empty() && Doc(part))
    return part;
  xmlDoc *main = Doc(MainPart());
  xmlNode *mainRoot = main ? xmlDocGetRootElement(main) : nullptr;
  const std::string types = "[Content_Types].xml";
  xmlDoc *typesDoc = Doc(types);
  if (!mainRoot || !mainRoot->ns || !typesDoc) {
    error = "This document can't have that added";
    return {};
  }
  const bool strict = IsStrict(mainRoot);
  auto set = [](xmlNode *n, const char *name, const std::string &value) {
    xmlSetProp(n, reinterpret_cast<const xmlChar *>(name),
               reinterpret_cast<const xmlChar *>(value.c_str()));
  };
  if (part.empty()) {
    const size_t slash = MainPart().rfind('/');
    const std::string folder = slash == std::string::npos ? "" : MainPart().substr(0, slash + 1);
    std::string name = kind + ".xml";
    for (int i = 1; m_Package.Read(folder + name) || Doc(folder + name); ++i)
      name = kind + std::to_string(i) + ".xml";
    part = folder + name;
    const std::string rels = DOCX::Package::RelsPath(MainPart());
    Touch(rels);
    Touch(types);
    xmlDoc *relsDoc = Doc(rels);
    if (!relsDoc) {
      relsDoc = xmlNewDoc(reinterpret_cast<const xmlChar *>("1.0"));
      relsDoc->standalone = 1;
      xmlNode *top = xmlNewDocNode(relsDoc, nullptr,
                                   reinterpret_cast<const xmlChar *>("Relationships"), nullptr);
      xmlDocSetRootElement(relsDoc, top);
      xmlSetNs(top, xmlNewNs(top, reinterpret_cast<const xmlChar *>(
                                      "http://schemas.openxmlformats.org/package/2006/relationships"),
                             nullptr));
      m_Docs[rels] = relsDoc;
    }
    xmlNode *relsRoot = xmlDocGetRootElement(relsDoc);
    std::set<std::string> ids;
    for (xmlNode *r = relsRoot->children; r; r = r->next)
      if (r->type == XML_ELEMENT_NODE)
        if (xmlChar *id = xmlGetProp(r, reinterpret_cast<const xmlChar *>("Id"))) {
          ids.insert(reinterpret_cast<const char *>(id));
          xmlFree(id);
        }
    std::string id;
    for (int i = 1; id.empty() || ids.count(id); ++i)
      id = "rId" + std::to_string(i);
    xmlNode *rel = xmlNewDocNode(relsDoc, relsRoot->ns,
                                 reinterpret_cast<const xmlChar *>("Relationship"), nullptr);
    set(rel, "Id", id);
    set(rel, "Type",
        (strict ? "http://purl.oclc.org/ooxml/officeDocument/relationships/"
                : "http://schemas.openxmlformats.org/officeDocument/2006/relationships/") +
            kind);
    set(rel, "Target", name);
    Wml::Append(rel, relsRoot);
    xmlNode *typesRoot = xmlDocGetRootElement(typesDoc);
    xmlNode *type = xmlNewDocNode(typesDoc, typesRoot->ns,
                                  reinterpret_cast<const xmlChar *>("Override"), nullptr);
    set(type, "PartName", "/" + part);
    set(type, "ContentType", contentType);
    Wml::Append(type, typesRoot);
    m_Package.ForgetRelationships();
  }
  Touch(part);
  xmlDoc *doc = xmlNewDoc(reinterpret_cast<const xmlChar *>("1.0"));
  doc->standalone = 1;
  xmlNode *top = xmlNewDocNode(doc, nullptr, reinterpret_cast<const xmlChar *>(root), nullptr);
  xmlDocSetRootElement(doc, top);
  xmlSetNs(top, xmlNewNs(top, mainRoot->ns->href, reinterpret_cast<const xmlChar *>("w")));
  if (xmlDoc *old = m_Docs[part])
    xmlFreeDoc(old);
  m_Docs[part] = doc;
  return part;
}

std::string EditDocument::NumberingPart(std::string &error) {
  return PartFor("numbering", "numbering",
                 "application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml",
                 error);
}

// A list's levels, as Word makes a new one: bullets in Symbol, Courier New
// and Wingdings, or numbers 1., a., i.
static std::string LevelsXml(bool bullets) {
  std::string xml;
  for (int i = 0; i < 9; ++i) {
    const std::string ind = std::to_string(720 * (i + 1));
    xml += "<w:lvl w:ilvl=\"" + std::to_string(i) + "\"><w:start w:val=\"1\"/>";
    if (bullets) {
      const char *text[] = {"\xEF\x82\xB7", "o", "\xEF\x82\xA7"};
      const char *font[] = {"Symbol", "Courier New", "Wingdings"};
      xml += std::string("<w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"") + text[i % 3] +
             "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"" + ind +
             "\" w:hanging=\"360\"/></w:pPr><w:rPr><w:rFonts w:ascii=\"" + font[i % 3] +
             "\" w:hAnsi=\"" + font[i % 3] + "\" w:hint=\"default\"/></w:rPr>";
    } else {
      const char *format[] = {"decimal", "lowerLetter", "lowerRoman"};
      xml += std::string("<w:numFmt w:val=\"") + format[i % 3] + "\"/><w:lvlText w:val=\"%" +
             std::to_string(i + 1) + ".\"/><w:lvlJc w:val=\"" + (i % 3 == 2 ? "right" : "left") +
             "\"/><w:pPr><w:ind w:left=\"" + ind + "\" w:hanging=\"" +
             (i % 3 == 2 ? "180" : "360") + "\"/></w:pPr>";
    }
    xml += "</w:lvl>";
  }
  return xml;
}

std::string EditDocument::ListFor(bool bullets, uint32_t k, std::string &error) {
  // Numbers carry on from a numbered paragraph just before.
  if (!bullets && k > 0) {
    xmlNode *before = Para(k - 1).Element;
    const std::string numId =
        Wml::Val(Wml::Child(Wml::Child(Wml::Child(before, "pPr"), "numPr"), "numId"));
    if (!numId.empty() && numId != "0" &&
        StyleAt({k - 1, Para(k - 1).Lead}).Kind == ParagraphKind::Numbered)
      return numId;
  }
  const std::string part = NumberingPart(error);
  if (part.empty())
    return {};
  Touch(part);
  xmlNode *root = xmlDocGetRootElement(Doc(part));
  const char *format = bullets ? "bullet" : "decimal";
  // A list of the kind there is already, or one made.
  std::string abstract;
  int maxAbstract = -1, maxNum = 0;
  xmlNode *lastAbstract = nullptr, *firstNum = nullptr, *lastNum = nullptr;
  for (xmlNode *n = Wml::FirstElement(root); n; n = Wml::NextElement(n)) {
    if (Wml::Is(n, "abstractNum")) {
      lastAbstract = n;
      const std::string id = Wml::Val(n, "abstractNumId");
      maxAbstract = std::max(maxAbstract, std::atoi(id.c_str()));
      for (xmlNode *lvl = Wml::FirstElement(n); lvl; lvl = Wml::NextElement(lvl))
        if (Wml::Is(lvl, "lvl") && Wml::Val(lvl, "ilvl") == "0" &&
            Wml::Val(Wml::Child(lvl, "numFmt")) == format && abstract.empty() && bullets)
          abstract = id; // Numbers get a list of their own, so they count on their own
    } else if (Wml::Is(n, "num")) {
      if (!firstNum)
        firstNum = n;
      lastNum = n;
      maxNum = std::max(maxNum, std::atoi(Wml::Val(n, "numId").c_str()));
    }
  }
  if (bullets && !abstract.empty())
    for (xmlNode *n = firstNum; n; n = Wml::NextElement(n))
      if (Wml::Is(n, "num") && Wml::Val(Wml::Child(n, "abstractNumId")) == abstract)
        return Wml::Val(n, "numId");
  const std::string href = reinterpret_cast<const char *>(root->ns->href);
  auto parse = [&](const std::string &xml) -> xmlNode * {
    const std::string wrapped = "<w:x xmlns:w=\"" + href + "\">" + xml + "</w:x>";
    xmlDoc *tmp = xmlReadMemory(wrapped.c_str(), static_cast<int>(wrapped.size()), nullptr, nullptr,
                                XML_PARSE_NONET);
    if (!tmp)
      return nullptr;
    xmlNode *made = xmlDocCopyNode(Wml::FirstElement(xmlDocGetRootElement(tmp)), root->doc, 1);
    xmlFreeDoc(tmp);
    xmlReconciliateNs(root->doc, made);
    return made;
  };
  if (abstract.empty()) {
    abstract = std::to_string(maxAbstract + 1);
    xmlNode *made = parse("<w:abstractNum w:abstractNumId=\"" + abstract +
                          "\"><w:multiLevelType w:val=\"hybridMultilevel\"/>" + LevelsXml(bullets) +
                          "</w:abstractNum>");
    if (!made) {
      error = "A list couldn't be made in this document";
      return {};
    }
    // Abstract lists come before the lists that use them.
    if (lastAbstract)
      Wml::InsertAfter(made, lastAbstract);
    else if (firstNum)
      Wml::InsertBefore(made, firstNum);
    else if (xmlNode *first = Wml::FirstElement(root); first && !Wml::Is(first, "numPicBullet"))
      Wml::InsertBefore(made, first);
    else
      Wml::Append(made, root);
    xmlReconciliateNs(root->doc, made);
  }
  const std::string numId = std::to_string(maxNum + 1);
  xmlNode *num = parse("<w:num w:numId=\"" + numId + "\"><w:abstractNumId w:val=\"" + abstract +
                       "\"/>" +
                       "</w:num>");
  if (!num) {
    error = "A list couldn't be made in this document";
    return {};
  }
  if (lastNum)
    Wml::InsertAfter(num, lastNum);
  else if (xmlNode *cleanup = Wml::Child(root, "numIdMacAtCleanup"))
    Wml::InsertBefore(num, cleanup);
  else
    Wml::Append(num, root);
  xmlReconciliateNs(root->doc, num);
  return numId;
}

} // namespace DOCXEdit
