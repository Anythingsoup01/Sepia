// Formatting, as Word writes it: run properties (w:rPr) for how text looks,
// paragraph properties (w:pPr) for spacing, indents and styles, and breaks
// in the text. Text to format is first put in runs of its own, so only it
// changes; a property is written only where the text doesn't look that way
// already.
#include "DOCXEdit/EditDocument.h"
#include "DOCXEdit/Wml.h"

#include <libxml/tree.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace DOCXEdit {

using DocumentCore::FlowBreak;
using DocumentCore::ParagraphFormat;
using DocumentCore::TextFormat;
using DocumentCore::TextScript;
using DOCX::Paragraph;
using DOCX::Source;
using DOCX::SourceKind;

static std::string Hex(uint32_t rgb) {
  char out[8];
  std::snprintf(out, sizeof(out), "%06X", rgb & 0xFFFFFF);
  return out;
}

static std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), ::tolower);
  return s;
}

static bool IsNoteMark(const xmlNode *n) {
  return Wml::Is(n, "footnoteReference") || Wml::Is(n, "endnoteReference");
}

// Word's highlighting colours: any other is shading.
static const struct {
  uint32_t Rgb;
  const char *Name;
} Highlights[] = {
    {0xFFFF00, "yellow"},    {0x00FF00, "green"},      {0x00FFFF, "cyan"},
    {0xFF00FF, "magenta"},   {0x0000FF, "blue"},       {0xFF0000, "red"},
    {0x000080, "darkBlue"},  {0x008080, "darkCyan"},   {0x008000, "darkGreen"},
    {0x800080, "darkMagenta"}, {0x800000, "darkRed"},  {0x808000, "darkYellow"},
    {0x808080, "darkGray"},  {0xC0C0C0, "lightGray"},  {0x000000, "black"},
};

// ---------------------------------------------------------------------------
// Runs

bool EditDocument::ForEachRun(TextPosition from, TextPosition to, const RunChange &change) {
  bool changed = false;
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    Paragraph &p = Para(k);
    const uint32_t a = k == from.Paragraph ? from.Offset : p.Lead;
    const uint32_t end = static_cast<uint32_t>(p.Text.size());
    const uint32_t b = k == to.Paragraph ? to.Offset : end;
    auto lookAt = [&](uint32_t at) {
      DOCX::Span found;
      for (const DOCX::Span &span : p.Spans)
        if (span.Start <= at && at < span.End)
          return span;
      if (!p.Spans.empty())
        return p.Spans.back();
      found.Font = p.MarkFont;
      found.Size = p.MarkSize;
      return found;
    };
    for (const Source &s : p.Sources) {
      if (s.End <= a || s.Start >= b)
        continue;
      if (s.Kind == SourceKind::Text && !Wml::Is(s.Node, "t"))
        continue; // An equation's text
      if (Wml::Is(s.Node, "sdt")) {
        // A page number: its runs, all, as one.
        const DOCX::Span now = lookAt(s.Start);
        std::vector<xmlNode *> runs, stack{Wml::Child(s.Node, "sdtContent")};
        while (!stack.empty()) {
          xmlNode *n = stack.back();
          stack.pop_back();
          for (xmlNode *c = n ? Wml::FirstElement(n) : nullptr; c; c = Wml::NextElement(c))
            (Wml::Is(c, "r") ? runs : stack).push_back(c);
        }
        for (xmlNode *run : runs) {
          xmlNode *props = Wml::Properties(run, true);
          if (change(run, props, now))
            changed = true;
          if (!props->children)
            Wml::Remove(props);
        }
        continue;
      }
      const DOCX::Span now = lookAt(std::max(a, s.Start));
      xmlNode *node;
      if (s.Kind == SourceKind::Text) {
        // Only the part of the w:t that's in the range.
        const std::string content = Wml::TextOf(s.Node);
        const size_t lo = std::min<size_t>(std::max(a, s.Start) - s.Start, content.size());
        const size_t hi = std::min<size_t>(std::min(b, s.End) - s.Start, content.size());
        if (lo >= hi)
          continue;
        node = s.Node;
        if (hi < content.size()) {
          xmlNode *after = xmlDocCopyNode(s.Node, s.Node->doc, 2);
          Wml::SetText(after, content.substr(hi));
          Wml::InsertAfter(after, s.Node);
        }
        if (lo > 0) {
          xmlNode *middle = xmlDocCopyNode(s.Node, s.Node->doc, 2);
          Wml::SetText(middle, content.substr(lo, hi - lo));
          Wml::InsertAfter(middle, s.Node);
          Wml::SetText(s.Node, content.substr(0, lo));
          node = middle;
        } else {
          Wml::SetText(s.Node, content.substr(0, hi));
        }
      } else {
        node = Wml::RunChildOf(s.Node, p.Element);
      }
      xmlNode *run = node->parent;
      if (!Wml::Is(run, "r"))
        continue;
      // In a run of its own.
      if (Wml::HasContentBefore(node))
        run = Wml::SplitElement(run, node);
      if (xmlNode *next = Wml::NextElement(node))
        Wml::SplitElement(run, next);
      xmlNode *props = Wml::Properties(run, true);
      if (change(run, props, now))
        changed = true;
      if (!props->children)
        Wml::Remove(props);
    }
    // All of it to its end: its mark too, which new text there starts from.
    if (a <= p.Lead && b >= end && p.Element &&
        (k + 1 >= Count() || Para(k + 1).Element != p.Element)) {
      xmlNode *pPr = Wml::Properties(p.Element, true);
      xmlNode *mark = Wml::Child(pPr, "rPr");
      if (!mark)
        mark = Wml::Property(pPr, "rPr");
      if (change(nullptr, mark, lookAt(end > 0 ? end - 1 : 0)))
        changed = true;
      if (!mark->children)
        Wml::Remove(mark);
      if (!pPr->children)
        Wml::Remove(pPr);
    }
  }
  return changed;
}

// A toggled property (w:b, w:i, w:strike): written only where the text
// isn't that way already.
static bool Toggle(xmlNode *props, const char *property, bool on, bool now) {
  if (on == now)
    return false;
  xmlNode *direct = Wml::Property(props, property);
  if (on)
    Wml::RemoveVal(direct);
  else
    Wml::SetVal(direct, "0");
  return true;
}

static void RemoveAttributes(xmlNode *n, std::initializer_list<const char *> names) {
  for (const char *name : names)
    Wml::RemoveVal(n, name);
}

bool EditDocument::ApplyFormat(xmlNode *props, const DOCX::Span &now, const TextFormat &f) {
  bool changed = false;
  if (f.Set & TextFormat::SetBold) {
    changed |= Toggle(props, "b", f.Bold, now.Bold);
    if (!f.Bold)
      Wml::RemoveProperty(props, "bCs");
  }
  if (f.Set & TextFormat::SetItalic) {
    changed |= Toggle(props, "i", f.Italic, now.Italic);
    if (!f.Italic)
      Wml::RemoveProperty(props, "iCs");
  }
  if (f.Set & TextFormat::SetStrike) {
    changed |= Toggle(props, "strike", f.Strike, now.Strike);
    if (!f.Strike && Wml::Child(props, "dstrike")) {
      Wml::RemoveProperty(props, "dstrike");
      changed = true;
    }
  }
  if ((f.Set & TextFormat::SetUnderline) &&
      f.Underline != (now.Under != DOCX::Underline::None)) {
    Wml::SetVal(Wml::Property(props, "u"), f.Underline ? "single" : "none");
    changed = true;
  }
  if (f.Set & TextFormat::SetScript) {
    const int8_t want = f.Script == TextScript::Superscript ? 1
                        : f.Script == TextScript::Subscript ? -1
                                                            : 0;
    if (want != now.VertAlign) {
      Wml::SetVal(Wml::Property(props, "vertAlign"),
                  want > 0 ? "superscript" : want < 0 ? "subscript" : "baseline");
      changed = true;
    }
  }
  if ((f.Set & TextFormat::SetFont) && !f.Font.empty() && f.Font != now.Font) {
    xmlNode *fonts = Wml::Property(props, "rFonts");
    RemoveAttributes(fonts, {"asciiTheme", "hAnsiTheme", "cstheme"});
    for (const char *which : {"ascii", "hAnsi", "cs"})
      Wml::SetVal(fonts, f.Font, which);
    changed = true;
  }
  if (f.Set & TextFormat::SetSize) {
    const long half = std::clamp(std::lround(f.Size * 2.0f), 2L, 3276L);
    if (std::lround(now.Size * 2.0f) != half) {
      Wml::SetVal(Wml::Property(props, "sz"), std::to_string(half));
      Wml::SetVal(Wml::Property(props, "szCs"), std::to_string(half));
      changed = true;
    }
  }
  if (f.Set & TextFormat::SetColor) {
    const bool same = f.Color ? !now.AutoColour && now.Colour == *f.Color : now.AutoColour;
    if (!same) {
      xmlNode *colour = Wml::Property(props, "color");
      RemoveAttributes(colour, {"themeColor", "themeTint", "themeShade"});
      Wml::SetVal(colour, f.Color ? Hex(*f.Color) : "auto");
      changed = true;
    }
  }
  if (f.Set & TextFormat::SetHighlight) {
    const int32_t want = f.Highlight ? static_cast<int32_t>(*f.Highlight & 0xFFFFFF) : -1;
    if (want != now.Background) {
      Wml::RemoveProperty(props, "highlight");
      Wml::RemoveProperty(props, "shd");
      if (want >= 0) {
        const char *name = nullptr;
        for (const auto &h : Highlights)
          if (h.Rgb == static_cast<uint32_t>(want))
            name = h.Name;
        if (name) {
          Wml::SetVal(Wml::Property(props, "highlight"), name);
        } else {
          xmlNode *shd = Wml::Property(props, "shd");
          Wml::SetVal(shd, "clear");
          Wml::SetVal(shd, "auto", "color");
          Wml::SetVal(shd, Hex(static_cast<uint32_t>(want)), "fill");
        }
      }
      changed = true;
    }
  }
  return changed;
}

bool EditDocument::SetTextFormat(TextPosition from, TextPosition to, const TextFormat &format,
                                 std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  if (from == to) {
    // Nothing selected: kept for what's typed here next, with what was
    // chosen before for the same place.
    if (m_Pending && m_Pending->At == from) {
      TextFormat &kept = m_Pending->Format;
      const TextFormat &f = format;
      kept.Set |= f.Set;
      if (f.Set & TextFormat::SetBold) kept.Bold = f.Bold;
      if (f.Set & TextFormat::SetItalic) kept.Italic = f.Italic;
      if (f.Set & TextFormat::SetUnderline) kept.Underline = f.Underline;
      if (f.Set & TextFormat::SetStrike) kept.Strike = f.Strike;
      if (f.Set & TextFormat::SetScript) kept.Script = f.Script;
      if (f.Set & TextFormat::SetFont) kept.Font = f.Font;
      if (f.Set & TextFormat::SetSize) kept.Size = f.Size;
      if (f.Set & TextFormat::SetColor) kept.Color = f.Color;
      if (f.Set & TextFormat::SetHighlight) kept.Highlight = f.Highlight;
    } else {
      m_Pending = Pending{from, format};
    }
    m_Typing = false; // What's typed with it is a step of its own
    return true;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  const bool changed = ForEachRun(from, to, [&](xmlNode *, xmlNode *props, const DOCX::Span &now) {
    return ApplyFormat(props, now, format);
  });
  if (!changed) {
    Abandon(newStep);
    return true;
  }
  Commit(newStep);
  return true;
}

bool EditDocument::ClearFormatting(TextPosition from, TextPosition to, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  if (from == to) {
    m_Pending.reset();
    return true;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  const bool changed = ForEachRun(from, to, [&](xmlNode *run, xmlNode *props, const DOCX::Span &) {
    // A note's mark keeps its look: it's what makes it a mark.
    if (run)
      for (xmlNode *c = run->children; c; c = c->next)
        if (IsNoteMark(c))
          return false;
    bool any = false;
    for (xmlNode *c = props->children; c;) {
      xmlNode *next = c->next;
      // Change tracking stays.
      if (c->type == XML_ELEMENT_NODE && !Wml::Is(c, "ins") && !Wml::Is(c, "del") &&
          !Wml::Is(c, "moveFrom") && !Wml::Is(c, "moveTo") && !Wml::Is(c, "rPrChange")) {
        Wml::Remove(c);
        any = true;
      }
      c = next;
    }
    return any;
  });
  if (!changed) {
    Abandon(newStep);
    return true;
  }
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Paragraphs

std::string EditDocument::DisplayName(const std::string &name) {
  if (name.empty())
    return name;
  // Word's own styles are named in lower case, and shown capitalised.
  if (name.rfind("toc ", 0) == 0)
    return "TOC" + name.substr(3);
  std::string out = name;
  out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
  return out;
}

std::vector<std::string> EditDocument::ParagraphStyles() {
  xmlDoc *doc = Doc(m_Package.Related(MainPart(), "styles"));
  if (!doc)
    return {};
  struct Entry {
    bool Quick;
    int Priority;
    std::string Name;
  };
  std::vector<Entry> entries;
  for (xmlNode *s = Wml::FirstElement(xmlDocGetRootElement(doc)); s; s = Wml::NextElement(s)) {
    if (!Wml::Is(s, "style") || Wml::Val(s, "type") != "paragraph")
      continue;
    auto on = [&](const char *name) {
      xmlNode *c = Wml::Child(s, name);
      const std::string v = Wml::Val(c);
      return c && v != "0" && v != "false" && v != "off";
    };
    if (on("hidden") || on("semiHidden"))
      continue;
    const std::string name = DisplayName(Wml::Val(Wml::Child(s, "name")));
    if (name.empty())
      continue;
    // The default ("Normal") comes first, as in Word, whatever it says.
    const std::string d = Wml::Val(s, "default");
    const bool isDefault = d == "1" || d == "true" || d == "on";
    const std::string priority = Wml::Val(Wml::Child(s, "uiPriority"));
    entries.push_back({on("qFormat") || isDefault,
                       isDefault ? -1 : priority.empty() ? 99 : std::atoi(priority.c_str()),
                       name});
  }
  // Word's gallery first (its quick styles, by priority), then the rest.
  std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    if (a.Quick != b.Quick)
      return a.Quick;
    if (a.Priority != b.Priority)
      return a.Priority < b.Priority;
    return a.Name < b.Name;
  });
  std::vector<std::string> out;
  for (const Entry &e : entries)
    if (std::find(out.begin(), out.end(), e.Name) == out.end())
      out.push_back(e.Name);
  return out;
}

bool EditDocument::SetParagraphStyle(TextPosition from, TextPosition to, const std::string &style,
                                     std::string &error) {
  const std::vector<xmlNode *> elements = ElementsIn(from, to);
  if (elements.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  xmlDoc *doc = Doc(m_Package.Related(MainPart(), "styles"));
  std::string id;
  const std::string want = Lower(style);
  for (xmlNode *s = doc ? Wml::FirstElement(xmlDocGetRootElement(doc)) : nullptr; s;
       s = Wml::NextElement(s))
    if (Wml::Is(s, "style") && Wml::Val(s, "type") == "paragraph" &&
        Lower(Wml::Val(Wml::Child(s, "name"))) == want) {
      id = Wml::Val(s, "styleId");
      break;
    }
  if (id.empty()) {
    error = "The document has no style called \"" + style + "\"";
    return false;
  }
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  m_Changed.insert(elements.begin(), elements.end());
  // Its default ("Normal") is what a paragraph naming none has.
  const bool normal = id == DefaultParagraphStyle();
  for (xmlNode *e : elements) {
    xmlNode *props = Wml::Properties(e, !normal);
    if (!props)
      continue;
    if (normal)
      Wml::RemoveProperty(props, "pStyle");
    else
      Wml::SetVal(Wml::Property(props, "pStyle"), id);
  }
  Commit(newStep);
  return true;
}

bool EditDocument::SetParagraphFormat(TextPosition from, TextPosition to,
                                      const ParagraphFormat &format, std::string &error) {
  const std::vector<xmlNode *> elements = ElementsIn(from, to);
  if (elements.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  if (!format.Set)
    return true;
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  m_Changed.insert(elements.begin(), elements.end());
  auto twips = [](float points) { return std::to_string(std::max(0L, std::lround(points * 20.0f))); };
  for (xmlNode *e : elements) {
    xmlNode *spacing = Wml::Property(Wml::Properties(e, true), "spacing");
    if (format.Set & ParagraphFormat::SetLineSpacing) {
      const long line = std::clamp(std::lround(format.LineSpacing * 240.0f), 24L, 31680L);
      Wml::SetVal(spacing, std::to_string(line), "line");
      Wml::SetVal(spacing, "auto", "lineRule");
    }
    if (format.Set & ParagraphFormat::SetSpaceBefore) {
      RemoveAttributes(spacing, {"beforeAutospacing", "beforeLines"});
      Wml::SetVal(spacing, twips(format.SpaceBefore), "before");
    }
    if (format.Set & ParagraphFormat::SetSpaceAfter) {
      RemoveAttributes(spacing, {"afterAutospacing", "afterLines"});
      Wml::SetVal(spacing, twips(format.SpaceAfter), "after");
    }
  }
  Commit(newStep);
  return true;
}

bool EditDocument::ChangeIndent(TextPosition from, TextPosition to, int steps,
                                std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  Order(from, to);
  if (steps == 0)
    return true;
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  bool changed = false;
  std::vector<xmlNode *> done;
  for (uint32_t k = from.Paragraph; k <= to.Paragraph; ++k) {
    Paragraph &p = Para(k);
    xmlNode *e = p.Element;
    if (!e || std::find(done.begin(), done.end(), e) != done.end())
      continue;
    done.push_back(e);
    xmlNode *props = Wml::Properties(e, true);
    if (p.Lead > 0) {
      // A list item: a level deeper, or back up. Its list may be its
      // style's; the level set here goes with it.
      xmlNode *numPr = Wml::Property(props, "numPr");
      xmlNode *ilvl = Wml::Child(numPr, "ilvl");
      const int level = ilvl ? std::atoi(Wml::Val(ilvl).c_str()) : 0;
      const int next = std::clamp(level + steps, 0, 8);
      if (next != level || !ilvl) {
        if (!ilvl) {
          ilvl = Wml::New(numPr, "ilvl");
          if (numPr->children)
            Wml::InsertBefore(ilvl, numPr->children);
          else
            Wml::Append(ilvl, numPr);
        }
        Wml::SetVal(ilvl, std::to_string(next));
        changed = changed || next != level;
      }
    } else {
      // Half an inch at a time, as Word's buttons do.
      xmlNode *ind = Wml::Property(props, "ind");
      const char *side = Wml::Val(ind, "start").empty() ? "left" : "start";
      const long now = std::lround(p.Left * 20.0f);
      long next = (now / 720 + steps) * 720;
      if (steps < 0 && now % 720 != 0)
        next = (now / 720 + steps + 1) * 720;
      next = std::max(0L, next);
      if (next != now) {
        Wml::SetVal(ind, std::to_string(next), side);
        changed = true;
      } else if (!ind->properties) {
        Wml::Remove(ind);
      }
    }
    if (!props->children)
      Wml::Remove(props);
    m_Changed.insert(e);
  }
  if (!changed) {
    Abandon(newStep);
    return true;
  }
  Commit(newStep);
  return true;
}

// ---------------------------------------------------------------------------
// Breaks

bool EditDocument::InsertBreak(TextPosition from, TextPosition to, FlowBreak what,
                               TextPosition &caret, std::string &error) {
  if (m_Editable.empty()) {
    error = "This document has no text to edit";
    return false;
  }
  if (what == FlowBreak::SectionNextPage || what == FlowBreak::SectionContinuous)
    return InsertSectionBreak(from, to, what == FlowBreak::SectionContinuous, caret, error);
  Order(from, to);
  caret = from;
  bool newStep = false;
  Begin(false, newStep);
  TouchFor(from, to);
  for (xmlNode *e : ElementsIn(from, to))
    m_Changed.insert(e);
  // Put in as text, where text would go, then made a break.
  Paragraph &p = Para(to.Paragraph);
  InsertAt(p, to.Offset, Wml::Marker());
  xmlNode *br = Wml::New(p.Element, "br");
  if (what == FlowBreak::Page)
    Wml::SetVal(br, "page", "type");
  if (!Wml::ReplaceMarker(p.Element, br)) {
    xmlFreeNode(br);
    Abandon(newStep);
    error = "A break can't go there";
    return false;
  }
  DeleteRange(from, to);
  Commit(newStep);
  // A line break is a character of the paragraph; a page break starts the
  // paragraph's next piece.
  if (what == FlowBreak::Line)
    caret = Clamp({from.Paragraph, from.Offset + 3});
  else
    caret = Clamp({from.Paragraph + 1, 0});
  return true;
}

} // namespace DOCXEdit
