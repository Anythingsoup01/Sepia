#include "EPUB/Content.h"
#include "EPUB/Css.h"

#include <glib.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace EPUB {

namespace {

enum class Display : uint8_t { Inline, Block, ListItem, None };
enum class Transform : uint8_t { None, Upper, Lower };

// What children inherit.
struct Style {
  float Scale = 1.0f;
  Family Face = Family::Serif;
  bool Bold = false, Italic = false, Underline = false, Strike = false;
  bool SmallCaps = false, Link = false, Pre = false;
  int8_t Shift = 0;
  Align TextAlign = Align::Start;
  float Indent = 0; // Points
  Transform Case = Transform::None;
  std::string ListType; // For list items: disc, decimal, ...
};

// What applies to one element only.
struct Box {
  Display Kind = Display::Inline;
  float Top = 0, Bottom = 0, Left = 0, Right = 0; // Points
  bool BreakBefore = false, BreakAfter = false;
  std::optional<float> Width; // Points; negative is a fraction of the width
};

std::string Lower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::vector<std::string> Words(const std::string &s) {
  std::vector<std::string> out;
  std::string word;
  for (char c : s + " ") {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!word.empty())
        out.push_back(word);
      word.clear();
    } else {
      word += c;
    }
  }
  return out;
}

// A CSS length in points. em is the element's text size, width the page's
// content width (for percentages).
std::optional<float> Length(const std::string &value, float em, float width) {
  const std::string v = Lower(value);
  if (v == "0" || v == "auto")
    return 0.0f;
  char *end = nullptr;
  const float n = std::strtof(v.c_str(), &end);
  if (end == v.c_str())
    return std::nullopt;
  const std::string unit(end);
  if (unit == "em" || unit.empty())
    return n * em;
  if (unit == "rem")
    return n * em; // Close enough: books rarely nest rem in em
  if (unit == "ex" || unit == "ch")
    return n * em * 0.5f;
  if (unit == "%")
    return n / 100.0f * width;
  if (unit == "px")
    return n * 0.75f;
  if (unit == "pt")
    return n;
  if (unit == "pc")
    return n * 12.0f;
  if (unit == "in")
    return n * 72.0f;
  if (unit == "cm")
    return n * 72.0f / 2.54f;
  if (unit == "mm")
    return n * 72.0f / 25.4f;
  if (unit == "vw" || unit == "vh")
    return n / 100.0f * width;
  return std::nullopt;
}

// The text size font-size asks for, as a fraction of the book's text size.
// Browsers' 16px (12pt) is the book's size.
std::optional<float> FontScale(const std::string &value, float parent) {
  static const std::map<std::string, float> keywords = {
      {"xx-small", 0.6f}, {"x-small", 0.75f}, {"small", 0.89f},
      {"medium", 1.0f},   {"large", 1.2f},    {"x-large", 1.5f},
      {"xx-large", 2.0f}, {"xxx-large", 3.0f}};
  const std::string v = Lower(value);
  if (auto it = keywords.find(v); it != keywords.end())
    return it->second;
  if (v == "smaller")
    return parent / 1.2f;
  if (v == "larger")
    return parent * 1.2f;
  char *end = nullptr;
  const float n = std::strtof(v.c_str(), &end);
  if (end == v.c_str() || n <= 0)
    return std::nullopt;
  const std::string unit(end);
  float scale;
  if (unit == "em" || unit == "rem")
    scale = n * parent;
  else if (unit == "%")
    scale = n / 100.0f * parent;
  else if (unit == "px")
    scale = n / 16.0f;
  else if (unit == "pt")
    scale = n / 12.0f;
  else
    return std::nullopt;
  // Text a book makes tiny or huge is kept readable.
  return std::clamp(scale, 0.5f, 4.0f);
}

std::string Roman(int n, bool upper) {
  static const std::pair<int, const char *> digits[] = {
      {1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
      {90, "xc"},  {50, "l"},   {40, "xl"}, {10, "x"},   {9, "ix"},
      {5, "v"},    {4, "iv"},   {1, "i"}};
  std::string out;
  for (auto [value, text] : digits)
    while (n >= value && n < 4000) {
      out += text;
      n -= value;
    }
  if (upper)
    for (char &c : out)
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

std::string Marker(const std::string &type, int n) {
  if (type == "none")
    return {};
  if (type == "circle")
    return "\u25E6";
  if (type == "square")
    return "\u25AA";
  if (type == "disc")
    return "\u2022";
  if (type == "lower-alpha" || type == "lower-latin")
    return n >= 1 && n <= 26 ? std::string(1, char('a' + n - 1)) + "." : std::to_string(n) + ".";
  if (type == "upper-alpha" || type == "upper-latin")
    return n >= 1 && n <= 26 ? std::string(1, char('A' + n - 1)) + "." : std::to_string(n) + ".";
  if (type == "lower-roman")
    return Roman(n, false) + ".";
  if (type == "upper-roman")
    return Roman(n, true) + ".";
  return std::to_string(n) + ".";
}

bool IsBlockTag(const std::string &tag) {
  static const char *tags[] = {
      "p",       "div",     "h1",       "h2",      "h3",     "h4",
      "h5",      "h6",      "blockquote", "ul",    "ol",     "dl",
      "dt",      "dd",      "pre",      "section", "article", "header",
      "footer",  "nav",     "aside",    "figure",  "figcaption", "table",
      "tr",      "body",    "html",     "center",  "address", "main",
      "caption", "tbody",   "thead",    "tfoot",   "hgroup", "details",
      "summary", "fieldset", "legend",  "form"};
  return std::find(std::begin(tags), std::end(tags), tag) != std::end(tags);
}

class Reader {
public:
  Reader(const Book &book, const std::string &path, const Metrics &metrics,
         bool editing, FileReader readFile)
      : m_Book(book), m_Path(path), m_Metrics(metrics), m_Editing(editing),
        m_ReadFile(std::move(readFile)) {}

  Chapter Read(const xmlNode *root) {
    m_Chapter.Path = m_Path;
    // Stylesheets first, from <head>.
    for (const xmlNode *c = root ? root->children : nullptr; c; c = c->next)
      if (IsElement(c, "head"))
        ReadHead(c);
    Style style;
    Walk(root, style, 0, 0, 0);
    Flush();
    // Ids at the very end still go somewhere: the last block.
    if (!m_Chapter.Blocks.empty())
      for (const std::string &id : m_PendingIds)
        m_Chapter.Blocks.back().Anchors.push_back(
            {static_cast<uint32_t>(m_Chapter.Blocks.back().Text.size()), id});
    return std::move(m_Chapter);
  }

private:
  void ReadHead(const xmlNode *head) {
    for (const xmlNode *c = head->children; c; c = c->next) {
      if (IsElement(c, "link") &&
          Lower(Attribute(c, "rel")).find("stylesheet") != std::string::npos) {
        const std::string path = ResolvePath(m_Path, Attribute(c, "href"));
        if (auto css = m_ReadFile(path))
          m_Sheets.push_back(ParseStyleSheet(*css));
      } else if (IsElement(c, "style")) {
        m_Sheets.push_back(ParseStyleSheet(TextOf(c)));
      }
    }
  }

  float Em(const Style &s) const { return m_Metrics.TextSize * s.Scale; }

  // The element's style: the defaults for its tag, then the book's CSS,
  // then its style attribute.
  void Compute(const xmlNode *node, const std::string &tag, Style &style,
               Box &box) {
    // Inline things that last only for this element.
    style.Link = style.Link; // Inherited
    if (IsBlockTag(tag))
      box.Kind = Display::Block;
    if (tag == "li")
      box.Kind = Display::ListItem;

    auto margins = [&](float top, float bottom) {
      box.Top = top * Em(style), box.Bottom = bottom * Em(style);
    };
    if (tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6') {
      static const float scale[] = {2.0f, 1.5f, 1.17f, 1.0f, 0.83f, 0.67f};
      static const float space[] = {0.67f, 0.83f, 1.0f, 1.33f, 1.67f, 2.33f};
      style.Scale *= scale[tag[1] - '1'];
      style.Bold = true;
      margins(space[tag[1] - '1'], space[tag[1] - '1']);
    } else if (tag == "p" || tag == "dl" || tag == "pre") {
      margins(1, 1);
    } else if (tag == "ul" || tag == "ol") {
      margins(1, 1);
      box.Left = 30.0f;
      style.ListType = tag == "ul" ? "disc" : "decimal";
      if (!m_Lists.empty() && tag == "ul")
        style.ListType = m_Lists.size() == 1 ? "circle" : "square";
    } else if (tag == "blockquote" || tag == "figure") {
      margins(1, 1);
      box.Left = box.Right = 2.0f * Em(style);
    } else if (tag == "dd") {
      box.Left = 2.0f * Em(style);
    } else if (tag == "b" || tag == "strong" || tag == "th") {
      style.Bold = true;
    } else if (tag == "i" || tag == "em" || tag == "cite" || tag == "dfn" ||
               tag == "var" || tag == "address") {
      style.Italic = true;
    } else if (tag == "u" || tag == "ins") {
      style.Underline = true;
    } else if (tag == "s" || tag == "strike" || tag == "del") {
      style.Strike = true;
    } else if (tag == "code" || tag == "kbd" || tag == "samp" || tag == "tt") {
      style.Face = Family::Mono;
    } else if (tag == "small") {
      style.Scale *= 0.83f;
    } else if (tag == "big") {
      style.Scale *= 1.2f;
    } else if (tag == "sup" || tag == "sub") {
      style.Scale *= 0.75f;
      style.Shift = tag == "sup" ? 1 : -1;
    } else if (tag == "center") {
      style.TextAlign = Align::Center;
    } else if (tag == "a" && !Attribute(node, "href").empty()) {
      style.Link = true;
    }
    if (tag == "pre") {
      style.Pre = true;
      style.Face = Family::Mono;
    }
    if (tag == "th")
      style.TextAlign = Align::Center;

    // The book's own.
    ElementInfo &info = m_Chain.back();
    std::vector<const Declaration *> declarations;
    for (const StyleSheet &sheet : m_Sheets)
      for (const Rule &rule : sheet.Rules)
        for (const Selector &selector : rule.Selectors)
          if (Matches(selector, m_Chain)) {
            for (const Declaration &d : rule.Declarations)
              declarations.push_back(&d);
            break;
          }
    (void)info;
    std::vector<Declaration> inline_ = ParseDeclarations(Attribute(node, "style"));
    for (const Declaration &d : inline_)
      declarations.push_back(&d);
    // font-size first: em in the others means the element's own size.
    for (const Declaration *d : declarations)
      if (d->Property == "font-size")
        if (auto scale = FontScale(d->Value, style.Scale))
          style.Scale = *scale;
    for (const Declaration *d : declarations)
      Apply(*d, style, box);
  }

  void Apply(const Declaration &d, Style &style, Box &box) {
    const std::string &p = d.Property;
    const std::string v = Lower(d.Value);
    const float em = Em(style), width = m_Metrics.ContentWidth;
    auto length = [&](const std::string &value) {
      return Length(value, em, width);
    };
    if (p == "display") {
      if (v == "none")
        box.Kind = Display::None;
      else if (v == "list-item")
        box.Kind = Display::ListItem;
      else if (v == "inline" || v == "inline-block")
        box.Kind = Display::Inline;
      else if (v.find("block") != std::string::npos || v.find("table") == 0 ||
               v == "flex" || v == "grid")
        box.Kind = Display::Block;
    } else if (p == "font-weight") {
      const int n = std::atoi(v.c_str());
      style.Bold = v == "bold" || v == "bolder" || n >= 600;
    } else if (p == "font-style") {
      style.Italic = v == "italic" || v == "oblique";
    } else if (p == "font-variant" || p == "font-variant-caps") {
      style.SmallCaps = v.find("small-caps") != std::string::npos;
    } else if (p == "font-family") {
      if (v.find("mono") != std::string::npos || v.find("courier") != std::string::npos)
        style.Face = Family::Mono;
      else if (v.find("sans") != std::string::npos ||
               v.find("helvetica") != std::string::npos ||
               v.find("arial") != std::string::npos)
        style.Face = Family::Sans;
      else if (v.find("serif") != std::string::npos)
        style.Face = Family::Serif;
    } else if (p == "font") {
      // The shorthand: only what's easy to see in it.
      for (const std::string &word : Words(v)) {
        if (word == "bold")
          style.Bold = true;
        else if (word == "italic")
          style.Italic = true;
        else if (word == "monospace")
          style.Face = Family::Mono;
        else if (word == "sans-serif")
          style.Face = Family::Sans;
      }
    } else if (p == "text-decoration" || p == "text-decoration-line") {
      style.Underline = v.find("underline") != std::string::npos;
      style.Strike = v.find("line-through") != std::string::npos;
    } else if (p == "text-transform") {
      style.Case = v == "uppercase"   ? Transform::Upper
                   : v == "lowercase" ? Transform::Lower
                                      : Transform::None;
    } else if (p == "vertical-align") {
      style.Shift = v == "super" ? 1 : v == "sub" ? -1 : v == "baseline" ? 0 : style.Shift;
    } else if (p == "text-align") {
      style.TextAlign = v == "center"                   ? Align::Center
                        : (v == "right" || v == "end")  ? Align::End
                        : v == "justify"                ? Align::Justify
                                                        : Align::Start;
    } else if (p == "text-indent") {
      if (auto n = length(d.Value))
        style.Indent = std::clamp(*n, -width / 2, width / 2);
    } else if (p == "white-space") {
      style.Pre = v.rfind("pre", 0) == 0 || v == "break-spaces";
    } else if (p == "list-style-type" || p == "list-style") {
      for (const std::string &word : Words(v))
        if (word != "inside" && word != "outside")
          style.ListType = word;
    } else if (p == "margin" || p == "padding") {
      // 1 to 4 values: top, right, bottom, left.
      std::vector<float> values;
      for (const std::string &word : Words(d.Value))
        values.push_back(length(word).value_or(0.0f));
      if (values.empty())
        return;
      const float top = values[0];
      const float right = values.size() > 1 ? values[1] : top;
      const float bottom = values.size() > 2 ? values[2] : top;
      const float left = values.size() > 3 ? values[3] : right;
      if (p == "margin")
        box.Top = top, box.Bottom = bottom, box.Left = left, box.Right = right;
      else
        box.Top += top, box.Bottom += bottom, box.Left += left, box.Right += right;
    } else if (p == "margin-top" || p == "padding-top") {
      box.Top = (p[0] == 'p' ? box.Top : 0) + length(d.Value).value_or(0.0f);
    } else if (p == "margin-bottom" || p == "padding-bottom") {
      box.Bottom = (p[0] == 'p' ? box.Bottom : 0) + length(d.Value).value_or(0.0f);
    } else if (p == "margin-left" || p == "padding-left" ||
               p == "margin-inline-start" || p == "padding-inline-start") {
      box.Left = (p[0] == 'p' ? box.Left : 0) + length(d.Value).value_or(0.0f);
    } else if (p == "margin-right" || p == "padding-right" ||
               p == "margin-inline-end" || p == "padding-inline-end") {
      box.Right = (p[0] == 'p' ? box.Right : 0) + length(d.Value).value_or(0.0f);
    } else if (p == "page-break-before" || p == "break-before") {
      box.BreakBefore = v == "always" || v == "page" || v == "left" || v == "right";
    } else if (p == "page-break-after" || p == "break-after") {
      box.BreakAfter = v == "always" || v == "page" || v == "left" || v == "right";
    } else if (p == "width" || p == "max-width") {
      if (v.find('%') != std::string::npos) {
        const float fraction = std::strtof(v.c_str(), nullptr) / 100.0f;
        if (fraction > 0 && (p == "width" || !box.Width || *box.Width < -fraction))
          box.Width = -std::min(fraction, 1.0f);
      } else if (auto n = length(d.Value); n && *n > 0 && p == "width") {
        box.Width = *n;
      }
    }
  }

  // ---- Building blocks

  struct Context {
    Style Base;
    float Left = 0, Right = 0;
    bool Heading = false;
    xmlNode *Element = nullptr;     // The block element text goes in
    const xmlNode *Child = nullptr; // Which of its children is being read
  };

  void Start() {
    if (m_Open)
      return;
    m_Open = true;
    m_Current = Block();
    m_Current.Scale = m_Context.Base.Scale;
    m_Current.TextAlign = m_Context.Base.TextAlign;
    m_Current.Indent = m_Context.Base.Indent;
    m_Current.Left = m_Context.Left;
    m_Current.Right = m_Context.Right;
    m_Current.KeepWithNext = m_Context.Heading;
    m_Current.From.Element = m_Context.Element;
    m_Current.From.First = const_cast<xmlNode *>(m_Context.Child);
    m_Current.From.Last = m_Current.From.First;
    TakeSpace(m_Current);
    ++m_Serial;
    for (const std::string &id : m_PendingIds)
      m_Current.Anchors.push_back({0, id});
    m_PendingIds.clear();
    if (!m_Marker.empty()) {
      // A list item's marker, hanging to the left of its text.
      const float tab = std::max(1.6f * Em(m_Context.Base),
                                 0.62f * Em(m_Context.Base) *
                                     (g_utf8_strlen(m_Marker.c_str(), -1) + 1));
      // Its first line starts a tab's width to the left; the marker is
      // against the text, as browsers put it.
      m_Current.Tab = tab;
      m_Current.Indent = -tab;
      Style plain = m_Context.Base;
      plain.Link = plain.Underline = plain.Strike = false;
      plain.Shift = 0;
      AppendRaw("\t" + m_Marker + "\t", plain, nullptr);
      m_Current.Lead = static_cast<uint32_t>(m_Current.Text.size());
      m_Marker.clear();
    }
  }

  void TakeSpace(Block &block) {
    block.SpaceBefore = m_Space;
    block.BreakBefore = m_Break;
    m_Space = 0;
    m_Break = false;
  }

  void AppendRaw(const std::string &text, const Style &s, const xmlNode *node) {
    const uint32_t start = static_cast<uint32_t>(m_Current.Text.size());
    m_Current.Text += text;
    const uint32_t end = static_cast<uint32_t>(m_Current.Text.size());
    m_Current.Pieces.push_back({start, end, const_cast<xmlNode *>(node)});
    if (m_Context.Child)
      m_Current.From.Last = const_cast<xmlNode *>(m_Context.Child);
    Span span;
    span.Start = start, span.End = end;
    span.Scale = s.Scale, span.Face = s.Face, span.Bold = s.Bold;
    span.Italic = s.Italic, span.Underline = s.Underline, span.Strike = s.Strike;
    span.SmallCaps = s.SmallCaps, span.Link = s.Link, span.Shift = s.Shift;
    if (!m_Current.Spans.empty()) {
      Span &last = m_Current.Spans.back();
      if (last.End == start && last.Scale == span.Scale && last.Face == span.Face &&
          last.Bold == span.Bold && last.Italic == span.Italic &&
          last.Underline == span.Underline && last.Strike == span.Strike &&
          last.SmallCaps == span.SmallCaps && last.Link == span.Link &&
          last.Shift == span.Shift) {
        last.End = end;
        return;
      }
    }
    m_Current.Spans.push_back(span);
  }

  void Text(const std::string &raw, const Style &s, const xmlNode *node) {
    std::string text;
    if (s.Pre) {
      for (size_t i = 0; i < raw.size(); ++i)
        if (raw[i] != '\r')
          text += raw[i];
    } else {
      // White space collapsed to single spaces, none at a line's start.
      bool space = false;
      const std::string &current = m_Current.Text;
      bool atStart = !m_Open || current.empty() || current.back() == ' ' ||
                     current.back() == '\n' || current.back() == '\t';
      for (char c : raw) {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f') {
          space = true;
        } else {
          if (space && !atStart)
            text += ' ';
          space = false;
          atStart = false;
          text += c;
        }
      }
      if (space && !atStart)
        text += ' ';
    }
    if (text.empty())
      return;
    if (s.Case != Transform::None) {
      gchar *changed = s.Case == Transform::Upper
                           ? g_utf8_strup(text.c_str(), -1)
                           : g_utf8_strdown(text.c_str(), -1);
      text = changed;
      g_free(changed);
    }
    Start();
    AppendRaw(text, s, node);
  }

  // A line break. To Pango it starts a paragraph, so the line before it
  // isn't spread out when the text is justified; each line after one takes
  // the first line's indent, which is what poems' hanging indents want.
  void LineBreak(const Style &s, const xmlNode *br) {
    Start();
    AppendRaw("\n", s, br);
  }

  void Flush() {
    if (!m_Open)
      return;
    m_Open = false;
    Block &b = m_Current;
    // Trailing spaces and line breaks off. While editing, whether there was
    // a space at the end is kept (one just typed, perhaps), but not in the
    // text: it must be laid out as it is when it's read.
    size_t breaks = 0;
    bool space = false;
    while (!b.Text.empty() && (b.Text.back() == ' ' || b.Text.back() == '\n')) {
      breaks += b.Text.back() == '\n';
      space = space || (b.Text.back() == ' ' && breaks == 0);
      b.Text.pop_back();
    }
    b.Trailing = m_Editing && space ? 1 : 0;
    const size_t end = b.Text.size();
    const uint32_t size = static_cast<uint32_t>(end);
    auto clamp = [&](uint32_t &x) { x = std::min(x, size); };
    for (Span &span : b.Spans)
      clamp(span.Start), clamp(span.End);
    std::erase_if(b.Spans, [](const Span &s) { return s.Start >= s.End; });
    for (Link &link : b.Links)
      clamp(link.Start), clamp(link.End);
    std::erase_if(b.Links, [](const Link &l) { return l.Start >= l.End; });
    for (Anchor &anchor : b.Anchors)
      clamp(anchor.At);
    for (TextPiece &piece : b.Pieces)
      clamp(piece.Start), clamp(piece.End);
    std::erase_if(b.Pieces, [](const TextPiece &p) { return p.Start >= p.End; });
    // Only a marker, or nothing: not a block, but its space and ids stay.
    // A paragraph of nothing but line breaks is a blank line, as a browser
    // shows it (and as a word processor makes an empty paragraph).
    const bool empty = b.Text.empty() || (b.Tab > 0 && b.Text.back() == '\t');
    const bool blankLine = b.Text.empty() && breaks > 0 && b.Kind == BlockKind::Text;
    if (blankLine) {
      m_Space = static_cast<float>(breaks - 1) * Em(m_Context.Base) * 1.2f;
      b.Pieces.clear();
      b.Spans.clear();
      m_Chapter.Blocks.push_back(std::move(b));
      return;
    }
    if (empty) {
      m_Space = std::max(m_Space, b.SpaceBefore) +
                static_cast<float>(breaks) * Em(m_Context.Base) * 1.2f;
      m_Break = m_Break || b.BreakBefore;
      for (const Anchor &anchor : b.Anchors)
        m_PendingIds.push_back(anchor.Id);
      return;
    }
    m_Chapter.Blocks.push_back(std::move(b));
  }

  void AddPicture(const std::string &href, const Box &box, const Style &style,
                  const std::string &id, const xmlNode *element) {
    const std::string path = ResolvePath(m_Path, href);
    auto bytes = m_ReadFile(path);
    uint32_t w = 0, h = 0;
    if (!bytes || !PictureSize(*bytes, w, h))
      return;
    // A small picture in a line of text (an icon, a drop cap) stays in the
    // line's place as a block of its own: pictures can't share lines here.
    Flush();
    Block block;
    block.Kind = BlockKind::Image;
    block.Image = path;
    block.ImageWidth = w, block.ImageHeight = h;
    block.Width = box.Width.value_or(0.0f);
    block.Left = m_Context.Left, block.Right = m_Context.Right;
    // Centred, unless it's asked to be at a side.
    block.TextAlign = style.TextAlign == Align::End ? Align::End : Align::Center;
    TakeSpace(block);
    for (const std::string &pending : m_PendingIds)
      block.Anchors.push_back({0, pending});
    m_PendingIds.clear();
    if (!id.empty())
      block.Anchors.push_back({0, id});
    block.From.Element = const_cast<xmlNode *>(element);
    block.From.Whole = true;
    m_Chapter.Blocks.push_back(std::move(block));
  }

  // ---- Walking the tree

  void Walk(const xmlNode *node, const Style &inherited, float left, float right,
            int depth) {
    if (depth > 200)
      return;
    for (const xmlNode *n = node; n; n = n->next) {
      if (n->parent && n->parent == m_Context.Element)
        m_Context.Child = n;
      if (n->type == XML_TEXT_NODE || n->type == XML_CDATA_SECTION_NODE) {
        if (n->content)
          Text(reinterpret_cast<const char *>(n->content), inherited, n);
        continue;
      }
      if (n->type != XML_ELEMENT_NODE)
        continue;
      Element(n, inherited, left, right, depth);
    }
  }

  void Element(const xmlNode *n, const Style &inherited, float left, float right,
               int depth) {
    const std::string tag = Lower(reinterpret_cast<const char *>(n->name));
    if (tag == "head" || tag == "script" || tag == "style" || tag == "title" ||
        tag == "noscript" || tag == "template" || tag == "audio" || tag == "video" ||
        tag == "object" || tag == "iframe" || tag == "rt" || tag == "rp")
      return;
    if (xmlHasProp(n, reinterpret_cast<const xmlChar *>("hidden")))
      return;

    ElementInfo info;
    info.Tag = tag;
    info.Classes = Words(Attribute(n, "class"));
    info.Id = Attribute(n, "id");
    m_Chain.push_back(info);
    struct Pop {
      std::vector<ElementInfo> &Chain;
      ~Pop() { Chain.pop_back(); }
    } pop{m_Chain};

    Style style = inherited;
    style.Indent = inherited.Indent;
    Box box;
    Compute(n, tag, style, box);
    if (box.Kind == Display::None)
      return;
    std::string id = info.Id;
    if (id.empty() && tag == "a")
      id = Attribute(n, "name");

    if (tag == "img" || tag == "image") {
      std::string href = Attribute(n, tag == "img" ? "src" : "href");
      // An HTML width attribute: pixels, or a percentage.
      if (const std::string w = Attribute(n, "width"); !box.Width && !w.empty()) {
        const float number = std::strtof(w.c_str(), nullptr);
        if (number > 0)
          box.Width = w.find('%') != std::string::npos
                          ? -std::min(number / 100.0f, 1.0f)
                          : number * 0.75f;
      }
      AddPicture(href, box, style, id, n);
      return;
    }
    if (tag == "svg") {
      // An SVG wrapping a picture (often the cover): the picture.
      std::function<const xmlNode *(const xmlNode *)> find =
          [&](const xmlNode *c) -> const xmlNode * {
        for (; c; c = c->next) {
          if (IsElement(c, "image"))
            return c;
          if (const xmlNode *f = find(c->children))
            return f;
        }
        return nullptr;
      };
      if (const xmlNode *image = find(n->children)) {
        Box whole;
        whole.Width = -1.0f;
        AddPicture(Attribute(image, "href"), whole, style, id, n);
      }
      return;
    }
    if (tag == "hr") {
      Flush();
      Block rule;
      rule.Kind = BlockKind::Rule;
      rule.Left = left, rule.Right = right;
      rule.From.Element = const_cast<xmlNode *>(n);
      rule.From.Whole = true;
      m_Space = std::max(m_Space, 0.5f * Em(style));
      TakeSpace(rule);
      m_Chapter.Blocks.push_back(rule);
      m_Space = 0.5f * Em(style);
      return;
    }
    if (tag == "br") {
      LineBreak(style, n);
      return;
    }

    const bool block = box.Kind != Display::Inline;
    if (!block) {
      // Inline: its id and link are places in the current block.
      if (!id.empty()) {
        if (m_Open)
          m_Current.Anchors.push_back(
              {static_cast<uint32_t>(m_Current.Text.size()), id});
        else
          m_PendingIds.push_back(id);
      }
      if (tag == "td" || tag == "th") {
        // Cells side by side, apart.
        if (m_Open && !m_Current.Text.empty() && m_Current.Text.back() != '\n')
          AppendRaw("\u2003\u2003", inherited, nullptr);
      }
      const uint64_t serial = m_Serial;
      const uint32_t start =
          m_Open ? static_cast<uint32_t>(m_Current.Text.size()) : 0;
      Walk(n->children, style, left, right, depth + 1);
      const std::string href = Attribute(n, "href");
      if (tag == "a" && !href.empty() && m_Open) {
        // If it began before the block did, it starts with the block.
        const uint32_t from = serial == m_Serial ? start : 0;
        const uint32_t to = static_cast<uint32_t>(m_Current.Text.size());
        if (to > from)
          m_Current.Links.push_back({from, to, ResolvePath(m_Path, href)});
      }
      return;
    }

    // A block: what came before it ends, its space is kept (margins between
    // blocks overlap, as in CSS), and its text starts a block of its own.
    Flush();
    m_Space = std::max(m_Space, box.Top);
    m_Break = m_Break || box.BreakBefore;
    if (!id.empty())
      m_PendingIds.push_back(id);

    Context saved = m_Context;
    const size_t blocksBefore = m_Chapter.Blocks.size();
    m_Context.Element = const_cast<xmlNode *>(n);
    m_Context.Child = nullptr;
    m_Context.Base = style;
    m_Context.Left = left + box.Left;
    m_Context.Right = right + box.Right;
    m_Context.Heading = tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' &&
                        tag[1] <= '6';
    const bool list = tag == "ul" || tag == "ol";
    if (list) {
      int start = 1;
      if (const std::string s = Attribute(n, "start"); !s.empty())
        start = std::atoi(s.c_str());
      m_Lists.push_back(start - 1);
    }
    if (box.Kind == Display::ListItem) {
      int number = m_Lists.empty() ? 1 : ++m_Lists.back();
      if (const std::string v = Attribute(n, "value"); !v.empty()) {
        number = std::atoi(v.c_str());
        if (!m_Lists.empty())
          m_Lists.back() = number;
      }
      m_Marker = Marker(style.ListType.empty() ? "disc" : style.ListType, number);
    }
    style.Indent = m_Context.Base.Indent;
    Walk(n->children, style, m_Context.Left, m_Context.Right, depth + 1);
    Flush();
    // The element is the block, if it made just the one.
    if (m_Chapter.Blocks.size() == blocksBefore + 1 &&
        m_Chapter.Blocks.back().From.Element == n &&
        m_Chapter.Blocks.back().Kind == BlockKind::Text)
      m_Chapter.Blocks.back().From.Whole = true;
    m_Marker.clear();
    if (list)
      m_Lists.pop_back();
    m_Context = saved;
    m_Space = std::max(m_Space, box.Bottom);
    m_Break = m_Break || box.BreakAfter;
  }

  const Book &m_Book;
  std::string m_Path;
  Metrics m_Metrics;
  bool m_Editing = false;
  FileReader m_ReadFile;
  Chapter m_Chapter;
  std::vector<StyleSheet> m_Sheets;
  std::vector<ElementInfo> m_Chain;

  Context m_Context;
  Block m_Current;
  bool m_Open = false;
  uint64_t m_Serial = 0; // Counts blocks started
  float m_Space = 0;     // Points, before the next block
  bool m_Break = false;  // The next block starts a page
  std::vector<std::string> m_PendingIds;
  std::vector<int> m_Lists; // Each open list's last number
  std::string m_Marker;     // The next block's list marker
};

} // namespace

Chapter ReadChapter(const Book &book, const SpineItem &item,
                    const Metrics &metrics) {
  Chapter chapter;
  chapter.Path = item.Path;
  auto bytes = book.Files().Read(item.Path);
  if (!bytes)
    return chapter;
  if (item.MediaType.rfind("image/", 0) == 0 && item.MediaType != "image/svg+xml") {
    // A picture as a page of its own.
    Block block;
    block.Kind = BlockKind::Image;
    block.Image = item.Path;
    block.Width = -1.0f;
    block.TextAlign = Align::Center;
    if (PictureSize(*bytes, block.ImageWidth, block.ImageHeight))
      chapter.Blocks.push_back(block);
    return chapter;
  }
  xmlDoc *doc = ParseMarkup(*bytes);
  if (!doc)
    return chapter;
  Reader reader(book, item.Path, metrics, false,
                [&book](const std::string &path) { return book.Files().Read(path); });
  chapter = reader.Read(xmlDocGetRootElement(doc));
  xmlFreeDoc(doc);
  // Nothing may point into the document now it's gone.
  for (Block &block : chapter.Blocks) {
    block.From = {};
    block.Pieces.clear();
  }
  return chapter;
}

Chapter ReadChapterFrom(xmlDoc *doc, const Book &book, const std::string &path,
                        const Metrics &metrics, const FileReader &readFile) {
  Reader reader(book, path, metrics, true, readFile);
  return reader.Read(doc ? xmlDocGetRootElement(doc) : nullptr);
}

bool IsParagraphTag(const std::string &tag) {
  static const char *tags[] = {"p",  "h1", "h2", "h3", "h4", "h5", "h6",
                               "li", "dt", "dd", "pre", "div", "blockquote",
                               "figcaption", "address", "center"};
  return std::find(std::begin(tags), std::end(tags), tag) != std::end(tags);
}

} // namespace EPUB
