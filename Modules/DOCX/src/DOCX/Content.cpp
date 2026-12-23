#include "DOCX/Content.h"

#include "DOCX/Xml.h"

#include <algorithm>
#include <functional>
#include <tuple>
#include <cstring>
#include <map>
#include <memory>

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
    m_Main = m_Part = package.MainPart();
    m_Theme = ReadTheme(package);
    m_Styles.Read(package, m_Theme);
    m_Numbering.Read(package, m_Theme);
    ReadSettings();
    ReadComments();
    m_Footnotes.Load(package, m_Main, "footnotes", "footnote");
    m_Endnotes.Load(package, m_Main, "endnotes", "endnote");
  }

  void RecordSources(bool record) { m_Record = record; }

  bool Read(std::string &message) {
    if (!m_Package.KeepsParsed() && !m_Package.Read(m_Part)) {
      message = "The document's text can't be read: the file is damaged.";
      return false;
    }
    ParsedPart parsed(m_Package, m_Part);
    xmlDoc *doc = parsed.Doc();
    if (!doc) {
      message = "The document's text isn't valid XML: the file is damaged.";
      return false;
    }
    const xmlNode *body = Child(xmlDocGetRootElement(doc), Ns::W, "body");
    m_InMain = true;
    m_Out = &m_Body.Main;
    if (body)
      Blocks(body);
    Section last;
    if (const xmlNode *sect = body ? Child(body, Ns::W, "sectPr") : nullptr)
      last = ReadSection(sect);
    m_Body.Sections.push_back(last);
    const uint32_t lastSection = static_cast<uint32_t>(m_Body.Sections.size() - 1);
    for (Paragraph &p : m_Body.Paragraphs)
      p.Section = std::min(p.Section, lastSection);
    for (struct Table &t : m_Body.Tables)
      t.Section = std::min(t.Section, lastSection);
    return true;
  }

private:
  // A field being read: its instructions, then (once separated) its result.
  struct Field {
    bool Separated = false;
    std::string Instr, Target;
    size_t In = 0; // Here() when it was separated
    uint32_t Start = 0;
  };

  // ---------------------------------------------------------------------
  // Settings and sections

  void ReadSettings() {
    const std::string part = m_Package.Related(m_Part, "settings");
    ParsedPart parsed(m_Package, part);
    if (xmlDoc *doc = parsed.Doc()) {
      const xmlNode *root = xmlDocGetRootElement(doc);
      if (auto tab = Number(ChildVal(root, "defaultTabStop")))
        if (*tab > 0)
          m_Body.DefaultTab = TwipsToPoints(*tab);
      m_Body.EvenHeaders = OnOff(root, "evenAndOddHeaders").value_or(false);
      m_Body.TrackChanges = OnOff(root, "trackRevisions").value_or(false);
      // Documents from before Word 2013 say so; it changes where tables go.
      m_Body.Compatibility = 12;
      if (const xmlNode *compat = Child(root, Ns::W, "compat"))
        for (const xmlNode *c = Child(compat, Ns::W, "compatSetting"); c;
             c = Next(c, Ns::W, "compatSetting"))
          if (Attr(c, Ns::W, "name").value_or("") == "compatibilityMode")
            m_Body.Compatibility = static_cast<int>(Number(Attr(c, Ns::W, "val")).value_or(12));
    }
  }

  // ---------------------------------------------------------------------
  // Comments and tracked changes

  // Who made a change or a comment, as an index into Body::Authors.
  uint32_t AuthorOf(const xmlNode *n) {
    const std::string name = Attr(n, Ns::W, "author").value_or("");
    auto &authors = m_Body.Authors;
    auto it = std::find(authors.begin(), authors.end(), name);
    if (it != authors.end())
      return static_cast<uint32_t>(it - authors.begin());
    authors.push_back(name);
    return static_cast<uint32_t>(authors.size() - 1);
  }

  void ReadComments() {
    const std::string part = m_Package.Related(m_Main, "comments");
    if (part.empty())
      return;
    ParsedPart parsed(m_Package, part);
    xmlDoc *doc = parsed.Doc();
    if (!doc)
      return;
    for (const xmlNode *c = Child(xmlDocGetRootElement(doc), Ns::W, "comment"); c;
         c = Next(c, Ns::W, "comment")) {
      Comment comment;
      comment.Id = Attr(c, Ns::W, "id").value_or("");
      comment.Author = Attr(c, Ns::W, "author").value_or("");
      comment.Initials = Attr(c, Ns::W, "initials").value_or("");
      comment.Date = Attr(c, Ns::W, "date").value_or("");
      AuthorOf(c);
      // Its text: each paragraph a line (tables' too).
      std::vector<const xmlNode *> stack{c};
      std::string line;
      bool first = true;
      std::function<void(const xmlNode *)> walk = [&](const xmlNode *n) {
        for (const xmlNode *k = n->children; k; k = k->next) {
          if (k->type != XML_ELEMENT_NODE)
            continue;
          if (Is(k, Ns::W, "p")) {
            line.clear();
            walk(k);
            if (!first)
              comment.Text += '\n';
            comment.Text += line;
            first = false;
          } else if (Is(k, Ns::W, "t")) {
            line += TextOf(k);
          } else if (Is(k, Ns::W, "tab")) {
            line += '\t';
          } else if (!Is(k, Ns::W, "del") && !Is(k, Ns::W, "moveFrom") && !Is(k, Ns::W, "rPr") &&
                     !Is(k, Ns::W, "pPr")) {
            walk(k);
          }
        }
      };
      walk(c);
      if (m_Package.KeepsParsed())
        comment.Node = const_cast<xmlNode *>(c);
      m_CommentIndex[comment.Id] = static_cast<uint32_t>(m_Body.Comments.size());
      m_Body.Comments.push_back(std::move(comment));
    }
  }

  void CommentStart(const xmlNode *n) {
    if (!m_Current)
      return;
    const std::string id = Attr(n, Ns::W, "id").value_or("");
    if (m_CommentIndex.count(id) && !m_CommentStart.count(id))
      m_CommentStart[id] = {static_cast<uint32_t>(Here() - 1),
                            static_cast<uint32_t>(m_Current->Text.size())};
  }

  // A comment's text ends here (or its mark is here, if it has no text).
  void CommentEnd(const xmlNode *n) {
    if (!m_Current)
      return;
    const std::string id = Attr(n, Ns::W, "id").value_or("");
    auto it = m_CommentIndex.find(id);
    if (it == m_CommentIndex.end())
      return;
    Comment &c = m_Body.Comments[it->second];
    if (c.Placed)
      return;
    const uint32_t ep = static_cast<uint32_t>(Here() - 1);
    const uint32_t eo = static_cast<uint32_t>(m_Current->Text.size());
    uint32_t sp = ep, so = eo;
    if (auto start = m_CommentStart.find(id); start != m_CommentStart.end())
      std::tie(sp, so) = start->second;
    if (sp > ep)
      sp = ep, so = 0;
    c.FromPara = sp;
    c.FromOffset = so;
    c.ToPara = ep;
    c.ToOffset = eo;
    c.Placed = true;
    auto &paras = m_Body.Paragraphs;
    if (sp == ep) {
      paras[sp].Comments.push_back({so, eo, it->second});
      return;
    }
    paras[sp].Comments.push_back({so, static_cast<uint32_t>(paras[sp].Text.size()), it->second});
    // Paragraphs between in the same place (not a note's, read on the way).
    for (uint32_t k = sp + 1; k < ep; ++k)
      if (k < m_Container.size() && m_Container[k] == m_Container[sp])
        paras[k].Comments.push_back({paras[k].Lead, static_cast<uint32_t>(paras[k].Text.size()),
                                     it->second});
    paras[ep].Comments.push_back({paras[ep].Lead, eo, it->second});
  }

  // Inserted (change 1) or deleted (-1) text in n, in its author's look.
  void Revise(const xmlNode *n, int8_t change) {
    const int8_t savedChange = m_Change;
    const uint8_t savedAuthor = m_ChangeAuthor;
    const uint32_t author = AuthorOf(n);
    m_Change = change;
    m_ChangeAuthor = static_cast<uint8_t>(std::min<uint32_t>(author, 255));
    const size_t in = Here();
    const uint32_t start = m_Current ? static_cast<uint32_t>(m_Current->Text.size()) : 0;
    Inline(n);
    m_Change = savedChange;
    m_ChangeAuthor = savedAuthor;
    if (m_Current && Here() == in && m_Current->Text.size() > start)
      m_Current->Changes.push_back({start, static_cast<uint32_t>(m_Current->Text.size()),
                                    change > 0 ? RevisionKind::Inserted : RevisionKind::Deleted,
                                    author, Attr(n, Ns::W, "date").value_or(""),
                                    const_cast<xmlNode *>(n)});
  }

  Section ReadSection(const xmlNode *sect) {
    Section s;
    if (const xmlNode *size = Child(sect, Ns::W, "pgSz")) {
      if (auto w = Twips(Attr(size, Ns::W, "w")); w && *w > 0)
        s.Width = TwipsToPoints(*w);
      if (auto h = Twips(Attr(size, Ns::W, "h")); h && *h > 0)
        s.Height = TwipsToPoints(*h);
    }
    if (const xmlNode *m = Child(sect, Ns::W, "pgMar")) {
      auto get = [&](const char *name, float &to) {
        if (auto v = Twips(Attr(m, Ns::W, name)))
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
      get("header", s.HeaderDistance);
      get("footer", s.FooterDistance);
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
    s.TitlePage = OnOff(sect, "titlePg").value_or(false);
    if (const xmlNode *num = Child(sect, Ns::W, "pgNumType")) {
      if (auto start = Number(Attr(num, Ns::W, "start")))
        s.PageStart = static_cast<int>(*start);
      if (auto fmt = Attr(num, Ns::W, "fmt"))
        s.PageFormat = *fmt;
    }
    if (const xmlNode *borders = Child(sect, Ns::W, "pgBorders")) {
      s.PageBorders = ReadBorders(borders);
      s.BordersFromText = Attr(borders, Ns::W, "offsetFrom").value_or("text") != "page";
    }
    // Headers and footers, each part read once however many sections use it.
    for (const xmlNode *n = sect->children; n; n = n->next) {
      const bool header = Is(n, Ns::W, "headerReference");
      if (!header && !Is(n, Ns::W, "footerReference"))
        continue;
      const std::string type = Attr(n, Ns::W, "type").value_or("default");
      const int kind = type == "first" ? FirstHeader : type == "even" ? EvenHeader : DefaultHeader;
      auto id = Attr(n, Ns::R, "id");
      if (!id)
        continue;
      const Relationships &rels = m_Package.RelationshipsOf(m_Main);
      auto it = rels.find(*id);
      if (it == rels.end() || it->second.External)
        continue;
      (header ? s.Header : s.Footer)[kind] = PartStory(it->second.Target);
    }
    return s;
  }

  int32_t PartStory(const std::string &part) {
    auto known = m_PartStories.find(part);
    if (known != m_PartStories.end())
      return known->second;
    int32_t story = -1;
    ParsedPart parsed(m_Package, part);
    if (xmlDoc *doc = parsed.Doc())
      story = ReadStory(xmlDocGetRootElement(doc), part);
    return m_PartStories[part] = story;
  }

  // ---------------------------------------------------------------------
  // Stories: the text of a header, a note or a text box, read in the
  // middle of reading something else.

  struct State {
    std::string Part;
    bool InMain = false;
    size_t Current = 0; // Here()
    RunProps ParaRun;
    std::vector<Field> Fields;
    std::vector<std::string> PendingAnchors;
    std::vector<ParaProps> TablePara;
    std::vector<RunProps> TableRun;
    DOCX::Blocks *Out = nullptr;
  };

  State Save() {
    State s{m_Part, m_InMain, Here(), m_ParaRun, std::move(m_Fields), std::move(m_PendingAnchors),
            std::move(m_TablePara), std::move(m_TableRun), m_Out};
    m_Fields.clear();
    m_PendingAnchors.clear();
    m_TablePara.clear();
    m_TableRun.clear();
    return s;
  }

  void Restore(State &s) {
    m_Part = s.Part;
    m_InMain = s.InMain;
    m_Current = s.Current ? &m_Body.Paragraphs[s.Current - 1] : nullptr;
    m_ParaRun = s.ParaRun;
    m_Fields = std::move(s.Fields);
    m_PendingAnchors = std::move(s.PendingAnchors);
    m_TablePara = std::move(s.TablePara);
    m_TableRun = std::move(s.TableRun);
    m_Out = s.Out;
  }

  // A story's text, maybe with run properties under its styles (a
  // shape's text colour).
  int32_t ReadStory(const xmlNode *container, const std::string &part,
                    const RunProps *base = nullptr) {
    State saved = Save();
    xmlNode *node = m_Node;
    if (base)
      m_TableRun.push_back(*base);
    m_Part = part;
    m_InMain = false;
    m_Current = nullptr;
    Story story;
    m_Out = &story.Content;
    Blocks(container);
    m_Body.Stories.push_back(std::move(story));
    Restore(saved);
    m_Node = node;
    return static_cast<int32_t>(m_Body.Stories.size() - 1);
  }

  // Footnotes or endnotes: their part, kept open while the document is
  // read, with each note's element by id.
  struct Notes {
    std::string Part;
    xmlDoc *Doc = nullptr;
    std::map<long, const xmlNode *> ById;
    void Load(const Package &package, const std::string &main, const char *type,
              const char *element) {
      Part = package.Related(main, type);
      Parsed = std::make_unique<ParsedPart>(package, Part);
      if (!(Doc = Parsed->Doc()))
        return;
      for (const xmlNode *n = Child(xmlDocGetRootElement(Doc), Ns::W, element); n;
           n = Next(n, Ns::W, element))
        if (auto id = Number(Attr(n, Ns::W, "id")))
          ById[*id] = n;
    }
    std::unique_ptr<ParsedPart> Parsed;
  };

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
          ReadTable(n);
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
  // Tables

  // Rows and cells may be wrapped in content controls: their elements, in
  // order.
  static void Collect(const xmlNode *parent, const char *name, std::vector<const xmlNode *> &out) {
    for (const xmlNode *n = parent->children; n; n = n->next) {
      if (Is(n, Ns::W, name))
        out.push_back(n);
      else if (Is(n, Ns::W, "sdt"))
        Collect(Child(n, Ns::W, "sdtContent") ? Child(n, Ns::W, "sdtContent") : n, name, out);
      else if (Is(n, Ns::W, "customXml"))
        Collect(n, name, out);
    }
  }

  void ReadTable(const xmlNode *tbl) {
    const xmlNode *tblPr = Child(tbl, Ns::W, "tblPr");
    const TableStyle &style = m_Styles.TableOf(ChildVal(tblPr, "tblStyle").value_or(""));

    // Which of the style's parts the table uses.
    bool firstRow = true, lastRow = false, firstCol = true, lastCol = false;
    bool rowBands = true, colBands = false;
    if (const xmlNode *look = Child(tblPr, Ns::W, "tblLook")) {
      if (auto v = Attr(look, Ns::W, "val")) {
        const unsigned long bits = std::strtoul(v->c_str(), nullptr, 16);
        firstRow = bits & 0x20;
        lastRow = bits & 0x40;
        firstCol = bits & 0x80;
        lastCol = bits & 0x100;
        rowBands = !(bits & 0x200);
        colBands = !(bits & 0x400);
      }
      auto flag = [&](const char *name, bool &to, bool invert) {
        if (auto v = Attr(look, Ns::W, name))
          to = IsTrue(*v) != invert;
      };
      flag("firstRow", firstRow, false);
      flag("lastRow", lastRow, false);
      flag("firstColumn", firstCol, false);
      flag("lastColumn", lastCol, false);
      flag("noHBand", rowBands, true);
      flag("noVBand", colBands, true);
    }

    struct Table t;
    t.Section = m_SectionIndex;
    if (const xmlNode *grid = Child(tbl, Ns::W, "tblGrid"))
      for (const xmlNode *c = Child(grid, Ns::W, "gridCol"); c; c = Next(c, Ns::W, "gridCol"))
        t.Grid.push_back(TwipsToPoints(Number(Attr(c, Ns::W, "w")).value_or(0)));
    if (const xmlNode *ind = Child(tblPr, Ns::W, "tblInd"))
      if (Attr(ind, Ns::W, "type").value_or("dxa") == "dxa")
        t.Indent = TwipsToPoints(Number(Attr(ind, Ns::W, "w")).value_or(0));
    if (auto jc = ChildVal(tblPr, "jc"))
      t.Alignment = *jc == "center" ? Align::Center
                    : (*jc == "right" || *jc == "end") ? Align::End
                                                       : Align::Start;

    TableFormat whole = style.Whole;
    TableFormat direct;
    direct.Borders = ReadBorders(Child(tblPr, Ns::W, "tblBorders"));
    direct.CellMargins = ReadMargins(Child(tblPr, Ns::W, "tblCellMar"));
    direct.Shading = ReadShading(Child(tblPr, Ns::W, "shd"));
    whole.Borders.Apply(direct.Borders);
    whole.CellMargins.Apply(direct.CellMargins);
    if (direct.Shading)
      whole.Shading = direct.Shading;

    std::vector<const xmlNode *> rows;
    Collect(tbl, "tr", rows);
    uint32_t columns = static_cast<uint32_t>(t.Grid.size());
    // Rows marked as headers at the start count as the first row.
    size_t headerRows = 0;
    while (headerRows < rows.size() &&
           OnOff(Child(rows[headerRows], Ns::W, "trPr"), "tblHeader").value_or(false))
      ++headerRows;
    const size_t firstRows = std::max<size_t>(headerRows, firstRow ? 1 : 0);

    for (size_t r = 0; r < rows.size(); ++r) {
      Row row;
      const xmlNode *trPr = Child(rows[r], Ns::W, "trPr");
      if (const xmlNode *h = Child(trPr, Ns::W, "trHeight")) {
        row.Height = TwipsToPoints(Number(Attr(h, Ns::W, "val")).value_or(0));
        row.Exact = Attr(h, Ns::W, "hRule").value_or("atLeast") == "exact";
      }
      row.Header = r < headerRows;
      row.CantSplit = OnOff(trPr, "cantSplit").value_or(false);
      uint32_t column = static_cast<uint32_t>(Number(ChildVal(trPr, "gridBefore")).value_or(0));

      std::vector<const xmlNode *> cells;
      Collect(rows[r], "tc", cells);
      for (const xmlNode *tc : cells) {
        Cell cell;
        const xmlNode *tcPr = Child(tc, Ns::W, "tcPr");
        cell.Column = column;
        cell.Span = static_cast<uint32_t>(std::max(1L, Number(ChildVal(tcPr, "gridSpan")).value_or(1)));
        column += cell.Span;
        if (const xmlNode *vm = Child(tcPr, Ns::W, "vMerge"))
          cell.Vertical = Attr(vm, Ns::W, "val").value_or("continue") == "restart"
                              ? Cell::Merge::Start
                              : Cell::Merge::Continue;
        if (auto va = ChildVal(tcPr, "vAlign"))
          cell.Valign = *va == "center" ? VAlign::Center : *va == "bottom" ? VAlign::Bottom : VAlign::Top;
        row.Cells.push_back(std::move(cell));
      }
      columns = std::max(columns, column);
      t.Rows.push_back(std::move(row));
    }

    // Each cell's look: the whole table's, then the parts of the style it's
    // in, then its own.
    const size_t lastRowIndex = rows.empty() ? 0 : rows.size() - 1;
    for (size_t r = 0; r < t.Rows.size(); ++r) {
      std::vector<const xmlNode *> cells;
      Collect(rows[r], "tc", cells);
      for (size_t c = 0; c < t.Rows[r].Cells.size(); ++c) {
        Cell &cell = t.Rows[r].Cells[c];
        const bool isFirstRow = r < firstRows, isLastRow = lastRow && r == lastRowIndex && r >= firstRows;
        const bool isFirstCol = firstCol && cell.Column == 0;
        const bool isLastCol = lastCol && cell.Column + cell.Span >= columns;
        const bool top = r == 0, bottom = r == lastRowIndex;
        const bool left = cell.Column == 0, right = cell.Column + cell.Span >= columns;

        TableFormat f = whole;
        std::optional<Border> bTop = top ? whole.Borders.Top : whole.Borders.InsideH;
        std::optional<Border> bBottom = bottom ? whole.Borders.Bottom : whole.Borders.InsideH;
        std::optional<Border> bLeft = left ? whole.Borders.Left : whole.Borders.InsideV;
        std::optional<Border> bRight = right ? whole.Borders.Right : whole.Borders.InsideV;
        auto part = [&](const char *name, bool rowPart) {
          auto it = style.Parts.find(name);
          if (it == style.Parts.end())
            return;
          const TableFormat &p = it->second;
          f.Run.Apply(p.Run);
          f.Para.Apply(p.Para);
          if (p.Shading)
            f.Shading = p.Shading;
          f.CellMargins.Apply(p.CellMargins);
          const BorderSet &b = p.Borders;
          auto take = [](std::optional<Border> &to, const std::optional<Border> &from) {
            if (from)
              to = from;
          };
          if (rowPart) {
            take(bTop, b.Top);
            take(bBottom, b.Bottom);
            take(bLeft, left ? b.Left : b.InsideV);
            take(bRight, right ? b.Right : b.InsideV);
          } else {
            take(bLeft, b.Left);
            take(bRight, b.Right);
            take(bTop, top ? b.Top : b.InsideH);
            take(bBottom, bottom ? b.Bottom : b.InsideH);
          }
        };
        if (colBands && !isFirstCol && !isLastCol) {
          const uint32_t from = firstCol ? 1 : 0;
          const bool odd = ((cell.Column - from) / static_cast<uint32_t>(style.ColumnBand)) % 2 == 0;
          part(odd ? "band1Vert" : "band2Vert", false);
        }
        if (rowBands && !isFirstRow && !isLastRow) {
          const size_t band = (r - firstRows) / static_cast<size_t>(style.RowBand);
          part(band % 2 == 0 ? "band1Horz" : "band2Horz", true);
        }
        if (isFirstCol)
          part("firstCol", false);
        if (isLastCol)
          part("lastCol", false);
        if (isFirstRow)
          part("firstRow", true);
        if (isLastRow)
          part("lastRow", true);
        if (isFirstRow && isFirstCol)
          part("nwCell", true);
        if (isFirstRow && isLastCol)
          part("neCell", true);
        if (isLastRow && isFirstCol)
          part("swCell", true);
        if (isLastRow && isLastCol)
          part("seCell", true);

        const xmlNode *tcPr = Child(cells[c], Ns::W, "tcPr");
        const BorderSet own = ReadBorders(Child(tcPr, Ns::W, "tcBorders"));
        auto pick = [](const std::optional<Border> &mine, const std::optional<Border> &from) {
          return mine ? *mine : from ? *from : Border();
        };
        cell.Top = pick(own.Top, bTop);
        cell.Bottom = pick(own.Bottom, bBottom);
        cell.Left = pick(own.Left, bLeft);
        cell.Right = pick(own.Right, bRight);
        if (auto shd = ReadShading(Child(tcPr, Ns::W, "shd")))
          cell.Shading = *shd;
        else
          cell.Shading = f.Shading.value_or(-1);
        Margins m = f.CellMargins;
        m.Apply(ReadMargins(Child(tcPr, Ns::W, "tcMar")));
        cell.MarginTop = m.Top.value_or(0);
        cell.MarginBottom = m.Bottom.value_or(0);
        cell.MarginLeft = m.Left.value_or(5.4f);
        cell.MarginRight = m.Right.value_or(5.4f);

        // Its paragraphs, with the table's formatting under their own.
        State saved = Save();
        m_TablePara = saved.TablePara;
        m_TableRun = saved.TableRun;
        m_TablePara.push_back(f.Para);
        m_TableRun.push_back(f.Run);
        m_Current = nullptr;
        m_Out = &cell.Content;
        m_Fields = saved.Fields;
        const int32_t backdrop = m_Backdrop;
        if (cell.Shading >= 0)
          m_Backdrop = cell.Shading;
        Blocks(cells[c]);
        m_Backdrop = backdrop;
        saved.Fields = std::move(m_Fields);
        Restore(saved);
      }
    }

    m_Body.Tables.push_back(std::move(t));
    m_Out->push_back({BlockKind::Table, static_cast<uint32_t>(m_Body.Tables.size() - 1)});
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

    // A table's formatting comes under the paragraph's style; the list
    // level's indents over the style's (as Word shows them), and what's set
    // on the paragraph over everything.
    ParaProps props = m_Styles.DefaultPara();
    for (const ParaProps &t : m_TablePara)
      props.Apply(t);
    props.Apply(styled);
    if (list)
      props.Apply(list->Para);
    props.Apply(direct);

    RunProps base = m_Styles.DefaultRun();
    for (const RunProps &t : m_TableRun)
      base.Apply(t);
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
    para.PageBreakBefore = props.PageBreakBefore.value_or(false) && m_InMain && m_TablePara.empty();
    para.Outline = props.Outline.value_or(-1);
    para.Shading = props.Shading.value_or(-1);
    auto shown = [](const std::optional<Border> &b) {
      return b && b->Shown() ? b : std::nullopt;
    };
    para.Borders.Top = shown(props.Borders.Top);
    para.Borders.Bottom = shown(props.Borders.Bottom);
    para.Borders.Left = shown(props.Borders.Left);
    para.Borders.Right = shown(props.Borders.Right);
    para.Borders.InsideH = shown(props.Borders.InsideH);
    para.Tabs = props.Tabs;
    para.MarkFont = mark.Font.value_or("Times New Roman");
    para.MarkSize = mark.Size.value_or(10.0f);
    para.Section = m_SectionIndex;
    if (m_Record)
      para.Element = const_cast<xmlNode *>(p);
    m_Node = nullptr;

    m_Body.Paragraphs.push_back(std::move(para));
    m_Current = &m_Body.Paragraphs.back();
    m_Container.resize(m_Body.Paragraphs.size(), nullptr);
    m_Container.back() = p->parent;
    const uint32_t index = static_cast<uint32_t>(m_Body.Paragraphs.size() - 1);
    m_Out->push_back({BlockKind::Paragraph, index});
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

    // Its mark inserted or deleted, its formatting changed.
    if (pPr && m_Current) {
      const uint32_t end = static_cast<uint32_t>(m_Current->Text.size());
      if (const xmlNode *markProps = Child(pPr, Ns::W, "rPr"))
        for (const char *kind : {"ins", "del", "moveTo", "moveFrom"})
          if (const xmlNode *mark = Child(markProps, Ns::W, kind)) {
            const bool inserted = kind[0] == 'i' || !std::strcmp(kind, "moveTo");
            m_Current->Changes.push_back(
                {end, end, inserted ? RevisionKind::MarkInserted : RevisionKind::MarkDeleted,
                 AuthorOf(mark), Attr(mark, Ns::W, "date").value_or(""),
                 const_cast<xmlNode *>(mark)});
          }
      if (const xmlNode *changed = Child(pPr, Ns::W, "pPrChange"))
        m_Current->Changes.push_back({m_Current->Lead, end, RevisionKind::ParagraphFormatted,
                                      AuthorOf(changed), Attr(changed, Ns::W, "date").value_or(""),
                                      const_cast<xmlNode *>(changed)});
    }

    if (pPr && m_InMain && m_TablePara.empty())
      if (const xmlNode *sect = Child(pPr, Ns::W, "sectPr")) {
        m_Body.Sections.push_back(ReadSection(sect));
        ++m_SectionIndex;
        // An empty paragraph that's only there to end a section takes no
        // room: Word doesn't show it.
        const Paragraph &last = m_Body.Paragraphs.back();
        if (m_Current == &last && last.Text.empty() && last.Floats.empty() &&
            !last.Continued && m_Out->size() > 1 &&
            m_Out->back().Kind == BlockKind::Paragraph && m_Out->back().Index == index) {
          for (const Anchor &a : last.Anchors)
            m_PendingAnchors.push_back(a.Name);
          m_Body.Paragraphs.pop_back();
          m_Out->pop_back();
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
    next.Element = cur.Element;
    next.BreakBefore = m_Record ? m_Node : nullptr;
    m_Current->After = 0;
    m_Body.Paragraphs.push_back(std::move(next));
    m_Current = &m_Body.Paragraphs.back();
    m_Container.resize(m_Body.Paragraphs.size(), nullptr);
    m_Container.back() = m_Container[m_Container.size() - 2];
    m_Out->push_back({BlockKind::Paragraph, static_cast<uint32_t>(m_Body.Paragraphs.size() - 1)});
  }

  // Text, links and fields: what can be in a paragraph.
  void Inline(const xmlNode *container) {
    for (const xmlNode *n = container->children; n; n = n->next) {
      if (n->type != XML_ELEMENT_NODE)
        continue;
      m_Node = nullptr;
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
          const std::string instr = Trim(Attr(n, Ns::W, "instr").value_or(""));
          const std::string target = HyperlinkTarget(instr);
          const uint32_t start = static_cast<uint32_t>(m_Current->Text.size());
          const size_t in = Here();
          Inline(n);
          if (Here() == in)
            FieldDone(instr, target, start);
        } else if (!std::strcmp(name, "ins") || !std::strcmp(name, "moveTo")) {
          Revise(n, 1);
        } else if (!std::strcmp(name, "del") || !std::strcmp(name, "moveFrom")) {
          Revise(n, -1);
        } else if (!std::strcmp(name, "commentRangeStart")) {
          CommentStart(n);
        } else if (!std::strcmp(name, "commentRangeEnd")) {
          CommentEnd(n);
        } else if (!std::strcmp(name, "smartTag") || !std::strcmp(name, "customXml") ||
                   !std::strcmp(name, "dir") || !std::strcmp(name, "bdo")) {
          Inline(n);
        } else if (!std::strcmp(name, "sdt")) {
          if (const xmlNode *content = Child(n, Ns::W, "sdtContent")) {
            // A page number put in as one (Word's gallery's): for an
            // editor, one thing, as a picture is.
            const bool whole = m_Record && m_Current && PageNumberControl(n);
            const uint32_t start = m_Current ? static_cast<uint32_t>(m_Current->Text.size()) : 0;
            const size_t sources = m_Current ? m_Current->Sources.size() : 0;
            const size_t in = Here();
            Inline(content);
            if (whole && Here() == in && m_Current->Text.size() > start) {
              m_Current->Sources.resize(sources);
              m_Current->Sources.push_back({start, static_cast<uint32_t>(m_Current->Text.size()),
                                            const_cast<xmlNode *>(n), SourceKind::Object});
            }
          }
        } else if (!std::strcmp(name, "bookmarkStart")) {
          Bookmark(n, false);
        }
      } else if (ns == Ns::MC && !std::strcmp(name, "AlternateContent")) {
        if (const xmlNode *chosen = Choose(n))
          Inline(chosen);
      } else if (ns == Ns::M && (!std::strcmp(name, "oMath") || !std::strcmp(name, "oMathPara"))) {
        Math(n);
      }
    }
  }

  static bool PageNumberControl(const xmlNode *sdt) {
    const xmlNode *gallery =
        Child(Child(Child(sdt, Ns::W, "sdtPr"), Ns::W, "docPartObj"), Ns::W, "docPartGallery");
    const std::string value = gallery ? Attr(gallery, Ns::W, "val").value_or("") : "";
    return value.rfind("Page Numbers", 0) == 0;
  }

  // A field's result has been read, from start to here: a link, or text
  // that depends on the page.
  void FieldDone(const std::string &instr, const std::string &target, uint32_t start) {
    if (!m_Current)
      return;
    const uint32_t end = static_cast<uint32_t>(m_Current->Text.size());
    if (end <= start)
      return;
    if (!target.empty()) {
      m_Current->Links.push_back({start, end, target});
      return;
    }
    std::string word = instr.substr(0, instr.find(' '));
    std::transform(word.begin(), word.end(), word.begin(), ::toupper);
    if (word == "PAGE")
      m_Current->Fields.push_back({start, end, FieldKind::Page});
    else if (word == "NUMPAGES")
      m_Current->Fields.push_back({start, end, FieldKind::NumPages});
    else if (word == "SECTIONPAGES")
      m_Current->Fields.push_back({start, end, FieldKind::SectionPages});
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
        if (const xmlNode *t = Child(c, Ns::M, "t")) {
          m_Node = const_cast<xmlNode *>(t);
          AddText(TextOf(t), rp);
          m_Node = nullptr;
        }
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
    const xmlNode *changed = Child(rPr, Ns::W, "rPrChange");
    const size_t in = Here();
    const uint32_t start = m_Current ? static_cast<uint32_t>(m_Current->Text.size()) : 0;
    RunContent(r, rp);
    if (changed && m_Current && Here() == in && m_Current->Text.size() > start)
      m_Current->Changes.push_back({start, static_cast<uint32_t>(m_Current->Text.size()),
                                    RevisionKind::Formatted, AuthorOf(changed),
                                    Attr(changed, Ns::W, "date").value_or(""),
                                    const_cast<xmlNode *>(changed)});
  }

  void Note(const xmlNode *n, const RunProps &rp, bool endnote) {
    Notes &notes = endnote ? m_Endnotes : m_Footnotes;
    int &count = endnote ? m_EndnoteCount : m_FootnoteCount;
    auto custom = Attr(n, Ns::W, "customMarkFollows");
    const bool own = custom && IsTrue(*custom);
    std::string mark;
    if (!own)
      mark = endnote ? FormatNumber(++count, "lowerRoman") : std::to_string(++count);
    if (!m_Current || !Visible())
      return;
    const uint32_t at = static_cast<uint32_t>(m_Current->Text.size());
    AddText(mark, rp);
    auto it = notes.ById.find(Number(Attr(n, Ns::W, "id")).value_or(-999));
    if (it == notes.ById.end())
      return;
    const std::string saved = m_NoteMark;
    m_NoteMark = mark;
    const size_t here = Here();
    const int32_t story = ReadStory(it->second, notes.Part);
    m_NoteMark = saved;
    m_Current = &m_Body.Paragraphs[here - 1];
    m_Current->Notes.push_back({at, static_cast<uint32_t>(story), endnote});
    if (endnote)
      m_Body.Endnotes.push_back(static_cast<uint32_t>(story));
  }

  void RunContent(const xmlNode *r, const RunProps &rp) {
    for (const xmlNode *n = r->children; n; n = n->next) {
      if (n->type != XML_ELEMENT_NODE)
        continue;
      m_Node = const_cast<xmlNode *>(n);
      const Ns ns = NamespaceOf(n);
      const char *name = reinterpret_cast<const char *>(n->name);
      if (ns == Ns::MC && !std::strcmp(name, "AlternateContent")) {
        if (const xmlNode *chosen = Choose(n))
          RunContent(chosen, rp);
        continue;
      }
      if (ns != Ns::W)
        continue;
      if (!std::strcmp(name, "t") || !std::strcmp(name, "delText")) {
        AddText(TextOf(n), rp);
      } else if (!std::strcmp(name, "tab") || !std::strcmp(name, "ptab")) {
        AddText("\t", rp);
      } else if (!std::strcmp(name, "br")) {
        const std::string type = Attr(n, Ns::W, "type").value_or("textWrapping");
        if ((type == "page" || type == "column") && m_InMain && m_TablePara.empty()) {
          if (Visible() && !rp.Hidden.value_or(false))
            PageBreak();
        } else if (type != "page" && type != "column") {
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
          // A form's check box shows as one, whatever the field's result.
          if (xmlNode *box = Child(Child(n, Ns::W, "ffData"), Ns::W, "checkBox")) {
            const bool on = OnOff(box, "checked").value_or(OnOff(box, "default").value_or(false));
            AddText(on ? "\xE2\x98\x92" : "\xE2\x98\x90", rp);
          }
          m_Fields.push_back({});
        } else if (type == "separate" && !m_Fields.empty()) {
          Field &f = m_Fields.back();
          f.Separated = true;
          f.Instr = Trim(f.Instr);
          f.Target = HyperlinkTarget(f.Instr);
          f.In = Here();
          f.Start = m_Current ? static_cast<uint32_t>(m_Current->Text.size()) : 0;
        } else if (type == "end" && !m_Fields.empty()) {
          Field f = m_Fields.back();
          m_Fields.pop_back();
          if (f.Separated && f.In && f.In == Here())
            FieldDone(f.Instr, f.Target, f.Start);
        }
      } else if (!std::strcmp(name, "commentReference")) {
        CommentEnd(n);
      } else if (!std::strcmp(name, "instrText") || !std::strcmp(name, "delInstrText")) {
        if (!m_Fields.empty() && !m_Fields.back().Separated)
          m_Fields.back().Instr += TextOf(n);
      } else if (!std::strcmp(name, "drawing")) {
        Drawing(n, rp);
      } else if (!std::strcmp(name, "pict") || !std::strcmp(name, "object")) {
        Vml(n, rp);
      } else if (!std::strcmp(name, "footnoteReference")) {
        Note(n, rp, false);
      } else if (!std::strcmp(name, "endnoteReference")) {
        Note(n, rp, true);
      } else if (!std::strcmp(name, "footnoteRef") || !std::strcmp(name, "endnoteRef")) {
        AddText(m_NoteMark, rp);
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
    s.AutoColour = !rp.Colour || rp.AutoColour.value_or(false);
    if (rp.Colour && !rp.AutoColour.value_or(false)) {
      s.Colour = *rp.Colour;
    } else {
      // "Automatic" text is black, or white on a dark background.
      int32_t bg = s.Background >= 0 ? s.Background : m_Current ? m_Current->Shading : -1;
      if (bg < 0)
        bg = m_Backdrop;
      if (bg >= 0) {
        const int r = (bg >> 16) & 0xFF, g = (bg >> 8) & 0xFF, b = bg & 0xFF;
        s.Colour = (r * 299 + g * 587 + b * 114) / 1000 < 100 ? 0xFFFFFF : 0;
      }
    }
    const int8_t va = rp.VertAlign.value_or(0);
    s.VertAlign = va;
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
           a.Rise == b.Rise && a.Spacing == b.Spacing && a.Scale == b.Scale &&
           a.VertAlign == b.VertAlign && a.Change == b.Change && a.ChangeAuthor == b.ChangeAuthor &&
           a.AutoColour == b.AutoColour;
  }

  // force: text made here (a list marker), shown even inside a field's
  // instructions.
  void AddText(const std::string &text, const RunProps &rp, bool force = false) {
    if (!m_Current || text.empty())
      return;
    if (!force && (!Visible() || rp.Hidden.value_or(false)))
      return;
    Span span = SpanOf(rp);
    if (!force) {
      span.Change = m_Change;
      span.ChangeAuthor = m_ChangeAuthor;
    }
    span.Start = static_cast<uint32_t>(m_Current->Text.size());
    m_Current->Text += text;
    span.End = static_cast<uint32_t>(m_Current->Text.size());
    if (m_Record && m_Node && !force) {
      // Text made up for a field (a check box) isn't the field's.
      const char *name = reinterpret_cast<const char *>(m_Node->name);
      if (std::strcmp(name, "fldChar") != 0) {
        const SourceKind kind = !std::strcmp(name, "t") || !std::strcmp(name, "delText") ? SourceKind::Text
                                : !std::strcmp(name, "tab") || !std::strcmp(name, "ptab") ? SourceKind::Tab
                                : !std::strcmp(name, "br") || !std::strcmp(name, "cr")    ? SourceKind::Break
                                                                                          : SourceKind::Object;
        m_Current->Sources.push_back({span.Start, span.End, m_Node, kind});
      }
    }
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

  // ---------------------------------------------------------------------
  // Drawings

  // A shape's place in its group, in the group's own units: a:xfrm's
  // offset and size.
  struct Box {
    double X = 0, Y = 0, W = 0, H = 0;
  };
  static Box XfrmBox(const xmlNode *xfrm, const char *off = "off", const char *ext = "ext") {
    Box b;
    if (const xmlNode *o = Child(xfrm, Ns::A, off)) {
      b.X = static_cast<double>(Number(Plain(o, "x")).value_or(0));
      b.Y = static_cast<double>(Number(Plain(o, "y")).value_or(0));
    }
    if (const xmlNode *e = Child(xfrm, Ns::A, ext)) {
      b.W = static_cast<double>(Number(Plain(e, "cx")).value_or(0));
      b.H = static_cast<double>(Number(Plain(e, "cy")).value_or(0));
    }
    return b;
  }

  static void ReadTransform(const xmlNode *xfrm, Float &f) {
    if (!xfrm)
      return;
    f.Rotation = static_cast<float>(Number(Plain(xfrm, "rot")).value_or(0)) / 60000.0f;
    if (auto h = Plain(xfrm, "flipH"))
      f.FlipH = IsTrue(*h);
    if (auto v = Plain(xfrm, "flipV"))
      f.FlipV = IsTrue(*v);
  }

  void ReadPicture(const xmlNode *pic, Float &f) {
    f.Kind = FloatKind::Picture;
    const xmlNode *fill = Child(pic, Ns::Pic, "blipFill");
    f.Part = ImagePart(Attr(Child(fill, Ns::A, "blip"), Ns::R, "embed"));
    if (const xmlNode *crop = Child(fill, Ns::A, "srcRect")) {
      auto frac = [&](const char *n) {
        return std::clamp(static_cast<float>(Number(Plain(crop, n)).value_or(0)) / 100000.0f,
                          0.0f, 0.95f);
      };
      f.CropLeft = frac("l");
      f.CropTop = frac("t");
      f.CropRight = frac("r");
      f.CropBottom = frac("b");
    }
    ReadTransform(Child(Child(pic, Ns::Pic, "spPr"), Ns::A, "xfrm"), f);
    if (f.Part.empty())
      f.Label = "Picture";
  }

  void ReadShape(const xmlNode *wsp, Float &f) {
    f.Kind = FloatKind::Shape;
    const xmlNode *spPr = Child(wsp, Ns::WPS, "spPr");
    const xmlNode *style = Child(wsp, Ns::WPS, "style");
    ReadTransform(Child(spPr, Ns::A, "xfrm"), f);
    const std::string prst = Plain(Child(spPr, Ns::A, "prstGeom"), "prst").value_or("rect");
    if (prst == "ellipse")
      f.Shape = Geometry::Ellipse;
    else if (prst.find("oundRect") != std::string::npos)
      f.Shape = Geometry::RoundRect;
    else if (prst == "line" || prst.find("Connector") != std::string::npos)
      f.Shape = Geometry::Line;
    else if (prst == "triangle" || prst == "rtTriangle")
      f.Shape = Geometry::Triangle;
    else if (prst == "diamond")
      f.Shape = Geometry::Diamond;
    else if (prst == "rightArrow")
      f.Shape = Geometry::RightArrow;
    else if (prst == "leftArrow")
      f.Shape = Geometry::LeftArrow;
    else if (prst == "upArrow")
      f.Shape = Geometry::UpArrow;
    else if (prst == "downArrow")
      f.Shape = Geometry::DownArrow;

    // Fill: its own, or the style's.
    if (Child(spPr, Ns::A, "noFill")) {
      f.Fill = -1;
    } else if (const xmlNode *solid = Child(spPr, Ns::A, "solidFill")) {
      f.Fill = ReadColour(solid, m_Theme);
    } else if (const xmlNode *grad = Child(spPr, Ns::A, "gradFill")) {
      f.Fill = ReadColour(Child(Child(grad, Ns::A, "gsLst"), Ns::A, "gs"), m_Theme);
    } else if (const xmlNode *blip = Child(spPr, Ns::A, "blipFill")) {
      f.Kind = FloatKind::Picture;
      f.Part = ImagePart(Attr(Child(blip, Ns::A, "blip"), Ns::R, "embed"));
    } else if (const xmlNode *ref = Child(style, Ns::A, "fillRef")) {
      if (Number(Plain(ref, "idx")).value_or(0) > 0)
        f.Fill = ReadColour(ref, m_Theme);
    }
    // Outline: its own, or the style's.
    const xmlNode *ln = Child(spPr, Ns::A, "ln");
    const xmlNode *lnRef = Child(style, Ns::A, "lnRef");
    const long lnIdx = Number(Plain(lnRef, "idx")).value_or(0);
    f.LineWidth = lnIdx >= 3 ? 1.5f : lnIdx == 2 ? 1.0f : 0.5f;
    if (ln && Plain(ln, "w"))
      f.LineWidth = EmuToPoints(Number(Plain(ln, "w")).value_or(9525));
    if (ln && Child(ln, Ns::A, "noFill"))
      f.Line = -1;
    else if (const xmlNode *solid = Child(ln, Ns::A, "solidFill"))
      f.Line = ReadColour(solid, m_Theme);
    else if (lnRef && lnIdx > 0)
      f.Line = ReadColour(lnRef, m_Theme);

    // Text in it, in the style's colour unless it says otherwise.
    RunProps text;
    if (const int32_t colour = ReadColour(Child(style, Ns::A, "fontRef"), m_Theme); colour >= 0)
      text.Colour = static_cast<uint32_t>(colour);
    if (const xmlNode *box = Child(wsp, Ns::WPS, "txbx"))
      if (const xmlNode *content = Child(box, Ns::W, "txbxContent")) {
        const int32_t backdrop = m_Backdrop;
        if (f.Fill >= 0)
          m_Backdrop = f.Fill;
        f.Story = ReadStory(content, m_Part, &text);
        m_Backdrop = backdrop;
      }
    if (const xmlNode *body = Child(wsp, Ns::WPS, "bodyPr")) {
      auto inset = [&](const char *name, float &to) {
        if (auto v = Number(Plain(body, name)))
          to = EmuToPoints(*v);
      };
      inset("lIns", f.InsetLeft);
      inset("tIns", f.InsetTop);
      inset("rIns", f.InsetRight);
      inset("bIns", f.InsetBottom);
      const std::string anchor = Plain(body, "anchor").value_or("t");
      f.TextAnchor = anchor == "ctr" ? VAlign::Center : anchor == "b" ? VAlign::Bottom : VAlign::Top;
    }
  }

  // A group's drawings, placed in its box (width by height points) by its
  // own coordinates (a:chOff, a:chExt).
  void ReadGroup(const xmlNode *group, const xmlNode *grpSpPr, Float &f) {
    f.Kind = FloatKind::Group;
    const xmlNode *xfrm = Child(grpSpPr, Ns::A, "xfrm");
    ReadTransform(xfrm, f);
    const Box child = XfrmBox(xfrm, "chOff", "chExt");
    const double sx = child.W > 0 ? f.Width / child.W : 0, sy = child.H > 0 ? f.Height / child.H : 0;
    for (const xmlNode *c = group->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE)
        continue;
      const xmlNode *node = c;
      if (Is(c, Ns::MC, "AlternateContent")) {
        const xmlNode *chosen = Choose(c);
        node = nullptr;
        for (const xmlNode *k = chosen ? chosen->children : nullptr; k && !node; k = k->next)
          if (k->type == XML_ELEMENT_NODE)
            node = k;
        if (!node)
          continue;
      }
      const xmlNode *props = nullptr;
      if (Is(node, Ns::WPS, "wsp"))
        props = Child(node, Ns::WPS, "spPr");
      else if (Is(node, Ns::Pic, "pic"))
        props = Child(node, Ns::Pic, "spPr");
      else if (Is(node, Ns::WPG, "grpSp"))
        props = Child(node, Ns::WPG, "grpSpPr");
      else
        continue;
      const Box b = XfrmBox(Child(props, Ns::A, "xfrm"));
      Float kid;
      kid.X = static_cast<float>((b.X - child.X) * sx);
      kid.Y = static_cast<float>((b.Y - child.Y) * sy);
      kid.Width = static_cast<float>(b.W * sx);
      kid.Height = static_cast<float>(b.H * sy);
      if (Is(node, Ns::WPS, "wsp"))
        ReadShape(node, kid);
      else if (Is(node, Ns::Pic, "pic"))
        ReadPicture(node, kid);
      else
        ReadGroup(node, props, kid);
      f.Children.push_back(std::move(kid));
    }
  }

  // What a wp:inline or wp:anchor shows, at the size it's given; false if
  // it's nothing that can be shown.
  bool ReadGraphic(const xmlNode *frame, Float &f) {
    if (const xmlNode *extent = Child(frame, Ns::WP, "extent")) {
      f.Width = EmuToPoints(Number(Plain(extent, "cx")).value_or(0));
      f.Height = EmuToPoints(Number(Plain(extent, "cy")).value_or(0));
    }
    if (auto hidden = Plain(Child(frame, Ns::WP, "docPr"), "hidden"); hidden && IsTrue(*hidden))
      return false;
    const xmlNode *data = Child(Child(frame, Ns::A, "graphic"), Ns::A, "graphicData");
    if (!data)
      return false;
    const std::string uri = Plain(data, "uri").value_or("");
    if (const xmlNode *pic = Child(data, Ns::Pic, "pic")) {
      ReadPicture(pic, f);
    } else if (const xmlNode *wsp = Child(data, Ns::WPS, "wsp")) {
      ReadShape(wsp, f);
    } else if (const xmlNode *group = Child(data, Ns::WPG, "wgp")) {
      ReadGroup(group, Child(group, Ns::WPG, "grpSpPr"), f);
    } else if (uri.find("/chart") != std::string::npos) {
      f.Kind = FloatKind::Box;
      f.Label = "Chart";
      // Drawn from the numbers its part keeps.
      if (auto id = Attr(Child(data, Ns::C, "chart"), Ns::R, "id")) {
        const Relationships &rels = m_Package.RelationshipsOf(m_Part);
        auto it = rels.find(*id);
        if (it != rels.end() && !it->second.External) {
          ParsedPart part(m_Package, it->second.Target);
          Chart chart;
          if (ReadChart(part.Doc(), m_Theme, chart)) {
            m_Body.Charts.push_back(std::move(chart));
            f.Chart = static_cast<int32_t>(m_Body.Charts.size() - 1);
          }
        }
      }
    } else if (uri.find("/diagram") != std::string::npos) {
      f.Kind = FloatKind::Box;
      f.Label = "Diagram";
    } else {
      return false;
    }
    return f.Width > 0 && f.Height > 0;
  }

  void Drawing(const xmlNode *d, const RunProps &rp) {
    if (!m_Current || !Visible() || rp.Hidden.value_or(false))
      return;
    if (const xmlNode *frame = Child(d, Ns::WP, "inline")) {
      Float f;
      if (!ReadGraphic(frame, f))
        return;
      Picture pic;
      pic.Width = f.Width;
      pic.Height = f.Height;
      if (f.Kind == FloatKind::Picture && f.Rotation == 0 && !f.FlipH && !f.FlipV) {
        pic.Part = f.Part;
        pic.CropLeft = f.CropLeft;
        pic.CropTop = f.CropTop;
        pic.CropRight = f.CropRight;
        pic.CropBottom = f.CropBottom;
        pic.Label = f.Label;
      } else {
        f.Para = static_cast<uint32_t>(Here() - 1);
        m_Body.Floats.push_back(std::move(f));
        pic.Drawing = static_cast<int32_t>(m_Body.Floats.size() - 1);
      }
      AddPicture(std::move(pic), rp);
      return;
    }
    const xmlNode *frame = Child(d, Ns::WP, "anchor");
    if (!frame)
      return;
    Float f;
    const size_t here = Here();
    if (!ReadGraphic(frame, f))
      return;
    m_Current = &m_Body.Paragraphs[here - 1]; // Text boxes add paragraphs
    f.Para = static_cast<uint32_t>(here - 1);
    if (auto behind = Plain(frame, "behindDoc"))
      f.Behind = IsTrue(*behind);
    auto dist = [&](const char *name, float &to) {
      if (auto v = Number(Plain(frame, name)))
        to = EmuToPoints(*v);
    };
    dist("distL", f.DistLeft);
    dist("distR", f.DistRight);
    dist("distT", f.DistTop);
    dist("distB", f.DistBottom);
    if (Child(frame, Ns::WP, "wrapTopAndBottom"))
      f.Wrapping = Wrap::TopBottom;
    else if (Child(frame, Ns::WP, "wrapSquare") || Child(frame, Ns::WP, "wrapTight") ||
             Child(frame, Ns::WP, "wrapThrough"))
      f.Wrapping = Wrap::Square;

    auto simple = Plain(frame, "simplePos");
    if (simple && IsTrue(*simple)) {
      const xmlNode *pos = Child(frame, Ns::WP, "simplePos");
      f.RelH = HRelative::Page;
      f.RelV = VRelative::Page;
      f.X = EmuToPoints(Number(Plain(pos, "x")).value_or(0));
      f.Y = EmuToPoints(Number(Plain(pos, "y")).value_or(0));
    } else {
      if (const xmlNode *h = Child(frame, Ns::WP, "positionH")) {
        const std::string rel = Plain(h, "relativeFrom").value_or("column");
        f.RelH = rel == "page"                                      ? HRelative::Page
                 : rel == "margin"                                  ? HRelative::Margin
                 : rel == "character"                               ? HRelative::Character
                 : rel == "leftMargin" || rel == "insideMargin"     ? HRelative::LeftMargin
                 : rel == "rightMargin" || rel == "outsideMargin"   ? HRelative::RightMargin
                                                                    : HRelative::Column;
        if (const xmlNode *off = Child(h, Ns::WP, "posOffset"))
          f.X = EmuToPoints(Number(TextOf(off)).value_or(0));
        else if (const xmlNode *al = Child(h, Ns::WP, "align")) {
          const std::string a = TextOf(al);
          f.AlignH = a == "center" ? 1 : (a == "right" || a == "outside") ? 2 : 0;
        }
      }
      if (const xmlNode *v = Child(frame, Ns::WP, "positionV")) {
        const std::string rel = Plain(v, "relativeFrom").value_or("paragraph");
        f.RelV = rel == "page"                                    ? VRelative::Page
                 : rel == "margin"                                ? VRelative::Margin
                 : rel == "line"                                  ? VRelative::Line
                 : rel == "topMargin" || rel == "insideMargin"    ? VRelative::TopMargin
                 : rel == "bottomMargin" || rel == "outsideMargin" ? VRelative::BottomMargin
                                                                  : VRelative::Paragraph;
        if (const xmlNode *off = Child(v, Ns::WP, "posOffset"))
          f.Y = EmuToPoints(Number(TextOf(off)).value_or(0));
        else if (const xmlNode *al = Child(v, Ns::WP, "align")) {
          const std::string a = TextOf(al);
          f.AlignV = a == "center" ? 1 : (a == "bottom" || a == "outside") ? 2 : 0;
        }
      }
    }
    m_Body.Floats.push_back(std::move(f));
    m_Current->Floats.push_back(static_cast<uint32_t>(m_Body.Floats.size() - 1));
  }

  // An old-style (VML) picture: v:shape with v:imagedata.
  void Vml(const xmlNode *n, const RunProps &rp) {
    for (const xmlNode *c = n->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE || NamespaceOf(c) != Ns::V)
        continue;
      const xmlNode *image = Child(c, Ns::V, "imagedata");
      if (!image)
        continue;
      const std::string style = Plain(c, "style").value_or("");
      // Positioned ones are left for now: they'd land in the middle of the
      // text.
      if (style.find("position:absolute") != std::string::npos)
        continue;
      Picture pic;
      pic.Width = StyleLength(style, "width");
      pic.Height = StyleLength(style, "height");
      pic.Part = ImagePart(Attr(image, Ns::R, "id"));
      if (pic.Part.empty())
        pic.Label = "Picture";
      AddPicture(std::move(pic), rp);
    }
  }

  const Package &m_Package;
  Body &m_Body;
  std::string m_Main, m_Part;
  Theme m_Theme;
  Styles m_Styles;
  Numbering m_Numbering;
  Notes m_Footnotes, m_Endnotes;
  std::map<std::string, int32_t> m_PartStories;
  bool m_InMain = false;
  DOCX::Blocks *m_Out = nullptr;
  Paragraph *m_Current = nullptr;
  RunProps m_ParaRun;
  std::vector<Field> m_Fields;
  std::vector<std::string> m_PendingAnchors;
  std::vector<ParaProps> m_TablePara; // Tables' formatting, outermost first
  std::vector<RunProps> m_TableRun;
  int32_t m_Backdrop = -1; // What's behind the text being read: a cell's shading, a shape's fill
  bool m_Record = false;     // Paragraphs' sources, for an editor
  xmlNode *m_Node = nullptr; // The element whose text is being added
  uint32_t m_SectionIndex = 0;
  int m_FootnoteCount = 0, m_EndnoteCount = 0;
  std::string m_NoteMark;
  // Tracked changes the text being read is in, and comments.
  int8_t m_Change = 0;
  uint8_t m_ChangeAuthor = 0;
  std::map<std::string, uint32_t> m_CommentIndex;
  std::map<std::string, std::pair<uint32_t, uint32_t>> m_CommentStart;
  std::vector<const xmlNode *> m_Container; // Each paragraph's parent element
};

uint32_t AuthorColour(uint32_t author) {
  static const uint32_t colours[] = {0xB5082E, 0x1F5FB0, 0x2E7D32, 0x7B2FBE,
                                     0xC25E00, 0x00838F, 0xAD1457, 0x5D6B2F};
  return colours[author % (sizeof colours / sizeof colours[0])];
}

uint32_t AuthorTint(uint32_t author) {
  const uint32_t c = AuthorColour(author);
  auto mix = [&](int shift) { return ((((c >> shift) & 0xFF) * 22 + 255 * 78) / 100) << shift; };
  return mix(16) | mix(8) | mix(0);
}

bool ReadBody(const Package &package, Body &out, std::string &message, bool sources) {
  out = Body();
  Reader reader(package, out);
  reader.RecordSources(sources);
  return reader.Read(message);
}

} // namespace DOCX
