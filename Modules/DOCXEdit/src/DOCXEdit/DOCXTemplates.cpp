#include "DOCXEdit/DOCXTemplates.h"

#include "DocumentCore/Zip.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace DOCXEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List() {
  return {
      {"resume", "Resume",
       "One page: summary, experience, education and skills"},
      {"letter", "Letter", "A business letter, with your address and theirs"},
      {"report", "Report",
       "A title page, contents, headings, lists, a table and footnotes"},
      {"meeting-notes", "Meeting Notes",
       "Attendees, agenda, discussion, decisions and action items"},
  };
}

namespace {

const std::string W_NS = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
const std::string R_NS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const std::string NS = "xmlns:w=\"" + W_NS + "\" xmlns:r=\"" + R_NS +
                       "\" xmlns:w14=\"http://schemas.microsoft.com/office/word/2010/wordml\" "
                       "xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\" "
                       "mc:Ignorable=\"w14\"";
const std::string DECL = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
const std::string TYPE = "application/vnd.openxmlformats-officedocument.wordprocessingml.";

constexpr int Bullets = 1, Numbers = 2;

std::string Escape(const std::string &text) {
  std::string out;
  for (char c : text) {
    switch (c) {
    case '&': out += "&amp;"; break;
    case '<': out += "&lt;"; break;
    case '>': out += "&gt;"; break;
    case '"': out += "&quot;"; break;
    default: out += c;
    }
  }
  return out;
}

struct Look {
  bool Bold = false, Italic = false;
  const char *Color = nullptr;
};

// Text in runs, a w:tab for each tab.
std::string Run(const std::string &text, Look look = {}) {
  std::string props;
  if (look.Bold)
    props += "<w:b/><w:bCs/>";
  if (look.Italic)
    props += "<w:i/><w:iCs/>";
  if (look.Color)
    props += std::string("<w:color w:val=\"") + look.Color + "\"/>";
  const std::string pr = props.empty() ? "" : "<w:rPr>" + props + "</w:rPr>";
  std::string out;
  size_t start = 0;
  while (true) {
    const size_t tab = text.find('\t', start);
    const std::string piece = text.substr(start, tab == std::string::npos ? std::string::npos : tab - start);
    if (!piece.empty())
      out += "<w:r>" + pr + "<w:t xml:space=\"preserve\">" + Escape(piece) + "</w:t></w:r>";
    if (tab == std::string::npos)
      break;
    out += "<w:r>" + pr + "<w:tab/></w:r>";
    start = tab + 1;
  }
  return out;
}

struct Tab {
  const char *Kind;
  int Position;
  const char *Leader = nullptr;
};

struct Shape {
  std::string Style;
  const char *Align = nullptr;
  int List = 0, Level = 0;
  std::vector<Tab> Tabs;
  int SpaceAfter = -1;
  bool KeepNext = false;
  bool NewPage = false; // Starts a page
};

// A paragraph of text, or of runs already made (starting with '<').
std::string Para(const std::string &content = {}, const Shape &shape = {}) {
  std::string pr;
  if (!shape.Style.empty())
    pr += "<w:pStyle w:val=\"" + shape.Style + "\"/>";
  if (shape.KeepNext)
    pr += "<w:keepNext/>";
  if (shape.NewPage)
    pr += "<w:pageBreakBefore/>";
  if (shape.List)
    pr += "<w:numPr><w:ilvl w:val=\"" + std::to_string(shape.Level) + "\"/><w:numId w:val=\"" +
          std::to_string(shape.List) + "\"/></w:numPr>";
  if (!shape.Tabs.empty()) {
    pr += "<w:tabs>";
    for (const Tab &t : shape.Tabs)
      pr += std::string("<w:tab w:val=\"") + t.Kind + "\"" +
            (t.Leader ? std::string(" w:leader=\"") + t.Leader + "\"" : std::string()) +
            " w:pos=\"" + std::to_string(t.Position) + "\"/>";
    pr += "</w:tabs>";
  }
  if (shape.SpaceAfter >= 0)
    pr += "<w:spacing w:after=\"" + std::to_string(shape.SpaceAfter) + "\"/>";
  if (shape.Align)
    pr += std::string("<w:jc w:val=\"") + shape.Align + "\"/>";
  const std::string runs = !content.empty() && content[0] != '<' ? Run(content) : content;
  return "<w:p>" + (pr.empty() ? "" : "<w:pPr>" + pr + "</w:pPr>") + runs + "</w:p>";
}

std::string Repeat(const std::string &s, int n) {
  std::string out;
  for (int i = 0; i < n; ++i)
    out += s;
  return out;
}

std::string PageBreak() { return "<w:p><w:r><w:br w:type=\"page\"/></w:r></w:p>"; }

std::string FootnoteRef(int n) {
  return "<w:r><w:rPr><w:rStyle w:val=\"FootnoteReference\"/></w:rPr><w:footnoteReference w:id=\"" +
         std::to_string(n) + "\"/></w:r>";
}

std::string Field(const std::string &instruction, const std::string &shown) {
  return "<w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText xml:space=\"preserve\"> " +
         instruction + " </w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r>" +
         Run(shown) + "<w:r><w:fldChar w:fldCharType=\"end\"/></w:r>";
}

// The page: its size and margins, in twentieths of a point, and the width
// the text has between the margins.
struct Page {
  int Width = 12240, Height = 15840, Margin = 1440;
  int Text() const { return Width - 2 * Margin; }
};

// A table filling the text width, its columns in these proportions.
std::string Table(const Page &page, const std::vector<int> &parts,
                  const std::vector<std::vector<std::string>> &rows, const std::string &style,
                  bool header = true) {
  const int total = std::accumulate(parts.begin(), parts.end(), 0);
  std::vector<int> widths;
  int used = 0;
  for (size_t i = 0; i < parts.size(); ++i) {
    const int w = i + 1 == parts.size() ? page.Text() - used : page.Text() * parts[i] / total;
    widths.push_back(w);
    used += w;
  }
  std::string out = "<w:tbl><w:tblPr><w:tblStyle w:val=\"" + style + "\"/><w:tblW w:w=\"" +
                    std::to_string(page.Text()) +
                    "\" w:type=\"dxa\"/><w:tblLook w:val=\"04A0\" w:firstRow=\"" +
                    (header ? "1" : "0") +
                    "\" w:lastRow=\"0\" w:firstColumn=\"1\" w:lastColumn=\"0\" w:noHBand=\"0\" "
                    "w:noVBand=\"1\"/></w:tblPr><w:tblGrid>";
  for (int w : widths)
    out += "<w:gridCol w:w=\"" + std::to_string(w) + "\"/>";
  out += "</w:tblGrid>";
  for (size_t r = 0; r < rows.size(); ++r) {
    out += header && r == 0 ? "<w:tr><w:trPr><w:tblHeader/></w:trPr>" : "<w:tr>";
    for (size_t c = 0; c < widths.size() && c < rows[r].size(); ++c)
      out += "<w:tc><w:tcPr><w:tcW w:w=\"" + std::to_string(widths[c]) +
             "\" w:type=\"dxa\"/></w:tcPr>" + Para(rows[r][c]) + "</w:tc>";
    out += "</w:tr>";
  }
  return out + "</w:tbl>";
}

std::string Section(const Page &page, const char *header = nullptr, const char *footer = nullptr,
                    bool titlePage = false) {
  std::string refs;
  if (header)
    refs += std::string("<w:headerReference w:type=\"default\" r:id=\"") + header + "\"/>";
  if (footer)
    refs += std::string("<w:footerReference w:type=\"default\" r:id=\"") + footer + "\"/>";
  const std::string m = std::to_string(page.Margin);
  return "<w:sectPr>" + refs + "<w:pgSz w:w=\"" + std::to_string(page.Width) + "\" w:h=\"" +
         std::to_string(page.Height) + "\"/><w:pgMar w:top=\"" + m + "\" w:right=\"" + m +
         "\" w:bottom=\"" + m + "\" w:left=\"" + m +
         "\" w:header=\"720\" w:footer=\"720\" w:gutter=\"0\"/><w:cols w:space=\"720\"/>" +
         (titlePage ? "<w:titlePg/>" : "") + "<w:docGrid w:linePitch=\"360\"/></w:sectPr>";
}

// ---------------------------------------------------------------------------
// The parts every Word document has

const char *MajorFonts = "<w:rFonts w:asciiTheme=\"majorHAnsi\" w:eastAsiaTheme=\"majorEastAsia\" "
                         "w:hAnsiTheme=\"majorHAnsi\" w:cstheme=\"majorBidi\"/>";

std::string Styles(const Page &page) {
  const std::string headingRun = std::string("<w:rPr>") + MajorFonts;
  const std::string tabs = "<w:tabs><w:tab w:val=\"center\" w:pos=\"" + std::to_string(page.Text() / 2) +
                           "\"/><w:tab w:val=\"right\" w:pos=\"" + std::to_string(page.Text()) +
                           "\"/></w:tabs>";
  const std::string border = "w:val=\"single\" w:sz=\"4\" w:space=\"0\"";
  auto borders = [&](const std::string &colour) {
    std::string out = "<w:tblBorders>";
    for (const char *side : {"top", "left", "bottom", "right", "insideH", "insideV"})
      out += std::string("<w:") + side + " " + border + " w:color=\"" + colour + "\"/>";
    return out + "</w:tblBorders>";
  };
  return "<w:styles " + NS + ">"
         "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:asciiTheme=\"minorHAnsi\" "
         "w:eastAsiaTheme=\"minorHAnsi\" w:hAnsiTheme=\"minorHAnsi\" w:cstheme=\"minorBidi\"/>"
         "<w:kern w:val=\"2\"/><w:sz w:val=\"22\"/><w:szCs w:val=\"22\"/><w:lang w:val=\"en-US\" "
         "w:eastAsia=\"en-US\" w:bidi=\"ar-SA\"/></w:rPr></w:rPrDefault><w:pPrDefault><w:pPr>"
         "<w:spacing w:after=\"160\" w:line=\"259\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault>"
         "</w:docDefaults>"
         "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/>"
         "<w:qFormat/></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:link w:val=\"Heading1Char\"/>"
         "<w:uiPriority w:val=\"9\"/><w:qFormat/><w:pPr><w:keepNext/><w:keepLines/>"
         "<w:spacing w:before=\"240\" w:after=\"0\"/><w:outlineLvl w:val=\"0\"/></w:pPr>" +
         headingRun +
         "<w:color w:val=\"2F5496\" w:themeColor=\"accent1\" w:themeShade=\"BF\"/>"
         "<w:sz w:val=\"32\"/><w:szCs w:val=\"32\"/></w:rPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"9\"/>"
         "<w:unhideWhenUsed/><w:qFormat/><w:pPr><w:keepNext/><w:keepLines/>"
         "<w:spacing w:before=\"40\" w:after=\"0\"/><w:outlineLvl w:val=\"1\"/></w:pPr>" +
         headingRun +
         "<w:color w:val=\"2F5496\" w:themeColor=\"accent1\" w:themeShade=\"BF\"/>"
         "<w:sz w:val=\"26\"/><w:szCs w:val=\"26\"/></w:rPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Heading3\"><w:name w:val=\"heading 3\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"9\"/>"
         "<w:unhideWhenUsed/><w:qFormat/><w:pPr><w:keepNext/><w:keepLines/>"
         "<w:spacing w:before=\"40\" w:after=\"0\"/><w:outlineLvl w:val=\"2\"/></w:pPr>" +
         headingRun +
         "<w:color w:val=\"1F3763\" w:themeColor=\"accent1\" w:themeShade=\"7F\"/>"
         "<w:sz w:val=\"24\"/><w:szCs w:val=\"24\"/></w:rPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Title\"><w:name w:val=\"Title\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"10\"/>"
         "<w:qFormat/><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/>"
         "<w:contextualSpacing/></w:pPr>" +
         headingRun +
         "<w:spacing w:val=\"-10\"/><w:kern w:val=\"28\"/><w:sz w:val=\"56\"/><w:szCs w:val=\"56\"/>"
         "</w:rPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Subtitle\"><w:name w:val=\"Subtitle\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"11\"/>"
         "<w:qFormat/><w:pPr><w:numPr><w:ilvl w:val=\"1\"/></w:numPr></w:pPr><w:rPr>"
         "<w:rFonts w:eastAsiaTheme=\"minorEastAsia\"/><w:color w:val=\"5A5A5A\" "
         "w:themeColor=\"text1\" w:themeTint=\"A5\"/><w:spacing w:val=\"15\"/></w:rPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Quote\"><w:name w:val=\"Quote\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:uiPriority w:val=\"29\"/>"
         "<w:qFormat/><w:pPr><w:spacing w:before=\"200\"/><w:ind w:left=\"864\" w:right=\"864\"/>"
         "<w:jc w:val=\"center\"/></w:pPr><w:rPr><w:i/><w:iCs/><w:color w:val=\"404040\" "
         "w:themeColor=\"text1\" w:themeTint=\"BF\"/></w:rPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"ListParagraph\"><w:name w:val=\"List Paragraph\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:uiPriority w:val=\"34\"/><w:qFormat/><w:pPr>"
         "<w:ind w:left=\"720\"/><w:contextualSpacing/></w:pPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"NoSpacing\"><w:name w:val=\"No Spacing\"/>"
         "<w:uiPriority w:val=\"1\"/><w:qFormat/><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" "
         "w:lineRule=\"auto\"/></w:pPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Header\"><w:name w:val=\"header\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/><w:pPr>" +
         tabs +
         "<w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"Footer\"><w:name w:val=\"footer\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/><w:pPr>" +
         tabs +
         "<w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr></w:style>"
         "<w:style w:type=\"paragraph\" w:styleId=\"FootnoteText\"><w:name w:val=\"footnote text\"/>"
         "<w:basedOn w:val=\"Normal\"/><w:uiPriority w:val=\"99\"/><w:semiHidden/><w:unhideWhenUsed/>"
         "<w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr><w:rPr>"
         "<w:sz w:val=\"20\"/><w:szCs w:val=\"20\"/></w:rPr></w:style>"
         "<w:style w:type=\"character\" w:default=\"1\" w:styleId=\"DefaultParagraphFont\">"
         "<w:name w:val=\"Default Paragraph Font\"/><w:uiPriority w:val=\"1\"/><w:semiHidden/>"
         "<w:unhideWhenUsed/></w:style>"
         "<w:style w:type=\"character\" w:customStyle=\"1\" w:styleId=\"Heading1Char\">"
         "<w:name w:val=\"Heading 1 Char\"/><w:basedOn w:val=\"DefaultParagraphFont\"/>"
         "<w:link w:val=\"Heading1\"/><w:uiPriority w:val=\"9\"/>" +
         headingRun +
         "<w:color w:val=\"2F5496\" w:themeColor=\"accent1\" w:themeShade=\"BF\"/>"
         "<w:sz w:val=\"32\"/><w:szCs w:val=\"32\"/></w:rPr></w:style>"
         "<w:style w:type=\"character\" w:styleId=\"FootnoteReference\">"
         "<w:name w:val=\"footnote reference\"/><w:basedOn w:val=\"DefaultParagraphFont\"/>"
         "<w:uiPriority w:val=\"99\"/><w:semiHidden/><w:unhideWhenUsed/><w:rPr>"
         "<w:vertAlign w:val=\"superscript\"/></w:rPr></w:style>"
         "<w:style w:type=\"character\" w:styleId=\"Hyperlink\"><w:name w:val=\"Hyperlink\"/>"
         "<w:basedOn w:val=\"DefaultParagraphFont\"/><w:uiPriority w:val=\"99\"/><w:unhideWhenUsed/>"
         "<w:rPr><w:color w:val=\"0563C1\" w:themeColor=\"hyperlink\"/><w:u w:val=\"single\"/></w:rPr>"
         "</w:style>"
         "<w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\">"
         "<w:name w:val=\"Normal Table\"/><w:uiPriority w:val=\"99\"/><w:semiHidden/>"
         "<w:unhideWhenUsed/><w:tblPr><w:tblInd w:w=\"0\" w:type=\"dxa\"/><w:tblCellMar>"
         "<w:top w:w=\"0\" w:type=\"dxa\"/><w:left w:w=\"108\" w:type=\"dxa\"/>"
         "<w:bottom w:w=\"0\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar>"
         "</w:tblPr></w:style>"
         "<w:style w:type=\"table\" w:styleId=\"TableGrid\"><w:name w:val=\"Table Grid\"/>"
         "<w:basedOn w:val=\"TableNormal\"/><w:uiPriority w:val=\"39\"/><w:pPr>"
         "<w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr><w:tblPr>" +
         borders("auto") +
         "</w:tblPr></w:style>"
         "<w:style w:type=\"table\" w:styleId=\"GridTable4-Accent1\">"
         "<w:name w:val=\"Grid Table 4 Accent 1\"/><w:basedOn w:val=\"TableNormal\"/>"
         "<w:uiPriority w:val=\"49\"/><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" "
         "w:lineRule=\"auto\"/></w:pPr><w:tblPr><w:tblStyleRowBandSize w:val=\"1\"/>"
         "<w:tblStyleColBandSize w:val=\"1\"/>" +
         borders("8EAADB") +
         "</w:tblPr><w:tblStylePr w:type=\"firstRow\"><w:rPr><w:b/><w:bCs/>"
         "<w:color w:val=\"FFFFFF\"/></w:rPr><w:tcPr><w:tcBorders>"
         "<w:top " + border + " w:color=\"4472C4\"/><w:left " + border + " w:color=\"4472C4\"/>"
         "<w:bottom " + border + " w:color=\"4472C4\"/><w:right " + border + " w:color=\"4472C4\"/>"
         "<w:insideH w:val=\"nil\"/><w:insideV w:val=\"nil\"/></w:tcBorders>"
         "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"4472C4\"/></w:tcPr></w:tblStylePr>"
         "<w:tblStylePr w:type=\"firstCol\"><w:rPr><w:b/><w:bCs/></w:rPr></w:tblStylePr>"
         "<w:tblStylePr w:type=\"band1Horz\"><w:tcPr><w:shd w:val=\"clear\" w:color=\"auto\" "
         "w:fill=\"D9E2F3\"/></w:tcPr></w:tblStylePr></w:style>"
         "</w:styles>";
}

// Nine levels of bullets (Symbol, Courier New, Wingdings) or numbers
// (1., a., i.), as Word makes a new list.
std::string Levels(bool bullets) {
  std::string out;
  for (int i = 0; i < 9; ++i) {
    const std::string level = std::to_string(i), ind = std::to_string(720 * (i + 1));
    if (bullets) {
      const char *text[] = {"\xEF\x82\xB7", "o", "\xEF\x82\xA7"};
      const char *font[] = {"Symbol", "Courier New", "Wingdings"};
      out += "<w:lvl w:ilvl=\"" + level +
             "\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"" +
             text[i % 3] + "\"/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"" + ind +
             "\" w:hanging=\"360\"/></w:pPr><w:rPr><w:rFonts w:ascii=\"" + font[i % 3] +
             "\" w:hAnsi=\"" + font[i % 3] + "\" w:hint=\"default\"/></w:rPr></w:lvl>";
    } else {
      const char *format[] = {"decimal", "lowerLetter", "lowerRoman"};
      const bool roman = i % 3 == 2;
      out += "<w:lvl w:ilvl=\"" + level + "\"><w:start w:val=\"1\"/><w:numFmt w:val=\"" +
             format[i % 3] + "\"/><w:lvlText w:val=\"%" + std::to_string(i + 1) +
             ".\"/><w:lvlJc w:val=\"" + (roman ? "right" : "left") + "\"/><w:pPr><w:ind w:left=\"" +
             ind + "\" w:hanging=\"" + (roman ? "180" : "360") + "\"/></w:pPr></w:lvl>";
    }
  }
  return out;
}

std::string Numbering() {
  return "<w:numbering " + NS +
         "><w:abstractNum w:abstractNumId=\"0\"><w:multiLevelType w:val=\"hybridMultilevel\"/>" +
         Levels(true) +
         "</w:abstractNum><w:abstractNum w:abstractNumId=\"1\"><w:multiLevelType "
         "w:val=\"hybridMultilevel\"/>" +
         Levels(false) + "</w:abstractNum><w:num w:numId=\"" + std::to_string(Bullets) +
         "\"><w:abstractNumId w:val=\"0\"/></w:num><w:num w:numId=\"" + std::to_string(Numbers) +
         "\"><w:abstractNumId w:val=\"1\"/></w:num></w:numbering>";
}

const char *Theme =
    "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"Office "
    "Theme\"><a:themeElements><a:clrScheme name=\"Office\"><a:dk1><a:sysClr val=\"windowText\" "
    "lastClr=\"000000\"/></a:dk1><a:lt1><a:sysClr val=\"window\" lastClr=\"FFFFFF\"/></a:lt1>"
    "<a:dk2><a:srgbClr val=\"44546A\"/></a:dk2><a:lt2><a:srgbClr val=\"E7E6E6\"/></a:lt2>"
    "<a:accent1><a:srgbClr val=\"4472C4\"/></a:accent1><a:accent2><a:srgbClr val=\"ED7D31\"/>"
    "</a:accent2><a:accent3><a:srgbClr val=\"A5A5A5\"/></a:accent3><a:accent4><a:srgbClr "
    "val=\"FFC000\"/></a:accent4><a:accent5><a:srgbClr val=\"5B9BD5\"/></a:accent5><a:accent6>"
    "<a:srgbClr val=\"70AD47\"/></a:accent6><a:hlink><a:srgbClr val=\"0563C1\"/></a:hlink>"
    "<a:folHlink><a:srgbClr val=\"954F72\"/></a:folHlink></a:clrScheme><a:fontScheme "
    "name=\"Office\"><a:majorFont><a:latin typeface=\"Calibri Light\"/><a:ea typeface=\"\"/>"
    "<a:cs typeface=\"\"/></a:majorFont><a:minorFont><a:latin typeface=\"Calibri\"/><a:ea "
    "typeface=\"\"/><a:cs typeface=\"\"/></a:minorFont></a:fontScheme><a:fmtScheme "
    "name=\"Office\"><a:fillStyleLst><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr "
    "val=\"phClr\"/></a:solidFill></a:fillStyleLst><a:lnStyleLst><a:ln w=\"6350\"><a:solidFill>"
    "<a:schemeClr val=\"phClr\"/></a:solidFill></a:ln><a:ln w=\"12700\"><a:solidFill><a:schemeClr "
    "val=\"phClr\"/></a:solidFill></a:ln><a:ln w=\"19050\"><a:solidFill><a:schemeClr "
    "val=\"phClr\"/></a:solidFill></a:ln></a:lnStyleLst><a:effectStyleLst><a:effectStyle>"
    "<a:effectLst/></a:effectStyle><a:effectStyle><a:effectLst/></a:effectStyle><a:effectStyle>"
    "<a:effectLst/></a:effectStyle></a:effectStyleLst><a:bgFillStyleLst><a:solidFill><a:schemeClr "
    "val=\"phClr\"/></a:solidFill><a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>"
    "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill></a:bgFillStyleLst></a:fmtScheme>"
    "</a:themeElements></a:theme>";

std::string Settings() {
  return "<w:settings " + NS +
         "><w:zoom w:percent=\"100\"/><w:defaultTabStop w:val=\"720\"/>"
         "<w:characterSpacingControl w:val=\"doNotCompress\"/><w:footnotePr><w:footnote "
         "w:id=\"-1\"/><w:footnote w:id=\"0\"/></w:footnotePr><w:compat><w:compatSetting "
         "w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" "
         "w:val=\"15\"/></w:compat></w:settings>";
}

std::string FontTable() {
  auto font = [](const char *name, const char *panose, const char *charset, const char *family) {
    return std::string("<w:font w:name=\"") + name + "\">" +
           (panose ? std::string("<w:panose1 w:val=\"") + panose + "\"/>" : std::string()) +
           "<w:charset w:val=\"" + charset + "\"/><w:family w:val=\"" + family +
           "\"/><w:pitch w:val=\"variable\"/></w:font>";
  };
  return "<w:fonts " + NS + ">" + font("Calibri", "020F0502020204030204", "00", "swiss") +
         font("Calibri Light", "020F0302020204030204", "00", "swiss") +
         font("Times New Roman", "02020603050405020304", "00", "roman") +
         font("Symbol", nullptr, "02", "roman") + "</w:fonts>";
}

std::string Footnotes(const std::vector<std::string> &notes) {
  std::string out = "<w:footnotes " + NS + ">";
  const char *separators[] = {"separator", "continuationSeparator"};
  for (int i = 0; i < 2; ++i)
    out += std::string("<w:footnote w:type=\"") + separators[i] + "\" w:id=\"" +
           std::to_string(i - 1) +
           "\"><w:p><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr>"
           "<w:r><w:" + separators[i] + "/></w:r></w:p></w:footnote>";
  for (size_t n = 0; n < notes.size(); ++n)
    out += "<w:footnote w:id=\"" + std::to_string(n + 1) +
           "\"><w:p><w:pPr><w:pStyle w:val=\"FootnoteText\"/></w:pPr><w:r><w:rPr><w:rStyle "
           "w:val=\"FootnoteReference\"/></w:rPr><w:footnoteRef/></w:r>" +
           Run(" " + notes[n]) + "</w:p></w:footnote>";
  return out + "</w:footnotes>";
}

std::string Core(const std::string &title) {
  const char *when = "2026-01-01T00:00:00Z";
  return "<cp:coreProperties "
         "xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
         "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" "
         "xmlns:dcmitype=\"http://purl.org/dc/dcmitype/\" "
         "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>" +
         Escape(title) +
         "</dc:title><cp:revision>1</cp:revision><dcterms:created xsi:type=\"dcterms:W3CDTF\">" +
         when + "</dcterms:created><dcterms:modified xsi:type=\"dcterms:W3CDTF\">" + when +
         "</dcterms:modified></cp:coreProperties>";
}

const char *App = "<Properties "
                  "xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\" "
                  "xmlns:vt=\"http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes\">"
                  "<Template>Normal.dotm</Template><Application>Sepia</Application></Properties>";

// A header or footer part (its relationship id, file name and contents).
struct Extra {
  std::string Id, Name, Xml;
};

std::string Package(const Page &page, const std::string &title, const std::string &body,
                    const std::string &section, const std::vector<Extra> &extras = {},
                    const std::vector<std::string> &notes = {}) {
  struct Part {
    std::string Name, Xml, Type;
  };
  std::vector<Part> parts = {
      {"word/document.xml", "<w:document " + NS + "><w:body>" + body + section + "</w:body></w:document>",
       TYPE + "document.main+xml"},
      {"word/styles.xml", Styles(page), TYPE + "styles+xml"},
      {"word/numbering.xml", Numbering(), TYPE + "numbering+xml"},
      {"word/settings.xml", Settings(), TYPE + "settings+xml"},
      {"word/fontTable.xml", FontTable(), TYPE + "fontTable+xml"},
      {"word/theme/theme1.xml", Theme, "application/vnd.openxmlformats-officedocument.theme+xml"},
  };
  struct Rel {
    std::string Id, Kind, Target;
  };
  std::vector<Rel> rels = {{"rId1", "styles", "styles.xml"},
                           {"rId2", "numbering", "numbering.xml"},
                           {"rId3", "settings", "settings.xml"},
                           {"rId4", "fontTable", "fontTable.xml"},
                           {"rId5", "theme", "theme/theme1.xml"}};
  if (!notes.empty()) {
    parts.push_back({"word/footnotes.xml", Footnotes(notes), TYPE + "footnotes+xml"});
    rels.push_back({"rId6", "footnotes", "footnotes.xml"});
  }
  for (const Extra &e : extras) {
    const std::string kind = e.Name.rfind("header", 0) == 0 ? "header" : "footer";
    parts.push_back({"word/" + e.Name, e.Xml, TYPE + kind + "+xml"});
    rels.push_back({e.Id, kind, e.Name});
  }
  std::string types = "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                      "<Default Extension=\"rels\" "
                      "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                      "<Default Extension=\"xml\" ContentType=\"application/xml\"/>";
  for (const Part &p : parts)
    types += "<Override PartName=\"/" + p.Name + "\" ContentType=\"" + p.Type + "\"/>";
  types += "<Override PartName=\"/docProps/core.xml\" "
           "ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
           "<Override PartName=\"/docProps/app.xml\" "
           "ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/>"
           "</Types>";
  const std::string relsStart =
      "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
  const std::string rootRels =
      relsStart + "<Relationship Id=\"rId1\" Type=\"" + R_NS +
      "/officeDocument\" Target=\"word/document.xml\"/><Relationship Id=\"rId2\" "
      "Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" "
      "Target=\"docProps/core.xml\"/><Relationship Id=\"rId3\" Type=\"" +
      R_NS + "/extended-properties\" Target=\"docProps/app.xml\"/></Relationships>";
  std::string documentRels = relsStart;
  for (const Rel &r : rels)
    documentRels += "<Relationship Id=\"" + r.Id + "\" Type=\"" + R_NS + "/" + r.Kind +
                    "\" Target=\"" + r.Target + "\"/>";
  documentRels += "</Relationships>";

  DocumentCore::ZipWriter zip;
  zip.Add("[Content_Types].xml", DECL + types);
  zip.Add("_rels/.rels", DECL + rootRels);
  zip.Add("docProps/core.xml", DECL + Core(title));
  zip.Add("docProps/app.xml", DECL + App);
  for (const Part &p : parts)
    zip.Add(p.Name, DECL + p.Xml);
  zip.Add("word/_rels/document.xml.rels", DECL + documentRels);
  std::string out;
  zip.Finish(out);
  return out;
}

// A footer: text at the left, "Page N of M" at the right.
std::string PageFooter(const Page &page, const std::string &left) {
  Shape shape;
  shape.Style = "Footer";
  shape.Tabs = {{"clear", page.Text() / 2}};
  return "<w:ftr " + NS + ">" +
         Para(Run(left) + Run("\tPage ") + Field("PAGE", "1") + Run(" of ") +
                  Field("NUMPAGES", "1"),
              shape) +
         "</w:ftr>";
}

Shape Styled(const char *style, int list = 0) {
  Shape s;
  s.Style = style;
  s.List = list;
  return s;
}

// ---------------------------------------------------------------------------
// The documents

std::string Blank(const Page &page) { return Package(page, "", Para(), Section(page)); }

std::string Letter(const Page &page) {
  std::string b;
  for (const char *line : {"Avery Lindqvist", "24 Harbour Street", "Portland, OR 97201", "avery@example.com"})
    b += Para(line, Styled("NoSpacing"));
  b += Para();
  b += Para("December 21, 2026");
  for (const char *line : {"Ms. Jordan Okafor", "Hiring Manager", "Northwind Publishing",
                           "1200 Market Avenue", "Seattle, WA 98101"})
    b += Para(line, Styled("NoSpacing"));
  b += Para();
  b += Para("Dear Ms. Okafor,");
  b += Para("I am writing to apply for the position of Production Editor at Northwind Publishing, "
            "which I saw advertised on your website. With six years of experience preparing "
            "manuscripts for print and digital editions, I believe I would be a strong addition "
            "to your team.");
  b += Para(Run("In my current role at Cedar Press, I manage the production schedule for about "
                "forty titles a year. I work closely with authors, designers and printers, and I "
                "have ") +
            Run("reduced our average time to press by three weeks", {.Bold = true}) +
            Run(" by introducing a shared style guide and clearer hand-off checklists."));
  b += Para("I would welcome the chance to discuss how my experience could help Northwind. Thank "
            "you for your time and consideration. I look forward to hearing from you.");
  Shape closing;
  closing.SpaceAfter = 960;
  b += Para("Sincerely,", closing);
  b += Para("Avery Lindqvist");
  return Package(page, "Letter", b, Section(page));
}

std::string Report(const Page &page) {
  const std::string lorem =
      "The figures in this section come from the quarterly survey of all regional offices. "
      "Response rates were high, and the results are broadly consistent with last year, "
      "although a few changes stand out and are discussed below.";
  std::string b;
  // A title page
  b += Repeat(Para(), 6);
  b += Para("Annual Operations Report", Styled("Title"));
  b += Para("Fiscal year 2026", Styled("Subtitle"));
  b += Repeat(Para(), 2);
  b += Para("Prepared by the Operations Team");
  b += Para("December 2026");
  b += PageBreak();
  // Contents, with dotted leaders to the page numbers
  b += Para("Contents", Styled("Heading1"));
  Shape contents;
  contents.Tabs = {{"right", page.Text() - 10, "dot"}};
  for (const auto &[name, number] : std::vector<std::pair<const char *, const char *>>{
           {"Summary", "3"}, {"Results", "3"}, {"Regional figures", "3"}, {"Next steps", "4"}})
    b += Para(Run(std::string(name) + "\t" + number), contents);
  b += PageBreak();
  b += Para("Summary", Styled("Heading1"));
  b += Para(Run("This report reviews the year's operations across all five regions. Overall output "
                "rose by ") +
            Run("12 percent", {.Bold = true}) + Run(", while costs stayed close to budget.") +
            FootnoteRef(1));
  b += Para("The main findings are:");
  for (const char *t : {"Customer satisfaction reached its highest level since the survey began.",
                        "Delivery times improved in every region except the north-east.",
                        "Two new distribution centres opened on schedule."})
    b += Para(t, Styled("ListParagraph", Bullets));
  b += Para("Results", Styled("Heading1"));
  b += Para("Output", Styled("Heading2"));
  b += Para(lorem);
  b += Para(lorem + " " + lorem);
  b += Para("Costs", Styled("Heading2"));
  b += Para(Run("Costs were held to ") + Run("101 percent", {.Italic = true}) +
            Run(" of the budget set in January.") + FootnoteRef(2));
  b += Para("\xE2\x80\x9CKeeping costs flat while output grew was the achievement of the year.\xE2\x80\x9D",
            Styled("Quote"));
  b += Para("Regional figures", Styled("Heading1"));
  b += Para("The table below shows output and cost by region, in thousands of dollars.");
  b += Table(page, {26, 22, 22, 24},
             {{"Region", "Output", "Cost", "Change"},
              {"North-east", "4,120", "3,880", "+4%"},
              {"South-east", "5,340", "4,610", "+15%"},
              {"Central", "6,005", "5,220", "+11%"},
              {"Mountain", "2,870", "2,400", "+9%"},
              {"Pacific", "7,410", "6,150", "+18%"}},
             "GridTable4-Accent1");
  b += Para();
  // On a page of its own, so the contents are right on any paper.
  Shape nextSteps = Styled("Heading1");
  nextSteps.NewPage = true;
  b += Para("Next steps", nextSteps);
  b += Para("For the coming year, the team proposes to:");
  for (const char *t : {"Review delivery routes in the north-east.",
                        "Extend the satisfaction survey to new customers.",
                        "Publish quarterly figures internally."})
    b += Para(t, Styled("ListParagraph", Numbers));
  b += Para(lorem);
  const std::string header =
      "<w:hdr " + NS + ">" +
      Para(Run("Annual Operations Report\t\tFiscal year 2026", {.Color = "7F7F7F"}), Styled("Header")) +
      "</w:hdr>";
  return Package(page, "Annual Operations Report", b, Section(page, "rId10", "rId11", true),
                 {{"rId10", "header1.xml", header},
                  {"rId11", "footer1.xml", PageFooter(page, "Operations Team")}},
                 {"Output is measured in units shipped, adjusted for returns.",
                  "The budget was revised once, in June, to include the new distribution centres."});
}

std::string Resume(Page page) {
  page.Margin = std::min(page.Margin, 1080);
  Shape dated;
  dated.Tabs = {{"right", page.Text() - 10}};
  dated.SpaceAfter = 0;
  dated.KeepNext = true;
  Shape centred;
  centred.Align = "center";
  Shape title = Styled("Title");
  title.Align = "center";
  std::string b;
  b += Para("Morgan Ellis", title);
  b += Para(Run("Seattle, WA  \xE2\x80\xA2  (555) 014-2290  \xE2\x80\xA2  morgan.ellis@example.com",
                {.Color = "595959"}),
            centred);
  b += Para("Summary", Styled("Heading1"));
  b += Para("Software engineer with eight years of experience building desktop and web "
            "applications. Enjoys making complex tools simple to use, and mentoring newer "
            "developers.");
  b += Para("Experience", Styled("Heading1"));
  struct Job {
    const char *Title, *Dates, *Place;
    std::vector<const char *> Points;
  };
  for (const Job &job : std::vector<Job>{
           {"Senior Software Engineer", "2022 \xE2\x80\x93 Present", "Blue Heron Systems, Seattle",
            {"Led a team of five building a document management app used by 40,000 people.",
             "Cut start-up time from 9 seconds to under 2 by loading modules on demand.",
             "Introduced code review guidelines adopted across the engineering department."}},
           {"Software Engineer", "2018 \xE2\x80\x93 2022", "Larkspur Labs, Portland",
            {"Built the printing and export features of a desktop publishing tool.",
             "Maintained the Linux and Windows builds and their installers."}}}) {
    b += Para(Run(job.Title, {.Bold = true}) + Run(std::string("\t") + job.Dates), dated);
    b += Para(Run(job.Place, {.Italic = true}));
    for (const char *point : job.Points)
      b += Para(point, Styled("ListParagraph", Bullets));
  }
  b += Para("Education", Styled("Heading1"));
  Shape degree = dated;
  degree.KeepNext = false;
  b += Para(Run("B.S. Computer Science", {.Bold = true}) + Run("\t2018"), degree);
  b += Para(Run("University of Washington", {.Italic = true}));
  b += Para("Skills", Styled("Heading1"));
  b += Para(Run("Languages: ", {.Bold = true}) + Run("C++, Python, TypeScript, SQL"));
  b += Para(Run("Tools: ", {.Bold = true}) + Run("Git, CMake, Linux, Docker"));
  return Package(page, "Resume", b, Section(page));
}

std::string MeetingNotes(const Page &page) {
  Shape tight;
  tight.SpaceAfter = 0;
  std::string b;
  b += Para("Project Kickoff Meeting", Styled("Title"));
  b += Para(Run("Date: ", {.Bold = true}) + Run("December 21, 2026"), tight);
  b += Para(Run("Time: ", {.Bold = true}) + Run("10:00 \xE2\x80\x93 11:00"), tight);
  b += Para(Run("Attendees: ", {.Bold = true}) +
            Run("Sam Rivera (chair), Priya Nair, Alex Chen, Dana Brooks"));
  b += Para("Agenda", Styled("Heading1"));
  for (const char *t : {"Welcome and introductions", "Project goals and scope",
                        "Timeline and milestones", "Questions"})
    b += Para(t, Styled("ListParagraph", Numbers));
  b += Para("Discussion", Styled("Heading1"));
  b += Para("Project goals", Styled("Heading2"));
  b += Para("Sam outlined the goals for the first release: a working prototype by the end of "
            "February, tested with a small group of users. Priya asked that accessibility be part "
            "of the first release rather than added later; everyone agreed.");
  b += Para("Timeline", Styled("Heading2"));
  b += Para("Alex shared a draft timeline. The design phase is expected to take four weeks, "
            "followed by six weeks of development.");
  b += Para("Decisions", Styled("Heading1"));
  for (const char *t : {"The prototype will support Linux and Windows.",
                        "Weekly check-ins on Tuesdays at 10:00."})
    b += Para(t, Styled("ListParagraph", Bullets));
  b += Para("Action items", Styled("Heading1"));
  b += Table(page, {2, 1, 1},
             {{"Task", "Owner", "Due"},
              {"Send the draft timeline to everyone", "Alex", "December 23"},
              {"Write up accessibility requirements", "Priya", "January 6"},
              {"Book the room for weekly check-ins", "Dana", "December 22"}},
             "TableGrid");
  b += Para();
  b += Para(Run("Next meeting: ", {.Bold = true}) + Run("Tuesday, January 6, 10:00"));
  return Package(page, "Project Kickoff Meeting", b, Section(page, nullptr, "rId11"),
                 {{"rId11", "footer1.xml",
                   PageFooter(page, "Project Kickoff \xE2\x80\x94 notes")}});
}

} // namespace

std::string Build(const std::string &id, DocumentCore::PageSize paper) {
  Page page;
  page.Width = static_cast<int>(std::lround(paper.Width * 20.0f));
  page.Height = static_cast<int>(std::lround(paper.Height * 20.0f));
  // Paper too small for inch margins (an index card) gets narrower ones.
  page.Margin = std::clamp(std::min(page.Width, page.Height) / 8, 360, 1440);
  if (page.Text() < 1440)
    page.Width = page.Margin * 2 + 1440;
  if (id == "letter")
    return Letter(page);
  if (id == "report")
    return Report(page);
  if (id == "resume")
    return Resume(page);
  if (id == "meeting-notes")
    return MeetingNotes(page);
  return Blank(page);
}

} // namespace DOCXEdit::Templates
