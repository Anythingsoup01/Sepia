#include "XLSXEdit/XLSXTemplates.h"

#include "DocumentCore/Grid.h"
#include "DocumentCore/Zip.h"
#include "XLSXEdit/SheetWriter.h"

#include <cstdio>
#include <functional>
#include <map>

namespace XLSXEdit::Templates {

std::vector<DocumentCore::DocumentTemplate> List() {
  return {
      {"budget", "Monthly Budget", "Income and spending, planned and actual, with what's left worked out"},
      {"invoice", "Invoice", "Your details, what was done, and the total with tax worked out"},
      {"timesheet", "Timesheet", "A week's hours from when you started and finished, with overtime"},
      {"gradebook", "Gradebook", "A class's scores, weighted averages and letter grades"},
      {"loan", "Loan Calculator", "Monthly payments, the interest, and every payment to the last"},
  };
}

namespace {

const std::string Head = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";
const std::string Main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const std::string Rels = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";

// How some cells look. Colours: a theme colour's number and tint as they're
// written ("theme=\"4\" tint=\"0.8\""), or empty.
struct Style {
  double Size = 11;
  bool Bold = false, Italic = false;
  std::string Colour, Back;
  char H = 0; // 'l', 'c', 'r'
  bool Middle = false, Wrap = false;
  std::string Top, Bottom; // Lines: "thin", "medium", "double"
  std::string Format;      // A code, or a built in one's number
  bool Heading = false;    // In the theme's heading font

  Style With(const std::function<void(Style &)> &change) const {
    Style s = *this;
    change(s);
    return s;
  }
};

const std::string White = "theme=\"0\"", Accent = "theme=\"4\"", Pale = "theme=\"4\" tint=\"0.79998168889431442\"",
                  Deep = "theme=\"3\"", Grey = "theme=\"1\" tint=\"0.34998626667073579\"", Faint = "theme=\"0\" tint=\"-4.9989318521683403E-2\"";
const std::string Money = "\"$\"#,##0.00", Percent = "0.0%", Clock = "h:mm\\ AM/PM", Day = "14", Hours = "0.00";

class Sheet {
public:
  explicit Sheet(std::string name) : Name(std::move(name)) {}
  std::string Name;
  std::map<uint32_t, double> Widths, Heights;
  std::vector<std::string> Merged;
  uint32_t Frozen = 0;
  bool Gridlines = false, Landscape = false;
  std::string Rules, Lists, Titles; // <conditionalFormatting>s, <dataValidation>s, rows on every page
  int ListCount = 0;
  struct Cell {
    std::string Text; // "=..." a formula, "#..." a number, else a text
    int Look = 0;
  };
  std::map<uint32_t, std::map<uint32_t, Cell>> Cells;

  void List(const std::string &where, const std::string &choices) {
    Lists += "<dataValidation type=\"list\" allowBlank=\"1\" showInputMessage=\"1\" showErrorMessage=\"1\" sqref=\"" + where +
             "\"><formula1>" + Escaped(choices) + "</formula1></dataValidation>";
    ++ListCount;
  }
};

class Book {
public:
  explicit Book(DocumentCore::PageSize paper) : m_A4(paper.Width < 600 && paper.Height > 800) { Look({}); }

  int Look(const Style &s) {
    char size[32];
    std::snprintf(size, sizeof size, "%g", s.Size);
    const std::string font = "<font>" + std::string(s.Bold ? "<b/>" : "") + (s.Italic ? "<i/>" : "") + "<sz val=\"" + size + "\"/><color " +
                             (s.Colour.empty() ? "theme=\"1\"" : s.Colour) + "/><name val=\"" + (s.Heading ? "Calibri Light" : "Calibri") +
                             "\"/><family val=\"2\"/><scheme val=\"" + (s.Heading ? "major" : "minor") + "\"/></font>";
    const std::string fill = s.Back.empty() ? "<fill><patternFill patternType=\"none\"/></fill>"
                                            : "<fill><patternFill patternType=\"solid\"><fgColor " + s.Back + "/><bgColor indexed=\"64\"/></patternFill></fill>";
    auto edge = [](const char *name, const std::string &style) {
      return style.empty() ? "<" + std::string(name) + "/>"
                           : "<" + std::string(name) + " style=\"" + style + "\"><color theme=\"0\" tint=\"-0.24994659260841701\"/></" + name + ">";
    };
    const std::string border = "<border><left/><right/>" + edge("top", s.Top) + edge("bottom", s.Bottom) + "<diagonal/></border>";
    int format = 0;
    if (!s.Format.empty() && s.Format.find_first_not_of("0123456789") == std::string::npos)
      format = std::atoi(s.Format.c_str());
    else if (!s.Format.empty())
      format = 164 + Place(m_Formats, s.Format);
    std::string xf = "<xf numFmtId=\"" + std::to_string(format) + "\" fontId=\"" + std::to_string(Place(m_Fonts, font)) + "\" fillId=\"" +
                     std::to_string(Place(m_Fills, fill)) + "\" borderId=\"" + std::to_string(Place(m_Borders, border)) +
                     "\" xfId=\"0\" applyNumberFormat=\"1\" applyFont=\"1\" applyFill=\"1\" applyBorder=\"1\"";
    if (s.H || s.Middle || s.Wrap)
      xf += " applyAlignment=\"1\"><alignment" + std::string(s.H == 'c' ? " horizontal=\"center\"" : s.H == 'r' ? " horizontal=\"right\"" : s.H == 'l' ? " horizontal=\"left\"" : "") +
            (s.Middle ? " vertical=\"center\"" : "") + (s.Wrap ? " wrapText=\"1\"" : "") + "/></xf>";
    else
      xf += "/>";
    return Place(m_Looks, xf);
  }
  // What a rule changes: a text colour and a background, "RRGGBB".
  int Change(const std::string &colour, const std::string &back) {
    return Place(m_Changes, "<dxf><font><color rgb=\"FF" + colour + "\"/></font><fill><patternFill><bgColor rgb=\"FF" + back + "\"/></patternFill></fill></dxf>");
  }

  Sheet &Add(const std::string &name) { return m_Sheets.emplace_back(name); }
  void Put(Sheet &s, const std::string &where, const std::string &text, const Style &style = {}) {
    const auto r = DocumentCore::ReadCellName(where);
    const int look = Look(style);
    for (uint32_t row = r->Row0; row <= r->Row1; ++row)
      for (uint32_t column = r->Column0; column <= r->Column1; ++column)
        s.Cells[row][column] = {row == r->Row0 && column == r->Column0 ? text : "", look};
  }
  void Join(Sheet &s, const std::string &where, const std::string &text, const Style &style = {}) {
    Put(s, where, text, style);
    s.Merged.push_back(where);
  }

  std::string Write() const {
    DocumentCore::ZipWriter zip;
    std::string types = Head + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" "
                               "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                               "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>";
    const std::string sheetType = "application/vnd.openxmlformats-officedocument.spreadsheetml.";
    std::string sheets, links, names;
    for (size_t i = 0; i < m_Sheets.size(); ++i) {
      const std::string n = std::to_string(i + 1);
      types += "<Override PartName=\"/xl/worksheets/sheet" + n + ".xml\" ContentType=\"" + sheetType + "worksheet+xml\"/>";
      sheets += "<sheet name=\"" + Escaped(m_Sheets[i].Name) + "\" sheetId=\"" + n + "\" r:id=\"rId" + n + "\"/>";
      links += "<Relationship Id=\"rId" + n + "\" Type=\"" + Rels + "/worksheet\" Target=\"worksheets/sheet" + n + ".xml\"/>";
      if (!m_Sheets[i].Titles.empty())
        names += "<definedName name=\"_xlnm.Print_Titles\" localSheetId=\"" + std::to_string(i) + "\">'" + Escaped(m_Sheets[i].Name) + "'!" + m_Sheets[i].Titles + "</definedName>";
    }
    const std::string after = std::to_string(m_Sheets.size() + 1), last = std::to_string(m_Sheets.size() + 2), texts = std::to_string(m_Sheets.size() + 3);
    links += "<Relationship Id=\"rId" + after + "\" Type=\"" + Rels + "/theme\" Target=\"theme/theme1.xml\"/><Relationship Id=\"rId" + last +
             "\" Type=\"" + Rels + "/styles\" Target=\"styles.xml\"/><Relationship Id=\"rId" + texts + "\" Type=\"" + Rels + "/sharedStrings\" Target=\"sharedStrings.xml\"/>";
    types += "<Override PartName=\"/xl/theme/theme1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.theme+xml\"/><Override PartName=\"/xl/styles.xml\" ContentType=\"" +
             sheetType + "styles+xml\"/><Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"" + sheetType +
             "sharedStrings+xml\"/><Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
             "<Override PartName=\"/docProps/app.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.extended-properties+xml\"/></Types>";
    zip.Add("[Content_Types].xml", types);
    const std::string package = "http://schemas.openxmlformats.org/package/2006/relationships";
    zip.Add("_rels/.rels", Head + "<Relationships xmlns=\"" + package + "\"><Relationship Id=\"rId1\" Type=\"" + Rels +
                               "/officeDocument\" Target=\"xl/workbook.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" "
                               "Target=\"docProps/core.xml\"/><Relationship Id=\"rId3\" Type=\"" + Rels + "/extended-properties\" Target=\"docProps/app.xml\"/></Relationships>");
    zip.Add("docProps/core.xml", Head + "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\"/>");
    zip.Add("docProps/app.xml", Head + "<Properties xmlns=\"http://schemas.openxmlformats.org/officeDocument/2006/extended-properties\"><Application>Sepia</Application></Properties>");
    zip.Add("xl/_rels/workbook.xml.rels", Head + "<Relationships xmlns=\"" + package + "\">" + links + "</Relationships>");
    zip.Add("xl/workbook.xml", Head + "<workbook xmlns=\"" + Main + "\" xmlns:r=\"" + Rels + "\"><bookViews><workbookView xWindow=\"0\" yWindow=\"0\" windowWidth=\"24000\" windowHeight=\"12000\"/></bookViews><sheets>" +
                                   sheets + "</sheets>" + (names.empty() ? "" : "<definedNames>" + names + "</definedNames>") + "<calcPr calcId=\"191029\" fullCalcOnLoad=\"1\"/></workbook>");
    std::vector<std::string> words;
    for (size_t i = 0; i < m_Sheets.size(); ++i)
      zip.Add("xl/worksheets/sheet" + std::to_string(i + 1) + ".xml", SheetXml(m_Sheets[i], i == 0, words));
    std::string shared;
    for (const std::string &w : words)
      shared += "<si><t xml:space=\"preserve\">" + Escaped(w) + "</t></si>";
    zip.Add("xl/sharedStrings.xml", Head + "<sst xmlns=\"" + Main + "\" uniqueCount=\"" + std::to_string(words.size()) + "\">" + shared + "</sst>");
    zip.Add("xl/styles.xml", Styles());
    zip.Add("xl/theme/theme1.xml", Theme());
    std::string out;
    zip.Finish(out);
    return out;
  }

private:
  static int Place(std::vector<std::string> &in, const std::string &what) {
    for (size_t i = 0; i < in.size(); ++i)
      if (in[i] == what)
        return static_cast<int>(i);
    in.push_back(what);
    return static_cast<int>(in.size() - 1);
  }

  std::string SheetXml(const Sheet &s, bool first, std::vector<std::string> &words) const {
    std::string out = Head + "<worksheet xmlns=\"" + Main + "\" xmlns:r=\"" + Rels + "\"><sheetPr><pageSetUpPr fitToPage=\"1\"/></sheetPr><sheetViews><sheetView" +
                      (s.Gridlines ? "" : " showGridLines=\"0\"") + (first ? " tabSelected=\"1\"" : "") + " workbookViewId=\"0\">";
    if (s.Frozen)
      out += "<pane ySplit=\"" + std::to_string(s.Frozen) + "\" topLeftCell=\"A" + std::to_string(s.Frozen + 1) + "\" activePane=\"bottomLeft\" state=\"frozen\"/><selection pane=\"bottomLeft\"/>";
    out += "</sheetView></sheetViews><sheetFormatPr defaultRowHeight=\"15\"/>";
    if (!s.Widths.empty()) {
      out += "<cols>";
      for (const auto &[column, width] : s.Widths)
        out += "<col min=\"" + std::to_string(column + 1) + "\" max=\"" + std::to_string(column + 1) + "\" width=\"" + std::to_string(width) + "\" customWidth=\"1\"/>";
      out += "</cols>";
    }
    out += "<sheetData>";
    for (const auto &[row, cells] : s.Cells) {
      out += "<row r=\"" + std::to_string(row + 1) + "\"";
      if (const auto h = s.Heights.find(row); h != s.Heights.end())
        out += " ht=\"" + std::to_string(h->second) + "\" customHeight=\"1\"";
      out += ">";
      for (const auto &[column, cell] : cells) {
        out += "<c r=\"" + DocumentCore::CellName({row, column}) + "\" s=\"" + std::to_string(cell.Look) + "\"";
        if (cell.Text.empty())
          out += "/>";
        else if (cell.Text[0] == '=')
          out += "><f>" + Escaped(cell.Text.substr(1)) + "</f></c>";
        else if (cell.Text[0] == '#')
          out += "><v>" + cell.Text.substr(1) + "</v></c>";
        else
          out += " t=\"s\"><v>" + std::to_string(Place(words, cell.Text)) + "</v></c>";
      }
      out += "</row>";
    }
    out += "</sheetData>";
    if (!s.Merged.empty()) {
      out += "<mergeCells count=\"" + std::to_string(s.Merged.size()) + "\">";
      for (const std::string &m : s.Merged)
        out += "<mergeCell ref=\"" + m + "\"/>";
      out += "</mergeCells>";
    }
    out += s.Rules;
    if (s.ListCount)
      out += "<dataValidations count=\"" + std::to_string(s.ListCount) + "\">" + s.Lists + "</dataValidations>";
    out += "<printOptions horizontalCentered=\"1\"/><pageMargins left=\"0.6\" right=\"0.6\" top=\"0.75\" bottom=\"0.75\" header=\"0.3\" footer=\"0.3\"/><pageSetup paperSize=\"" +
           std::string(m_A4 ? "9" : "1") + "\"" + (s.Landscape ? " orientation=\"landscape\"" : "") + " fitToHeight=\"0\"/></worksheet>";
    return out;
  }

  std::string Styles() const {
    auto list = [](const char *name, const std::vector<std::string> &of) {
      std::string out = "<" + std::string(name) + " count=\"" + std::to_string(of.size()) + "\">";
      for (const std::string &x : of)
        out += x;
      return out + "</" + name + ">";
    };
    std::string out = Head + "<styleSheet xmlns=\"" + Main + "\">";
    if (!m_Formats.empty()) {
      out += "<numFmts count=\"" + std::to_string(m_Formats.size()) + "\">";
      for (size_t i = 0; i < m_Formats.size(); ++i)
        out += "<numFmt numFmtId=\"" + std::to_string(164 + i) + "\" formatCode=\"" + Escaped(m_Formats[i]) + "\"/>";
      out += "</numFmts>";
    }
    out += list("fonts", m_Fonts) + list("fills", m_Fills) + list("borders", m_Borders) +
           "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>" + list("cellXfs", m_Looks) +
           "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>" + list("dxfs", m_Changes) + "</styleSheet>";
    return out;
  }

  static std::string Theme() {
    std::string colours;
    for (const auto &[name, value] : {std::pair{"dk1", "000000"}, {"lt1", "FFFFFF"}, {"dk2", "1F3B4D"}, {"lt2", "EEF2F5"}, {"accent1", "2E75A3"}, {"accent2", "D9822B"},
                                      {"accent3", "5B8C5A"}, {"accent4", "C9A227"}, {"accent5", "8A5A83"}, {"accent6", "4F9D9A"}, {"hlink", "1F6FB5"}, {"folHlink", "6B4F8A"}})
      colours += "<a:" + std::string(name) + "><a:srgbClr val=\"" + value + "\"/></a:" + name + ">";
    const std::string fill = "<a:solidFill><a:schemeClr val=\"phClr\"/></a:solidFill>", line = "<a:ln w=\"6350\">" + fill + "</a:ln>", none = "<a:effectStyle><a:effectLst/></a:effectStyle>";
    auto font = [](const char *kind, const char *face) {
      return "<a:" + std::string(kind) + "><a:latin typeface=\"" + face + "\"/><a:ea typeface=\"\"/><a:cs typeface=\"\"/></a:" + kind + ">";
    };
    return Head + "<a:theme xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" name=\"Sepia\"><a:themeElements><a:clrScheme name=\"Sepia\">" + colours +
           "</a:clrScheme><a:fontScheme name=\"Office\">" + font("majorFont", "Calibri Light") + font("minorFont", "Calibri") + "</a:fontScheme><a:fmtScheme name=\"Office\"><a:fillStyleLst>" +
           fill + fill + fill + "</a:fillStyleLst><a:lnStyleLst>" + line + line + line + "</a:lnStyleLst><a:effectStyleLst>" + none + none + none +
           "</a:effectStyleLst><a:bgFillStyleLst>" + fill + fill + fill + "</a:bgFillStyleLst></a:fmtScheme></a:themeElements></a:theme>";
  }

  bool m_A4 = false;
  std::vector<Sheet> m_Sheets = [] { std::vector<Sheet> s; s.reserve(8); return s; }(); // (Added to while held)
  std::vector<std::string> m_Fonts, m_Borders, m_Formats, m_Looks, m_Changes;
  std::vector<std::string> m_Fills = {"<fill><patternFill patternType=\"none\"/></fill>", "<fill><patternFill patternType=\"gray125\"/></fill>"};
};

// Looks the templates have in common.
const Style Plain;
const Style Title{24, false, false, Deep, "", 0, true, false, "", "", "", true};
const Style Note{10, false, true, Grey};
const Style Header{11, true, false, White, Accent, 0, true};
const Style Line{11, false, false, "", "", 0, false, false, "", "thin"};
const Style Total{11, true, false, "", Pale, 0, false, false, "thin", "thin"};
const Style Input{11, false, false, "theme=\"4\" tint=\"-0.249977111117893\"", Faint, 0, false, false, "", "thin"};

Style In(const Style &s, const std::string &format, char h = 0) {
  return s.With([&](Style &x) { x.Format = format; if (h) x.H = h; });
}
std::string N(uint32_t row) { return std::to_string(row); }

void Budget(Book &b) {
  Sheet &s = b.Add("Budget");
  s.Widths = {{0, 2}, {1, 30}, {2, 15}, {3, 15}, {4, 15}, {5, 2}};
  s.Heights = {{0, 36}};
  b.Put(s, "B1", "Monthly Budget", Title);
  b.Put(s, "B2", "Type over the shaded amounts: everything else is worked out.", Note);
  const std::string left[] = {"Income", "Spending", "Left over"};
  uint32_t row = 9;
  uint32_t totals[2] = {};
  struct Item { const char *Name; int Planned, Actual; };
  const std::vector<Item> groups[] = {{{"Salary", 3200, 3200}, {"Side work", 400, 350}, {"Other income", 0, 0}},
                                      {{"Rent or mortgage", 1200, 1200}, {"Electricity, water and gas", 160, 148}, {"Internet and phone", 95, 95}, {"Groceries", 420, 463},
                                       {"Transport", 180, 162}, {"Insurance", 140, 140}, {"Eating out", 150, 188}, {"Clothes", 60, 0}, {"Fun", 120, 104}, {"Savings", 400, 400}, {"Everything else", 100, 76}}};
  for (int g = 0; g < 2; ++g) {
    b.Put(s, "B" + N(row), left[g], Header);
    b.Put(s, "C" + N(row), "Planned", In(Header, "", 'r'));
    b.Put(s, "D" + N(row), "Actual", In(Header, "", 'r'));
    b.Put(s, "E" + N(row), "Difference", In(Header, "", 'r'));
    const uint32_t first = ++row;
    for (const Item &i : groups[g]) {
      b.Put(s, "B" + N(row), i.Name, Line);
      b.Put(s, "C" + N(row), "#" + std::to_string(i.Planned), In(Input, Money));
      b.Put(s, "D" + N(row), "#" + std::to_string(i.Actual), In(Input, Money));
      b.Put(s, "E" + N(row), g ? "=C" + N(row) + "-D" + N(row) : "=D" + N(row) + "-C" + N(row), In(Line, Money));
      ++row;
    }
    b.Put(s, "B" + N(row), "Total " + std::string(g ? "spending" : "income"), Total);
    for (char c : {'C', 'D', 'E'})
      b.Put(s, c + N(row), "=SUM(" + std::string(1, c) + N(first) + ":" + c + N(row - 1) + ")", In(Total, Money));
    totals[g] = row;
    row += 2;
  }
  b.Put(s, "B4", "In short", Header);
  b.Put(s, "C4", "Planned", In(Header, "", 'r'));
  b.Put(s, "D4", "Actual", In(Header, "", 'r'));
  b.Put(s, "E4", "Difference", In(Header, "", 'r'));
  for (int g = 0; g < 2; ++g) {
    b.Put(s, "B" + N(5 + g), left[g], Line);
    for (char c : {'C', 'D', 'E'})
      b.Put(s, c + N(5 + g), "=" + std::string(1, c) + N(totals[g]), In(Line, Money));
  }
  b.Put(s, "B7", left[2], Total);
  b.Put(s, "C7", "=C5-C6", In(Total, Money));
  b.Put(s, "D7", "=D5-D6", In(Total, Money));
  b.Put(s, "E7", "=D7-C7", In(Total, Money));
  const int red = b.Change("9C0006", "FFC7CE"), green = b.Change("006100", "C6EFCE");
  s.Rules = "<conditionalFormatting sqref=\"E5:E" + N(totals[1]) + "\"><cfRule type=\"cellIs\" dxfId=\"" + std::to_string(red) +
            "\" priority=\"1\" operator=\"lessThan\"><formula>0</formula></cfRule></conditionalFormatting><conditionalFormatting sqref=\"C7:D7\"><cfRule type=\"cellIs\" dxfId=\"" +
            std::to_string(green) + "\" priority=\"2\" operator=\"greaterThan\"><formula>0</formula></cfRule></conditionalFormatting>";
}

void Invoice(Book &b) {
  Sheet &s = b.Add("Invoice");
  s.Widths = {{0, 2}, {1, 44}, {2, 11}, {3, 15}, {4, 17}, {5, 2}};
  s.Heights = {{0, 40}};
  b.Put(s, "B1", "Your Company", Title);
  b.Put(s, "E1", "INVOICE", Title.With([](Style &x) { x.H = 'r'; x.Colour = Accent; }));
  const Style right = In(Plain, "", 'r'), label = In(Note, "", 'r');
  b.Put(s, "B2", "123 Street, City, State 00000", Note);
  b.Put(s, "B3", "you@example.com  \u00B7  (555) 555-0100", Note);
  b.Put(s, "D3", "Number", label);
  b.Put(s, "E3", "#1001", In(Input, "0", 'r'));
  b.Put(s, "D4", "Date", label);
  b.Put(s, "E4", "=TODAY()", In(Input, Day, 'r'));
  b.Put(s, "D5", "Days to pay", label);
  b.Put(s, "E5", "#30", In(Input, "0", 'r'));
  b.Put(s, "D6", "Due", label);
  b.Put(s, "E6", "=E4+E5", In(Line, Day, 'r'));
  b.Put(s, "B5", "Bill to", Plain.With([](Style &x) { x.Bold = true; x.Colour = Accent; }));
  b.Put(s, "B6", "Client's name", Plain);
  b.Put(s, "B7", "Client's address", Plain);
  b.Put(s, "B9", "What it's for", Header);
  b.Put(s, "C9", "Quantity", In(Header, "", 'r'));
  b.Put(s, "D9", "Price", In(Header, "", 'r'));
  b.Put(s, "E9", "Amount", In(Header, "", 'r'));
  const char *items[][3] = {{"Design work, by the hour", "#12", "#65"}, {"Website set-up", "#1", "#450"}, {"Hosting, by the month", "#3", "#20"}};
  for (uint32_t i = 0; i < 12; ++i) {
    const std::string r = N(10 + i);
    b.Put(s, "B" + r, i < 3 ? items[i][0] : "", Line);
    b.Put(s, "C" + r, i < 3 ? items[i][1] : "", Line);
    b.Put(s, "D" + r, i < 3 ? items[i][2] : "", In(Line, Money));
    b.Put(s, "E" + r, "=IF(C" + r + "=\"\",\"\",C" + r + "*D" + r + ")", In(Line, Money));
  }
  b.Put(s, "D22", "Subtotal", right);
  b.Put(s, "E22", "=SUM(E10:E21)", In(Plain, Money));
  b.Put(s, "D23", "Tax rate", right);
  b.Put(s, "E23", "#0.07", In(Input, Percent));
  b.Put(s, "D24", "Tax", right);
  b.Put(s, "E24", "=ROUND(E22*E23,2)", In(Plain, Money));
  b.Put(s, "D25", "Total due", In(Total, "", 'r'));
  b.Put(s, "E25", "=E22+E24", In(Total, Money));
  b.Put(s, "B23", "Please pay by the date above.", Note);
  b.Put(s, "B24", "Thank you!", Note);
}

void Timesheet(Book &b) {
  Sheet &s = b.Add("Timesheet");
  s.Landscape = true;
  s.Widths = {{0, 2}, {1, 15}, {2, 13}, {3, 13}, {4, 13}, {5, 15}, {6, 13}, {7, 26}, {8, 2}};
  s.Heights = {{0, 36}};
  b.Put(s, "B1", "Timesheet", Title);
  const Style label{11, true, false, Accent};
  b.Put(s, "B3", "Name", label);
  b.Put(s, "C3:D3", "", Input);
  b.Put(s, "B4", "Week starting", label);
  b.Put(s, "C4", "=TODAY()-WEEKDAY(TODAY(),2)+1", In(Input, Day));
  b.Put(s, "F3", "Hourly pay", label);
  b.Put(s, "G3", "#20", In(Input, Money));
  b.Put(s, "F4", "Overtime after", label);
  b.Put(s, "G4", "#40", In(Input, "0\" hours\""));
  const char *heads[] = {"Day", "Date", "Start", "Finish", "Break (min)", "Hours", "Notes"};
  for (int i = 0; i < 7; ++i)
    b.Put(s, std::string(1, static_cast<char>('B' + i)) + "6", heads[i], In(Header, "", i > 0 && i < 6 ? 'r' : i == 6 ? 'c' : 0));
  for (uint32_t i = 0; i < 7; ++i) {
    const std::string r = N(7 + i);
    b.Put(s, "B" + r, "=TEXT(C" + r + ",\"dddd\")", Line);
    b.Put(s, "C" + r, i ? "=C" + N(6 + i) + "+1" : "=C4", In(Line, Day));
    b.Put(s, "D" + r, i < 5 ? "#0.375" : "", In(Input, Clock));
    b.Put(s, "E" + r, i < 5 ? "#0.72916666666666663" : "", In(Input, Clock));
    b.Put(s, "F" + r, i < 5 ? "#30" : "", In(Input, "0"));
    b.Put(s, "G" + r, "=IF(OR(D" + r + "=\"\",E" + r + "=\"\"),0,MOD(E" + r + "-D" + r + ",1)*24-F" + r + "/60)", In(Line, Hours));
    b.Put(s, "H" + r, "", Input);
  }
  b.Put(s, "B14:F14", "Total", Total);
  b.Put(s, "G14", "=SUM(G7:G13)", In(Total, Hours));
  b.Put(s, "H14", "", Total);
  b.Put(s, "F16", "Usual hours", Line);
  b.Put(s, "G16", "=MIN(G14,G4)", In(Line, Hours));
  b.Put(s, "F17", "Overtime", Line);
  b.Put(s, "G17", "=MAX(0,G14-G4)", In(Line, Hours));
  b.Put(s, "F18", "Pay", Total);
  b.Put(s, "G18", "=G16*G3+G17*G3*1.5", In(Total, Money));
  b.Put(s, "B16", "Overtime is paid at one and a half times the usual rate.", Note);
}

void Gradebook(Book &b) {
  Sheet &s = b.Add("Grades");
  s.Landscape = true;
  s.Frozen = 6;
  s.Titles = "$5:$6";
  s.Widths = {{0, 24}, {1, 12}, {2, 12}, {3, 12}, {4, 12}, {5, 12}, {6, 12}, {7, 12}, {8, 10}};
  s.Heights = {{0, 36}, {4, 20}};
  b.Put(s, "A1", "Gradebook", Title);
  b.Put(s, "A2", "Scores are out of 100. Each piece of work counts for its share of the grade.", Note);
  const char *work[] = {"Homework", "Quiz 1", "Quiz 2", "Project", "Midterm", "Final"};
  const char *share[] = {"#0.2", "#0.1", "#0.1", "#0.2", "#0.15", "#0.25"};
  b.Put(s, "A5", "Student", Header);
  b.Put(s, "A6", "Counts for", Note.With([](Style &x) { x.Bottom = "thin"; }));
  for (int i = 0; i < 6; ++i) {
    const std::string c(1, static_cast<char>('B' + i));
    b.Put(s, c + "5", work[i], In(Header, "", 'r'));
    b.Put(s, c + "6", share[i], In(Input, "9"));
  }
  b.Put(s, "H5", "Average", In(Header, "", 'r'));
  b.Put(s, "I5", "Grade", In(Header, "", 'c'));
  b.Put(s, "H6", "=SUM(B6:G6)", In(Line, "9"));
  b.Put(s, "I6", "", Line);
  const char *names[] = {"Student 1", "Student 2", "Student 3", "Student 4", "Student 5", "Student 6"};
  const int scores[][6] = {{95, 88, 92, 90, 85, 91}, {78, 82, 75, 88, 71, 79}, {100, 96, 98, 95, 97, 99}, {62, 70, 58, 74, 65, 61}, {85, 79, 88, 92, 80, 84}, {71, 65, 77, 80, 69, 73}};
  constexpr uint32_t last = 31;
  for (uint32_t r = 7; r <= last; ++r) {
    const uint32_t i = r - 7;
    b.Put(s, "A" + N(r), i < 6 ? names[i] : "", Line);
    for (int c = 0; c < 6; ++c)
      b.Put(s, std::string(1, static_cast<char>('B' + c)) + N(r), i < 6 ? "#" + std::to_string(scores[i][c]) : "", In(Line, "0"));
    const std::string row = "B" + N(r) + ":G" + N(r);
    b.Put(s, "H" + N(r), "=IF(COUNT(" + row + ")=0,\"\",SUMPRODUCT(" + row + ",$B$6:$G$6)/SUMIF(" + row + ",\"<>\",$B$6:$G$6))", In(Line, "0.0").With([](Style &x) { x.Bold = true; }));
    b.Put(s, "I" + N(r), "=IF(H" + N(r) + "=\"\",\"\",LOOKUP(H" + N(r) + ",Scale!$A$4:$A$8,Scale!$B$4:$B$8))", In(Line, "", 'c').With([](Style &x) { x.Bold = true; }));
  }
  const struct { const char *Name, *Function; } sums[] = {{"Class average", "AVERAGE"}, {"Highest", "MAX"}, {"Lowest", "MIN"}};
  for (uint32_t k = 0; k < 3; ++k) {
    const std::string r = N(last + 2 + k);
    b.Put(s, "A" + r, sums[k].Name, Total);
    for (char c = 'B'; c <= 'H'; ++c)
      b.Put(s, c + r, "=IF(COUNT(" + std::string(1, c) + "7:" + c + N(last) + ")=0,\"\"," + sums[k].Function + "(" + c + "7:" + c + N(last) + "))", In(Total, "0.0"));
    b.Put(s, "I" + r, "", Total);
  }
  const int low = b.Change("9C0006", "FFC7CE"), high = b.Change("006100", "C6EFCE");
  s.Rules = "<conditionalFormatting sqref=\"H7:H" + N(last) + "\"><cfRule type=\"expression\" dxfId=\"" + std::to_string(low) + "\" priority=\"1\"><formula>AND(ISNUMBER(H7),H7&lt;65)</formula></cfRule>"
            "<cfRule type=\"expression\" dxfId=\"" + std::to_string(high) + "\" priority=\"2\"><formula>AND(ISNUMBER(H7),H7&gt;=90)</formula></cfRule></conditionalFormatting>";

  Sheet &t = b.Add("Scale");
  t.Widths = {{0, 14}, {1, 10}};
  b.Put(t, "A1", "Grading scale", Style{16, false, false, Deep, "", 0, true, false, "", "", "", true});
  b.Put(t, "A3", "From", In(Header, "", 'r'));
  b.Put(t, "B3", "Grade", In(Header, "", 'c'));
  const struct { const char *From, *Grade; } scale[] = {{"#0", "F"}, {"#60", "D"}, {"#70", "C"}, {"#80", "B"}, {"#90", "A"}};
  for (uint32_t i = 0; i < 5; ++i) {
    b.Put(t, "A" + N(4 + i), scale[i].From, In(Input, "0"));
    b.Put(t, "B" + N(4 + i), scale[i].Grade, In(Input, "", 'c'));
  }
}

void Loan(Book &b) {
  Sheet &s = b.Add("Loan");
  s.Frozen = 14;
  s.Titles = "$14:$14";
  s.Widths = {{0, 24}, {1, 16}, {2, 16}, {3, 16}, {4, 16}, {5, 18}};
  s.Heights = {{0, 36}};
  b.Put(s, "A1", "Loan Calculator", Title);
  b.Put(s, "A2", "Type over the shaded cells. Loans of up to 30 years.", Note);
  const struct { const char *Name, *Value; std::string Format; } inputs[] = {{"Amount borrowed", "#25000", Money}, {"Yearly interest rate", "#0.065", "10"}, {"Years", "#5", "0"}, {"First payment", "=EDATE(TODAY(),1)", Day}};
  for (uint32_t i = 0; i < 4; ++i) {
    b.Put(s, "A" + N(4 + i), inputs[i].Name, Line);
    b.Put(s, "B" + N(4 + i), inputs[i].Value, In(Input, inputs[i].Format));
  }
  const struct { const char *Name, *Value; std::string Format; } answers[] = {{"Monthly payment", "=IF(B5=0,B4/(B6*12),-PMT(B5/12,B6*12,B4))", Money}, {"Number of payments", "=B6*12", "0"}, {"Total interest", "=SUM(D15:D374)", Money}, {"Total paid", "=B4+B11", Money}};
  for (uint32_t i = 0; i < 4; ++i) {
    b.Put(s, "A" + N(9 + i), answers[i].Name, i == 0 ? Total : Line);
    b.Put(s, "B" + N(9 + i), answers[i].Value, In(i == 0 ? Total : Line, answers[i].Format));
  }
  const char *heads[] = {"Payment", "Date", "Pays", "Interest", "Off the loan", "Still owed"};
  for (int i = 0; i < 6; ++i)
    b.Put(s, std::string(1, static_cast<char>('A' + i)) + "14", heads[i], In(Header, "", i ? 'r' : 'l'));
  for (uint32_t i = 0; i < 360; ++i) {
    const std::string r = N(15 + i), before = i ? "F" + N(14 + i) : "$B$4";
    b.Put(s, "A" + r, i ? "=IF(A" + N(14 + i) + "=\"\",\"\",IF(A" + N(14 + i) + "<$B$10,A" + N(14 + i) + "+1,\"\"))" : "#1", In(Line, "0", 'l'));
    b.Put(s, "B" + r, "=IF(A" + r + "=\"\",\"\",EDATE($B$7,A" + r + "-1))", In(Line, Day));
    b.Put(s, "C" + r, "=IF(A" + r + "=\"\",\"\",$B$9)", In(Line, Money));
    b.Put(s, "D" + r, "=IF(A" + r + "=\"\",\"\"," + before + "*$B$5/12)", In(Line, Money));
    b.Put(s, "E" + r, "=IF(A" + r + "=\"\",\"\",C" + r + "-D" + r + ")", In(Line, Money));
    b.Put(s, "F" + r, "=IF(A" + r + "=\"\",\"\",MAX(0,ROUND(" + before + "-E" + r + ",6)))", In(Line, Money));
  }
}

} // namespace

std::string Build(const std::string &id, DocumentCore::PageSize paper) {
  Book book(paper);
  if (id == "budget")
    Budget(book);
  else if (id == "invoice")
    Invoice(book);
  else if (id == "timesheet")
    Timesheet(book);
  else if (id == "gradebook")
    Gradebook(book);
  else if (id == "loan")
    Loan(book);
  else
    book.Add("Sheet1").Gridlines = true;
  return book.Write();
}

} // namespace XLSXEdit::Templates
