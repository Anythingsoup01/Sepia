// Text bodies: paragraphs of runs, laid out with Pango in a shape's text box
// as PowerPoint lays them out (its level styles, bullets and numbering,
// indents, spacing, autofit's shrinking, the box's anchor and insets).
#include "PPTX/PPTXDocument.h"

#include "DOCX/Xml.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PPTX {

using DOCX::Child;
using DOCX::Ns;

namespace {

inline int ToUnits(double points) { return static_cast<int>(std::lround(points * PANGO_SCALE)); }
inline double ToPoints(int units) { return static_cast<double>(units) / PANGO_SCALE; }

bool IsA(const xmlNode *n, const char *name) { return DOCX::Is(n, Ns::A, name); }

struct RunStyle {
  std::optional<double> Size; // Points
  std::optional<bool> Bold, Italic;
  std::optional<std::string> Underline, Strike, Cap, Latin, Symbol;
  std::optional<double> Baseline; // Share of the size, + up
  std::optional<double> Spacing;  // Points between letters
  std::optional<Rgba> Colour, Highlight;
  bool Hidden = false; // a:noFill: not drawn

  void Apply(const xmlNode *rPr, const ColourContext &colours) {
    if (!rPr)
      return;
    if (auto v = Long(rPr, "sz"))
      Size = *v / 100.0;
    if (auto v = Text(rPr, "b"))
      Bold = DOCX::IsTrue(*v);
    if (auto v = Text(rPr, "i"))
      Italic = DOCX::IsTrue(*v);
    if (auto v = Text(rPr, "u"))
      Underline = *v;
    if (auto v = Text(rPr, "strike"))
      Strike = *v;
    if (auto v = Text(rPr, "cap"))
      Cap = *v;
    if (auto v = Long(rPr, "baseline"))
      Baseline = *v / 100000.0;
    if (auto v = Long(rPr, "spc"))
      Spacing = *v / 100.0;
    if (auto f = Text(Child(rPr, Ns::A, "latin"), "typeface"))
      if (!f->empty())
        Latin = *f;
    if (auto f = Text(Child(rPr, Ns::A, "sym"), "typeface"))
      if (!f->empty())
        Symbol = *f;
    for (const xmlNode *c = rPr->children; c; c = c->next) {
      if (IsA(c, "solidFill")) {
        if (auto col = ReadColour(c, colours))
          Colour = *col, Hidden = false;
      } else if (IsA(c, "gradFill")) {
        const xmlNode *gs = Child(Child(c, Ns::A, "gsLst"), Ns::A, "gs");
        if (auto col = ReadColour(gs, colours))
          Colour = *col, Hidden = false;
      } else if (IsA(c, "noFill")) {
        Hidden = true;
      } else if (IsA(c, "highlight")) {
        if (auto col = ReadColour(c, colours))
          Highlight = *col;
      }
    }
  }
};

struct ParaStyle {
  std::optional<char> Align;
  std::optional<double> MarL, Indent;
  // Spacing: a share of the line (Pct) or points.
  struct Space {
    bool Pct = true;
    double Value = 1.0;
  };
  std::optional<Space> Line, Before, After;
  std::optional<int> Bullet; // 0 none, 1 a character, 2 numbering
  std::string BulletChar, BulletFont, AutoNum;
  long StartAt = 1;
  std::optional<Rgba> BulletColour;
  std::optional<double> BulletPct, BulletPts;
  bool BulletFontFollowsText = true;
  std::optional<double> DefaultTab;
  std::vector<std::pair<double, char>> Tabs;
  RunStyle Run;

  static std::optional<Space> ReadSpace(const xmlNode *n) {
    if (!n)
      return std::nullopt;
    if (const xmlNode *pct = Child(n, Ns::A, "spcPct"))
      return Space{true, Long(pct, "val").value_or(100000) / 100000.0};
    if (const xmlNode *pts = Child(n, Ns::A, "spcPts"))
      return Space{false, Long(pts, "val").value_or(0) / 100.0};
    return std::nullopt;
  }

  void Apply(const xmlNode *pPr, const ColourContext &colours) {
    if (!pPr)
      return;
    if (auto v = Text(pPr, "algn"))
      Align = *v == "ctr" ? 'c' : *v == "r" ? 'r' : *v == "just" ? 'j' : *v == "dist" ? 'd' : 'l';
    if (auto v = Long(pPr, "marL"))
      MarL = Emu(*v);
    if (auto v = Long(pPr, "indent"))
      Indent = Emu(*v);
    if (auto v = Long(pPr, "defTabSz"))
      DefaultTab = Emu(*v);
    if (auto s = ReadSpace(Child(pPr, Ns::A, "lnSpc")))
      Line = s;
    if (auto s = ReadSpace(Child(pPr, Ns::A, "spcBef")))
      Before = s;
    if (auto s = ReadSpace(Child(pPr, Ns::A, "spcAft")))
      After = s;
    for (const xmlNode *c = pPr->children; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE || DOCX::NamespaceOf(c) != Ns::A)
        continue;
      const std::string name = reinterpret_cast<const char *>(c->name);
      if (name == "buNone") {
        Bullet = 0;
      } else if (name == "buChar") {
        Bullet = 1;
        BulletChar = Text(c, "char").value_or("\u2022");
        // One character: the first.
        if (!BulletChar.empty()) {
          const unsigned char lead = static_cast<unsigned char>(BulletChar[0]);
          const size_t n = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
          BulletChar = BulletChar.substr(0, n);
        }
      } else if (name == "buAutoNum") {
        Bullet = 2;
        AutoNum = Text(c, "type").value_or("arabicPeriod");
        StartAt = Long(c, "startAt").value_or(1);
      } else if (name == "buBlip") {
        Bullet = 1;
        BulletChar = "\u2022";
      } else if (name == "buFont") {
        BulletFont = Text(c, "typeface").value_or("");
        BulletFontFollowsText = false;
      } else if (name == "buFontTx") {
        BulletFontFollowsText = true;
        BulletFont.clear();
      } else if (name == "buClr") {
        BulletColour = ReadColour(c, colours);
      } else if (name == "buClrTx") {
        BulletColour.reset();
      } else if (name == "buSzPct") {
        BulletPct = Long(c, "val").value_or(100000) / 100000.0;
        BulletPts.reset();
      } else if (name == "buSzPts") {
        BulletPts = Long(c, "val").value_or(1200) / 100.0;
        BulletPct.reset();
      } else if (name == "buSzTx") {
        BulletPct.reset();
        BulletPts.reset();
      } else if (name == "tabLst") {
        Tabs.clear();
        for (const xmlNode *t = Child(c, Ns::A, "tab"); t; t = DOCX::Next(t, Ns::A, "tab"))
          Tabs.push_back({Emu(Long(t, "pos").value_or(0)), Text(t, "algn").value_or("l")[0]});
      } else if (name == "defRPr") {
        Run.Apply(c, colours);
      }
    }
  }
};

// Symbol fonts' characters, as the Unicode ones they draw, for bullets:
// Linux seldom has Wingdings.
std::string SymbolBullet(const std::string &font, const std::string &given) {
  // Symbol fonts' characters are often written in the private use area
  // (U+F020..U+F0FF), each standing for the one 0xF000 lower.
  std::string c = given;
  if (c.size() == 3 && static_cast<unsigned char>(c[0]) == 0xEF &&
      (static_cast<unsigned char>(c[1]) == 0x80 || static_cast<unsigned char>(c[1]) == 0x81 ||
       static_cast<unsigned char>(c[1]) == 0x82 || static_cast<unsigned char>(c[1]) == 0x83)) {
    const unsigned code = ((static_cast<unsigned char>(c[1]) & 0x3F) << 6) | (static_cast<unsigned char>(c[2]) & 0x3F);
    if (code < 0x80)
      c = std::string(1, static_cast<char>(code));
    else
      c = {static_cast<char>(0xC0 | (code >> 6)), static_cast<char>(0x80 | (code & 0x3F))};
  }
  if (font.find("Wingdings") != std::string::npos) {
    static const struct {
      const char *From, *To;
    } wingdings[] = {
        {"l", "\u25CF"}, {"n", "\u25A0"}, {"q", "\u2751"}, {"v", "\u2756"}, {"u", "\u25C6"},
        {"\u00FC", "\u2714"}, {"\u00D8", "\u27A2"}, {"\u00A7", "\u25AA"}, {"\u009F", "\u2022"},
        {"\u0178", "\u2022"}, {"o", "\u25A1"}, {"p", "\u25FB"}, {"\u00E0", "\u2794"}, {"\u00E8", "\u27A4"},
        {"\u00F0", "\u21E8"}, {"\u00D7", "\u2B9A"}, {"w", "\u2B25"}, {"s", "\u2666"}, {"t", "\u2B25"},
        {"\u00A8", "\u25FB"}, {"\u00FB", "\u2718"}, {"\u00FE", "\u2611"}, {"\u00A1", "\u25CB"},
    };
    for (const auto &w : wingdings)
      if (c == w.From)
        return w.To;
    return "\u25AA";
  }
  if (font == "Symbol") {
    if (c == "\u00B7" || c == "\u00B7")
      return "\u2022";
    if (c == "\u00D8")
      return "\u2192";
    return c;
  }
  return c;
}

std::string Roman(long n, bool upper) {
  static const struct {
    long Value;
    const char *Upper, *Lower;
  } numerals[] = {{1000, "M", "m"}, {900, "CM", "cm"}, {500, "D", "d"}, {400, "CD", "cd"}, {100, "C", "c"},
                  {90, "XC", "xc"}, {50, "L", "l"},    {40, "XL", "xl"}, {10, "X", "x"},    {9, "IX", "ix"},
                  {5, "V", "v"},    {4, "IV", "iv"},   {1, "I", "i"}};
  std::string out;
  for (const auto &r : numerals)
    while (n >= r.Value) {
      out += upper ? r.Upper : r.Lower;
      n -= r.Value;
    }
  return out;
}

std::string Letters(long n, bool upper) {
  std::string out;
  while (n > 0) {
    --n;
    out.insert(out.begin(), static_cast<char>((upper ? 'A' : 'a') + n % 26));
    n /= 26;
  }
  return out;
}

// "arabicPeriod", "romanUcParenR"... and the number, as it shows.
std::string AutoNumber(const std::string &type, long n) {
  std::string digits;
  if (type.rfind("arabic", 0) == 0)
    digits = std::to_string(n);
  else if (type.rfind("romanUc", 0) == 0)
    digits = Roman(n, true);
  else if (type.rfind("romanLc", 0) == 0)
    digits = Roman(n, false);
  else if (type.rfind("alphaUc", 0) == 0)
    digits = Letters(n, true);
  else if (type.rfind("alphaLc", 0) == 0)
    digits = Letters(n, false);
  else
    digits = std::to_string(n);
  if (type.find("ParenBoth") != std::string::npos)
    return "(" + digits + ")";
  if (type.find("ParenR") != std::string::npos)
    return digits + ")";
  if (type.find("Period") != std::string::npos)
    return digits + ".";
  if (type.find("Minus") != std::string::npos)
    return "- " + digits + " -";
  if (type.find("Colon") != std::string::npos)
    return digits + ":";
  return digits;
}

// Separators between words.
bool IsSpace(const std::string &t, size_t i, size_t &length) {
  const unsigned char c = static_cast<unsigned char>(t[i]);
  length = 1;
  if (c == ' ' || c == '\t' || c == '\n')
    return true;
  if (c == 0xE2 && i + 2 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0x80 &&
      static_cast<unsigned char>(t[i + 2]) == 0xA8) { // U+2028
    length = 3;
    return true;
  }
  if (c == 0xC2 && i + 1 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0xA0) { // No-break space
    length = 2;
    return true;
  }
  return false;
}

} // namespace

std::vector<TextPiece> PiecesOf(const xmlNode *p, uint32_t slide, std::string &text) {
  std::vector<TextPiece> out;
  text.clear();
  for (const xmlNode *r = p ? p->children : nullptr; r; r = r->next) {
    if (r->type != XML_ELEMENT_NODE || DOCX::NamespaceOf(r) != Ns::A)
      continue;
    TextPiece piece;
    piece.Node = r;
    piece.From = static_cast<uint32_t>(text.size());
    if (IsA(r, "br")) {
      piece.Is = TextPiece::Break;
      text += "\u2028";
    } else if (IsA(r, "r") || IsA(r, "fld")) {
      piece.Is = IsA(r, "fld") ? TextPiece::Field : TextPiece::Run;
      if (piece.Is == TextPiece::Field && Text(r, "type").value_or("") == "slidenum") {
        text += std::to_string(slide + 1);
      } else {
        std::string own = DOCX::TextOf(Child(r, Ns::A, "t"));
        // Vertical tabs are PowerPoint's line breaks inside a run.
        for (char &c : own)
          if (c == '\v')
            c = '\n';
        text += own;
      }
    } else {
      continue;
    }
    piece.To = static_cast<uint32_t>(text.size());
    out.push_back(piece);
  }
  return out;
}

std::vector<const xmlNode *> PPTXDocument::ListStylesFor(const Chain &chain, const Scope &scope) const {
  std::vector<const xmlNode *> out;
  const xmlNode *presentation = m_Presentation ? xmlDocGetRootElement(m_Presentation) : nullptr;
  out.push_back(Child(presentation, Ns::P, "defaultTextStyle"));
  const xmlNode *masterRoot =
      scope.MasterPart && scope.MasterPart->Doc ? xmlDocGetRootElement(scope.MasterPart->Doc) : nullptr;
  const xmlNode *styles = Child(masterRoot, Ns::P, "txStyles");
  const std::string &type = chain.Type;
  if (!type.empty()) {
    if (type == "title" || type == "ctrTitle")
      out.push_back(Child(styles, Ns::P, "titleStyle"));
    else if (type == "dt" || type == "ftr" || type == "sldNum" || type == "hdr")
      out.push_back(Child(styles, Ns::P, "otherStyle"));
    else
      out.push_back(Child(styles, Ns::P, "bodyStyle"));
  } else {
    out.push_back(Child(styles, Ns::P, "otherStyle"));
  }
  auto listOf = [](const xmlNode *sp) { return Child(Child(sp, Ns::P, "txBody"), Ns::A, "lstStyle"); };
  if (chain.Master && chain.Master != chain.Own)
    out.push_back(listOf(chain.Master));
  if (chain.Layout && chain.Layout != chain.Own)
    out.push_back(listOf(chain.Layout));
  out.push_back(listOf(chain.Own));
  return out;
}

bool PPTXDocument::ResolveLink(const xmlNode *link, const Scope &scope, DocumentCore::PageLink &out) const {
  // Where it goes: a web address, or a slide.
  const std::string action = Text(link, "action").value_or("");
  auto id = DOCX::Attr(link, Ns::R, "id");
  if (id && !id->empty() && scope.Rels)
    if (auto it = scope.Rels->find(*id); it != scope.Rels->end()) {
      if (it->second.External)
        out.Uri = it->second.Target;
      else
        for (uint32_t s = 0; s < m_Slides.size(); ++s)
          if (m_Slides[s].Part == it->second.Target)
            out.Target.Page = static_cast<int32_t>(s);
    }
  const int32_t last = static_cast<int32_t>(m_Slides.size()) - 1;
  if (action.find("jump=nextslide") != std::string::npos)
    out.Target.Page = std::min<int32_t>(static_cast<int32_t>(scope.Slide) + 1, last);
  else if (action.find("jump=previousslide") != std::string::npos)
    out.Target.Page = scope.Slide > 0 ? static_cast<int32_t>(scope.Slide) - 1 : 0;
  else if (action.find("jump=firstslide") != std::string::npos)
    out.Target.Page = 0;
  else if (action.find("jump=lastslide") != std::string::npos)
    out.Target.Page = last;
  return !out.Uri.empty() || out.Target.Page >= 0;
}

double PPTXDocument::DrawText(cairo_t *cr, const TextBox &box, const Scope &scope, Collect *collect) {
  if (!box.Body)
    return 0;
  const Theme *theme = scope.Colours.Palette;
  const std::string major = theme ? theme->Major : "Calibri Light";
  const std::string minor = theme ? theme->Minor : "Calibri";

  // The box: insets, anchor, wrapping, autofit, direction, merged from the
  // most general a:bodyPr to the shape's own.
  double insets[4] = {box.Insets[0], box.Insets[1], box.Insets[2], box.Insets[3]};
  char anchor = box.Anchor;
  bool wrap = true;
  double fontScale = 1.0, spacingCut = 0.0;
  LaidBody::Fit fits = LaidBody::None;
  std::string vert = "horz";
  int columns = 1;
  double columnGap = 0;
  bool centred = false; // anchorCtr: the text, as a block, centred across
  for (const xmlNode *bp : box.BodyProps) {
    if (!bp)
      continue;
    if (auto c = Text(bp, "anchorCtr"))
      centred = DOCX::IsTrue(*c);
    if (auto n = Long(bp, "numCol"))
      columns = static_cast<int>(std::clamp<long>(*n, 1, 16));
    if (auto g = Long(bp, "spcCol"))
      columnGap = Emu(*g);
    if (!box.CellInsets) {
      const char *names[4] = {"lIns", "tIns", "rIns", "bIns"};
      for (int k = 0; k < 4; ++k)
        if (auto v = Long(bp, names[k]))
          insets[k] = Emu(*v);
    }
    if (auto a = Text(bp, "anchor"))
      anchor = *a == "ctr" ? 'c' : *a == "b" ? 'b' : 't';
    if (auto w = Text(bp, "wrap"))
      wrap = *w != "none";
    if (auto v = Text(bp, "vert"))
      vert = *v;
    if (const xmlNode *fit = Child(bp, Ns::A, "normAutofit")) {
      fontScale = Long(fit, "fontScale").value_or(100000) / 100000.0;
      spacingCut = Long(fit, "lnSpcReduction").value_or(0) / 100000.0;
      fits = LaidBody::Shrink;
    } else if (Child(bp, Ns::A, "noAutofit") || Child(bp, Ns::A, "spAutoFit")) {
      fontScale = 1.0;
      spacingCut = 0.0;
      fits = Child(bp, Ns::A, "spAutoFit") ? LaidBody::Grow : LaidBody::None;
    }
  }

  // Vertical text: the box turned, and the text laid out across it.
  double bx = box.X, by = box.Y, bw = box.W, bh = box.H;
  const bool turned = vert == "vert" || vert == "eaVert" || vert == "vert270" || vert == "mongolianVert" ||
                      vert == "wordArtVertRtl";
  if (cr)
    cairo_save(cr);
  if (turned) {
    const double cx = bx + bw / 2, cy = by + bh / 2;
    if (cr) {
      cairo_translate(cr, cx, cy);
      cairo_rotate(cr, vert == "vert270" ? -M_PI / 2 : M_PI / 2);
    }
    std::swap(bw, bh);
    bx = -bw / 2;
    by = -bh / 2;
  }
  const double left = bx + insets[0];
  const double fullWidth = std::max(1.0, bw - insets[0] - insets[2]);
  // Columns: the text flows down each in turn.
  const double width = columns > 1 ? std::max(1.0, (fullWidth - columnGap * (columns - 1)) / columns) : fullWidth;

  struct Laid {
    PangoLayout *Layout = nullptr;
    PangoLayout *Bullet = nullptr;
    double X = 0;           // The layout's left edge
    double BulletX = 0;     // The bullet's
    double Before = 0, After = 0;
    ParaStyle::Space Line;
    double Height = 0;      // Lines, with their spacing
    std::vector<double> Pitches;   // Each line's height, with its spacing
    double Spacing = 1, SpaceBefore = 0, SpaceAfter = 0; // As set, for an editor
    std::vector<double> BaseIn;    // Its baseline, down from its top
    std::vector<double> Baselines; // Placed: each line's baseline
    std::vector<double> Shifts;    // And how far right (its column)
    std::string Text;
    const xmlNode *Paragraph = nullptr;
    std::vector<std::pair<std::pair<int, int>, const xmlNode *>> Links; // Byte ranges, their a:hlinkClick
    std::optional<Rgba> BulletColour;
    // For an editor.
    std::vector<LaidRun> Runs;
    LaidRun Mark;
    char Align = 'l';
    int Level = 0, BulletKind = 0;
    double Margin = 0;
  };
  std::vector<Laid> laid;
  const bool capture = cr && collect && collect->Bodies && box.Body->doc == scope.SlideDoc;

  std::map<int, long> counters; // Numbering, by level
  std::map<int, std::string> counterTypes;
  const size_t styleCount = box.ListStyles.size();

  for (const xmlNode *p = Child(box.Body, Ns::A, "p"); p; p = DOCX::Next(p, Ns::A, "p")) {
    const xmlNode *pPr = Child(p, Ns::A, "pPr");
    const int level = std::clamp(static_cast<int>(Long(pPr, "lvl").value_or(0)), 0, 8);
    const std::string levelName = "lvl" + std::to_string(level + 1) + "pPr";
    ParaStyle style;
    for (size_t k = 0; k < styleCount; ++k) {
      // A shape style's text colour comes before the shape's own styles.
      if (k + 1 == styleCount && box.FontColour)
        style.Run.Colour = *box.FontColour;
      if (box.ListStyles[k])
        style.Apply(Child(box.ListStyles[k], Ns::A, levelName.c_str()), scope.Colours);
    }
    if (styleCount == 0 && box.FontColour)
      style.Run.Colour = *box.FontColour;
    if (box.Bold)
      style.Run.Bold = *box.Bold;
    if (box.Italic)
      style.Run.Italic = *box.Italic;
    style.Apply(pPr, scope.Colours);

    Laid l;
    l.Paragraph = p;
    PangoLayout *layout = pango_layout_new(m_Context);
    PangoAttrList *attrs = pango_attr_list_new();
    std::string &text = l.Text;
    double biggest = 0;
    std::optional<RunStyle> firstRun;

    auto fontOf = [&](const RunStyle &r) {
      std::string face = r.Latin.value_or("");
      if (face.empty() || face == "+mn-lt")
        face = face.empty() && box.FontRef == "major" ? major : minor;
      if (face == "+mj-lt")
        face = major;
      if (face.rfind("+mn-", 0) == 0)
        face = minor;
      if (face.rfind("+mj-", 0) == 0)
        face = major;
      return face;
    };
    auto add = [&](PangoAttribute *a, size_t start, size_t end) {
      a->start_index = static_cast<guint>(start);
      a->end_index = static_cast<guint>(end);
      pango_attr_list_insert(attrs, a);
    };
    auto runAttrs = [&](const RunStyle &r, size_t start, size_t end, bool link) {
      const double size = std::max(1.0, r.Size.value_or(18.0) * fontScale);
      biggest = std::max(biggest, size);
      if (start == end)
        return;
      add(pango_attr_family_new(Family(fontOf(r)).c_str()), start, end);
      double drawn = size;
      if (r.Baseline && *r.Baseline != 0) {
        drawn = size * 2 / 3;
        add(pango_attr_rise_new(ToUnits(size * *r.Baseline)), start, end);
      }
      add(pango_attr_size_new(ToUnits(drawn)), start, end);
      if (r.Bold.value_or(false))
        add(pango_attr_weight_new(PANGO_WEIGHT_BOLD), start, end);
      if (r.Italic.value_or(false))
        add(pango_attr_style_new(PANGO_STYLE_ITALIC), start, end);
      const std::string u = r.Underline.value_or(link ? "sng" : "none");
      if (u != "none")
        add(pango_attr_underline_new(u == "dbl" ? PANGO_UNDERLINE_DOUBLE : PANGO_UNDERLINE_SINGLE), start, end);
      if (r.Strike.value_or("noStrike") != "noStrike")
        add(pango_attr_strikethrough_new(TRUE), start, end);
      if (r.Cap.value_or("none") == "all")
        add(pango_attr_text_transform_new(PANGO_TEXT_TRANSFORM_UPPERCASE), start, end);
      else if (r.Cap.value_or("none") == "small")
        add(pango_attr_variant_new(PANGO_VARIANT_SMALL_CAPS), start, end);
      if (r.Spacing && *r.Spacing != 0)
        add(pango_attr_letter_spacing_new(ToUnits(*r.Spacing)), start, end);
      std::optional<Rgba> colour = r.Colour;
      if (link && theme) {
        // Links in the theme's link colour.
        if (auto it = theme->Colours.find("hlink"); it != theme->Colours.end())
          colour = Rgba::FromHex(it->second);
      }
      const Rgba c = colour.value_or(Rgba{});
      add(pango_attr_foreground_new(static_cast<guint16>(c.R * 65535), static_cast<guint16>(c.G * 65535),
                                    static_cast<guint16>(c.B * 65535)),
          start, end);
      if (r.Highlight)
        add(pango_attr_background_new(static_cast<guint16>(r.Highlight->R * 65535),
                                      static_cast<guint16>(r.Highlight->G * 65535),
                                      static_cast<guint16>(r.Highlight->B * 65535)),
            start, end);
      if (r.Hidden || c.A < 1.0)
        add(pango_attr_foreground_alpha_new(static_cast<guint16>(r.Hidden ? 1 : std::max(1.0, c.A * 65535))),
            start, end);
    };

    auto laidRun = [&](const RunStyle &r, uint32_t from, uint32_t to) {
      LaidRun run{from, to, r.Bold.value_or(false), r.Italic.value_or(false), r.Size.value_or(18.0), fontOf(r)};
      run.Underline = r.Underline.value_or("none") != "none";
      run.Strike = r.Strike.value_or("noStrike") != "noStrike";
      run.Baseline = r.Baseline.value_or(0);
      if (r.Colour)
        run.Colour = r.Colour->Hex();
      if (r.Highlight)
        run.Highlight = r.Highlight->Hex();
      return run;
    };
    for (const TextPiece &piece : PiecesOf(p, scope.Slide, text)) {
      const xmlNode *rPr = Child(piece.Node, Ns::A, "rPr");
      RunStyle rs = style.Run;
      rs.Apply(rPr, scope.Colours);
      const bool isBreak = piece.Is == TextPiece::Break;
      const size_t start = piece.From, end = piece.To;
      if (capture)
        l.Runs.push_back(laidRun(rs, piece.From, piece.To));
      const xmlNode *link = Child(rPr, Ns::A, "hlinkClick");
      runAttrs(rs, start, end, link != nullptr && !isBreak);
      if (link && collect && collect->Links)
        l.Links.push_back({{static_cast<int>(start), static_cast<int>(end)}, link});
      if (!firstRun && !isBreak && end > start)
        firstRun = rs;
    }
    // The paragraph mark's size: an empty paragraph is a line of it.
    RunStyle mark = style.Run;
    mark.Apply(Child(p, Ns::A, "endParaRPr"), scope.Colours);
    if (capture)
      l.Mark = laidRun(mark, 0, 0);
    const double markSize = std::max(1.0, mark.Size.value_or(18.0) * fontScale);
    if (text.empty() || biggest == 0)
      biggest = markSize;
    PangoFontDescription *font = pango_font_description_from_string("");
    const RunStyle &base = firstRun ? *firstRun : mark;
    pango_font_description_set_family(font, Family(fontOf(base)).c_str());
    pango_font_description_set_absolute_size(font, ToUnits(text.empty() ? markSize : biggest));
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_text(layout, text.c_str(), static_cast<int>(text.size()));
    pango_layout_set_attributes(layout, attrs);
    pango_attr_list_unref(attrs);

    // Tabs: the default every so far, or the paragraph's own stops.
    {
      const double every = style.DefaultTab.value_or(72.0);
      PangoTabArray *tabs = pango_tab_array_new(static_cast<int>(style.Tabs.size()) + 1, FALSE);
      int k = 0;
      for (const auto &[pos, algn] : style.Tabs)
        pango_tab_array_set_tab(tabs, k++, algn == 'r' ? PANGO_TAB_RIGHT : algn == 'c' ? PANGO_TAB_CENTER : PANGO_TAB_LEFT,
                                ToUnits(pos - style.MarL.value_or(0)));
      double last = style.Tabs.empty() ? 0 : style.Tabs.back().first - style.MarL.value_or(0);
      pango_tab_array_set_tab(tabs, k, PANGO_TAB_LEFT, ToUnits(std::max(every, last + every)));
      pango_layout_set_tabs(layout, tabs);
      pango_tab_array_free(tabs);
    }

    // Bullets and numbering.
    const int bulletKind = style.Bullet.value_or(0);
    std::string bulletText;
    if (bulletKind == 2) {
      // Numbering goes on through paragraphs of its level, starting again
      // when a shallower paragraph comes between.
      for (auto it = counters.begin(); it != counters.end();)
        it = it->first > level ? counters.erase(it) : std::next(it);
      if (!counters.count(level) || counterTypes[level] != style.AutoNum)
        counters[level] = style.StartAt - 1;
      counterTypes[level] = style.AutoNum;
      if (!text.empty())
        bulletText = AutoNumber(style.AutoNum, ++counters[level]);
    } else {
      counters.erase(level);
      if (bulletKind == 1 && !text.empty())
        bulletText = SymbolBullet(style.BulletFont, style.BulletChar);
    }
    double bulletWidth = 0;
    if (!bulletText.empty()) {
      PangoLayout *b = pango_layout_new(m_Context);
      PangoFontDescription *bf = pango_font_description_from_string("");
      std::string bulletFace = style.BulletFontFollowsText || style.BulletFont.empty() ||
                                       style.BulletFont.find("Wingdings") != std::string::npos ||
                                       style.BulletFont == "Symbol"
                                   ? fontOf(base)
                                   : style.BulletFont;
      if (bulletFace.rfind("+", 0) == 0)
        bulletFace = minor;
      pango_font_description_set_family(bf, Family(bulletFace).c_str());
      const double textSize = firstRun ? std::max(1.0, firstRun->Size.value_or(18.0) * fontScale) : markSize;
      const double size = style.BulletPts ? *style.BulletPts * fontScale : textSize * style.BulletPct.value_or(1.0);
      pango_font_description_set_absolute_size(bf, ToUnits(std::max(1.0, size)));
      if (bulletKind == 2 && base.Bold.value_or(false))
        pango_font_description_set_weight(bf, PANGO_WEIGHT_BOLD);
      pango_layout_set_font_description(b, bf);
      pango_font_description_free(bf);
      pango_layout_set_text(b, bulletText.c_str(), -1);
      PangoRectangle logical;
      pango_layout_get_extents(b, nullptr, &logical);
      bulletWidth = ToPoints(logical.width);
      l.Bullet = b;
      l.BulletColour = style.BulletColour ? style.BulletColour : base.Colour;
    }

    // Indents: marL for every line; the first starts at marL + indent
    // (left of it for a hanging indent), and after the bullet.
    const double marL = style.MarL.value_or(0), indent = style.Indent.value_or(0);
    // A first line can't start left of the box.
    const double firstStart = std::max(0.0, marL + indent);
    l.BulletX = left + firstStart;
    double layoutX = marL, firstOffset = 0;
    if (l.Bullet) {
      const double afterBullet = firstStart + bulletWidth;
      if (firstStart < marL)
        firstOffset = std::max(0.0, afterBullet - marL);
      else
        firstOffset = firstStart - marL + bulletWidth;
    } else if (firstStart < marL) {
      layoutX = firstStart;
      firstOffset = firstStart - marL; // Hanging: Pango indents the other lines
    } else {
      firstOffset = indent;
    }
    l.X = left + layoutX;
    if (wrap)
      pango_layout_set_width(layout, ToUnits(std::max(1.0, width - layoutX)));
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_indent(layout, ToUnits(firstOffset));
    const char align = style.Align.value_or('l');
    pango_layout_set_alignment(layout, align == 'c' ? PANGO_ALIGN_CENTER : align == 'r' ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
    pango_layout_set_justify(layout, align == 'j' || align == 'd');
    if (!wrap && align != 'l') {
      // Unwrapped text still sits in the box as aligned.
      pango_layout_set_width(layout, ToUnits(std::max(1.0, width - layoutX)));
    }
    l.Layout = layout;
    l.Align = align;
    l.Level = level;
    l.BulletKind = bulletKind;
    l.Margin = marL;

    // Lines and their spacing.
    l.Line = style.Line.value_or(ParaStyle::Space{true, 1.0});
    if (l.Line.Pct)
      l.Line.Value = std::max(0.1, l.Line.Value - spacingCut);
    auto spacing = [&](const std::optional<ParaStyle::Space> &s) {
      if (!s)
        return 0.0;
      return s->Pct ? s->Value * biggest * 1.2 : s->Value * (s->Value > 0 ? fontScale : 1.0);
    };
    if (capture) {
      auto points = [&](const std::optional<ParaStyle::Space> &s) {
        return !s ? 0.0 : s->Pct ? s->Value * biggest / fontScale * 1.2 : s->Value;
      };
      l.Spacing = !style.Line ? 1.0 : style.Line->Pct ? style.Line->Value : 0.0;
      l.SpaceBefore = points(style.Before);
      l.SpaceAfter = points(style.After);
    }
    l.Before = spacing(style.Before);
    l.After = spacing(style.After);
    PangoLayoutIter *iter = pango_layout_get_iter(layout);
    double y = 0;
    do {
      PangoRectangle logical;
      pango_layout_iter_get_line_extents(iter, nullptr, &logical);
      const double baseline = ToPoints(pango_layout_iter_get_baseline(iter));
      const double top = ToPoints(logical.y), height = ToPoints(logical.height);
      const double ascent = baseline - top;
      double pitch = l.Line.Pct ? height * l.Line.Value : l.Line.Value;
      // Extra (or less) room goes above the line, as PowerPoint puts it.
      l.Pitches.push_back(pitch);
      l.BaseIn.push_back(pitch - (height - ascent));
      y += pitch;
    } while (pango_layout_iter_next_line(iter));
    pango_layout_iter_free(iter);
    l.Height = y;
    laid.push_back(std::move(l));
  }

  // The whole, placed by the anchor.
  double total = 0;
  // Centred as a block: every line moved right by half the room the
  // widest leaves.
  if (centred && columns == 1 && !laid.empty()) {
    double widest = 0;
    for (const Laid &l : laid) {
      PangoLayoutIter *it = pango_layout_get_iter(l.Layout);
      do {
        PangoRectangle r;
        pango_layout_iter_get_line_extents(it, nullptr, &r);
        widest = std::max(widest, l.X - left + ToPoints(r.x + r.width));
      } while (pango_layout_iter_next_line(it));
      pango_layout_iter_free(it);
      if (l.Bullet)
        widest = std::max(widest, l.BulletX - left);
    }
    const double shift = std::max(0.0, (width - widest) / 2);
    for (Laid &l : laid) {
      l.X += shift;
      l.BulletX += shift;
    }
  }
  // Space before the first paragraph isn't kept, as in PowerPoint.
  if (!laid.empty())
    laid.front().Before = 0;
  for (size_t i = 0; i < laid.size(); ++i)
    total += laid[i].Before + laid[i].Height + (i + 1 < laid.size() ? laid[i].After : 0);
  const double room = bh - insets[1] - insets[3];
  double top = by + insets[1];
  if (columns == 1) {
    if (anchor == 'c')
      top += (room - total) / 2;
    else if (anchor == 'b')
      top += room - total;
  }
  // Each line placed: down the box, or down each column in turn.
  {
    double y = top;
    int column = 0;
    const double bottom = by + bh - insets[3];
    double tallest = 0;
    for (size_t i = 0; i < laid.size(); ++i) {
      Laid &l = laid[i];
      y += l.Before;
      for (size_t k = 0; k < l.Pitches.size(); ++k) {
        if (columns > 1 && column + 1 < columns && y + l.Pitches[k] > bottom + 0.5 && y > top + 0.01) {
          ++column;
          y = top;
        }
        l.Baselines.push_back(y + l.BaseIn[k]);
        l.Shifts.push_back(column * (width + columnGap));
        y += l.Pitches[k];
        tallest = std::max(tallest, y - top);
      }
      y += l.After;
    }
    if (columns > 1)
      total = tallest;
  }

  if (cr || collect) {
    for (size_t i = 0; i < laid.size(); ++i) {
      Laid &l = laid[i];
      const int lines = pango_layout_get_line_count(l.Layout);
      if (cr && !collect) {
        for (int k = 0; k < lines && k < static_cast<int>(l.Baselines.size()); ++k) {
          PangoLayoutLine *line = pango_layout_get_line_readonly(l.Layout, k);
          PangoRectangle logical;
          pango_layout_line_get_extents(line, nullptr, &logical);
          // The line's own start (alignment, indent), as the layout puts it.
          PangoLayoutIter *it = pango_layout_get_iter(l.Layout);
          for (int skip = 0; skip < k; ++skip)
            pango_layout_iter_next_line(it);
          PangoRectangle lineRect;
          pango_layout_iter_get_line_extents(it, nullptr, &lineRect);
          pango_layout_iter_free(it);
          cairo_move_to(cr, l.X + l.Shifts[k] + ToPoints(lineRect.x), l.Baselines[k]);
          pango_cairo_show_layout_line(cr, line);
          if (k == 0 && l.Bullet) {
            const Rgba c = l.BulletColour.value_or(Rgba{});
            cairo_set_source_rgba(cr, c.R, c.G, c.B, c.A);
            PangoLayoutIter *bi = pango_layout_get_iter(l.Bullet);
            const double bb = ToPoints(pango_layout_iter_get_baseline(bi));
            pango_layout_iter_free(bi);
            cairo_move_to(cr, l.BulletX + l.Shifts[0], l.Baselines[0] - bb);
            pango_cairo_show_layout(cr, l.Bullet);
          }
        }
      }
      if (collect && cr) {
        // Words, and links' areas, from where each character is.
        auto charBox = [&](int index, double &x0, double &y0, double &x1, double &y1) {
          PangoRectangle pos;
          pango_layout_index_to_pos(l.Layout, index, &pos);
          int line = 0, xpos = 0;
          pango_layout_index_to_line_x(l.Layout, index, FALSE, &line, &xpos);
          line = std::clamp(line, 0, static_cast<int>(l.Baselines.size()) - 1);
          PangoLayoutLine *pl = pango_layout_get_line_readonly(l.Layout, line);
          PangoRectangle lr;
          pango_layout_line_get_extents(pl, nullptr, &lr);
          // The line's extents are about its baseline.
          const double lineTop = l.Baselines[line] + ToPoints(lr.y);
          x0 = l.X + l.Shifts[line] + ToPoints(std::min(pos.x, pos.x + pos.width));
          x1 = l.X + l.Shifts[line] + ToPoints(std::max(pos.x, pos.x + pos.width));
          y0 = lineTop;
          y1 = lineTop + ToPoints(lr.height);
          return line;
        };
        auto toPage = [&](double x0, double y0, double x1, double y1) {
          double xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
          DocumentCore::Rect r{1e9f, 1e9f, -1e9f, -1e9f};
          for (int k = 0; k < 4; ++k) {
            double dx = xs[k], dy = ys[k];
            cairo_user_to_device(cr, &dx, &dy);
            r.X0 = std::min(r.X0, static_cast<float>(dx));
            r.Y0 = std::min(r.Y0, static_cast<float>(dy));
            r.X1 = std::max(r.X1, static_cast<float>(dx));
            r.Y1 = std::max(r.Y1, static_cast<float>(dy));
          }
          return r;
        };
        const std::string &t = l.Text;
        if (collect->Words) {
          size_t i2 = 0;
          while (i2 < t.size()) {
            size_t len = 0;
            if (IsSpace(t, i2, len)) {
              i2 += len;
              continue;
            }
            size_t j = i2;
            while (j < t.size() && !IsSpace(t, j, len))
              j += static_cast<unsigned char>(t[j]) < 0x80 ? 1 : static_cast<unsigned char>(t[j]) < 0xE0 ? 2
                   : static_cast<unsigned char>(t[j]) < 0xF0 ? 3 : 4;
            j = std::min(j, t.size());
            // A word split over lines goes in as a piece on each.
            size_t start = i2;
            while (start < j) {
              double ax0, ay0, ax1, ay1;
              const int line = charBox(static_cast<int>(start), ax0, ay0, ax1, ay1);
              size_t end = start;
              double bx1 = ax1;
              while (end < j) {
                const size_t step = static_cast<unsigned char>(t[end]) < 0x80 ? 1 : static_cast<unsigned char>(t[end]) < 0xE0 ? 2
                                    : static_cast<unsigned char>(t[end]) < 0xF0 ? 3 : 4;
                double cx0, cy0, cx1, cy1;
                if (charBox(static_cast<int>(end), cx0, cy0, cx1, cy1) != line)
                  break;
                bx1 = std::max(bx1, cx1);
                ax0 = std::min(ax0, cx0);
                end += step;
              }
              end = std::min(end, j);
              if (end == start)
                end = j;
              DocumentCore::TextWord word;
              word.Text = t.substr(start, end - start);
              word.Box = toPage(ax0, ay0, bx1, ay1);
              word.SpaceAfter = end == j && j < t.size() && (t[j] == ' ' || t[j] == '\t');
              collect->Words->push_back(std::move(word));
              start = end;
            }
            i2 = j;
          }
        }
        if (collect->Links)
          for (const auto &[range, link] : l.Links) {
            if (range.first >= range.second)
              continue;
            double x0, y0, x1, y1;
            charBox(range.first, x0, y0, x1, y1);
            double ex0, ey0, ex1, ey1;
            charBox(range.second - 1, ex0, ey0, ex1, ey1);
            DocumentCore::PageLink pl;
            pl.Page = collect->Page;
            pl.Area = toPage(std::min(x0, ex0), std::min(y0, ey0), std::max(x1, ex1), std::max(y1, ey1));
            if (ResolveLink(link, scope, pl))
              collect->Links->push_back(std::move(pl));
          }
      }
    }
  }
  if (capture) {
    LaidBody body;
    body.Element = box.Body;
    cairo_matrix_t m;
    cairo_get_matrix(cr, &m);
    const double matrix[6] = {m.xx, m.yx, m.xy, m.yy, m.x0, m.y0};
    std::copy(matrix, matrix + 6, body.Matrix);
    body.X = bx;
    body.Y = by;
    body.W = bw;
    body.H = bh;
    body.Total = total;
    body.Room = room;
    body.Fits = fits;
    body.FontScale = fontScale;
    body.SpacingCut = spacingCut;
    body.ScaleY = scope.ScaleY;
    body.Turned = turned;
    body.Anchor = anchor;
    body.Placeholder = box.Placeholder;
    for (Laid &l : laid) {
      LaidParagraph p;
      p.Element = l.Paragraph;
      p.Text = l.Text;
      p.Layout = std::shared_ptr<PangoLayout>(static_cast<PangoLayout *>(g_object_ref(l.Layout)),
                                              [](PangoLayout *layout) { g_object_unref(layout); });
      p.X = l.X;
      p.Baselines = l.Baselines;
      p.Shifts = l.Shifts;
      p.Runs = std::move(l.Runs);
      p.Mark = l.Mark;
      p.Align = l.Align;
      p.Level = l.Level;
      p.Bullet = l.BulletKind;
      p.Margin = l.Margin;
      p.Spacing = l.Spacing;
      p.Before = l.SpaceBefore;
      p.After = l.SpaceAfter;
      body.Paragraphs.push_back(std::move(p));
    }
    collect->Bodies->push_back(std::move(body));
  }
  for (Laid &l : laid) {
    if (l.Layout)
      g_object_unref(l.Layout);
    if (l.Bullet)
      g_object_unref(l.Bullet);
  }
  if (cr)
    cairo_restore(cr);
  return total + insets[1] + insets[3];
}

} // namespace PPTX
