#include "DOCX/Content.h"

#include "DOCX/Xml.h"

#include <algorithm>
#include <cstring>

namespace DOCX {

static const char *const LineBreak = "\xE2\x80\xA8";  // U+2028
static const char *const ObjectMark = "\xEF\xBF\xBC"; // U+FFFC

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

static uint32_t DecodeUtf8(const std::string &s, size_t &i) {
  const auto b = [&](size_t k) { return static_cast<uint8_t>(s[k]); };
  uint32_t c = b(i);
  size_t n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
  if (i + n >= s.size() + (n ? 0 : 1) && n) {
    ++i;
    return 0xFFFD;
  }
  if (n == 1)
    c &= 0x1F;
  else if (n == 2)
    c &= 0x0F;
  else if (n == 3)
    c &= 0x07;
  for (size_t k = 1; k <= n; ++k)
    c = (c << 6) | (b(i + k) & 0x3F);
  i += n + 1;
  return c;
}

// Symbol fonts put their characters in the private use area (U+F0xx).
// Bullets and the like are mapped to the Unicode characters they show, so
// any font can draw them; Linux rarely has Microsoft's Symbol and
// Wingdings, and their stand-ins use Unicode.
static uint32_t FromSymbolFont(const std::string &font, uint32_t c) {
  const uint32_t low = c >= 0xF000 && c <= 0xF0FF ? c - 0xF000 : c;
  if (low > 0xFF)
    return c;
  std::string f = font;
  std::transform(f.begin(), f.end(), f.begin(), ::tolower);
  if (f.rfind("wingdings", 0) == 0) {
    switch (low) {
    case 0x4A: return 0x263A;
    case 0x6C: return 0x25CF;
    case 0x6E: return 0x25A0;
    case 0x6F: return 0x25A1;
    case 0x71: return 0x2751;
    case 0x76: return 0x2756;
    case 0x77: return 0x2B25;
    case 0x9F: return 0x2022;
    case 0xA1: return 0x25CB;
    case 0xA7: return 0x25AA;
    case 0xA8: return 0x25FB;
    case 0xD8: return 0x27A2;
    case 0xE0: return 0x27A4;
    case 0xE8: return 0x2794;
    case 0xFB: return 0x2717;
    case 0xFC: return 0x2713;
    case 0xFE: return 0x2611;
    default: return 0x2022;
    }
  }
  if (f == "symbol") {
    static const char *lower = "\xCE\xB1\xCE\xB2\xCF\x87\xCE\xB4\xCE\xB5\xCF\x86\xCE\xB3"
                               "\xCE\xB7\xCE\xB9\xCF\x95\xCE\xBA\xCE\xBB\xCE\xBC\xCE\xBD"
                               "\xCE\xBF\xCF\x80\xCE\xB8\xCF\x81\xCF\x83\xCF\x84\xCF\x85"
                               "\xCF\x96\xCF\x89\xCE\xBE\xCF\x88\xCE\xB6";
    static const char *upper = "\xCE\x91\xCE\x92\xCE\xA7\xCE\x94\xCE\x95\xCE\xA6\xCE\x93"
                               "\xCE\x97\xCE\x99\xCF\x91\xCE\x9A\xCE\x9B\xCE\x9C\xCE\x9D"
                               "\xCE\x9F\xCE\xA0\xCE\x98\xCE\xA1\xCE\xA3\xCE\xA4\xCE\xA5"
                               "\xCF\x82\xCE\xA9\xCE\x9E\xCE\xA8\xCE\x96";
    auto greek = [](const char *table, uint32_t i) {
      std::string s(table);
      size_t at = 0;
      uint32_t ch = 0;
      for (uint32_t k = 0; k <= i && at < s.size(); ++k)
        ch = DecodeUtf8(s, at);
      return ch;
    };
    if (low >= 'a' && low <= 'z')
      return greek(lower, low - 'a');
    if (low >= 'A' && low <= 'Z')
      return greek(upper, low - 'A');
    switch (low) {
    case 0x2D: return 0x2212;
    case 0xA3: return 0x2264;
    case 0xA7: return 0x2663;
    case 0xA8: return 0x2666;
    case 0xA9: return 0x2665;
    case 0xAA: return 0x2660;
    case 0xAE: return 0x2192;
    case 0xB0: return 0x00B0;
    case 0xB1: return 0x00B1;
    case 0xB3: return 0x2265;
    case 0xB4: return 0x00D7;
    case 0xB7: return 0x2022;
    case 0xB9: return 0x2260;
    case 0xBB: return 0x2248;
    case 0xD6: return 0x221A;
    case 0xDE: return 0x21D2;
    default: return low >= 0x20 && low < 0x7F ? low : 0x2022;
    }
  }
  return c;
}

static bool IsSymbolFont(const std::string &font) {
  std::string f = font;
  std::transform(f.begin(), f.end(), f.begin(), ::tolower);
  return f == "symbol" || f.rfind("wingdings", 0) == 0 || f == "webdings";
}

static std::string MapSymbols(const std::string &text, const std::string &font) {
  std::string out;
  for (size_t i = 0; i < text.size();)
    AppendUtf8(out, FromSymbolFont(font, DecodeUtf8(text, i)));
  return out;
}

// A length in a VML style ("width:120pt;height:2.5in").
static float StyleLength(const std::string &style, const char *name) {
  const std::string key = std::string(name) + ":";
  size_t at = 0;
  while ((at = style.find(key, at)) != std::string::npos) {
    if (at == 0 || style[at - 1] == ';' || style[at - 1] == ' ')
      break;
    at += key.size();
  }
  if (at == std::string::npos)
    return 0;
  const char *s = style.c_str() + at + key.size();
  char *end = nullptr;
  const double v = std::strtod(s, &end);
  const std::string unit(end, std::min<size_t>(2, std::strlen(end)));
  if (unit == "in")
    return static_cast<float>(v * 72);
  if (unit == "cm")
    return static_cast<float>(v * 72 / 2.54);
  if (unit == "mm")
    return static_cast<float>(v * 72 / 25.4);
  if (unit == "px")
    return static_cast<float>(v * 0.75);
  return static_cast<float>(v); // pt, or none
}

class Reader {
public:
  Reader(const Package &package, Body &body) : m_Package(package), m_Body(body) {
    m_Part = package.MainPart();
    m_Theme = ReadTheme(package);
    m_Styles.Read(package, m_Theme);
    m_Numbering.Read(package, m_Theme);
    ReadSettings();
  }

  bool Read(std::string &message) {
    auto bytes = m_Package.Read(m_Part);
    if (!bytes) {
      message = "The document's text can't be read: the file is damaged.";
      return false;
    }
    xmlDoc *doc = Parse(*bytes);
    if (!doc) {
      message = "The document's text isn't valid XML: the file is damaged.";
      return false;
    }
    const xmlNode *body = Child(xmlDocGetRootElement(doc), Ns::W, "body");
    if (body)
      Blocks(body);
    Section last;
    if (const xmlNode *sect = body ? Child(body, Ns::W, "sectPr") : nullptr)
      last = ReadSection(sect);
    m_Body.Sections.push_back(last);
    xmlFreeDoc(doc);
    for (Paragraph &p : m_Body.Paragraphs)
      p.Section = std::min<uint32_t>(p.Section, static_cast<uint32_t>(m_Body.Sections.size() - 1));
    return true;
  }

private:
  // ---------------------------------------------------------------------
  // Settings and sections

  void ReadSettings() {
    const std::string part = m_Package.Related(m_Part, "settings");
    auto bytes = part.empty() ? std::nullopt : m_Package.Read(part);
    if (!bytes)
      return;
    if (xmlDoc *doc = Parse(*bytes)) {
      if (auto tab = Number(ChildVal(xmlDocGetRootElement(doc), "defaultTabStop")))
        if (*tab > 0)
          m_Body.DefaultTab = TwipsToPoints(*tab);
      xmlFreeDoc(doc);
    }
  }

  static Section ReadSection(const xmlNode *sect) {
    Section s;
    if (const xmlNode *size = Child(sect, Ns::W, "pgSz")) {
      if (auto w = Number(Attr(size, Ns::W, "w")); w && *w > 0)
        s.Width = TwipsToPoints(*w);
      if (auto h = Number(Attr(size, Ns::W, "h")); h && *h > 0)
        s.Height = TwipsToPoints(*h);
    }
    if (const xmlNode *m = Child(sect, Ns::W, "pgMar")) {
      auto get = [&](const char *name, float &to) {
        if (auto v = Number(Attr(m, Ns::W, name)))
          to = TwipsToPoints(std::labs(*v));
      };
      get("top", s.Top);
      get("bottom", s.Bottom);
      get("left", s.Left);
      get("right", s.Right);
      if (!Attr(m, Ns::W, "left"))
        get("start", s.Left);
      if (!Attr(m, Ns::W, "right"))
        get("end", s.Right);
    }
    // Margins that leave no room are made to leave some.
    s.Left = std::min(s.Left, s.Width * 0.45f);
    s.Right = std::min(s.Right, s.Width * 0.45f);
    s.Top = std::min(s.Top, s.Height * 0.45f);
    s.Bottom = std::min(s.Bottom, s.Height * 0.45f);
    if (auto type = ChildVal(sect, "type")) {
      if (*type == "continuous" || *type == "nextColumn")
        s.Begin = Section::Start::Continuous;
      else if (*type == "oddPage")
        s.Begin = Section::Start::OddPage;
      else if (*type == "evenPage")
        s.Begin = Section::Start::EvenPage;
    }
    return s;
  }

  // ---------------------------------------------------------------------
  // Blocks: paragraphs, and what holds them

  void Blocks(const xmlNode *container) {
    for (const xmlNode *n = container->children; n; n = n->next) {
      if (n->type != XML_ELEMENT_NODE)
        continue;
      const Ns ns = NamespaceOf(n);
      const char *name = reinterpret_cast<const char *>(n->name);
      if (ns == Ns::W) {
        if (!std::strcmp(name, "p"))
          ReadParagraph(n);
        else if (!std::strcmp(name, "tbl"))
          Table(n);
        else if (!std::strcmp(name, "sdt"))
          Blocks(Child(n, Ns::W, "sdtContent") ? Child(n, Ns::W, "sdtContent") : n);
        else if (!std::strcmp(name, "customXml") || !std::strcmp(name, "ins") ||
                 !std::strcmp(name, "moveTo") || !std::strcmp(name, "txbxContent"))
          Blocks(n);
        else if (!std::strcmp(name, "bookmarkStart"))
          Bookmark(n, true);
      } else if (ns == Ns::MC && !std::strcmp(name, "AlternateContent")) {
        if (const xmlNode *chosen = Choose(n))
          Blocks(chosen);
      }
    }
  }

  // Tables, until they're laid out as tables: each cell's paragraphs in
  // turn, row by row, so nothing in them is lost.
  void Table(const xmlNode *tbl) {
    for (const xmlNode *n = tbl->children; n; n = n->next) {
      if (Is(n, Ns::W, "tr")) {
        for (const xmlNode *c = n->children; c; c = c->next) {
          if (Is(c, Ns::W, "tc"))
            Blocks(c);
          else if (Is(c, Ns::W, "sdt") || Is(c, Ns::W, "customXml"))
            Table(Child(c, Ns::W, "sdtContent") ? Child(c, Ns::W, "sdtContent") : c);
        }
      } else if (Is(n, Ns::W, "tc")) {
        Blocks(n);
      } else if (Is(n, Ns::W, "sdt") || Is(n, Ns::W, "customXml")) {
        Table(Child(n, Ns::W, "sdtContent") ? Child(n, Ns::W, "sdtContent") : n);
      }
    }
  }

  // The branch of mc:AlternateContent to read: the first choice whose
  // requirements are understood here (DrawingML shapes and the like),
  // otherwise the fallback.
  static const xmlNode *Choose(const xmlNode *alt) {
    static const char *known[] = {"wps", "wpg", "wpc", "wpi", "wp14", "w14", "w15",
                                  "w16se", "w16cid", "a14", "v", "o", "w10"};
    for (const xmlNode *c = alt->children; c; c = c->next) {
      if (!Is(c, Ns::MC, "Choice"))
        continue;
      const std::string requires_ = Plain(c, "Requires").value_or("");
      bool ok = true;
      size_t from = 0;
      while (from < requires_.size()) {
        size_t to = requires_.find(' ', from);
        if (to == std::string::npos)
          to = requires_.size();
        const std::string prefix = requires_.substr(from, to - from);
        if (!prefix.empty() &&
            std::none_of(std::begin(known), std::end(known),
                         [&](const char *k) { return prefix == k; }))
          ok = false;
        from = to + 1;
      }
      if (ok)
        return c;
    }
    return Child(alt, Ns::MC, "Fallback");
  }

  void Bookmark(const xmlNode *n, bool outside) {
    auto name = Attr(n, Ns::W, "name");
    if (!name || name->empty() || *name == "_GoBack")
      return;
    if (outside || !m_Current)
      m_PendingAnchors.push_back(*name);
    else
      m_Current->Anchors.push_back({static_cast<uint32_t>(m_Current->Text.size()), *name});
  }

  // ---------------------------------------------------------------------
  // Paragraphs

  void ReadParagraph(const xmlNode *p) {
    const xmlNode *pPr = Child(p, Ns::W, "pPr");
    const ParaProps direct = ReadParaProps(pPr);
    const std::string styleId = direct.Style.value_or(m_Styles.DefaultParagraphStyle());
    const ParaProps &styled = m_Styles.ParaOf(styleId);

    int numId = direct.NumId.value_or(styled.NumId.value_or(0));
    int level = direct.NumLevel.value_or(styled.NumLevel.value_or(0));
    const ListLevel *list = numId > 0 ? m_Numbering.Level(numId, level) : nullptr;

    // The list level's indents come over the style's (as Word shows them),
    // and what's set on the paragraph over both.
    ParaProps props = m_Styles.DefaultPara();
    props.Apply(styled);
    if (list)
      props.Apply(list->Para);
    props.Apply(direct);

    RunProps base = m_Styles.DefaultRun();
    base.Apply(m_Styles.RunOf(styleId));
    m_ParaRun = base;
    RunProps mark = base;
    if (pPr)
      mark.Apply(ReadRunProps(Child(pPr, Ns::W, "rPr"), m_Theme));

    Paragraph para;
    para.Style = styleId;
    para.Alignment = props.Alignment.value_or(Align::Start);
    para.Left = props.Left.value_or(0);
    para.Right = props.Right.value_or(0);
    para.FirstLine = props.FirstLine.value_or(0);
    para.Before = props.BeforeAuto.value_or(false) ? 14.0f : props.Before.value_or(0);
    para.After = props.AfterAuto.value_or(false) ? 14.0f : props.After.value_or(0);
    para.Rule = props.Rule.value_or(LineRule::Auto);
    para.Line = props.Line.value_or(1.0f);
    para.KeepNext = props.KeepNext.value_or(false);
    para.KeepLines = props.KeepLines.value_or(false);
    para.WidowControl = props.WidowControl.value_or(true);
    para.Contextual = props.Contextual.value_or(false);
    para.PageBreakBefore = props.PageBreakBefore.value_or(false);
    para.Outline = props.Outline.value_or(-1);
    para.Shading = props.Shading.value_or(-1);
    para.Tabs = props.Tabs;
    para.MarkFont = mark.Font.value_or("Times New Roman");
    para.MarkSize = mark.Size.value_or(10.0f);
    para.Section = m_SectionIndex;

    m_Body.Paragraphs.push_back(std::move(para));
    m_Current = &m_Body.Paragraphs.back();
    for (const std::string &name : m_PendingAnchors)
      m_Current->Anchors.push_back({0, name});
    m_PendingAnchors.clear();

    if (list) {
      std::string marker = m_Numbering.NextMarker(numId, level);
      RunProps markerRun = mark;
      markerRun.Under = Underline::None;
      markerRun.Apply(list->Run);
      markerRun.Hidden.reset();
      if (!marker.empty()) {
        const std::string font = markerRun.Font.value_or("");
        if (IsSymbolFont(font)) {
          marker = MapSymbols(marker, font);
          markerRun.Font = base.Font;
        }
        if (list->Suffix == "tab")
          marker += '\t';
        else if (list->Suffix == "space")
          marker += ' ';
        AddText(marker, markerRun, true);
        m_Current->Lead = static_cast<uint32_t>(m_Current->Text.size());
      }
    }

    Inline(p);

    if (pPr)
      if (const xmlNode *sect = Child(pPr, Ns::W, "sectPr")) {
        m_Body.Sections.push_back(ReadSection(sect));
        ++m_SectionIndex;
        // An empty paragraph that's only there to end a section takes no
        // room: Word doesn't show it.
        if (m_Current->Text.empty() && !m_Current->Continued && m_Body.Paragraphs.size() > 1) {
          for (const Anchor &a : m_Current->Anchors)
            m_PendingAnchors.push_back(a.Name);
          m_Body.Paragraphs.pop_back();
        }
      }
    m_Current = nullptr;
  }

  // The rest of the paragraph goes on a new page: it carries on in a
  // paragraph of its own, with the same formatting.
  void PageBreak() {
    if (!m_Current)
      return;
    Paragraph next;
    const Paragraph &cur = *m_Current;
    next.Style = cur.Style;
    next.Alignment = cur.Alignment;
    next.Left = cur.Left;
    next.Right = cur.Right;
    next.FirstLine = cur.FirstLine > 0 ? 0 : cur.FirstLine;
    next.After = cur.After;
    next.Rule = cur.Rule;
    next.Line = cur.Line;
    next.Shading = cur.Shading;
    next.Tabs = cur.Tabs;
    next.MarkFont = cur.MarkFont;
    next.MarkSize = cur.MarkSize;
    next.Section = cur.Section;
    next.Outline = -1;
    next.PageBreakBefore = true;
    next.Continued = true;
    m_Current->After = 0;
    m_Body.Paragraphs.push_back(std::move(next));
    m_Current = &m_Body.Paragraphs.back();
  }

  // Text, links and fields: what can be in a paragraph.
  void Inline(const xmlNode *container) {
    for (const xmlNode *n = container->children; n; n = n->next) {
      if (n->type != XML_ELEMENT_NODE)
        continue;
      const Ns ns = NamespaceOf(n);
      const char *name = reinterpret_cast<const char *>(n->name);
      if (ns == Ns::W) {
        if (!std::strcmp(name, "r")) {
          Run(n);
        } else if (!std::strcmp(name, "hyperlink")) {
          std::string target;
          if (auto id = Attr(n, Ns::R, "id")) {
            const Relationships &rels = m_Package.RelationshipsOf(m_Part);
            auto it = rels.find(*id);
            if (it != rels.end())
              target = it->second.Target;
          }
          if (auto anchor = Attr(n, Ns::W, "anchor"))
            target = target.empty() ? "#" + *anchor : target + "#" + *anchor;
          const uint32_t start = static_cast<uint32_t>(m_Current->Text.size());
          const size_t in = Here();
          Inline(n);
          if (!target.empty() && Here() == in && m_Current->Text.size() > start)
            m_Current->Links.push_back(
                {start, static_cast<uint32_t>(m_Current->Text.size()), target});
        } else if (!std::strcmp(name, "fldSimple")) {
          const std::string target = HyperlinkTarget(Attr(n, Ns::W, "instr").value_or(""));
          const uint32_t start = static_cast<uint32_t>(m_Current->Text.size());
          const size_t in = Here();
          Inline(n);
          if (!target.empty() && Here() == in && m_Current->Text.size() > start)
            m_Current->Links.push_back(
                {start, static_cast<uint32_t>(m_Current->Text.size()), target});
        } else if (!std::strcmp(name, "ins") || !std::strcmp(name, "moveTo") ||
                   !std::strcmp(name, "smartTag") || !std::strcmp(name, "customXml") ||
                   !std::strcmp(name, "dir") || !std::strcmp(name, "bdo")) {
          Inline(n);
        } else if (!std::strcmp(name, "sdt")) {
          if (const xmlNode *content = Child(n, Ns::W, "sdtContent"))
            Inline(content);
        } else if (!std::strcmp(name, "bookmarkStart")) {
          Bookmark(n, false);
        }
        // w:del and w:moveFrom are deleted text: the document is shown
        // with its changes made.
      } else if (ns == Ns::MC && !std::strcmp(name, "AlternateContent")) {
        if (const xmlNode *chosen = Choose(n))
          Inline(chosen);
      } else if (ns == Ns::M && (!std::strcmp(name, "oMath") || !std::strcmp(name, "oMathPara"))) {
        Math(n);
      }
    }
  }

  // Equations, as their text for now.
  void Math(const xmlNode *n) {
    for (const xmlNode *c = n->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE)
        continue;
      if (Is(c, Ns::M, "r")) {
        RunProps rp = m_ParaRun;
        rp.Apply(ReadRunProps(Child(c, Ns::W, "rPr"), m_Theme));
        rp.Font = "Cambria Math";
        if (const xmlNode *t = Child(c, Ns::M, "t"))
          AddText(TextOf(t), rp);
      } else {
        Math(c);
      }
    }
  }

  static std::string HyperlinkTarget(const std::string &instr) {
    // HYPERLINK "https://..." \l "bookmark" \o "tip"
    std::vector<std::string> words;
    for (size_t i = 0; i < instr.size();) {
      if (instr[i] == ' ' || instr[i] == '\t') {
        ++i;
      } else if (instr[i] == '"') {
        const size_t end = instr.find('"', i + 1);
        words.push_back(instr.substr(i + 1, (end == std::string::npos ? instr.size() : end) - i - 1));
        i = end == std::string::npos ? instr.size() : end + 1;
      } else {
        size_t end = i;
        while (end < instr.size() && instr[end] != ' ' && instr[end] != '\t')
          ++end;
        words.push_back(instr.substr(i, end - i));
        i = end;
      }
    }
    if (words.empty() || words[0] != "HYPERLINK")
      return {};
    std::string url, anchor;
    for (size_t i = 1; i < words.size(); ++i) {
      if (words[i] == "\\l" && i + 1 < words.size())
        anchor = words[++i];
      else if (words[i].size() == 2 && words[i][0] == '\\')
        ++i; // A switch with its value
      else if (url.empty())
        url = words[i];
    }
    if (!anchor.empty())
      return url + "#" + anchor;
    return url;
  }

  // ---------------------------------------------------------------------
  // Runs

  // Which paragraph text is going into, 1 based, or 0 for none. Not a
  // pointer: the paragraphs move as more are added.
  size_t Here() const {
    return m_Current ? static_cast<size_t>(m_Current - m_Body.Paragraphs.data()) + 1 : 0;
  }

  bool Visible() const {
    return std::all_of(m_Fields.begin(), m_Fields.end(),
                       [](const Field &f) { return f.Separated; });
  }

  void Run(const xmlNode *r) {
    const xmlNode *rPr = Child(r, Ns::W, "rPr");
    RunProps rp = m_ParaRun;
    if (auto charStyle = ChildVal(rPr, "rStyle"))
      rp.Apply(m_Styles.RunOf(*charStyle));
    rp.Apply(ReadRunProps(rPr, m_Theme));
    RunContent(r, rp);
  }

  void RunContent(const xmlNode *r, const RunProps &rp) {
    for (const xmlNode *n = r->children; n; n = n->next) {
      if (n->type != XML_ELEMENT_NODE)
        continue;
      const Ns ns = NamespaceOf(n);
      const char *name = reinterpret_cast<const char *>(n->name);
      if (ns == Ns::MC && !std::strcmp(name, "AlternateContent")) {
        if (const xmlNode *chosen = Choose(n))
          RunContent(chosen, rp);
        continue;
      }
      if (ns != Ns::W)
        continue;
      if (!std::strcmp(name, "t")) {
        AddText(TextOf(n), rp);
      } else if (!std::strcmp(name, "tab") || !std::strcmp(name, "ptab")) {
        AddText("\t", rp);
      } else if (!std::strcmp(name, "br")) {
        const std::string type = Attr(n, Ns::W, "type").value_or("textWrapping");
        if (type == "page" || type == "column") {
          if (Visible() && !rp.Hidden.value_or(false))
            PageBreak();
        } else {
          AddText(LineBreak, rp);
        }
      } else if (!std::strcmp(name, "cr")) {
        AddText(LineBreak, rp);
      } else if (!std::strcmp(name, "noBreakHyphen")) {
        AddText("\xE2\x80\x91", rp);
      } else if (!std::strcmp(name, "softHyphen")) {
        AddText("\xC2\xAD", rp);
      } else if (!std::strcmp(name, "sym")) {
        auto code = Attr(n, Ns::W, "char");
        if (code) {
          const uint32_t c = static_cast<uint32_t>(std::strtoul(code->c_str(), nullptr, 16));
          std::string s;
          AppendUtf8(s, FromSymbolFont(Attr(n, Ns::W, "font").value_or(""), c));
          RunProps plain = rp;
          plain.Font = m_ParaRun.Font;
          AddText(s, plain);
        }
      } else if (!std::strcmp(name, "fldChar")) {
        const std::string type = Attr(n, Ns::W, "fldCharType").value_or("");
        if (type == "begin") {
          m_Fields.push_back({});
        } else if (type == "separate" && !m_Fields.empty()) {
          Field &f = m_Fields.back();
          f.Separated = true;
          f.Target = HyperlinkTarget(Trim(f.Instr));
          f.In = Here();
          f.Start = m_Current ? static_cast<uint32_t>(m_Current->Text.size()) : 0;
        } else if (type == "end" && !m_Fields.empty()) {
          Field f = m_Fields.back();
          m_Fields.pop_back();
          if (!f.Target.empty() && f.In && f.In == Here() &&
              m_Current->Text.size() > f.Start)
            m_Current->Links.push_back(
                {f.Start, static_cast<uint32_t>(m_Current->Text.size()), f.Target});
        }
      } else if (!std::strcmp(name, "instrText")) {
        if (!m_Fields.empty() && !m_Fields.back().Separated)
          m_Fields.back().Instr += TextOf(n);
      } else if (!std::strcmp(name, "drawing")) {
        Drawing(n, rp);
      } else if (!std::strcmp(name, "pict") || !std::strcmp(name, "object")) {
        Vml(n, rp);
      } else if (!std::strcmp(name, "footnoteReference") ||
                 !std::strcmp(name, "endnoteReference")) {
        int &count = name[0] == 'f' ? m_Footnotes : m_Endnotes;
        ++count;
        AddText(name[0] == 'f' ? std::to_string(count) : FormatNumber(count, "lowerRoman"), rp);
      } else if (!std::strcmp(name, "ruby")) {
        if (const xmlNode *base = Child(n, Ns::W, "rubyBase"))
          for (const xmlNode *br = Child(base, Ns::W, "r"); br; br = Next(br, Ns::W, "r"))
            Run(br);
      }
    }
  }

  static std::string Trim(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos)
      return {};
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
  }

  Span SpanOf(const RunProps &rp) const {
    Span s;
    s.Font = rp.Font.value_or("Times New Roman");
    s.Size = rp.Size.value_or(10.0f);
    s.Bold = rp.Bold.value_or(false);
    s.Italic = rp.Italic.value_or(false);
    s.Strike = rp.Strike.value_or(false);
    s.Caps = rp.Caps.value_or(false);
    s.SmallCaps = rp.SmallCaps.value_or(false);
    s.Under = rp.Under.value_or(Underline::None);
    if (rp.UnderColour)
      s.UnderColour = static_cast<int32_t>(*rp.UnderColour);
    const int32_t highlight = rp.Highlight.value_or(-1);
    s.Background = highlight >= 0 ? highlight : rp.Shading.value_or(-1);
    if (rp.Colour && !rp.AutoColour.value_or(false)) {
      s.Colour = *rp.Colour;
    } else {
      // "Automatic" text is black, or white on a dark background.
      int32_t bg = s.Background >= 0 ? s.Background : m_Current ? m_Current->Shading : -1;
      if (bg >= 0) {
        const int r = (bg >> 16) & 0xFF, g = (bg >> 8) & 0xFF, b = bg & 0xFF;
        s.Colour = (r * 299 + g * 587 + b * 114) / 1000 < 100 ? 0xFFFFFF : 0;
      }
    }
    const int8_t va = rp.VertAlign.value_or(0);
    if (va != 0) {
      s.Scale = 0.65f;
      s.Rise = va > 0 ? s.Size * 0.33f : -s.Size * 0.08f;
    }
    s.Rise += rp.Position.value_or(0);
    s.Spacing = rp.Spacing.value_or(0);
    return s;
  }

  static bool SameLook(const Span &a, const Span &b) {
    return a.Font == b.Font && a.Size == b.Size && a.Bold == b.Bold &&
           a.Italic == b.Italic && a.Strike == b.Strike && a.SmallCaps == b.SmallCaps &&
           a.Caps == b.Caps && a.Under == b.Under && a.Colour == b.Colour &&
           a.Background == b.Background && a.UnderColour == b.UnderColour &&
           a.Rise == b.Rise && a.Spacing == b.Spacing && a.Scale == b.Scale;
  }

  // force: text made here (a list marker), shown even inside a field's
  // instructions.
  void AddText(const std::string &text, const RunProps &rp, bool force = false) {
    if (!m_Current || text.empty())
      return;
    if (!force && (!Visible() || rp.Hidden.value_or(false)))
      return;
    Span span = SpanOf(rp);
    span.Start = static_cast<uint32_t>(m_Current->Text.size());
    m_Current->Text += text;
    span.End = static_cast<uint32_t>(m_Current->Text.size());
    std::vector<Span> &spans = m_Current->Spans;
    if (!spans.empty() && spans.back().End == span.Start && SameLook(spans.back(), span))
      spans.back().End = span.End;
    else
      spans.push_back(std::move(span));
  }

  void AddPicture(Picture picture, const RunProps &rp) {
    if (!m_Current || !Visible() || rp.Hidden.value_or(false))
      return;
    if (picture.Width <= 0 || picture.Height <= 0)
      return;
    picture.At = static_cast<uint32_t>(m_Current->Text.size());
    AddText(ObjectMark, rp);
    m_Current->Pictures.push_back(std::move(picture));
  }

  std::string ImagePart(const std::optional<std::string> &id) const {
    if (!id)
      return {};
    const Relationships &rels = m_Package.RelationshipsOf(m_Part);
    auto it = rels.find(*id);
    if (it == rels.end() || it->second.External)
      return {};
    return it->second.Target;
  }

  void Drawing(const xmlNode *d, const RunProps &rp) {
    const xmlNode *frame = Child(d, Ns::WP, "inline");
    const bool anchored = !frame;
    if (!frame)
      frame = Child(d, Ns::WP, "anchor");
    if (!frame)
      return;
    // Pictures behind the text (a page background, a watermark) wait for
    // floating pictures to be laid out properly.
    if (anchored) {
      auto behind = Plain(frame, "behindDoc");
      if (behind && IsTrue(*behind))
        return;
    }
    Picture pic;
    if (const xmlNode *extent = Child(frame, Ns::WP, "extent")) {
      pic.Width = EmuToPoints(Number(Plain(extent, "cx")).value_or(0));
      pic.Height = EmuToPoints(Number(Plain(extent, "cy")).value_or(0));
    }
    const xmlNode *data = Child(Child(frame, Ns::A, "graphic"), Ns::A, "graphicData");
    if (!data)
      return;
    const std::string uri = Plain(data, "uri").value_or("");
    if (const xmlNode *p = Child(data, Ns::Pic, "pic")) {
      const xmlNode *fill = Child(p, Ns::Pic, "blipFill");
      const xmlNode *blip = Child(fill, Ns::A, "blip");
      pic.Part = ImagePart(Attr(blip, Ns::R, "embed"));
      if (const xmlNode *crop = Child(fill, Ns::A, "srcRect")) {
        auto frac = [&](const char *n) {
          return std::clamp(static_cast<float>(Number(Plain(crop, n)).value_or(0)) / 100000.0f,
                            0.0f, 0.95f);
        };
        pic.CropLeft = frac("l");
        pic.CropTop = frac("t");
        pic.CropRight = frac("r");
        pic.CropBottom = frac("b");
      }
      if (pic.Part.empty())
        pic.Label = "Picture";
      AddPicture(std::move(pic), rp);
    } else if (uri.find("/chart") != std::string::npos) {
      pic.Label = "Chart";
      AddPicture(std::move(pic), rp);
    } else if (uri.find("/diagram") != std::string::npos) {
      pic.Label = "Diagram";
      AddPicture(std::move(pic), rp);
    }
    // Shapes and text boxes come with floating objects.
  }

  // An old-style (VML) picture: v:shape with v:imagedata.
  void Vml(const xmlNode *n, const RunProps &rp) {
    for (const xmlNode *c = n->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE || NamespaceOf(c) != Ns::V)
        continue;
      const xmlNode *image = Child(c, Ns::V, "imagedata");
      if (!image)
        continue;
      Picture pic;
      const std::string style = Plain(c, "style").value_or("");
      pic.Width = StyleLength(style, "width");
      pic.Height = StyleLength(style, "height");
      pic.Part = ImagePart(Attr(image, Ns::R, "id"));
      if (pic.Part.empty())
        pic.Label = "Picture";
      AddPicture(std::move(pic), rp);
    }
  }

  struct Field {
    bool Separated = false;
    std::string Instr, Target;
    size_t In = 0; // Here() when it was separated
    uint32_t Start = 0;
  };

  const Package &m_Package;
  Body &m_Body;
  std::string m_Part;
  Theme m_Theme;
  Styles m_Styles;
  Numbering m_Numbering;
  Paragraph *m_Current = nullptr;
  RunProps m_ParaRun;
  std::vector<Field> m_Fields;
  std::vector<std::string> m_PendingAnchors;
  uint32_t m_SectionIndex = 0;
  int m_Footnotes = 0, m_Endnotes = 0;
};

bool ReadBody(const Package &package, Body &out, std::string &message) {
  out = Body();
  Reader reader(package, out);
  return reader.Read(message);
}

} // namespace DOCX
