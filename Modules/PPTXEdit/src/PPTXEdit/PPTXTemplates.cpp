#include "PPTXEdit/PPTXTemplates.h"

#include "DocumentCore/Zip.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace PPTXEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List() {
  return {
      {"pitch", "Pitch Deck",
       "Dark slides: the problem, your solution, the market, the team and the ask"},
      {"lecture", "Lecture",
       "An agenda, sections, key ideas, a comparison, key terms and a summary"},
      {"status", "Project Status",
       "Status, milestones and risks in tables, what's done and what's next"},
      {"talk", "Talk",
       "Big type for speaking: about you, one idea, a quote, three points"},
  };
}

namespace {

const std::string DECL = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
const std::string A_NS = "http://schemas.openxmlformats.org/drawingml/2006/main";
const std::string R_NS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const std::string P_NS = "http://schemas.openxmlformats.org/presentationml/2006/main";
const std::string NS = "xmlns:a=\"" + A_NS + "\" xmlns:r=\"" + R_NS + "\" xmlns:p=\"" + P_NS + "\"";

// 16:9 widescreen, in inches.
constexpr double SlideW = 13.333, SlideH = 7.5;

std::string Emu(double inches) { return std::to_string(std::llround(inches * 914400)); }

std::string Esc(std::string_view s) {
  std::string out;
  for (char c : s)
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default: out += c;
    }
  return out;
}

// A colour: a theme colour's name ("accent1", "tx1") or "#RRGGBB", then
// optionally "*N" (N% of the way from white: lumMod and lumOff), "/N"
// (darkened to N%) and "%N" (N% opaque).
std::string Clr(const std::string &spec) {
  size_t end = spec.find_first_of("*/%");
  const std::string base = spec.substr(0, end);
  std::string mods;
  while (end != std::string::npos) {
    const char op = spec[end];
    const size_t next = spec.find_first_of("*/%", end + 1);
    const int n = std::stoi(spec.substr(end + 1, next == std::string::npos ? std::string::npos
                                                                            : next - end - 1));
    if (op == '*')
      mods += "<a:lumMod val=\"" + std::to_string(n * 1000) + "\"/><a:lumOff val=\"" +
              std::to_string((100 - n) * 1000) + "\"/>";
    else if (op == '/')
      mods += "<a:lumMod val=\"" + std::to_string(n * 1000) + "\"/>";
    else
      mods += "<a:alpha val=\"" + std::to_string(n * 1000) + "\"/>";
    end = next;
  }
  if (!base.empty() && base[0] == '#')
    return "<a:srgbClr val=\"" + base.substr(1) + "\">" + mods + "</a:srgbClr>";
  return "<a:schemeClr val=\"" + base + "\">" + mods + "</a:schemeClr>";
}

std::string Solid(const std::string &spec) {
  return spec.empty() ? "<a:noFill/>" : "<a:solidFill>" + Clr(spec) + "</a:solidFill>";
}

std::string Xfrm(double x, double y, double w, double h) {
  return "<a:xfrm><a:off x=\"" + Emu(x) + "\" y=\"" + Emu(y) + "\"/><a:ext cx=\"" + Emu(w) +
         "\" cy=\"" + Emu(h) + "\"/></a:xfrm>";
}

// ---------------------------------------------------------------------------
// Text

struct Para {
  std::string Text;
  int Lvl = 0;
  int Size = 0; // Points; 0 keeps the placeholder's
  bool Bold = false, Italic = false;
  std::string Colour;
  const char *Align = nullptr; // "l", "ctr", "r"
  bool Number = false;         // 1. 2. 3.
  bool NoBullet = false;
  int SpaceBefore = -1; // Points
  std::string Font;
};

std::string ParaXml(const Para &p) {
  std::string ppr;
  if (p.Number)
    ppr += "<a:buFont typeface=\"+mj-lt\"/><a:buAutoNum type=\"arabicPeriod\"/>";
  else if (p.NoBullet)
    ppr += "<a:buNone/>";
  if (p.SpaceBefore >= 0)
    ppr = "<a:spcBef><a:spcPts val=\"" + std::to_string(p.SpaceBefore * 100) + "\"/></a:spcBef>" +
          ppr;
  std::string attrs;
  if (p.Number)
    attrs += " marL=\"457200\" indent=\"-457200\"";
  if (p.Lvl)
    attrs += " lvl=\"" + std::to_string(p.Lvl) + "\"";
  if (p.Align)
    attrs += std::string(" algn=\"") + p.Align + "\"";
  std::string out = "<a:p>";
  if (!attrs.empty() || !ppr.empty())
    out += ppr.empty() ? "<a:pPr" + attrs + "/>" : "<a:pPr" + attrs + ">" + ppr + "</a:pPr>";
  std::string rpr = " lang=\"en-US\"";
  if (p.Size)
    rpr += " sz=\"" + std::to_string(p.Size * 100) + "\"";
  if (p.Bold)
    rpr += " b=\"1\"";
  if (p.Italic)
    rpr += " i=\"1\"";
  rpr += " dirty=\"0\"";
  std::string inner;
  if (!p.Colour.empty())
    inner += Solid(p.Colour);
  if (!p.Font.empty())
    inner += "<a:latin typeface=\"" + Esc(p.Font) + "\"/>";
  const std::string props =
      inner.empty() ? "<a:rPr" + rpr + "/>" : "<a:rPr" + rpr + ">" + inner + "</a:rPr>";
  if (p.Text.empty())
    out += inner.empty() ? "<a:endParaRPr" + rpr + "/>"
                         : "<a:endParaRPr" + rpr + ">" + inner + "</a:endParaRPr>";
  else
    out += "<a:r>" + props + "<a:t>" + Esc(p.Text) + "</a:t></a:r>";
  return out + "</a:p>";
}

// Paragraphs from lines, each leading tab a level down.
std::vector<Para> Lines(std::initializer_list<std::string> lines) {
  std::vector<Para> out;
  for (const std::string &line : lines) {
    Para p;
    size_t tabs = 0;
    while (tabs < line.size() && line[tabs] == '\t')
      ++tabs;
    p.Lvl = static_cast<int>(tabs);
    p.Text = line.substr(tabs);
    out.push_back(p);
  }
  return out;
}

std::vector<Para> Numbered(std::initializer_list<std::string> lines) {
  std::vector<Para> out;
  for (const std::string &line : lines)
    out.push_back({.Text = line, .Number = true});
  return out;
}

std::string TextBody(const std::vector<Para> &paras, const std::string &bodyPr = "<a:bodyPr/>",
                     const char *tag = "p:txBody") {
  std::string out = std::string("<") + tag + ">" + bodyPr + "<a:lstStyle/>";
  for (const Para &p : paras)
    out += ParaXml(p);
  if (paras.empty())
    out += "<a:p><a:endParaRPr lang=\"en-US\" dirty=\"0\"/></a:p>";
  return out + "</" + tag + ">";
}

// ---------------------------------------------------------------------------
// Shapes

// A shape tree's contents, numbering its shapes.
struct Tree {
  int Next = 2;
  std::string Xml;

  std::string Id(const std::string &name) {
    const int id = Next++;
    return "<p:cNvPr id=\"" + std::to_string(id) + "\" name=\"" + Esc(name) + " " +
           std::to_string(id - 1) + "\"/>";
  }
};

std::string TreeXml(const Tree &tree) {
  return "<p:spTree><p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/>"
         "</p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/>"
         "<a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>" +
         tree.Xml + "</p:spTree>";
}

// A placeholder: type ("title", "body", "ctrTitle"...; empty for a content
// placeholder) and idx (-1 for none). A box (w > 0) and a text body are
// for layouts and masters; slides leave the box to their layout.
struct Box {
  double X = 0, Y = 0, W = 0, H = 0;
};

void Placeholder(Tree &tree, const std::string &type, int idx, const std::string &name,
                 const std::string &body, Box box = {}, const std::string &extra = "") {
  std::string ph = "<p:ph";
  if (!type.empty())
    ph += " type=\"" + type + "\"";
  if (idx >= 0)
    ph += " idx=\"" + std::to_string(idx) + "\"";
  ph += extra + "/>";
  tree.Xml += "<p:sp><p:nvSpPr>" + tree.Id(name) +
              "<p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr>" + ph +
              "</p:nvPr></p:nvSpPr>";
  tree.Xml += box.W > 0 ? "<p:spPr>" + Xfrm(box.X, box.Y, box.W, box.H) + "</p:spPr>"
                        : "<p:spPr/>";
  tree.Xml += body + "</p:sp>";
}

struct Look {
  std::string Fill;      // Colour spec; empty for none
  std::string Line;      // Colour spec; empty for none
  double LineWidth = 0;  // Points
  bool Dashed = false;
};

void Shape(Tree &tree, const std::string &preset, Box box, const Look &look,
           const std::vector<Para> &text = {}, const std::string &bodyPr = "",
           const std::string &name = "Shape") {
  tree.Xml += "<p:sp><p:nvSpPr>" + tree.Id(name) + "<p:cNvSpPr/><p:nvPr/></p:nvSpPr><p:spPr>" +
              Xfrm(box.X, box.Y, box.W, box.H) + "<a:prstGeom prst=\"" + preset +
              "\"><a:avLst/></a:prstGeom>" + Solid(look.Fill);
  if (look.Line.empty())
    tree.Xml += "<a:ln><a:noFill/></a:ln>";
  else
    tree.Xml += "<a:ln w=\"" + std::to_string(std::lround(look.LineWidth * 12700)) + "\">" +
                Solid(look.Line) +
                (look.Dashed ? "<a:prstDash val=\"dash\"/>" : "") + "</a:ln>";
  tree.Xml += "</p:spPr>";
  if (!text.empty())
    tree.Xml += TextBody(text, bodyPr.empty() ? "<a:bodyPr rtlCol=\"0\" anchor=\"ctr\"/>" : bodyPr);
  tree.Xml += "</p:sp>";
}

// Text with no shape around it.
void TextBox(Tree &tree, Box box, const std::vector<Para> &text,
             const char *anchor = "t") {
  tree.Xml += "<p:sp><p:nvSpPr>" + tree.Id("TextBox") +
              "<p:cNvSpPr txBox=\"1\"/><p:nvPr/></p:nvSpPr><p:spPr>" +
              Xfrm(box.X, box.Y, box.W, box.H) +
              "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/></p:spPr>" +
              TextBody(text, std::string("<a:bodyPr wrap=\"square\" rtlCol=\"0\" anchor=\"") +
                                 anchor + "\"><a:normAutofit/></a:bodyPr>") +
              "</p:sp>";
}

struct Cell {
  Para Text;
  std::string Fill; // Over the table style's
};

// Office's Medium Style 2 - Accent 1, its default table style.
const char *const TableStyle = "{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}";

void Table(Tree &tree, double x, double y, const std::vector<double> &columns, double rowH,
           const std::vector<std::vector<Cell>> &rows) {
  double width = 0;
  for (double c : columns)
    width += c;
  std::string grid;
  for (double c : columns)
    grid += "<a:gridCol w=\"" + Emu(c) + "\"/>";
  std::string cells;
  for (const auto &row : rows) {
    cells += "<a:tr h=\"" + Emu(rowH) + "\">";
    for (const Cell &cell : row)
      cells += "<a:tc>" + TextBody({cell.Text}, "<a:bodyPr/>", "a:txBody") +
               "<a:tcPr anchor=\"ctr\">" + (cell.Fill.empty() ? "" : Solid(cell.Fill)) +
               "</a:tcPr></a:tc>";
    cells += "</a:tr>";
  }
  tree.Xml += "<p:graphicFrame><p:nvGraphicFramePr>" + tree.Id("Table") +
              "<p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr>"
              "<p:nvPr/></p:nvGraphicFramePr><p:xfrm><a:off x=\"" +
              Emu(x) + "\" y=\"" + Emu(y) + "\"/><a:ext cx=\"" + Emu(width) + "\" cy=\"" +
              Emu(rowH * static_cast<double>(rows.size())) +
              "\"/></p:xfrm><a:graphic><a:graphicData "
              "uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl>"
              "<a:tblPr firstRow=\"1\" bandRow=\"1\"><a:tableStyleId>" +
              TableStyle + "</a:tableStyleId></a:tblPr><a:tblGrid>" + grid + "</a:tblGrid>" +
              cells + "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>";
}

// ---------------------------------------------------------------------------
// Designs: a theme, and what the master and layouts add to it

struct Design {
  std::string Name;
  // dk1, lt1, dk2, lt2, accent1-6, hlink, folHlink.
  const char *Colours[12];
  std::string Major, Minor;
  bool Dark = false; // Light text on dark: bg1 is dk1 and tx1 is lt1
  int TitleSize = 44;
  std::string TitleColour = "tx1";
  std::string BodyColour = "tx1";
  std::string BulletColour; // Empty: the text's
  const char *TitleAnchor = "ctr";
  // Shapes behind every slide, the title slide and section headers.
  void (*MasterDecor)(Tree &) = nullptr;
  void (*TitleDecor)(Tree &) = nullptr;
  void (*SectionDecor)(Tree &) = nullptr;
  // A background for the title slide and section headers (colour spec);
  // empty keeps the master's.
  std::string TitleBackground, SectionBackground;
  std::string TitleSlideTitle = "tx1", TitleSlideSub = "tx1*75";
  std::string SectionTitle = "tx1", SectionSub = "tx1*75";
  bool TitleLeft = false;    // Title slide text at the left, not centred
  double TitleWidth = 10.0;  // When at the left
};

const char *const Names[12] = {"dk1",     "lt1",     "dk2",     "lt2",     "accent1", "accent2",
                               "accent3", "accent4", "accent5", "accent6", "hlink",   "folHlink"};

std::string ThemeXml(const Design &d) {
  std::string colours;
  for (int i = 0; i < 12; ++i)
    colours += std::string("<a:") + Names[i] + "><a:srgbClr val=\"" + d.Colours[i] +
               "\"/></a:" + Names[i] + ">";
  auto font = [](const std::string &face) {
    return "<a:latin typeface=\"" + Esc(face) + "\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/>";
  };
  auto ln = [](int w) {
    return "<a:ln w=\"" + std::to_string(w) +
           "\" cap=\"flat\" cmpd=\"sng\" algn=\"ctr\"><a:solidFill><a:schemeClr val=\"phClr\"/>"
           "</a:solidFill><a:prstDash val=\"solid\"/><a:miter lim=\"800000\"/></a:ln>";
  };
  const std::string tinted = "<a:solidFill><a:schemeClr val=\"phClr\"><a:tint val=\"95000\"/>"
                             "<a:satMod val=\"170000\"/></a:schemeClr></a:solidFill>";
  const std::string shaded = "<a:solidFill><a:schemeClr val=\"phClr\"><a:shade val=\"90000\"/>"
                             "<a:satMod val=\"120000\"/></a:schemeClr></a:solidFill>";
  const std::string plain = "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>";
  return "<a:theme " + std::string("xmlns:a=\"") + A_NS + "\" name=\"" + Esc(d.Name) +
         "\"><a:themeElements><a:clrScheme name=\"" + Esc(d.Name) + "\">" + colours +
         "</a:clrScheme><a:fontScheme name=\"" + Esc(d.Name) + "\"><a:majorFont>" + font(d.Major) +
         "</a:majorFont><a:minorFont>" + font(d.Minor) +
         "</a:minorFont></a:fontScheme><a:fmtScheme name=\"" + Esc(d.Name) +
         "\"><a:fillStyleLst>" + plain + tinted + shaded + "</a:fillStyleLst><a:lnStyleLst>" +
         ln(6350) + ln(12700) + ln(19050) +
         "</a:lnStyleLst><a:effectStyleLst><a:effectStyle><a:effectLst/></a:effectStyle>"
         "<a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst>"
         "<a:outerShdw blurRad=\"57150\" dist=\"19050\" dir=\"5400000\" algn=\"ctr\" "
         "rotWithShape=\"0\"><a:srgbClr val=\"000000\"><a:alpha val=\"63000\"/></a:srgbClr>"
         "</a:outerShdw></a:effectLst></a:effectStyle></a:effectStyleLst><a:bgFillStyleLst>" +
         plain + tinted + shaded +
         "</a:bgFillStyleLst></a:fmtScheme></a:themeElements><a:objectDefaults/>"
         "<a:extraClrSchemeLst/></a:theme>";
}

std::string Rpr(int size, const std::string &colour, const char *font) {
  return "<a:defRPr sz=\"" + std::to_string(size * 100) + "\" kern=\"1200\">" + Solid(colour) +
         "<a:latin typeface=\"" + font + "-lt\"/><a:ea typeface=\"" + font +
         "-ea\"/><a:cs typeface=\"" + font + "-cs\"/></a:defRPr>";
}

std::string MasterXml(const Design &d, int layouts) {
  Tree tree;
  if (d.MasterDecor)
    d.MasterDecor(tree);
  Placeholder(tree, "title", -1, "Title Placeholder",
              TextBody({{.Text = "Click to edit Master title style"}},
                       std::string("<a:bodyPr vert=\"horz\" lIns=\"91440\" tIns=\"45720\" "
                                   "rIns=\"91440\" bIns=\"45720\" rtlCol=\"0\" anchor=\"") +
                           d.TitleAnchor + "\"><a:normAutofit/></a:bodyPr>"),
              {0.917, 0.4, 11.5, 1.45});
  Placeholder(tree, "body", 1, "Text Placeholder",
              TextBody(Lines({"Click to edit Master text styles", "\tSecond level",
                              "\t\tThird level", "\t\t\tFourth level", "\t\t\t\tFifth level"}),
                       "<a:bodyPr vert=\"horz\" lIns=\"91440\" tIns=\"45720\" rIns=\"91440\" "
                       "bIns=\"45720\" rtlCol=\"0\"><a:normAutofit/></a:bodyPr>"),
              {0.917, 2.0, 11.5, 4.76});
  const std::string small = "<a:bodyPr vert=\"horz\" lIns=\"91440\" tIns=\"45720\" rIns=\"91440\" "
                            "bIns=\"45720\" rtlCol=\"0\" anchor=\"ctr\"/>";
  auto footer = [&](const char *algn, const std::string &inner) {
    return "<p:txBody>" + small + "<a:lstStyle><a:lvl1pPr algn=\"" + algn +
           "\"><a:defRPr sz=\"1200\">" + Solid(d.BodyColour + "*65") +
           "</a:defRPr></a:lvl1pPr></a:lstStyle><a:p>" + inner + "</a:p></p:txBody>";
  };
  Placeholder(tree, "dt", 2, "Date Placeholder",
              footer("l", "<a:endParaRPr lang=\"en-US\" dirty=\"0\"/>"), {0.917, 6.95, 3.0, 0.4},
              " sz=\"half\"");
  Placeholder(tree, "ftr", 3, "Footer Placeholder",
              footer("ctr", "<a:endParaRPr lang=\"en-US\" dirty=\"0\"/>"),
              {4.417, 6.95, 4.5, 0.4}, " sz=\"quarter\"");
  Placeholder(tree, "sldNum", 4, "Slide Number Placeholder",
              footer("r", "<a:fld id=\"{B6F15528-21DE-4FAA-801E-634DDDAF4B2B}\" "
                          "type=\"slidenum\"><a:rPr lang=\"en-US\"/><a:t>&lt;#&gt;</a:t></a:fld>"
                          "<a:endParaRPr lang=\"en-US\" dirty=\"0\"/>"),
              {9.417, 6.95, 3.0, 0.4}, " sz=\"quarter\"");

  std::string ids;
  for (int i = 0; i < layouts; ++i)
    ids += "<p:sldLayoutId id=\"" + std::to_string(2147483649LL + i) + "\" r:id=\"rId" +
           std::to_string(i + 1) + "\"/>";

  const std::string bullet =
      d.BulletColour.empty() ? "" : "<a:buClr>" + Clr(d.BulletColour) + "</a:buClr>";
  std::string body;
  const int sizes[9] = {28, 24, 20, 18, 18, 18, 18, 18, 18};
  for (int i = 0; i < 9; ++i) {
    const long marL = 228600 + 457200L * i;
    body += "<a:lvl" + std::to_string(i + 1) + "pPr marL=\"" + std::to_string(marL) +
            "\" indent=\"-228600\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" "
            "latinLnBrk=\"0\" hangingPunct=\"1\"><a:lnSpc><a:spcPct val=\"90000\"/></a:lnSpc>"
            "<a:spcBef><a:spcPts val=\"" +
            std::string(i == 0 ? "1000" : "500") + "\"/></a:spcBef>" + bullet +
            "<a:buFont typeface=\"Arial\" panose=\"020B0604020202020204\"/>"
            "<a:buChar char=\"&#8226;\"/>" +
            Rpr(sizes[i], d.BodyColour, "+mn") + "</a:lvl" + std::to_string(i + 1) + "pPr>";
  }
  std::string clrMap =
      d.Dark ? "bg1=\"dk1\" tx1=\"lt1\" bg2=\"dk2\" tx2=\"lt2\"" : "bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\"";
  clrMap += " accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\" "
            "accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"";
  return "<p:sldMaster " + NS +
         "><p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg>" +
         TreeXml(tree) + "</p:cSld><p:clrMap " + clrMap + "/><p:sldLayoutIdLst>" + ids +
         "</p:sldLayoutIdLst><p:txStyles><p:titleStyle><a:lvl1pPr algn=\"l\" "
         "defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\">"
         "<a:lnSpc><a:spcPct val=\"90000\"/></a:lnSpc><a:spcBef><a:spcPct val=\"0\"/></a:spcBef>"
         "<a:buNone/>" +
         Rpr(d.TitleSize, d.TitleColour, "+mj") +
         "</a:lvl1pPr></p:titleStyle><p:bodyStyle>" + body +
         "</p:bodyStyle><p:otherStyle><a:defPPr><a:defRPr lang=\"en-US\"/></a:defPPr>"
         "<a:lvl1pPr marL=\"0\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" "
         "latinLnBrk=\"0\" hangingPunct=\"1\">" +
         Rpr(18, "tx1", "+mn") + "</a:lvl1pPr></p:otherStyle></p:txStyles></p:sldMaster>";
}

// The layouts, in this order; slides name them by it.
enum Layout { TitleSlide, Content, Section, TwoContent, Comparison, TitleOnly, BlankLayout, LayoutCount };

std::string Background(const std::string &colour) {
  return colour.empty() ? ""
                        : "<p:bg><p:bgPr>" + Solid(colour) +
                              "<a:effectLst/></p:bgPr></p:bg>";
}

// A placeholder's own list style: its first level's alignment, size,
// colour and bullet.
std::string LevelOne(const char *algn, int size, const std::string &colour, bool noBullet,
                     bool bold = false) {
  std::string out = "<a:lstStyle><a:lvl1pPr";
  if (noBullet)
    out += " marL=\"0\" indent=\"0\"";
  if (algn)
    out += std::string(" algn=\"") + algn + "\"";
  out += ">";
  if (noBullet)
    out += "<a:buNone/>";
  std::string rpr = "<a:defRPr";
  if (size)
    rpr += " sz=\"" + std::to_string(size * 100) + "\"";
  if (bold)
    rpr += " b=\"1\"";
  out += colour.empty() ? rpr + "/>" : rpr + ">" + Solid(colour) + "</a:defRPr>";
  return out + "</a:lvl1pPr></a:lstStyle>";
}

std::string Prompt(const std::string &bodyPr, const std::string &lstStyle, const std::string &text) {
  return "<p:txBody>" + bodyPr + lstStyle + "<a:p><a:r><a:rPr lang=\"en-US\"/><a:t>" + Esc(text) +
         "</a:t></a:r></a:p></p:txBody>";
}

std::string LayoutXml(const Design &d, Layout which) {
  static const struct {
    const char *Type, *Name;
  } kinds[LayoutCount] = {{"title", "Title Slide"},  {"obj", "Title and Content"},
                          {"secHead", "Section Header"}, {"twoObj", "Two Content"},
                          {"twoTxTwoObj", "Comparison"}, {"titleOnly", "Title Only"},
                          {"blank", "Blank"}};
  Tree tree;
  std::string background;
  const std::string plain = "<a:bodyPr/>";
  const std::string bottom = "<a:bodyPr anchor=\"b\"><a:normAutofit/></a:bodyPr>";
  const std::string top = "<a:bodyPr><a:normAutofit/></a:bodyPr>";
  const std::string content = "Click to edit Master text styles";
  switch (which) {
  case TitleSlide: {
    background = Background(d.TitleBackground);
    if (d.TitleDecor)
      d.TitleDecor(tree);
    const char *algn = d.TitleLeft ? "l" : "ctr";
    const double x = d.TitleLeft ? 0.917 : 1.667, w = d.TitleLeft ? d.TitleWidth : 10.0;
    Placeholder(tree, "ctrTitle", -1, "Title",
                Prompt(bottom, LevelOne(algn, d.TitleSize + 16, d.TitleSlideTitle, false),
                       "Click to edit Master title style"),
                {x, 1.227, w, 2.61});
    Placeholder(tree, "subTitle", 1, "Subtitle",
                Prompt(top, LevelOne(algn, 24, d.TitleSlideSub, true),
                       "Click to edit Master subtitle style"),
                {x, 3.94, w, 1.81});
    break;
  }
  case Content:
    Placeholder(tree, "title", -1, "Title", Prompt(plain, "<a:lstStyle/>", "Click to edit Master title style"));
    Placeholder(tree, "", 1, "Content Placeholder", Prompt(top, "<a:lstStyle/>", content),
                {0.917, 2.0, 11.5, 4.76});
    break;
  case Section:
    background = Background(d.SectionBackground);
    if (d.SectionDecor)
      d.SectionDecor(tree);
    Placeholder(tree, "title", -1, "Title",
                Prompt(bottom, LevelOne(nullptr, d.TitleSize + 16, d.SectionTitle, false),
                       "Click to edit Master title style"),
                {0.917, 1.55, 11.5, 2.85});
    Placeholder(tree, "body", 1, "Text Placeholder",
                Prompt(top, LevelOne(nullptr, 24, d.SectionSub, true), content),
                {0.917, 4.7, 11.5, 1.5});
    break;
  case TwoContent:
    Placeholder(tree, "title", -1, "Title", Prompt(plain, "<a:lstStyle/>", "Click to edit Master title style"));
    Placeholder(tree, "", 1, "Content Placeholder", Prompt(top, "<a:lstStyle/>", content),
                {0.917, 2.0, 5.65, 4.76});
    Placeholder(tree, "", 2, "Content Placeholder", Prompt(top, "<a:lstStyle/>", content),
                {6.767, 2.0, 5.65, 4.76}, " sz=\"half\"");
    break;
  case Comparison:
    Placeholder(tree, "title", -1, "Title", Prompt(plain, "<a:lstStyle/>", "Click to edit Master title style"));
    for (int side = 0; side < 2; ++side) {
      const double x = side ? 6.767 : 0.917;
      Placeholder(tree, "body", 1 + side * 2, "Text Placeholder",
                  Prompt(bottom, LevelOne(nullptr, 24, "", true, true), content),
                  {x, 1.95, 5.65, 0.75}, " sz=\"quarter\"");
      Placeholder(tree, "", 2 + side * 2, "Content Placeholder",
                  Prompt(top, "<a:lstStyle/>", content), {x, 2.8, 5.65, 3.96}, " sz=\"quarter\"");
    }
    break;
  case TitleOnly:
    Placeholder(tree, "title", -1, "Title", Prompt(plain, "<a:lstStyle/>", "Click to edit Master title style"));
    break;
  case BlankLayout:
  case LayoutCount:
    break;
  }
  // Title slides and section headers have their own decoration, not the
  // master's.
  const bool own = which == TitleSlide || which == Section;
  return "<p:sldLayout " + NS + " type=\"" + kinds[which].Type + "\" preserve=\"1\"" +
         (own ? " showMasterSp=\"0\"" : "") + "><p:cSld name=\"" + kinds[which].Name + "\">" + background +
         TreeXml(tree) + "</p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sldLayout>";
}

// ---------------------------------------------------------------------------
// Slides

struct Slide {
  Layout Uses = Content;
  Tree Shapes;
};

void Title(Slide &s, const std::string &text, const char *type = "title") {
  Placeholder(s.Shapes, type, -1, "Title", TextBody({{.Text = text}}));
}

void Body(Slide &s, int idx, const std::vector<Para> &paras, const char *type = "") {
  Placeholder(s.Shapes, type, idx, idx == 1 ? "Content Placeholder" : "Placeholder",
              TextBody(paras, "<a:bodyPr><a:normAutofit/></a:bodyPr>"));
}

Slide TitleSlideOf(const std::string &title, const std::string &subtitle) {
  Slide s{TitleSlide, {}};
  Title(s, title, "ctrTitle");
  Body(s, 1, {{.Text = subtitle}}, "subTitle");
  return s;
}

Slide SectionOf(const std::string &title, const std::string &text) {
  Slide s{Section, {}};
  Title(s, title);
  Body(s, 1, {{.Text = text}}, "body");
  return s;
}

Slide ContentOf(const std::string &title, const std::vector<Para> &paras) {
  Slide s{Content, {}};
  Title(s, title);
  Body(s, 1, paras);
  return s;
}

std::string SlideXml(const Slide &s) {
  return "<p:sld " + NS + "><p:cSld>" + TreeXml(s.Shapes) +
         "</p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>";
}

// ---------------------------------------------------------------------------
// The templates

Design OfficeDesign() {
  Design d;
  d.Name = "Office Theme";
  const char *c[12] = {"000000", "FFFFFF", "44546A", "E7E6E6", "4472C4", "ED7D31",
                       "A5A5A5", "FFC000", "5B9BD5", "70AD47", "0563C1", "954F72"};
  std::copy(c, c + 12, d.Colours);
  d.Major = "Calibri Light";
  d.Minor = "Calibri";
  return d;
}

std::vector<Slide> BlankSlides() {
  Slide s{TitleSlide, {}};
  Placeholder(s.Shapes, "ctrTitle", -1, "Title", TextBody({}));
  Placeholder(s.Shapes, "subTitle", 1, "Subtitle", TextBody({}));
  return {s};
}

Design PitchDesign() {
  Design d;
  d.Name = "Pitch";
  const char *c[12] = {"0F172A", "FFFFFF", "1E293B", "CBD5E1", "2DD4BF", "F59E0B",
                       "F43F5E", "818CF8", "A3E635", "38BDF8", "38BDF8", "A78BFA"};
  std::copy(c, c + 12, d.Colours);
  d.Major = "Segoe UI Semibold";
  d.Minor = "Segoe UI";
  d.Dark = true;
  d.TitleSize = 40;
  d.BodyColour = "tx2";
  d.BulletColour = "accent1";
  d.TitleAnchor = "b";
  d.MasterDecor = [](Tree &t) {
    Shape(t, "rect", {0.99, 1.9, 0.9, 0.07}, {.Fill = "accent1"}, {}, "", "Accent");
  };
  d.TitleDecor = [](Tree &t) {
    Shape(t, "ellipse", {8.6, -1.4, 6.4, 6.4}, {.Fill = "accent1%14"}, {}, "", "Circle");
    Shape(t, "ellipse", {10.4, 3.9, 3.8, 3.8}, {.Fill = "accent4%22"}, {}, "", "Circle");
    Shape(t, "rect", {0, 0, 0.22, SlideH}, {.Fill = "accent1"}, {}, "", "Accent");
  };
  d.SectionDecor = [](Tree &t) {
    Shape(t, "rect", {0, 0, 0.22, SlideH}, {.Fill = "accent1"}, {}, "", "Accent");
  };
  d.SectionBackground = "bg2";
  d.TitleSlideTitle = "tx1";
  d.TitleSlideSub = "accent1";
  d.SectionTitle = "tx1";
  d.SectionSub = "accent1";
  d.TitleLeft = true;
  d.TitleWidth = 8.2;
  return d;
}

std::vector<Slide> PitchSlides() {
  std::vector<Slide> slides;
  slides.push_back(TitleSlideOf("Company Name", "One sentence on what you do, and for whom"));
  slides.push_back(ContentOf("The problem",
                             Lines({"Who has the problem, and how often they run into it",
                                    "What it costs them today, in time or money",
                                    "Why the ways they deal with it now fall short"})));
  {
    Slide s{TwoContent, {}};
    Title(s, "Our solution");
    Body(s, 1, Lines({"What the product does", "\tThe one thing it does better than anything else",
                      "How it works, in plain words", "Who is using it already"}));
    Shape(s.Shapes, "roundRect", {6.767, 2.1, 5.65, 4.4},
          {.Line = "tx2*50", .LineWidth = 1.5, .Dashed = true},
          {{.Text = "A picture of the product", .Size = 20, .Colour = "tx2", .Align = "ctr"}});
    slides.push_back(std::move(s));
  }
  {
    Slide s{TitleOnly, {}};
    Title(s, "The market");
    const char *numbers[3] = {"$12B", "$1.8B", "$90M"};
    const char *labels[3] = {"Everyone who could use it", "Those we can reach",
                             "Who we aim to win in three years"};
    const char *colours[3] = {"accent1", "accent4", "accent2"};
    for (int i = 0; i < 3; ++i) {
      const double x = 0.917 + i * 3.95;
      Shape(s.Shapes, "roundRect", {x, 2.35, 3.6, 3.4}, {.Fill = "bg2"}, {}, "", "Card");
      TextBox(s.Shapes, {x + 0.2, 2.8, 3.2, 1.3},
              {{.Text = numbers[i], .Size = 54, .Bold = true, .Colour = colours[i], .Align = "ctr"}},
              "ctr");
      TextBox(s.Shapes, {x + 0.25, 4.2, 3.1, 1.2},
              {{.Text = labels[i], .Size = 18, .Colour = "tx2", .Align = "ctr"}});
    }
    slides.push_back(std::move(s));
  }
  slides.push_back(ContentOf("Business model",
                             Lines({"How you charge: a subscription, per use, or a licence",
                                    "What a customer pays, and is worth over time",
                                    "What it costs to win a customer, and how that falls"})));
  {
    Slide s{TitleOnly, {}};
    Title(s, "The team");
    const char *initials[4] = {"AB", "CD", "EF", "GH"};
    const char *roles[4] = {"Chief Executive", "Chief Technology Officer", "Head of Design",
                            "Head of Sales"};
    const char *colours[4] = {"accent1", "accent4", "accent2", "accent6"};
    for (int i = 0; i < 4; ++i) {
      const double x = 0.917 + i * 2.95;
      Shape(s.Shapes, "ellipse", {x + 0.55, 2.3, 1.8, 1.8}, {.Fill = colours[i]},
            {{.Text = initials[i], .Size = 28, .Bold = true, .Colour = "bg1", .Align = "ctr"}});
      TextBox(s.Shapes, {x, 4.3, 2.9, 1.4},
              {{.Text = "Full Name", .Size = 20, .Bold = true, .Colour = "tx1", .Align = "ctr"},
               {.Text = roles[i], .Size = 16, .Colour = "tx2", .Align = "ctr"}});
    }
    slides.push_back(std::move(s));
  }
  slides.push_back(SectionOf("Raising $1.5M",
                             "Eighteen months to 10,000 customers: product, sales and two hires"));
  return slides;
}

Design LectureDesign() {
  Design d;
  d.Name = "Lecture";
  const char *c[12] = {"2B2522", "FFFDF7", "4A3B32", "F3EDE2", "8C2F39", "2F5D62",
                       "C8963E", "5B7DB1", "6E8B5E", "A0522D", "2F5D62", "8C2F39"};
  std::copy(c, c + 12, d.Colours);
  d.Major = "Cambria";
  d.Minor = "Calibri";
  d.TitleSize = 40;
  d.TitleColour = "accent1";
  d.BulletColour = "accent1";
  d.TitleAnchor = "b";
  d.MasterDecor = [](Tree &t) {
    Shape(t, "rect", {0.917, 1.92, 11.5, 0.03}, {.Fill = "accent1"}, {}, "", "Rule");
  };
  d.TitleDecor = [](Tree &t) {
    Shape(t, "rect", {0, 6.25, SlideW, 1.25}, {.Fill = "accent1"}, {}, "", "Band");
    Shape(t, "rect", {0, 6.17, SlideW, 0.05}, {.Fill = "accent3"}, {}, "", "Rule");
  };
  d.SectionDecor = [](Tree &t) {
    Shape(t, "rect", {0.99, 4.53, 1.5, 0.05}, {.Fill = "accent3"}, {}, "", "Rule");
  };
  d.SectionBackground = "accent1";
  d.TitleSlideTitle = "accent1";
  d.SectionTitle = "bg1";
  d.SectionSub = "bg2";
  return d;
}

std::vector<Slide> LectureSlides() {
  std::vector<Slide> slides;
  slides.push_back(TitleSlideOf("Course Name: Lecture Title", "Lecturer Name  \xC2\xB7  Week 1"));
  slides.push_back(ContentOf("Today", Numbered({"Where we left off", "Key ideas",
                                                "A worked example", "Comparing two approaches",
                                                "Summary and questions"})));
  slides.push_back(SectionOf("Part 1", "Key ideas"));
  slides.push_back(ContentOf("Key ideas",
                             Lines({"The first idea, stated in one sentence",
                                    "\tAn example that makes it concrete",
                                    "\tWhere it comes up again later in the course",
                                    "The second idea", "\tHow it builds on the first",
                                    "The third idea"})));
  {
    Slide s{Comparison, {}};
    Title(s, "Comparing two approaches");
    Body(s, 1, {{.Text = "Approach A"}}, "body");
    Body(s, 2, Lines({"What it's good at", "Where it falls short", "When to choose it"}));
    Body(s, 3, {{.Text = "Approach B"}}, "body");
    Body(s, 4, Lines({"What it's good at", "Where it falls short", "When to choose it"}));
    slides.push_back(std::move(s));
  }
  {
    Slide s{TitleOnly, {}};
    Title(s, "Key terms");
    auto row = [](const char *term, const char *meaning) {
      return std::vector<Cell>{{{.Text = term, .Size = 18, .Bold = true}},
                               {{.Text = meaning, .Size = 18}}};
    };
    Table(s.Shapes, 0.917, 2.25, {3.5, 8.0}, 0.75,
          {{{{.Text = "Term", .Size = 18}}, {{.Text = "What it means", .Size = 18}}},
           row("First term", "A short definition, in the course's own words"),
           row("Second term", "A short definition, and where it was introduced"),
           row("Third term", "A short definition, with an everyday example"),
           row("Fourth term", "A short definition, and how it differs from the third")});
    slides.push_back(std::move(s));
  }
  slides.push_back(ContentOf("Summary",
                             Lines({"The three ideas, in a sentence each",
                                    "How they fit together",
                                    "What to read or practise before next time"})));
  slides.push_back(SectionOf("Questions?", "Reading for next week: Chapter 2"));
  return slides;
}

Design StatusDesign() {
  Design d;
  d.Name = "Project Status";
  const char *c[12] = {"1F2937", "FFFFFF", "1E3A5F", "EEF2F7", "2563EB", "16A34A",
                       "D97706", "DC2626", "7C3AED", "0891B2", "2563EB", "7C3AED"};
  std::copy(c, c + 12, d.Colours);
  d.Major = "Aptos Display";
  d.Minor = "Aptos";
  d.TitleSize = 36;
  d.TitleColour = "tx2";
  d.BulletColour = "accent1";
  d.MasterDecor = [](Tree &t) {
    Shape(t, "rect", {0.55, 0.72, 0.1, 0.8}, {.Fill = "accent1"}, {}, "", "Accent");
    Shape(t, "rect", {0, 7.3, SlideW, 0.2}, {.Fill = "tx2"}, {}, "", "Band");
  };
  d.TitleDecor = [](Tree &t) {
    Shape(t, "rect", {0.917, 3.86, 1.3, 0.08}, {.Fill = "accent1"}, {}, "", "Accent");
  };
  d.SectionDecor = d.TitleDecor;
  d.TitleBackground = "tx2";
  d.SectionBackground = "tx2";
  d.TitleSlideTitle = "bg1";
  d.TitleSlideSub = "bg2/90";
  d.SectionTitle = "bg1";
  d.SectionSub = "bg2/90";
  d.TitleLeft = true;
  return d;
}

std::vector<Slide> StatusSlides() {
  std::vector<Slide> slides;
  slides.push_back(TitleSlideOf("Project Name", "Status report  \xC2\xB7  Week of January 5"));
  const std::string green = "accent2", amber = "accent3", red = "accent4";
  auto status = [](const char *text, const std::string &fill) {
    return Cell{{.Text = text, .Size = 16, .Bold = true, .Colour = "bg1", .Align = "ctr"}, fill};
  };
  auto text = [](const char *t, bool bold = false) {
    return Cell{{.Text = t, .Size = 16, .Bold = bold}};
  };
  auto head = [](const char *t) { return Cell{{.Text = t, .Size = 16}}; };
  {
    Slide s{TitleOnly, {}};
    Title(s, "Summary");
    Table(s.Shapes, 0.917, 2.1, {2.6, 2.0, 6.9}, 0.8,
          {{head("Area"), head("Status"), head("Notes")},
           {text("Schedule", true), status("On track", green),
            text("Beta still planned for March 16")},
           {text("Budget", true), status("At risk", amber),
            text("Contractor costs 8% over plan; see risks")},
           {text("Scope", true), status("On track", green),
            text("No changes since the last report")},
           {text("Staffing", true), status("Off track", red),
            text("One developer post still open")}});
    slides.push_back(std::move(s));
  }
  {
    Slide s{TitleOnly, {}};
    Title(s, "Milestones");
    auto state = [](const char *t, const std::string &colour) {
      return Cell{{.Text = t, .Size = 16, .Bold = true, .Colour = colour}};
    };
    Table(s.Shapes, 0.917, 2.1, {4.6, 2.5, 2.0, 2.4}, 0.75,
          {{head("Milestone"), head("Owner"), head("Due"), head("Status")},
           {text("Requirements signed off"), text("Owner Name"), text("January 12"),
            state("Done", green)},
           {text("Design review"), text("Owner Name"), text("February 2"),
            state("On track", green)},
           {text("Beta release"), text("Owner Name"), text("March 16"),
            state("At risk", amber)},
           {text("Launch"), text("Owner Name"), text("April 27"),
            state("Not started", "tx1*65")}});
    slides.push_back(std::move(s));
  }
  {
    Slide s{Comparison, {}};
    Title(s, "Progress");
    Body(s, 1, {{.Text = "Done this week"}}, "body");
    Body(s, 2, Lines({"Finished the design review", "Settled the hosting contract",
                      "Hired a second tester"}));
    Body(s, 3, {{.Text = "Next week"}}, "body");
    Body(s, 4, Lines({"Start the beta build", "Agree the launch date with marketing",
                      "Interview for the open developer post"}));
    slides.push_back(std::move(s));
  }
  {
    Slide s{TitleOnly, {}};
    Title(s, "Risks and issues");
    Table(s.Shapes, 0.917, 2.1, {3.6, 1.6, 1.8, 4.5}, 0.85,
          {{head("Risk"), head("Impact"), head("Likelihood"), head("What we're doing")},
           {text("Beta slips past March"), status("High", red), status("Medium", amber),
            text("Weekly check on the build; scope held")},
           {text("Contractor costs keep rising"), status("Medium", amber),
            status("High", red), text("Fixed-price quote asked for")},
           {text("Developer post stays open"), status("Medium", amber),
            status("Medium", amber), text("Second agency engaged")}});
    slides.push_back(std::move(s));
  }
  slides.push_back(ContentOf("Decisions needed",
                             Lines({"Approve the extra contractor budget",
                                    "\tBy January 19, to keep the beta date",
                                    "Confirm who signs off the launch"})));
  return slides;
}

Design TalkDesign() {
  Design d;
  d.Name = "Talk";
  const char *c[12] = {"1A1A1A", "FFFFFF", "2B2D42", "F4F4F6", "E85D04", "3A86FF",
                       "8338EC", "06A77D", "FFBE0B", "FB5607", "3A86FF", "8338EC"};
  std::copy(c, c + 12, d.Colours);
  d.Major = "Century Gothic";
  d.Minor = "Century Gothic";
  d.TitleSize = 40;
  d.BulletColour = "accent1";
  d.TitleAnchor = "b";
  d.MasterDecor = [](Tree &t) {
    Shape(t, "rect", {0.99, 1.95, 0.6, 0.08}, {.Fill = "accent1"}, {}, "", "Accent");
  };
  d.TitleDecor = [](Tree &t) {
    Shape(t, "rect", {9.4, 0, SlideW - 9.4, SlideH}, {.Fill = "accent1"}, {}, "", "Panel");
    Shape(t, "rect", {9.4, 5.2, 1.2, 1.2}, {.Fill = "tx2"}, {}, "", "Square");
  };
  d.SectionDecor = [](Tree &t) {
    Shape(t, "rect", {0.99, 4.53, 0.6, 0.06}, {.Fill = "bg1"}, {}, "", "Accent");
  };
  d.SectionBackground = "accent1";
  d.TitleSlideSub = "accent1";
  d.SectionTitle = "bg1";
  d.SectionSub = "bg1";
  d.TitleLeft = true;
  d.TitleWidth = 8.0;
  return d;
}

std::vector<Slide> TalkSlides() {
  std::vector<Slide> slides;
  slides.push_back(TitleSlideOf("Talk Title", "Speaker Name  \xC2\xB7  Event, City"));
  {
    Slide s{TitleOnly, {}};
    Title(s, "About me");
    Shape(s.Shapes, "ellipse", {0.917, 2.4, 3.4, 3.4}, {.Fill = "bg2"},
          {{.Text = "Your photo", .Size = 18, .Colour = "tx1*50", .Align = "ctr"}});
    TextBox(s.Shapes, {4.9, 2.4, 7.5, 3.4},
            {{.Text = "Your Name", .Size = 32, .Bold = true},
             {.Text = "What you do, and where", .Size = 22, .Colour = "tx1*65", .SpaceBefore = 12},
             {.Text = "One thing people should know about you", .Size = 22,
              .Colour = "tx1*65", .SpaceBefore = 6}},
            "ctr");
    slides.push_back(std::move(s));
  }
  {
    Slide s{BlankLayout, {}};
    Shape(s.Shapes, "rect", {0.99, 2.0, 0.6, 0.08}, {.Fill = "accent1"}, {}, "", "Accent");
    TextBox(s.Shapes, {0.917, 2.3, 11.5, 3.2},
            {{.Text = "The one idea the audience should leave with.", .Size = 54, .Bold = true}});
    slides.push_back(std::move(s));
  }
  {
    Slide s{BlankLayout, {}};
    TextBox(s.Shapes, {0.917, 0.7, 2.5, 2.2},
            {{.Text = "\xE2\x80\x9C", .Size = 180, .Bold = true, .Colour = "accent1"}});
    TextBox(s.Shapes, {1.5, 2.45, 10.4, 2.6},
            {{.Text = "A quote that sums up the point, in the words of someone the audience "
                      "trusts.",
              .Size = 36, .Italic = true}});
    TextBox(s.Shapes, {1.5, 5.2, 10.4, 0.7},
            {{.Text = "\xE2\x80\x94 Name, Source", .Size = 20, .Colour = "tx1*65"}});
    slides.push_back(std::move(s));
  }
  {
    Slide s{TitleOnly, {}};
    Title(s, "Three things to remember");
    const char *heads[3] = {"First point", "Second point", "Third point"};
    const char *colours[3] = {"accent1", "accent2", "accent4"};
    for (int i = 0; i < 3; ++i) {
      const double x = 0.917 + i * 3.95;
      const std::string number(1, static_cast<char>('1' + i));
      Shape(s.Shapes, "ellipse", {x, 2.4, 1.0, 1.0}, {.Fill = colours[i]},
            {{.Text = number, .Size = 28, .Bold = true, .Colour = "bg1", .Align = "ctr"}});
      TextBox(s.Shapes, {x - 0.05, 3.65, 3.6, 2.6},
              {{.Text = heads[i], .Size = 24, .Bold = true},
               {.Text = "A sentence or two on why it matters, and what to do about it.",
                .Size = 18, .Colour = "tx1*65", .SpaceBefore = 8}});
    }
    slides.push_back(std::move(s));
  }
  slides.push_back(SectionOf("Thank you", "your.name@example.com  \xC2\xB7  example.com/slides"));
  return slides;
}

// ---------------------------------------------------------------------------
// The package

std::string Package(const Design &design, const std::vector<Slide> &slides,
                    const std::string &title) {
  const std::string relsStart =
      "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
  auto rel = [](int id, const std::string &kind, const std::string &target) {
    return "<Relationship Id=\"rId" + std::to_string(id) + "\" Type=\"" + R_NS + "/" + kind +
           "\" Target=\"" + target + "\"/>";
  };
  const std::string ct = "application/vnd.openxmlformats-officedocument.presentationml.";
  std::string types =
      "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
      "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
      "relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
      "<Override PartName=\"/ppt/presentation.xml\" ContentType=\"" +
      ct + "presentation.main+xml\"/><Override PartName=\"/ppt/slideMasters/slideMaster1.xml\" "
           "ContentType=\"" +
      ct + "slideMaster+xml\"/>";
  for (int i = 1; i <= LayoutCount; ++i)
    types += "<Override PartName=\"/ppt/slideLayouts/slideLayout" + std::to_string(i) +
             ".xml\" ContentType=\"" + ct + "slideLayout+xml\"/>";
  for (size_t i = 1; i <= slides.size(); ++i)
    types += "<Override PartName=\"/ppt/slides/slide" + std::to_string(i) +
             ".xml\" ContentType=\"" + ct + "slide+xml\"/>";
  types += "<Override PartName=\"/ppt/theme/theme1.xml\" ContentType=\"application/"
           "vnd.openxmlformats-officedocument.theme+xml\"/>"
           "<Override PartName=\"/ppt/presProps.xml\" ContentType=\"" +
           ct + "presProps+xml\"/><Override PartName=\"/ppt/viewProps.xml\" ContentType=\"" + ct +
           "viewProps+xml\"/><Override PartName=\"/ppt/tableStyles.xml\" ContentType=\"" + ct +
           "tableStyles+xml\"/><Override PartName=\"/docProps/core.xml\" "
           "ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
           "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/"
           "vnd.openxmlformats-officedocument.extended-properties+xml\"/></Types>";

  const std::string rootRels =
      relsStart + rel(1, "officeDocument", "ppt/presentation.xml") +
      "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/"
      "relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>" +
      rel(3, "extended-properties", "docProps/app.xml") + "</Relationships>";

  // presentation.xml: the master is rId1, slides rId2..., then the rest.
  std::string presRels = relsStart + rel(1, "slideMaster", "slideMasters/slideMaster1.xml");
  std::string slideIds;
  int id = 2;
  for (size_t i = 1; i <= slides.size(); ++i, ++id) {
    presRels += rel(id, "slide", "slides/slide" + std::to_string(i) + ".xml");
    slideIds += "<p:sldId id=\"" + std::to_string(255 + i) + "\" r:id=\"rId" +
                std::to_string(id) + "\"/>";
  }
  presRels += rel(id, "presProps", "presProps.xml") + rel(id + 1, "viewProps", "viewProps.xml") +
              rel(id + 2, "theme", "theme/theme1.xml") +
              rel(id + 3, "tableStyles", "tableStyles.xml") + "</Relationships>";

  std::string levels;
  for (int i = 0; i < 9; ++i)
    levels += "<a:lvl" + std::to_string(i + 1) + "pPr marL=\"" + std::to_string(457200L * i) +
              "\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" "
              "hangingPunct=\"1\">" +
              Rpr(18, "tx1", "+mn") + "</a:lvl" + std::to_string(i + 1) + "pPr>";
  const std::string presentation =
      "<p:presentation " + NS +
      " saveSubsetFonts=\"1\"><p:sldMasterIdLst><p:sldMasterId id=\"2147483648\" "
      "r:id=\"rId1\"/></p:sldMasterIdLst><p:sldIdLst>" +
      slideIds + "</p:sldIdLst><p:sldSz cx=\"" + Emu(SlideW) + "\" cy=\"" + Emu(SlideH) +
      "\"/><p:notesSz cx=\"6858000\" cy=\"9144000\"/><p:defaultTextStyle><a:defPPr>"
      "<a:defRPr lang=\"en-US\"/></a:defPPr>" +
      levels + "</p:defaultTextStyle></p:presentation>";

  const std::string core =
      "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/"
      "core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
      "xmlns:dcterms=\"http://purl.org/dc/terms/\" "
      "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>" +
      Esc(title) + "</dc:title></cp:coreProperties>";
  const std::string app =
      "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/"
      "extended-properties\"><Application>Sepia</Application><PresentationFormat>"
      "Widescreen</PresentationFormat><Slides>" +
      std::to_string(slides.size()) + "</Slides></Properties>";

  DocumentCore::ZipWriter zip;
  zip.Add("[Content_Types].xml", DECL + types);
  zip.Add("_rels/.rels", DECL + rootRels);
  zip.Add("docProps/core.xml", DECL + core);
  zip.Add("docProps/app.xml", DECL + app);
  zip.Add("ppt/presentation.xml", DECL + presentation);
  zip.Add("ppt/_rels/presentation.xml.rels", DECL + presRels);
  zip.Add("ppt/presProps.xml", DECL + "<p:presentationPr " + NS + "/>");
  zip.Add("ppt/viewProps.xml",
          DECL + "<p:viewPr " + NS + "><p:normalViewPr><p:restoredLeft sz=\"15620\"/>"
                 "<p:restoredTop sz=\"94660\"/></p:normalViewPr><p:gridSpacing cx=\"76200\" "
                 "cy=\"76200\"/></p:viewPr>");
  zip.Add("ppt/tableStyles.xml", DECL + "<a:tblStyleLst xmlns:a=\"" + A_NS + "\" def=\"" +
                                     TableStyle + "\"/>");
  zip.Add("ppt/theme/theme1.xml", DECL + ThemeXml(design));
  zip.Add("ppt/slideMasters/slideMaster1.xml", DECL + MasterXml(design, LayoutCount));
  std::string masterRels = relsStart;
  for (int i = 1; i <= LayoutCount; ++i) {
    masterRels += rel(i, "slideLayout", "../slideLayouts/slideLayout" + std::to_string(i) + ".xml");
    zip.Add("ppt/slideLayouts/slideLayout" + std::to_string(i) + ".xml",
            DECL + LayoutXml(design, static_cast<Layout>(i - 1)));
    zip.Add("ppt/slideLayouts/_rels/slideLayout" + std::to_string(i) + ".xml.rels",
            DECL + relsStart + rel(1, "slideMaster", "../slideMasters/slideMaster1.xml") +
                "</Relationships>");
  }
  masterRels += rel(LayoutCount + 1, "theme", "../theme/theme1.xml") + "</Relationships>";
  zip.Add("ppt/slideMasters/_rels/slideMaster1.xml.rels", DECL + masterRels);
  for (size_t i = 0; i < slides.size(); ++i) {
    const std::string n = std::to_string(i + 1);
    zip.Add("ppt/slides/slide" + n + ".xml", DECL + SlideXml(slides[i]));
    zip.Add("ppt/slides/_rels/slide" + n + ".xml.rels",
            DECL + relsStart +
                rel(1, "slideLayout",
                    "../slideLayouts/slideLayout" + std::to_string(slides[i].Uses + 1) + ".xml") +
                "</Relationships>");
  }
  std::string out;
  zip.Finish(out);
  return out;
}

} // namespace

std::string Build(const std::string &id) {
  if (id == "pitch")
    return Package(PitchDesign(), PitchSlides(), "Pitch Deck");
  if (id == "lecture")
    return Package(LectureDesign(), LectureSlides(), "Lecture");
  if (id == "status")
    return Package(StatusDesign(), StatusSlides(), "Project Status");
  if (id == "talk")
    return Package(TalkDesign(), TalkSlides(), "Talk");
  return Package(OfficeDesign(), BlankSlides(), "Presentation");
}

} // namespace PPTXEdit::Templates
