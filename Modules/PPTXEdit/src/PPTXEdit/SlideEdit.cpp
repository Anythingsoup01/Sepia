// Changes to the text on slides, made in the slides' XML (DrawingML's a:p,
// a:r), and undoing them.
#include "PPTXEdit/Nodes.h"
#include "PPTXEdit/SlideText.h"

#include "DOCX/Xml.h"

#include <libxml/parserInternals.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace PPTXEdit {

using DocumentCore::ParagraphKind;
using DocumentCore::TextAlign;
using DocumentCore::TextFormat;
using DOCX::Child;
using DOCX::Ns;
using PPTX::LaidBody;
using PPTX::TextPiece;

namespace {

constexpr size_t MaxSteps = 200;

bool IsA(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::A, name); }

xmlNode *New(const xmlNode *near, const char *name) {
  return xmlNewDocNode(near->doc, near->ns, X(name), nullptr);
}

// What a change to text's look does to an a:rPr (or a:endParaRPr).
void Format(xmlNode *rPr, const TextFormat &f, const Palette &theme) {
  auto flag = [&](TextFormat::Field field, const char *name, const char *value) {
    if (f.Set & field)
      xmlSetProp(rPr, X(name), X(value));
  };
  flag(TextFormat::SetBold, "b", f.Bold ? "1" : "0");
  flag(TextFormat::SetItalic, "i", f.Italic ? "1" : "0");
  flag(TextFormat::SetUnderline, "u", f.Underline ? "sng" : "none");
  flag(TextFormat::SetStrike, "strike", f.Strike ? "sngStrike" : "noStrike");
  flag(TextFormat::SetScript, "baseline",
       f.Script == DocumentCore::TextScript::Superscript ? "30000"
       : f.Script == DocumentCore::TextScript::Subscript ? "-25000"
                                                         : "0");
  if (f.Set & TextFormat::SetSize)
    xmlSetProp(rPr, X("sz"), X(std::to_string(std::lround(std::clamp(f.Size, 1.0f, 4000.0f) * 100))));
  if (f.Set & TextFormat::SetColor) {
    DropChildren(rPr, {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"});
    if (f.Color)
      PutBefore(rPr, ColourElement(rPr, "solidFill", f.Color, theme),
                {"effectLst", "effectDag", "highlight", "uLnTx", "uLn", "uFillTx", "uFill", "latin", "ea", "cs", "sym",
                 "hlinkClick", "hlinkMouseOver", "rtl", "extLst"});
  }
  if (f.Set & TextFormat::SetHighlight) {
    DropChildren(rPr, {"highlight"});
    if (f.Highlight)
      PutBefore(rPr, ColourElement(rPr, "highlight", f.Highlight, theme),
                {"uLnTx", "uLn", "uFillTx", "uFill", "latin", "ea", "cs", "sym", "hlinkClick", "hlinkMouseOver", "rtl",
                 "extLst"});
  }
  if ((f.Set & TextFormat::SetFont) && !f.Font.empty()) {
    DropChildren(rPr, {"latin", "cs"});
    xmlNode *latin = New(rPr, "latin"), *complex = New(rPr, "cs");
    xmlSetProp(latin, X("typeface"), X(f.Font));
    xmlSetProp(complex, X("typeface"), X(f.Font));
    PutBefore(rPr, latin, {"ea", "sym", "hlinkClick", "hlinkMouseOver", "rtl", "extLst"});
    PutBefore(rPr, complex, {"sym", "hlinkClick", "hlinkMouseOver", "rtl", "extLst"});
  }
}

// A run's or paragraph mark's look (an a:rPr), on its own: what new text
// gets. Freed with this.
class Look {
public:
  Look() = default;
  explicit Look(const xmlNode *rPr) {
    if (!rPr)
      return;
    m_Node = xmlDocCopyNode(const_cast<xmlNode *>(rPr), rPr->doc, 1);
    if (!m_Node)
      return;
    xmlNodeSetName(m_Node, X("rPr"));
    // The spelling checker's marks are about the old text.
    for (const char *mark : {"err", "dirty", "smtClean"})
      xmlUnsetProp(m_Node, X(mark));
  }
  Look(Look &&o) noexcept : m_Node(std::exchange(o.m_Node, nullptr)) {}
  Look &operator=(Look &&o) noexcept {
    std::swap(m_Node, o.m_Node);
    return *this;
  }
  ~Look() {
    if (m_Node)
      xmlFreeNode(m_Node);
  }

  void DropLinks() {
    for (const char *link : {"hlinkClick", "hlinkMouseOver"})
      if (xmlNode *n = Child(m_Node, Ns::A, link))
        Remove(n);
  }
  // Changed as f says; near is where it's going.
  void Change(const TextFormat &f, const Palette &theme, const xmlNode *near) {
    if (!m_Node)
      m_Node = New(near, "rPr");
    Format(m_Node, f, theme);
  }
  // Another copy, as the first (name "rPr") or last (name "endParaRPr")
  // child of parent; nothing if there's no look to give.
  void PutIn(xmlNode *parent, const char *name) const {
    if (!m_Node)
      return;
    xmlNode *n = xmlDocCopyNode(m_Node, parent->doc, 1);
    if (!n)
      return;
    xmlNodeSetName(n, X(name));
    if (std::strcmp(name, "rPr") == 0 && parent->children)
      xmlAddPrevSibling(parent->children, n);
    else
      xmlAddChild(parent, n);
    Tidy(n);
  }
  // The same for looks that are the same.
  std::string Key() const {
    if (!m_Node)
      return {};
    std::vector<std::string> attributes;
    for (const xmlAttr *a = m_Node->properties; a; a = a->next)
      attributes.push_back(std::string(C(a->name)) + "=" +
                           (a->children && a->children->content ? C(a->children->content) : ""));
    std::sort(attributes.begin(), attributes.end());
    std::string key;
    for (const std::string &a : attributes)
      key += a + ";";
    xmlBuffer *buffer = xmlBufferCreate();
    for (xmlNode *c = m_Node->children; c; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        xmlNodeDump(buffer, m_Node->doc, c, 0, 0);
    key += C(xmlBufferContent(buffer));
    xmlBufferFree(buffer);
    return key;
  }
  // Nothing set is the same as no a:rPr.
  bool SameAs(const Look &o) const { return Key() == o.Key(); }

private:
  xmlNode *m_Node = nullptr;
};

// A paragraph, and the slide it's on (which its slide number fields' text
// depends on).
struct Paragraph {
  xmlNode *Node;
  uint32_t Slide;
  std::vector<TextPiece> Get(std::string *text = nullptr) const {
    std::string own;
    return PPTX::PiecesOf(Node, Slide, text ? *text : own);
  }
  uint32_t Length() const {
    std::string text;
    PPTX::PiecesOf(Node, Slide, text);
    return static_cast<uint32_t>(text.size());
  }
};

// An a:r's text, as it's written (vertical tabs and all).
std::string RunText(const xmlNode *r) { return DOCX::TextOf(Child(r, Ns::A, "t")); }

void SetRunText(xmlNode *r, const std::string &text) {
  xmlNode *t = Child(r, Ns::A, "t");
  if (!t)
    t = xmlAddChild(r, New(r, "t"));
  xmlNodeSetContent(t, nullptr);
  xmlNodeAddContentLen(t, X(text.c_str()), static_cast<int>(text.size()));
}

// Before what: a node, or null for the end (before the paragraph's mark).
void Insert(xmlNode *p, xmlNode *n, xmlNode *before) {
  if (!before)
    before = Child(p, Ns::A, "endParaRPr");
  if (before)
    xmlAddPrevSibling(before, n);
  else
    xmlAddChild(p, n);
}

// The runs parted at offset: what starts there, or null for the end.
xmlNode *SplitAt(const Paragraph &p, uint32_t offset) {
  for (const TextPiece &piece : p.Get()) {
    if (piece.From >= offset)
      return const_cast<xmlNode *>(piece.Node);
    if (piece.To <= offset || piece.Is != TextPiece::Run)
      continue;
    xmlNode *r = const_cast<xmlNode *>(piece.Node);
    const std::string text = RunText(r);
    xmlNode *rest = xmlDocCopyNode(r, r->doc, 1);
    xmlAddNextSibling(r, rest);
    Tidy(rest);
    SetRunText(r, text.substr(0, offset - piece.From));
    SetRunText(rest, text.substr(offset - piece.From));
    return rest;
  }
  return nullptr;
}

// How text put in at offset looks: as what's before it, or for text that
// takes the place of some (replacing), as that.
Look LookAt(const Paragraph &p, uint32_t offset, bool replacing) {
  const TextPiece *before = nullptr, *after = nullptr;
  const std::vector<TextPiece> pieces = p.Get();
  for (const TextPiece &piece : pieces) {
    if (piece.From == piece.To)
      continue;
    if (piece.From < offset && offset <= piece.To)
      before = &piece;
    if (piece.From <= offset && offset < piece.To && !after)
      after = &piece;
  }
  const TextPiece *from = before;
  if (after && (replacing || !before || (before->Is != TextPiece::Run && after->Is == TextPiece::Run)))
    from = after;
  if (!from) {
    // An empty paragraph: an empty run's, or its mark's.
    if (!pieces.empty())
      return Look(Child(pieces.front().Node, Ns::A, "rPr"));
    return Look(Child(p.Node, Ns::A, "endParaRPr"));
  }
  Look look(Child(from->Node, Ns::A, "rPr"));
  // Typing at a link's edge is outside it.
  if (!replacing && (before != after))
    look.DropLinks();
  return look;
}

void SetMark(xmlNode *p, const Look &look) {
  Look had(Child(p, Ns::A, "endParaRPr"));
  if (look.Key().empty() || look.SameAs(had))
    return;
  if (xmlNode *mark = Child(p, Ns::A, "endParaRPr"))
    Remove(mark);
  look.PutIn(p, "endParaRPr");
}

// Text and line breaks (U+2028) put in at offset.
void InsertText(const Paragraph &p, uint32_t offset, const std::string &text, const Look &look) {
  static const std::string Break = "\u2028";
  for (size_t at = 0; at < text.size();) {
    const size_t end = text.compare(at, Break.size(), Break) == 0 ? at : std::min(text.find(Break, at), text.size());
    if (end == at) {
      xmlNode *before = SplitAt(p, offset);
      xmlNode *br = New(p.Node, "br");
      Insert(p.Node, br, before);
      look.PutIn(br, "rPr");
      at += Break.size();
      offset += static_cast<uint32_t>(Break.size());
      continue;
    }
    const std::string part = text.substr(at, end - at);
    // Into a run that looks the same, or a new one.
    bool done = false;
    for (const TextPiece &piece : p.Get()) {
      if (piece.Is != TextPiece::Run || offset < piece.From || offset > piece.To ||
          !look.SameAs(Look(Child(piece.Node, Ns::A, "rPr"))))
        continue;
      std::string own = RunText(piece.Node);
      own.insert(offset - piece.From, part);
      SetRunText(const_cast<xmlNode *>(piece.Node), own);
      done = true;
      break;
    }
    if (!done) {
      xmlNode *before = SplitAt(p, offset);
      xmlNode *r = New(p.Node, "r");
      Insert(p.Node, r, before);
      SetRunText(r, part);
      look.PutIn(r, "rPr");
    }
    offset += static_cast<uint32_t>(part.size());
    at = end;
  }
}

void DeleteText(const Paragraph &p, uint32_t from, uint32_t to) {
  if (from >= to)
    return;
  SplitAt(p, from);
  SplitAt(p, to);
  for (const TextPiece &piece : p.Get())
    if (piece.From >= from && piece.To <= to && piece.To > piece.From)
      Remove(const_cast<xmlNode *>(piece.Node));
}

// The paragraph parted at offset; what follows is a new one after it, set
// the same way.
xmlNode *SplitParagraph(const Paragraph &p, uint32_t offset) {
  xmlNode *from = SplitAt(p, offset);
  xmlNode *next = New(p.Node, "p");
  xmlAddNextSibling(p.Node, next);
  if (const xmlNode *pPr = Child(p.Node, Ns::A, "pPr")) {
    xmlNode *copy = xmlDocCopyNode(const_cast<xmlNode *>(pPr), pPr->doc, 1);
    xmlAddChild(next, copy);
    Tidy(copy);
  }
  for (xmlNode *n = from; n && !IsA(n, "endParaRPr");) {
    xmlNode *after = n->next;
    xmlUnlinkNode(n);
    xmlAddChild(next, n);
    n = after;
  }
  if (const xmlNode *mark = Child(p.Node, Ns::A, "endParaRPr")) {
    xmlNode *copy = xmlDocCopyNode(const_cast<xmlNode *>(mark), mark->doc, 1);
    xmlAddChild(next, copy);
    Tidy(copy);
  }
  Settle(next);
  return next;
}

// first and what's left of last made one.
void Join(const Paragraph &first, xmlNode *last) {
  // An empty paragraph joined to one with text is that one.
  if (first.Length() == 0 && Paragraph{last, first.Slide}.Length() > 0) {
    if (xmlNode *own = Child(first.Node, Ns::A, "pPr"))
      Remove(own);
    if (xmlNode *pPr = Child(last, Ns::A, "pPr")) {
      xmlUnlinkNode(pPr);
      if (first.Node->children)
        xmlAddPrevSibling(first.Node->children, pPr);
      else
        xmlAddChild(first.Node, pPr);
    }
  }
  for (const TextPiece &piece : Paragraph{last, first.Slide}.Get()) {
    xmlNode *n = const_cast<xmlNode *>(piece.Node);
    xmlUnlinkNode(n);
    Insert(first.Node, n, nullptr);
  }
  if (xmlNode *mark = Child(last, Ns::A, "endParaRPr")) {
    if (xmlNode *own = Child(first.Node, Ns::A, "endParaRPr"))
      Remove(own);
    xmlUnlinkNode(mark);
    xmlAddChild(first.Node, mark);
  }
  Settle(first.Node);
  Remove(last);
}

xmlNode *ParagraphProperties(xmlNode *p) {
  if (xmlNode *pPr = Child(p, Ns::A, "pPr"))
    return pPr;
  xmlNode *pPr = New(p, "pPr");
  if (p->children)
    xmlAddPrevSibling(p->children, pPr);
  else
    xmlAddChild(p, pPr);
  return pPr;
}

// Bullets' elements go after spacing and before tabs.
void AddBullet(xmlNode *pPr, xmlNode *bullet) {
  for (xmlNode *c = pPr->children; c; c = c->next)
    if (IsA(c, "tabLst") || IsA(c, "defRPr") || IsA(c, "extLst")) {
      xmlAddPrevSibling(c, bullet);
      return;
    }
  xmlAddChild(pPr, bullet);
}

void DropBullets(xmlNode *pPr) {
  std::vector<xmlNode *> gone;
  for (xmlNode *c = pPr->children; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE && std::strncmp(C(c->name), "bu", 2) == 0)
      gone.push_back(c);
  for (xmlNode *n : gone)
    Remove(n);
  xmlUnsetProp(pPr, X("marL"));
  xmlUnsetProp(pPr, X("indent"));
}

void SetNumber(xmlNode *n, const char *name, long value) {
  xmlSetProp(n, X(name), X(std::to_string(value).c_str()));
}

// Text as it can go in a slide: valid UTF-8, no control characters but
// tabs, new lines as \n, line breaks as U+2028.
std::string Cleaned(const std::string &text) {
  std::string out;
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      if (c == '\r') {
        if (i + 1 >= text.size() || text[i + 1] != '\n')
          out += '\n';
      } else if (c == '\v') {
        out += "\u2028";
      } else if (c >= 0x20 ? c != 0x7F : (c == '\n' || c == '\t')) {
        out += text[i];
      }
      ++i;
      continue;
    }
    int left = 4;
    if (i + 4 > text.size())
      left = static_cast<int>(text.size() - i);
    int length = left;
    const int code = xmlGetUTF8Char(reinterpret_cast<const unsigned char *>(text.data() + i), &length);
    if (code < 0 || length <= 0) {
      ++i;
      continue;
    }
    if (IS_CHAR(code))
      out.append(text, i, static_cast<size_t>(length));
    i += static_cast<size_t>(length);
  }
  return out;
}

// What PowerPoint shrinks text to, to fit its box: the size, and how much
// is taken off the line spacing.
constexpr struct {
  int Scale, Cut;
} FitSteps[] = {{100000, 0},    {100000, 10000}, {92500, 10000}, {92500, 20000}, {85000, 20000}, {77500, 20000},
                {70000, 20000}, {62500, 20000},  {55000, 20000}, {47500, 20000}, {40000, 20000}, {32500, 20000},
                {25000, 20000}};
constexpr int FitCount = static_cast<int>(std::size(FitSteps));

} // namespace

// ---------------------------------------------------------------------------
// Steps

xmlNode *SlideText::Element(uint32_t paragraph) {
  const uint32_t slide = SlideOf(paragraph);
  uint32_t k = paragraph - m_Starts[slide];
  for (xmlNode *body : m_Slides.TextBodies(slide))
    for (xmlNode *p = Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p"))
      if (k-- == 0)
        return p;
  return nullptr;
}

SlideText::Fitting SlideText::FitOf(uint32_t slide, uint32_t body) {
  const std::vector<xmlNode *> bodies = m_Slides.TextBodies(slide);
  const uint32_t first = IndexOf(slide).BodyStart[body];
  const View &view = ViewOf(slide);
  if (body >= bodies.size() || first >= view.Paragraphs.size() || view.Paragraphs[first].first < 0)
    return {};
  const LaidBody &laid = view.Bodies[view.Paragraphs[first].first];
  return {true, laid.Fits == LaidBody::Grow, laid.Total};
}

SlideText::Fitting SlideText::FitOf(uint32_t slide, const xmlNode *body) {
  const std::vector<xmlNode *> bodies = m_Slides.TextBodies(slide);
  const auto at = std::find(bodies.begin(), bodies.end(), body);
  return at == bodies.end() ? Fitting{} : FitOf(slide, static_cast<uint32_t>(at - bodies.begin()));
}

void SlideText::FitAgain(uint32_t slide, const xmlNode *body, const Fitting &before, bool resized) {
  const std::vector<xmlNode *> bodies = m_Slides.TextBodies(slide);
  if (const auto at = std::find(bodies.begin(), bodies.end(), body); at != bodies.end())
    FitAgain(slide, static_cast<uint32_t>(at - bodies.begin()), before, resized);
}

void SlideText::ChangeSlide(uint32_t slide, Parts others, const std::string &what, bool join) {
  if (!others.empty()) {
    xmlDoc *doc = m_Slides.SlideXml(slide);
    others[m_Slides.SlidePart(slide)] = doc ? Serialize(doc) : std::string();
    ChangeParts(std::move(others));
  } else {
    bool newStep = false;
    std::string error;
    Forget(slide);
    Finish({slide}, false, join && !what.empty() && what == m_What && !m_Undo.empty(), newStep, error);
  }
  m_What = what;
}

void SlideText::FitAgain(uint32_t slide, uint32_t body, const Fitting &before, bool resized) {
  if (xmlNode *cell = m_Slides.TextBodies(slide)[body]->parent; IsA(cell, "tc")) {
    FitTable(slide, cell->parent->parent);
    return;
  }
  if (!before.Known)
    return;
  auto laid = [&]() -> const LaidBody * {
    Forget(slide);
    const Index &index = IndexOf(slide);
    const View &view = ViewOf(slide);
    const int b = body + 1 < index.BodyStart.size() ? view.Paragraphs[index.BodyStart[body]].first : -1;
    return b < 0 ? nullptr : &view.Bodies[b];
  };
  const LaidBody *now = laid();
  if (!now || now->Fits == LaidBody::None ||
      (!resized && std::fabs(now->Total - before.Total) < 0.01))
    return;
  const bool taller = resized && now->Fits == LaidBody::Shrink ? now->Total > now->Room + 0.5
                                                               : now->Total > before.Total;
  xmlNode *txBody = m_Slides.TextBodies(slide)[body];

  if (now->Fits == LaidBody::Grow) {
    // The shape is as tall as its text, from its top (or about its middle,
    // or up from its bottom, as its text is anchored).
    xmlNode *xfrm = Child(Child(txBody->parent, Ns::P, "spPr"), Ns::A, "xfrm");
    xmlNode *off = Child(xfrm, Ns::A, "off"), *ext = Child(xfrm, Ns::A, "ext");
    if (!off || !ext || now->Turned || now->ScaleY <= 0)
      return;
    const long more = std::lround((now->Total - before.Total) / now->ScaleY * 12700);
    const long y = DOCX::Number(DOCX::Plain(off, "y")).value_or(0);
    const long h = DOCX::Number(DOCX::Plain(ext, "cy")).value_or(0);
    if (h + more < 12700)
      return;
    SetNumber(ext, "cy", h + more);
    if (now->Anchor != 't')
      SetNumber(off, "y", y - (now->Anchor == 'c' ? more / 2 : more));
    Forget(slide);
    return;
  }

  // Shrunk to fit, or let back up now there's room.
  auto apply = [&](int k) {
    xmlNode *props = Child(txBody, Ns::A, "bodyPr");
    if (!props) {
      props = xmlNewDocNode(txBody->doc, Child(txBody, Ns::A, "p")->ns, X("bodyPr"), nullptr);
      xmlAddPrevSibling(txBody->children, props);
    }
    xmlNode *fit = Child(props, Ns::A, "normAutofit");
    if (!fit) {
      fit = New(props, "normAutofit");
      if (xmlNode *warp = Child(props, Ns::A, "prstTxWarp"))
        xmlAddNextSibling(warp, fit);
      else if (props->children)
        xmlAddPrevSibling(props->children, fit);
      else
        xmlAddChild(props, fit);
    }
    xmlUnsetProp(fit, X("fontScale"));
    xmlUnsetProp(fit, X("lnSpcReduction"));
    if (FitSteps[k].Scale != 100000)
      SetNumber(fit, "fontScale", FitSteps[k].Scale);
    if (FitSteps[k].Cut)
      SetNumber(fit, "lnSpcReduction", FitSteps[k].Cut);
  };
  auto fits = [](const LaidBody *b) { return !b || b->Total <= b->Room + 0.5; };
  // Where it's got to: the step at or below what the file says.
  int k = 0;
  while (k + 1 < FitCount && (now->FontScale * 100000 < FitSteps[k].Scale - 1 ||
                              (now->FontScale * 100000 < FitSteps[k].Scale + 1 &&
                               now->SpacingCut * 100000 > FitSteps[k].Cut + 1)))
    ++k;
  if (taller) {
    while (!fits(now) && k + 1 < FitCount) {
      apply(++k);
      now = laid();
    }
  } else {
    while (k > 0 && fits(now)) {
      apply(k - 1);
      now = laid();
      if (!fits(now)) {
        apply(k);
        break;
      }
      --k;
    }
  }
  Forget(slide);
}

bool SlideText::Finish(const std::vector<uint32_t> &slides, bool typing, bool join, bool &newStep,
                       std::string &error) {
  if (m_Grouping)
    join = std::exchange(m_Grouped, true);
  m_Pending.reset();
  newStep = !join;
  if (!join) {
    m_Undo.emplace_back();
    m_Undo.back().State = m_State;
    m_Undo.back().Typing = typing;
    ++m_StepCount;
    if (m_Undo.size() > MaxSteps)
      m_Undo.erase(m_Undo.begin());
  }
  Undone &step = m_Undo.back();
  for (uint32_t slide : slides) {
    const std::string &part = m_Slides.SlidePart(slide);
    if (!step.Was.count(part))
      step.Was[part] = m_Slides.EditedSlide(slide);
    xmlDoc *doc = m_Slides.SlideXml(slide);
    m_Slides.SetEditedSlide(slide, doc ? Serialize(doc) : std::string(), true);
    Forget(slide);
    Recount(slide);
  }
  m_State = m_NextState++;
  m_Redo.clear();
  m_Typing = typing;
  m_What.clear();
  (void)error;
  return true;
}

void SlideText::Swap(Undone &step) {
  if (step.Deck) {
    Exchange(step.Was);
  } else {
    for (uint32_t slide = 0; slide < m_Slides.GetPageCount(); ++slide) {
      auto it = step.Was.find(m_Slides.SlidePart(slide));
      if (it == step.Was.end())
        continue;
      std::optional<std::string> now = m_Slides.EditedSlide(slide);
      m_Slides.SetEditedSlide(slide, std::move(it->second), false);
      it->second = std::move(now);
      Forget(slide);
      Recount(slide);
    }
  }
  std::swap(m_State, step.State);
  m_Typing = false;
  m_What.clear();
  m_Pending.reset();
}

void SlideText::Exchange(Parts &parts) {
  for (auto &[part, bytes] : parts) {
    std::optional<std::string> now = m_Slides.EditedPart(part);
    m_Slides.SetEditedPart(part, std::move(bytes));
    bytes = std::move(now);
    m_Counts.erase(part);
  }
  m_Slides.Reload();
  m_Indexes.clear();
  m_Views.clear();
  CountAll();
}

void SlideText::ChangeParts(Parts parts, const std::string &what, bool join) {
  Exchange(parts);
  if (join && !what.empty() && what == m_What && !m_Undo.empty() && m_Undo.back().Deck) {
    // What each part was before the step's first change is what undoing it
    // puts back.
    for (auto &[part, was] : parts)
      m_Undo.back().Was.emplace(part, std::move(was));
    m_State = m_NextState++;
    m_Redo.clear();
    return;
  }
  Undone step;
  step.Was = std::move(parts);
  step.Deck = true;
  step.State = m_State;
  m_Undo.push_back(std::move(step));
  if (m_Undo.size() > MaxSteps)
    m_Undo.erase(m_Undo.begin());
  ++m_StepCount;
  m_State = m_NextState++;
  m_Redo.clear();
  m_Typing = false;
  m_What = what;
  m_Pending.reset();
}

bool SlideText::AsOneStep(const std::function<bool()> &edit) {
  m_Grouping = true;
  m_Grouped = false;
  const bool ok = edit();
  m_Grouping = false;
  return ok;
}

bool SlideText::Undo(std::string &error) {
  if (m_Undo.empty()) {
    error = "There's nothing to undo";
    return false;
  }
  Undone step = std::move(m_Undo.back());
  m_Undo.pop_back();
  Swap(step);
  m_Redo.push_back(std::move(step));
  return true;
}

bool SlideText::Redo(std::string &error) {
  if (m_Redo.empty()) {
    error = "There's nothing to redo";
    return false;
  }
  Undone step = std::move(m_Redo.back());
  m_Redo.pop_back();
  Swap(step);
  m_Undo.push_back(std::move(step));
  return true;
}

// ---------------------------------------------------------------------------
// Text

SlideText::Position SlideText::ReplaceIn(xmlNode *first, uint32_t from, xmlNode *last, uint32_t to, uint32_t slide,
                                         const std::string &text, const TextFormat *format, const Palette &theme) {
  Paragraph p{first, slide};
  Look look = LookAt(p, from, first != last || from != to);
  if (format)
    look.Change(*format, theme, p.Node);
  if (first == last) {
    DeleteText(p, from, to);
  } else {
    DeleteText(p, from, p.Length());
    DeleteText({last, slide}, 0, to);
    while (xmlNode *between = DOCX::Next(first, Ns::A, "p")) {
      if (between == last)
        break;
      Remove(between);
    }
    Join(p, last);
  }

  Position end{0, from};
  for (size_t at = 0;;) {
    const size_t stop = std::min(text.find('\n', at), text.size());
    InsertText(p, end.Offset, text.substr(at, stop - at), look);
    end.Offset += static_cast<uint32_t>(stop - at);
    if (stop == text.size())
      break;
    xmlNode *next = SplitParagraph(p, end.Offset);
    // An empty line keeps the look of the text it came from.
    if (p.Length() == 0)
      SetMark(p.Node, look);
    p.Node = next;
    end = {end.Paragraph + 1, 0};
    at = stop + 1;
  }
  if (p.Length() == 0)
    SetMark(p.Node, look);
  return end;
}

void SlideText::EmptyBody(xmlNode *body, uint32_t slide) {
  xmlNode *first = Child(body, Ns::A, "p"), *last = first;
  while (xmlNode *next = last ? DOCX::Next(last, Ns::A, "p") : nullptr)
    last = next;
  if (first)
    ReplaceIn(first, 0, last, Paragraph{last, slide}.Length(), slide, "", nullptr, {});
}

bool SlideText::ChangeBody(xmlNode *body, uint32_t slide, const std::string &given) {
  if (!Child(body, Ns::A, "p")) {
    xmlNs *ns = nullptr;
    for (const xmlNode *c = body->children; c && !ns; c = c->next)
      if (c->type == XML_ELEMENT_NODE)
        ns = c->ns;
    if (!ns)
      return false;
    xmlAddChild(body, xmlNewDocNode(body->doc, ns, X("p"), nullptr));
  }
  std::string text = Cleaned(given);
  static const std::string Break = "\u2028";
  for (size_t at; (at = text.find(Break)) != std::string::npos;)
    text.replace(at, Break.size(), "\n");

  // The text as it is, a line break as a new line too, and where each of
  // its bytes is.
  struct Place {
    xmlNode *P;
    uint32_t Offset;
  };
  std::string was;
  std::vector<Place> places;
  std::vector<std::pair<size_t, size_t>> whole; // Fields: changed all at once
  for (xmlNode *p = Child(body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
    if (!places.empty() || !was.empty())
      was += '\n';
    std::string own;
    for (const TextPiece &piece : Paragraph{p, slide}.Get(&own)) {
      const size_t from = was.size();
      if (piece.Is == TextPiece::Break) {
        was += '\n';
        places.push_back({p, piece.From});
        continue;
      }
      for (uint32_t i = piece.From; i < piece.To; ++i) {
        was += own[i];
        places.push_back({p, i});
      }
      if (piece.Is == TextPiece::Field)
        whole.emplace_back(from, was.size());
    }
    places.push_back({p, static_cast<uint32_t>(own.size())}); // Its end
  }
  if (was == text)
    return false;

  // What's the same at both ends stays; whole characters and fields.
  size_t head = 0, tail = 0;
  const size_t most = std::min(was.size(), text.size());
  while (head < most && was[head] == text[head])
    ++head;
  while (tail < most - head && was[was.size() - 1 - tail] == text[text.size() - 1 - tail])
    ++tail;
  auto inside = [](const std::string &s, size_t at) {
    return at < s.size() && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80;
  };
  while (head > 0 && (inside(was, head) || inside(text, head)))
    --head;
  while (tail > 0 && (inside(was, was.size() - tail) || inside(text, text.size() - tail)))
    --tail;
  for (const auto &[from, to] : whole) {
    if (head > from && head < to)
      head = from;
    if (was.size() - tail > from && was.size() - tail < to)
      tail = was.size() - to;
  }
  const Place from = places[head], to = places[was.size() - tail];
  ReplaceIn(from.P, from.Offset, to.P, to.Offset, slide, text.substr(head, text.size() - tail - head), nullptr, {});
  return true;
}

bool SlideText::Replace(Position from, Position to, const std::string &given, bool typing, Position &caret,
                        bool &newStep, std::string &error) {
  newStep = false;
  const std::string text = Cleaned(given);
  if (const std::vector<Stretch> cells = CellsBetween(from, to); !cells.empty()) {
    // Cells chosen: each is emptied, and text goes in the first.
    const uint64_t steps = m_StepCount;
    const bool ok = AsOneStep([&] {
      for (auto cell = cells.rbegin(); cell != cells.rend(); ++cell)
        if (!Replace(cell->first, cell->second, cell + 1 == cells.rend() ? text : "", typing, caret, newStep, error))
          return false;
      return true;
    });
    newStep = m_StepCount != steps;
    return ok;
  }
  if (!Order(from, to)) {
    error = "There's no text here to change";
    return false;
  }
  caret = from;
  if (from == to && text.empty())
    return true;
  const uint32_t slide = SlideOf(from.Paragraph);
  const uint32_t body = IndexOf(slide).Body[from.Paragraph - m_Starts[slide]];
  const Fitting before = FitOf(slide, body);
  const bool join = typing && m_Typing && !m_Undo.empty() && m_Undo.back().Typing &&
                    m_Undo.back().Was.count(m_Slides.SlidePart(slide)) && (m_TypingAt == from || m_TypingAt == to);

  xmlNode *first = Element(from.Paragraph), *last = first;
  for (uint32_t k = from.Paragraph; k < to.Paragraph; ++k)
    last = DOCX::Next(last, Ns::A, "p");
  const bool pending = m_Pending && from == to && m_Pending->At == from && !text.empty();
  const Position end = ReplaceIn(first, from.Offset, last, to.Offset, slide, text, pending ? &m_Pending->Format : nullptr,
                                 pending ? m_Slides.ThemeColours(slide) : Palette{});
  caret = {from.Paragraph + end.Paragraph, end.Offset};

  FitAgain(slide, body, before);
  if (!Finish({slide}, typing, join, newStep, error))
    return false;
  caret = Clamp(caret);
  m_TypingAt = caret;
  return true;
}

bool SlideText::InsertBreak(Position from, Position to, DocumentCore::FlowBreak what, Position &caret,
                            std::string &error) {
  if (what != DocumentCore::FlowBreak::Line) {
    error = "Text on a slide has no page breaks";
    return false;
  }
  bool newStep = false;
  return Replace(from, to, "\u2028", false, caret, newStep, error);
}

bool SlideText::ReplaceAll(const std::string &find, const std::string &with, bool matchCase, uint32_t &count,
                           std::string &error) {
  count = 0;
  if (find.empty())
    return true;
  auto lower = [&](std::string s) {
    if (!matchCase)
      for (char &c : s)
        if (c >= 'A' && c <= 'Z')
          c = static_cast<char>(c - 'A' + 'a');
    return s;
  };
  const std::string needle = lower(find);
  std::string put = Cleaned(with);
  std::replace(put.begin(), put.end(), '\n', ' ');
  bool started = false, newStep = false;
  for (uint32_t slide = 0; slide + 1 < m_Starts.size(); ++slide) {
    // Where every match is, before anything moves; not in fields, whose
    // text is worked out.
    const Index index = IndexOf(slide);
    std::map<uint32_t, std::vector<uint32_t>> found; // By paragraph on the slide
    for (uint32_t k = 0; k < index.Texts.size(); ++k) {
      const std::string hay = lower(index.Texts[k]);
      std::vector<TextPiece> pieces;
      for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + needle.size())) {
        if (pieces.empty())
          pieces = Paragraph{Element(m_Starts[slide] + k), slide}.Get();
        if (std::none_of(pieces.begin(), pieces.end(), [&](const TextPiece &piece) {
              return piece.Is == TextPiece::Field && piece.From < at + needle.size() && piece.To > at;
            }))
          found[k].push_back(static_cast<uint32_t>(at));
      }
      if (found.count(k) && found[k].empty())
        found.erase(k);
    }
    if (found.empty())
      continue;
    std::map<uint32_t, Fitting> bodies;
    for (const auto &[k, places] : found)
      if (!bodies.count(index.Body[k]))
        bodies[index.Body[k]] = FitOf(slide, index.Body[k]);
    for (const auto &[k, places] : found) {
      const Paragraph p{Element(m_Starts[slide] + k), slide};
      for (auto at = places.rbegin(); at != places.rend(); ++at) {
        const Look look = LookAt(p, *at, true);
        DeleteText(p, *at, *at + static_cast<uint32_t>(needle.size()));
        InsertText(p, *at, put, look);
        if (p.Length() == 0)
          SetMark(p.Node, look);
        ++count;
      }
    }
    for (const auto &[body, before] : bodies)
      FitAgain(slide, body, before);
    // This slide now: its XML may not be kept while others are read.
    if (!Finish({slide}, false, started, newStep, error))
      return false;
    started = true;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Looks

template <typename F>
bool SlideText::EachParagraph(Position from, Position to, std::string &error, F &&change) {
  const std::vector<Stretch> stretches = StretchesOf(from, to);
  if (stretches.empty()) {
    error = "There's no text here to change";
    return false;
  }
  const uint32_t slide = SlideOf(stretches.front().first.Paragraph);
  const uint32_t body = IndexOf(slide).Body[stretches.front().first.Paragraph - m_Starts[slide]];
  const Fitting before = FitOf(slide, body);
  for (const auto &[a, b] : stretches)
    for (uint32_t k = a.Paragraph; k <= b.Paragraph; ++k)
      change(k, Paragraph{Element(k), slide}, k == a.Paragraph ? a.Offset : 0, k == b.Paragraph ? b.Offset : ~0u);
  FitAgain(slide, body, before); // (A table, all of it)
  bool newStep = false;
  return Finish({slide}, false, false, newStep, error);
}

bool SlideText::SetAlignment(Position from, Position to, TextAlign align, std::string &error) {
  const char *value = align == TextAlign::Center    ? "ctr"
                      : align == TextAlign::Right   ? "r"
                      : align == TextAlign::Justify ? "just"
                                                    : "l";
  return EachParagraph(from, to, error, [&](uint32_t, const Paragraph &p, uint32_t, uint32_t) {
    xmlSetProp(ParagraphProperties(p.Node), X("algn"), X(value));
  });
}

bool SlideText::ChangeIndent(Position from, Position to, int steps, std::string &error) {
  // Nothing to do (all as far as they go) isn't a step.
  auto level = [](const xmlNode *p) {
    return DOCX::Number(DOCX::Plain(Child(p, Ns::A, "pPr"), "lvl")).value_or(0);
  };
  bool any = false;
  for (const auto &[a, b] : StretchesOf(from, to))
    for (uint32_t k = a.Paragraph; k <= b.Paragraph; ++k)
      any = any || std::clamp(level(Element(k)) + steps, 0L, 8L) != level(Element(k));
  if (!any)
    return true;
  return EachParagraph(from, to, error, [&](uint32_t, const Paragraph &p, uint32_t, uint32_t) {
    const long now = std::clamp(level(p.Node) + steps, 0L, 8L);
    xmlNode *pPr = ParagraphProperties(p.Node);
    if (now > 0)
      SetNumber(pPr, "lvl", now);
    else
      xmlUnsetProp(pPr, X("lvl"));
  });
}

bool SlideText::SetParagraphKind(Position from, Position to, ParagraphKind kind, std::string &error) {
  if (kind != ParagraphKind::Body && kind != ParagraphKind::Bullet && kind != ParagraphKind::Numbered) {
    error = "Text on a slide is a list item or it isn't: it has no headings";
    return false;
  }
  // Without bullets of its own, a paragraph has its placeholder's: those
  // are kept to where they're what's asked for.
  const int want = kind == ParagraphKind::Body ? 0 : kind == ParagraphKind::Bullet ? 1 : 2;
  return EachParagraph(from, to, error, [&](uint32_t k, const Paragraph &p, uint32_t, uint32_t) {
    xmlNode *pPr = ParagraphProperties(p.Node);
    DropBullets(pPr);
    const uint32_t slide = p.Slide;
    Forget(slide);
    const PPTX::LaidParagraph *laid = LaidOf(k);
    const int has = laid ? laid->Bullet : 0;
    const double margin = laid ? laid->Margin : 0;
    if (has != want) {
      if (want == 0) {
        AddBullet(pPr, New(pPr, "buNone"));
        SetNumber(pPr, "marL", 0);
        SetNumber(pPr, "indent", 0);
      } else {
        if (want == 1) {
          xmlNode *font = New(pPr, "buFont");
          xmlSetProp(font, X("typeface"), X("Arial"));
          AddBullet(pPr, font);
        }
        xmlNode *bullet = New(pPr, want == 1 ? "buChar" : "buAutoNum");
        xmlSetProp(bullet, X(want == 1 ? "char" : "type"), X(want == 1 ? "\u2022" : "arabicPeriod"));
        AddBullet(pPr, bullet);
        // Room for it, where the text has none.
        if (margin < 1) {
          SetNumber(pPr, "marL", 342900);
          SetNumber(pPr, "indent", -342900);
        }
      }
    }
    if (!pPr->properties && !pPr->children)
      Remove(pPr);
    Forget(slide);
  });
}

template <typename F>
bool SlideText::EachRun(Position from, Position to, std::string &error, F &&change) {
  return EachParagraph(from, to, error, [&](uint32_t, const Paragraph &p, uint32_t a, uint32_t b) {
    const uint32_t length = p.Length();
    b = std::min(b, length);
    const bool whole = a == 0 && b == length;
    if (a < b) {
      SplitAt(p, a);
      SplitAt(p, b);
    }
    for (const TextPiece &piece : p.Get()) {
      // An empty paragraph's empty runs say how what's typed looks.
      if (piece.From < a || piece.To > b || (piece.From == piece.To && length > 0))
        continue;
      xmlNode *n = const_cast<xmlNode *>(piece.Node);
      xmlNode *rPr = Child(n, Ns::A, "rPr");
      if (!rPr) {
        rPr = New(n, "rPr");
        if (n->children)
          xmlAddPrevSibling(n->children, rPr);
        else
          xmlAddChild(n, rPr);
      }
      change(rPr);
    }
    if (!whole)
      return;
    xmlNode *mark = Child(p.Node, Ns::A, "endParaRPr");
    if (!mark && length == 0)
      mark = xmlAddChild(p.Node, New(p.Node, "endParaRPr"));
    if (mark)
      change(mark);
  });
}

bool SlideText::SetTextFormat(Position from, Position to, const TextFormat &format, std::string &error) {
  const bool cells = !CellsBetween(from, to).empty();
  if ((!cells && !Order(from, to)) || !format.Set)
    return true;
  if (from == to && !TextOf(from.Paragraph).empty()) {
    // For what's typed here next.
    if (!m_Pending || m_Pending->At != from)
      m_Pending = Pending{from, {}};
    TextFormat &kept = m_Pending->Format;
    const uint32_t had = kept.Set;
    const TextFormat was = std::exchange(kept, format);
    kept.Set = had | format.Set;
    auto keep = [&](TextFormat::Field field, auto member) {
      if (!(format.Set & field))
        kept.*member = was.*member;
    };
    keep(TextFormat::SetBold, &TextFormat::Bold);
    keep(TextFormat::SetItalic, &TextFormat::Italic);
    keep(TextFormat::SetUnderline, &TextFormat::Underline);
    keep(TextFormat::SetStrike, &TextFormat::Strike);
    keep(TextFormat::SetScript, &TextFormat::Script);
    keep(TextFormat::SetFont, &TextFormat::Font);
    keep(TextFormat::SetSize, &TextFormat::Size);
    keep(TextFormat::SetColor, &TextFormat::Color);
    keep(TextFormat::SetHighlight, &TextFormat::Highlight);
    m_Typing = false; // What's typed is a step of its own
    return true;
  }
  const Palette theme = m_Slides.ThemeColours(SlideOf(from.Paragraph));
  return EachRun(from, to, error, [&](xmlNode *rPr) { Format(rPr, format, theme); });
}

bool SlideText::ClearFormatting(Position from, Position to, std::string &error) {
  if (CellsBetween(from, to).empty() && !Order(from, to))
    return true;
  if (from == to && !TextOf(from.Paragraph).empty()) {
    m_Pending.reset();
    return true;
  }
  // Its language and links stay.
  return EachRun(from, to, error, [&](xmlNode *rPr) {
    for (const char *name : {"b", "i", "u", "strike", "baseline", "sz", "cap", "spc", "kern", "normalizeH"})
      xmlUnsetProp(rPr, X(name));
    DropChildren(rPr, {"ln", "noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill", "effectLst",
                       "effectDag", "highlight", "uLnTx", "uLn", "uFillTx", "uFill", "latin", "ea", "cs", "sym"});
  });
}

bool SlideText::SetParagraphFormat(Position from, Position to, const DocumentCore::ParagraphFormat &format,
                                   std::string &error) {
  using DocumentCore::ParagraphFormat;
  if (!format.Set)
    return true;
  return EachParagraph(from, to, error, [&](uint32_t, const Paragraph &p, uint32_t, uint32_t) {
    xmlNode *pPr = ParagraphProperties(p.Node);
    auto space = [&](const char *name, const char *unit, long value) {
      DropChildren(pPr, {name});
      xmlNode *n = New(pPr, name);
      SetNumber(xmlNewChild(n, n->ns, X(unit), nullptr), "val", value);
      // In order: line spacing, before, after, then all the rest.
      xmlNode *after = nullptr;
      for (const char *earlier : {"lnSpc", "spcBef", "spcAft"}) {
        if (std::strcmp(earlier, name) == 0)
          break;
        if (xmlNode *e = Child(pPr, Ns::A, earlier))
          after = e;
      }
      if (after)
        xmlAddNextSibling(after, n);
      else if (pPr->children)
        xmlAddPrevSibling(pPr->children, n);
      else
        xmlAddChild(pPr, n);
    };
    auto points = [](float v) { return std::lround(std::clamp(v, 0.0f, 1584.0f) * 100); };
    if (format.Set & ParagraphFormat::SetLineSpacing)
      space("lnSpc", "spcPct", std::lround(std::clamp(format.LineSpacing, 0.1f, 100.0f) * 100000));
    if (format.Set & ParagraphFormat::SetSpaceBefore)
      space("spcBef", "spcPts", points(format.SpaceBefore));
    if (format.Set & ParagraphFormat::SetSpaceAfter)
      space("spcAft", "spcPts", points(format.SpaceAfter));
  });
}

bool SlideText::SetBold(Position from, Position to, bool bold, std::string &error) {
  TextFormat f;
  f.Set = TextFormat::SetBold;
  f.Bold = bold;
  return from == to || SetTextFormat(from, to, f, error);
}

bool SlideText::SetItalic(Position from, Position to, bool italic, std::string &error) {
  TextFormat f;
  f.Set = TextFormat::SetItalic;
  f.Italic = italic;
  return from == to || SetTextFormat(from, to, f, error);
}

} // namespace PPTXEdit
