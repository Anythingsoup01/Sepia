#include "XLSXEdit/BookWriter.h"

#include "XLSX/Nodes.h"
#include "XLSXEdit/SheetWriter.h"

#include <algorithm>
#include <cmath>

namespace XLSXEdit {

using XLSX::Cell;
using XLSX::Sheet;
using XLSX::Workbook;

// ---------------------------------------------------------------------------
// XML changed as text, so that what isn't changed stays as it is

// Where an element whose tag has something in it is: from its < to its end.
static bool ElementWith(const std::string &xml, const std::string &what, size_t &from, size_t &to) {
  const size_t at = xml.find(what);
  if (at == std::string::npos)
    return false;
  from = xml.rfind('<', at);
  const size_t close = xml.find('>', at);
  if (from == std::string::npos || close == std::string::npos)
    return false;
  to = close + 1;
  if (xml[close - 1] != '/') {
    const size_t end = xml.find('>', close + 1); // "></Override>"
    if (end == std::string::npos || xml.compare(close + 1, 2, "</") != 0)
      return false;
    to = end + 1;
  }
  return true;
}

// The place of an element's closing tag, whatever its prefix; and that
// prefix. (An element that closes itself is opened first.)
static size_t EndOf(std::string &xml, const std::string &name, std::string &prefix) {
  for (size_t at = 0; (at = xml.find(name, at)) != std::string::npos; ++at) {
    const size_t open = xml.rfind('<', at);
    if (open == std::string::npos || (open + 1 != at && xml[at - 1] != ':') || xml[open + 1] == '/' ||
        xml.find_first_of(" />\n\r\t", open) != at + name.size())
      continue;
    prefix = xml.substr(open + 1, at - open - 1);
    const size_t close = xml.find('>', at);
    if (close == std::string::npos)
      return close;
    if (xml[close - 1] == '/') {
      xml.replace(close - 1, 2, "></" + prefix + name + ">");
      return close;
    }
    return xml.find("</" + prefix + name, close);
  }
  return std::string::npos;
}

// An attribute of the element at from set, or added.
static void SetAttribute(std::string &xml, size_t from, const std::string &name, const std::string &value) {
  size_t close = xml.find('>', from);
  if (close == std::string::npos)
    return;
  const size_t at = xml.find(" " + name + "=", from);
  if (at != std::string::npos && at < close) {
    const size_t open = at + name.size() + 2, end = xml.find(xml[open], open + 1);
    if (end != std::string::npos)
      xml.replace(open + 1, end - open - 1, value);
    return;
  }
  if (xml[close - 1] == '/')
    --close;
  xml.insert(close, " " + name + "=\"" + value + "\"");
}

// ---------------------------------------------------------------------------

namespace {

class Assembler {
public:
  Assembler(const CellEdit &edit, ChangedParts &out)
      : m_Edit(edit), m_Book(edit.Document().Book()), m_Main(m_Book.Package.MainPart()), m_Out(out) {}

  void Sheets() {
    // The shared texts, that new ones are added to.
    const std::string strings = m_Book.Package.Related(m_Main, "sharedStrings");
    std::string texts = strings.empty() ? "" : m_Book.Package.Read(strings).value_or("");
    std::string prefix;
    size_t end = texts.empty() || static_cast<unsigned char>(texts[0]) >= 0xFE ? std::string::npos : EndOf(texts, "sst", prefix);
    uint32_t count = m_Book.SharedTexts;
    std::map<uint32_t, uint32_t> added;
    std::string more;
    auto shared = [&](uint32_t text) -> std::string {
      if (text < m_Book.SharedTexts)
        return std::to_string(text);
      if (end == std::string::npos)
        return {};
      const auto [it, isNew] = added.try_emplace(text, count);
      if (isNew) {
        ++count;
        const std::string words = Escaped(m_Book.Texts[text].Text);
        const bool edges = !words.empty() && (std::isspace(static_cast<unsigned char>(words.front())) || std::isspace(static_cast<unsigned char>(words.back())) || words.find('\n') != std::string::npos);
        more += "<" + prefix + "si><" + prefix + "t" + (edges ? " xml:space=\"preserve\"" : "") + ">" + words + "</" + prefix + "t></" + prefix + "si>";
      }
      return std::to_string(it->second);
    };

    bool formulas = false, any = false;
    for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i) {
      SheetChanges changes;
      bool spills = false;
      Changes(i, changes, formulas, spills);
      if (changes.Cells.empty() && changes.Heights.empty() && changes.Widths.empty())
        continue;
      any = true;
      const auto xml = m_Book.SheetXml(m_Book.Sheets[i]);
      if (!xml)
        continue;
      CellNaming naming{m_Book, m_Book.Sheets[i], shared, spills ? Dynamic() : 0};
      m_Out.Parts[m_Book.Sheets[i].Part] = WriteSheet(*xml, changes, naming);
    }
    if (!more.empty()) {
      texts.insert(end, more);
      const size_t root = texts.find("<" + prefix + "sst");
      const size_t close = texts.find('>', root);
      if (texts.find(" uniqueCount=", root) < close)
        SetAttribute(texts, root, "uniqueCount", std::to_string(count));
      if (const size_t at = texts.find(" count=\"", root); at < close)
        SetAttribute(texts, root, "count", std::to_string(std::max<long>(count, std::atol(texts.c_str() + at + 8) + long(added.size()))));
      m_Out.Parts[strings] = std::move(texts);
    }
    if (any)
      Styles();
    if (formulas)
      Chain();
    if (any)
      Recalculate();
  }

  void Tables() {
    for (const auto &[sheet, table] : m_Edit.ChangedTables()) {
      const Sheet &s = m_Book.Sheets[sheet];
      const XLSX::Table &t = s.Tables[table];
      const auto bytes = m_Book.Package.Read(t.Part);
      xmlDoc *doc = bytes ? DOCX::Parse(*bytes) : nullptr;
      if (!doc)
        continue;
      const xmlNode *columns = XLSX::Sub(xmlDocGetRootElement(doc), "tableColumns");
      size_t i = 0;
      bool touched = false; // (Not when it was all undone)
      for (const xmlNode *c = XLSX::Sub(columns, "tableColumn"); c && i < t.Columns.size(); c = XLSX::After(c, "tableColumn"), ++i) {
        xmlNode *column = const_cast<xmlNode *>(c);
        std::string name = t.Columns[i];
        for (size_t k = 0; (k = name.find('\n', k)) != std::string::npos; k += 7)
          name.replace(k, 1, "_x000a_");
        if (XLSX::Text(c, "name").value_or("") != name)
          Set(column, "name", name), touched = true;
        if (t.Totals)
          touched |= Total(column, sheet, {t.Where.Row1, t.Where.Column0 + static_cast<uint32_t>(i)});
      }
      xmlChar *text = nullptr;
      int size = 0;
      xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
      if (text && touched)
        m_Out.Parts[t.Part].assign(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
      xmlFree(text);
      xmlFreeDoc(doc);
    }
  }

  bool Kind(const std::filesystem::path &path, std::string &error) {
    std::string end = path.extension().string();
    std::transform(end.begin(), end.end(), end.begin(), ::tolower);
    const bool macros = !m_Book.Package.Related(m_Main, "vbaProject").empty();
    const char *type = end == ".xlsx"   ? "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"
                       : end == ".xltx" ? "application/vnd.openxmlformats-officedocument.spreadsheetml.template.main+xml"
                       : end == ".xlsm" ? "application/vnd.ms-excel.sheet.macroEnabled.main+xml"
                       : end == ".xltm" ? "application/vnd.ms-excel.template.macroEnabled.main+xml"
                                        : nullptr;
    if (!type)
      return true;
    if (macros && (end == ".xlsx" || end == ".xltx")) {
      error = "This workbook has macros in it, which a " + end + " file can't hold: save it as " + (end == ".xlsx" ? ".xlsm" : ".xltm");
      return false;
    }
    std::string &types = Types();
    size_t from = 0, to = 0;
    if (ElementWith(types, "PartName=\"/" + m_Main + "\"", from, to)) {
      if (types.substr(from, to - from).find(type) == std::string::npos)
        SetAttribute(types, from, "ContentType", type), m_Out.Parts["[Content_Types].xml"] = types;
    }
    return true;
  }

private:
  static void Set(xmlNode *n, const char *name, const std::string &value) {
    xmlSetProp(n, reinterpret_cast<const xmlChar *>(name), reinterpret_cast<const xmlChar *>(value.c_str()));
  }
  // What a table says is at its foot, as its cell now is.
  bool Total(xmlNode *column, uint32_t sheet, DocumentCore::CellRef at) {
    const Sheet &s = m_Book.Sheets[sheet];
    const Cell *cell = s.CellAt(at);
    const auto &was = m_Edit.OriginalOf(sheet).Cells;
    const auto before = was.find(CellEdit::KeyOf(at));
    if (before == was.end())
      return false;
    const Cell none, &old = before->second.Cell ? *before->second.Cell : none, &now = cell ? *cell : none;
    if (old.Formula == now.Formula && (now.Formula || (old.Kind == now.Kind && old.Text == now.Text && old.Number == now.Number)))
      return false; // The same formula, whatever it comes to now
    for (const char *name : {"totalsRowLabel", "totalsRowFunction"})
      xmlUnsetProp(column, reinterpret_cast<const xmlChar *>(name));
    if (xmlNode *f = const_cast<xmlNode *>(XLSX::Sub(column, "totalsRowFormula"))) {
      xmlUnlinkNode(f);
      xmlFreeNode(f);
    }
    if (cell && cell->Formula) {
      Set(column, "totalsRowFunction", "custom");
      xmlNode *f = xmlNewTextChild(column, column->ns, reinterpret_cast<const xmlChar *>("totalsRowFormula"),
                                   reinterpret_cast<const xmlChar *>(m_Book.FormulaOf(s, *cell).c_str()));
      // (After the column's own formula, before anything else.)
      xmlNode *own = const_cast<xmlNode *>(XLSX::Sub(column, "calculatedColumnFormula"));
      xmlUnlinkNode(f);
      if (own)
        xmlAddNextSibling(own, f);
      else if (column->children)
        xmlAddPrevSibling(column->children, f);
      else
        xmlAddChild(column, f);
    } else if (cell && cell->Kind == XLSX::CellKind::Text) {
      Set(column, "totalsRowLabel", m_Book.Texts[cell->Text].Text);
    }
    return true;
  }

  void Changes(uint32_t index, SheetChanges &out, bool &formulas, bool &spills) {
    const Sheet &s = m_Book.Sheets[index];
    const CellEdit::Original &was = m_Edit.OriginalOf(index);
    std::set<uint32_t> firsts; // Of groups sharing a formula, now gone
    for (const auto &[key, before] : was.Cells) {
      const DocumentCore::CellRef at = CellEdit::At(key);
      const Cell *now = s.CellAt(at);
      const uint32_t formula = now ? now->Formula : 0, old = before.Cell ? before.Cell->Formula : 0;
      const bool refilled = formula && formula == old && s.Formulas[formula].Array && !(s.Formulas[formula].Fills == before.Fills);
      if (formula != old)
        formulas = true;
      if (old && formula != old && s.Formulas[old].Group >= 0 && !s.Formulas[old].Text.empty())
        firsts.insert(old);
      if (!refilled && Same(now, before.Cell ? &*before.Cell : nullptr))
        continue;
      if (now && !before.Cell && now->Kind == XLSX::CellKind::Empty && !formula) {
        // One that was put there and emptied again says nothing, unless
        // it looks other than its row and column.
        if (now->Look == m_Edit.UsualLook(index, at))
          continue;
      }
      out.Cells[at.Row][at.Column] = {now, formula && formula == old, refilled};
      spills |= formula && s.Formulas[formula].Array && s.Formulas[formula].Spills;
    }
    // The others of a group say it themselves.
    if (!firsts.empty())
      for (const XLSX::Row &row : s.Rows)
        for (const Cell &cell : row.Cells)
          if (cell.Formula && s.Formulas[cell.Formula].Shared >= 0 && firsts.count(static_cast<uint32_t>(s.Formulas[cell.Formula].Shared)))
            out.Cells[row.Index][cell.Column] = {&cell, false, false};
    for (const auto &[row, before] : was.Heights)
      if (const XLSX::Row *now = s.RowAt(row); now && now->Height != before)
        out.Heights[row] = now->Height;
    for (const auto &[column, before] : was.Widths)
      if (const double now = s.Along.SizeOf(column); now != before)
        out.Widths[column] = std::ceil(now / 0.75 / m_Book.DigitWidth * 256) / 256;
  }

  bool Same(const Cell *a, const Cell *b) const {
    if (!a || !b)
      return !a && !b;
    return a->Kind == b->Kind && a->Number == b->Number && a->Formula == b->Formula && a->Look == b->Look &&
           (a->Text == b->Text || (a->Kind != XLSX::CellKind::Text && a->Kind != XLSX::CellKind::Error) ||
            (m_Book.Texts[a->Text].Text == m_Book.Texts[b->Text].Text && m_Book.Texts[a->Text].Runs.empty() && m_Book.Texts[b->Text].Runs.empty()));
  }

  // The looks that were added, after the file's: like the ones they're
  // from, but for what's different.
  void Styles() {
    if (m_Book.MadeLooks.empty())
      return;
    std::string part = m_Book.Package.Related(m_Main, "styles");
    std::string xml = m_Book.Package.Read(part).value_or("");
    std::string prefix;
    size_t end = EndOf(xml, "cellXfs", prefix);
    if (end == std::string::npos) {
      // A file with none, as some programs make them: the plainest.
      xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font></fonts>"
            "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
            "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
            "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs><cellXfs count=\"1\">"
            "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/></cellXfs>"
            "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>";
      end = EndOf(xml, "cellXfs", prefix);
      if (part.empty())
        part = NewPart("styles", "styles.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml");
      if (part.empty())
        return;
    }
    // The file's own.
    const size_t start = xml.find("<" + prefix + "cellXfs");
    std::vector<std::string> own;
    for (size_t at = start; (at = xml.find("<" + prefix + "xf", at)) != std::string::npos && at < end;) {
      const size_t close = xml.find('>', at);
      size_t stop = close + 1;
      if (close == std::string::npos)
        break;
      if (xml[close - 1] != '/') {
        const size_t ends = xml.find("</" + prefix + "xf>", close);
        if (ends == std::string::npos)
          break; // Damaged
        stop = ends + prefix.size() + 5;
      }
      own.push_back(xml.substr(at, stop - at));
      at = stop;
    }
    std::string more;
    for (const Workbook::MadeLook &made : m_Book.MadeLooks) {
      std::string x = made.Base < own.size() ? own[made.Base] : "<" + prefix + "xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/>";
      if (made.Format) {
        SetAttribute(x, 0, "numFmtId", std::to_string(*made.Format));
        SetAttribute(x, 0, "applyNumberFormat", "1");
      }
      if (made.Wrap) {
        SetAttribute(x, 0, "applyAlignment", "1");
        if (const size_t a = x.find("<" + prefix + "alignment"); a != std::string::npos) {
          SetAttribute(x, a, "wrapText", "1");
        } else {
          const std::string wrap = "<" + prefix + "alignment wrapText=\"1\"/>";
          const size_t close = x.find('>');
          if (x[close - 1] == '/')
            x.replace(close - 1, 2, ">" + wrap + "</" + prefix + "xf>");
          else
            x.insert(close + 1, wrap);
        }
      }
      more += x;
    }
    xml.insert(end, more);
    if (const size_t close = xml.find('>', start); xml.find(" count=", start) < close)
      SetAttribute(xml, start, "count", std::to_string(own.size() + m_Book.MadeLooks.size()));
    m_Out.Parts[part] = std::move(xml);
  }

  std::string &Types() {
    if (m_Types.empty())
      m_Types = m_Book.Package.Read("[Content_Types].xml").value_or("");
    return m_Types;
  }
  std::string &Links() {
    if (m_Links.empty())
      m_Links = m_Book.Package.Read(DOCX::Package::RelsPath(m_Main)).value_or("");
    return m_Links;
  }

  // A part in the workbook's folder that there's none of, told of where
  // parts are; its name in the package, or nothing if it can't be.
  std::string NewPart(const std::string &relation, const std::string &name, const std::string &type) {
    const size_t slash = m_Main.rfind('/');
    const std::string part = (slash == std::string::npos ? "" : m_Main.substr(0, slash + 1)) + name;
    const size_t links = Links().rfind("</"), types = Types().rfind("</");
    if (m_Book.Package.Files().Has(part) || links == std::string::npos || types == std::string::npos)
      return {};
    // (Whatever the prefix of the elements it goes among.)
    auto prefix = [](const std::string &xml, size_t end) {
      const size_t colon = xml.find(':', end), close = xml.find('>', end);
      return colon < close ? xml.substr(end + 2, colon - end - 1) : std::string();
    };
    std::string id = "rIdSepia1";
    while (Links().find("\"" + id + "\"") != std::string::npos)
      id += "1";
    Links().insert(links, "<" + prefix(Links(), links) + "Relationship Id=\"" + id + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" +
                              relation + "\" Target=\"" + name + "\"/>");
    Types().insert(types, "<" + prefix(Types(), types) + "Override PartName=\"/" + part + "\" ContentType=\"" + type + "\"/>");
    m_Out.Parts["[Content_Types].xml"] = Types();
    m_Out.Parts[DOCX::Package::RelsPath(m_Main)] = Links();
    return part;
  }

  // The order formulas were last worked out in names cells that have none
  // now: left out, as Excel makes its own again.
  void Chain() {
    const std::string part = m_Book.Package.Related(m_Main, "calcChain");
    if (part.empty())
      return;
    size_t from = 0, to = 0;
    if (ElementWith(Links(), "relationships/calcChain\"", from, to))
      Links().erase(from, to - from);
    if (ElementWith(Types(), "PartName=\"/" + part + "\"", from, to))
      Types().erase(from, to - from);
    m_Out.Parts["[Content_Types].xml"] = Types();
    m_Out.Parts[DOCX::Package::RelsPath(m_Main)] = Links();
    m_Out.Gone.insert(part);
  }

  // Every formula worked out again by whatever opens it next.
  void Recalculate() {
    if (std::none_of(m_Book.Sheets.begin(), m_Book.Sheets.end(), [](const Sheet &s) { return s.Formulas.size() > 1; }))
      return;
    std::string xml = m_Book.Package.Read(m_Main).value_or("");
    if (xml.empty() || static_cast<unsigned char>(xml[0]) >= 0xFE)
      return;
    size_t at = xml.find("calcPr");
    while (at != std::string::npos && xml[at - 1] != '<' && xml[at - 1] != ':')
      at = xml.find("calcPr", at + 1);
    if (at != std::string::npos) {
      SetAttribute(xml, xml.rfind('<', at), "fullCalcOnLoad", "1");
    } else {
      std::string prefix;
      // After the last of what comes before it.
      size_t after = std::string::npos;
      for (const char *name : {"sheets", "functionGroups", "externalReferences", "definedNames"})
        if (const size_t end = FindEnd(xml, name, prefix); end != std::string::npos)
          after = end;
      if (after == std::string::npos)
        return;
      xml.insert(after, "<" + prefix + "calcPr calcId=\"191029\" fullCalcOnLoad=\"1\"/>");
    }
    m_Out.Parts[m_Main] = std::move(xml);
  }
  static size_t FindEnd(const std::string &xml, const std::string &name, std::string &prefix) {
    size_t at = xml.rfind(name + ">");
    if (at == std::string::npos)
      return at;
    const size_t open = xml.rfind("</", at);
    if (open == std::string::npos || (open + 2 != at && xml[at - 1] != ':'))
      return std::string::npos;
    prefix = xml.substr(open + 2, at - open - 2);
    return at + name.size() + 1;
  }

  // The number, for a cell's cm, that says its formula spills: found in the
  // workbook's metadata, or put there.
  int Dynamic() {
    if (m_Dynamic >= 0)
      return m_Dynamic;
    static const std::string main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
    static const std::string type = "<metadataType name=\"XLDAPR\" minSupportedVersion=\"120000\" copy=\"1\" pasteAll=\"1\" pasteValues=\"1\" "
                                    "merge=\"1\" splitFirst=\"1\" rowColShift=\"1\" clearFormats=\"1\" clearComments=\"1\" assign=\"1\" coerce=\"1\" cellMeta=\"1\"/>";
    static const std::string future = "<futureMetadata name=\"XLDAPR\" count=\"1\"><bk><extLst><ext uri=\"{bdbb8cdc-fa1e-496e-a857-3c3f30c029c3}\">"
                                      "<xda:dynamicArrayProperties xmlns:xda=\"http://schemas.microsoft.com/office/spreadsheetml/2017/dynamicarray\" "
                                      "fDynamic=\"1\" fCollapsed=\"0\"/></ext></extLst></bk></futureMetadata>";
    std::string part = m_Book.Package.Related(m_Main, "sheetMetadata");
    std::string xml = part.empty() ? "" : m_Book.Package.Read(part).value_or("");
    m_Dynamic = 0;
    if (xml.empty()) {
      if (!part.empty())
        return 0;
      part = NewPart("sheetMetadata", "metadata.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheetMetadata+xml");
      if (part.empty())
        return 0;
      m_Out.Parts[part] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<metadata xmlns=\"" + main +
                          "\"><metadataTypes count=\"1\">" + type + "</metadataTypes>" + future +
                          "<cellMetadata count=\"1\"><bk><rc t=\"1\" v=\"0\"/></bk></cellMetadata></metadata>";
      return m_Dynamic = 1;
    }
    xmlDoc *doc = DOCX::Parse(xml);
    const xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
    int kinds = 0, kind = 0, cells = 0, found = 0, futures = 0, which = -1;
    for (const xmlNode *t = XLSX::Sub(XLSX::Sub(root, "metadataTypes"), "metadataType"); t; t = XLSX::After(t, "metadataType"))
      if (++kinds; XLSX::Text(t, "name") == "XLDAPR")
        kind = kinds;
    for (const xmlNode *f = XLSX::Sub(root, "futureMetadata"); f; f = XLSX::After(f, "futureMetadata"))
      if (XLSX::Text(f, "name") == "XLDAPR")
        for (const xmlNode *b = XLSX::Sub(f, "bk"); b; b = XLSX::After(b, "bk"), ++futures)
          if (which < 0 && XLSX::Flag(XLSX::Sub(XLSX::Sub(XLSX::Sub(b, "extLst"), "ext"), "dynamicArrayProperties"), "fDynamic", false))
            which = futures;
    for (const xmlNode *b = XLSX::Sub(XLSX::Sub(root, "cellMetadata"), "bk"); b; b = XLSX::After(b, "bk")) {
      ++cells;
      const xmlNode *rc = XLSX::Sub(b, "rc");
      if (!found && kind && which >= 0 && XLSX::Whole(rc, "t") == kind && XLSX::Whole(rc, "v") == which)
        found = cells;
    }
    const bool hasCells = XLSX::Sub(root, "cellMetadata") != nullptr;
    const bool plain = root && !root->ns ? true : root && !root->ns->prefix;
    if (doc)
      xmlFreeDoc(doc);
    if (found)
      return m_Dynamic = found;
    std::string prefix;
    if (!root || !plain || (kind && which < 0))
      return 0; // One this can't be put in: the formula is kept as one for its cells
    if (!kind) {
      const size_t types = EndOf(xml, "metadataTypes", prefix);
      if (types == std::string::npos)
        return 0;
      xml.insert(types, type);
      SetAttribute(xml, xml.find("<metadataTypes"), "count", std::to_string(kinds + 1));
      kind = kinds + 1;
      which = 0;
      size_t at = std::string::npos;
      for (const char *name : {"metadataTypes", "metadataStrings", "mdxMetadata", "futureMetadata"})
        if (const size_t after = FindEnd(xml, name, prefix); after != std::string::npos)
          at = after;
      xml.insert(at, future);
    }
    const std::string block = "<bk><rc t=\"" + std::to_string(kind) + "\" v=\"" + std::to_string(which) + "\"/></bk>";
    if (hasCells) {
      xml.insert(EndOf(xml, "cellMetadata", prefix), block);
      SetAttribute(xml, xml.find("<cellMetadata"), "count", std::to_string(cells + 1));
    } else {
      xml.insert(FindEnd(xml, "futureMetadata", prefix), "<cellMetadata count=\"1\">" + block + "</cellMetadata>");
    }
    m_Out.Parts[part] = std::move(xml);
    return m_Dynamic = cells + 1;
  }

  const CellEdit &m_Edit;
  Workbook &m_Book;
  const std::string m_Main;
  ChangedParts &m_Out;
  std::string m_Types, m_Links;
  int m_Dynamic = -1;
};

} // namespace

bool ChangesOf(const CellEdit &edit, const std::filesystem::path &path, ChangedParts &out, std::string &error) {
  Assembler assembler(edit, out);
  assembler.Sheets();
  assembler.Tables();
  return assembler.Kind(path, error);
}

} // namespace XLSXEdit
