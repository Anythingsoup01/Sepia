#include "XLSXEdit/BookWriter.h"

#include "XLSX/Nodes.h"
#include "XLSXEdit/Parts.h"
#include "XLSXEdit/SheetWriter.h"

#include <algorithm>
#include <cmath>

namespace XLSXEdit {

using XLSX::Cell;
using XLSX::LookEdit;
using XLSX::NumberText;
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
    XLSX::MakeUtf8(texts);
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
        if (!m_Book.Texts[text].Runs.empty()) {
          more += "<" + prefix + "si>" + RunsText(m_Book.Texts[text], prefix) + "</" + prefix + "si>";
          return std::to_string(it->second);
        }
        const std::string words = Escaped(m_Book.Texts[text].Text);
        const bool edges = !words.empty() && (std::isspace(static_cast<unsigned char>(words.front())) || std::isspace(static_cast<unsigned char>(words.back())) || words.find('\n') != std::string::npos);
        more += "<" + prefix + "si><" + prefix + "t" + (edges ? " xml:space=\"preserve\"" : "") + ">" + words + "</" + prefix + "t></" + prefix + "si>";
      }
      return std::to_string(it->second);
    };

    const std::vector<Move> &log = m_Edit.Log();
    const bool changed = HasMoved(log);
    bool formulas = changed, any = changed;
    for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i) {
      const Sheet &s = m_Book.Sheets[i];
      if (s.Part.empty())
        continue;
      const bool copy = !s.SavedAs.empty(), made = !m_Book.Package.Files().Has(s.Part);
      const std::string part = copy ? s.SavedAs : s.Part;
      const Follower follower(log, s.Id);
      SheetPart how;
      how.Copy = copy;
      how.TabColour = m_Edit.TabColourOf(i);
      // The parts that go with it.
      Around(s, follower, copy, how);
      SheetChanges changes;
      bool spills = false;
      if (!s.Chart)
        Changes(i, follower, changes, formulas, spills);
      if (!s.Chart)
        how.Merged = &s.Merged;
      if (m_Edit.PanesChanged(i))
        how.Panes = &s;
      const bool moved = changed || copy || how.TabColour || how.Panes || !how.Drawing.empty() || m_Edit.OriginalOf(i).Merges;
      if (!moved && !made && changes.Cells.empty() && changes.Columns.empty())
        continue;
      auto xml = m_Book.SheetXml(s);
      if (!xml)
        continue;
      bool other = made || copy;
      if (moved)
        if (auto now = SheetAfter(*xml, follower, how))
          xml = std::move(now), other = true;
      if (!changes.Cells.empty() || !changes.Columns.empty()) {
        CellNaming naming{m_Book, s, shared, spills ? Dynamic() : 0};
        xml = WriteSheet(*xml, changes, naming);
        other = true;
      }
      if (other)
        m_Out.Parts[part] = std::move(*xml), any = true;
      if (made || copy)
        Declare(part, copy ? s.Part : "", "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");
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
    if (changed)
      Sources();
    Slicers();
    if (changed || m_Edit.SheetsChanged())
      Book();
    if (any)
      Recalculate();
    if (!log.empty() || m_Edit.SheetsChanged())
      Sweep();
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

  void Changes(uint32_t index, const Follower &follower, SheetChanges &out, bool &formulas, bool &spills) {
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
    // Once rows or columns went in among a group, each of it says its own.
    if (follower.HasLines(true) || follower.HasLines(false))
      for (const XLSX::Row &row : s.Rows)
        for (const Cell &cell : row.Cells)
          if (cell.Formula && s.Formulas[cell.Formula].Group >= 0)
            {
            SheetChanges::Change &c = out.Cells[row.Index][cell.Column];
            c.Now = &cell, c.KeepsFormula = false;
          }
    for (const auto &[row, before] : was.Rows) {
      const CellEdit::RowSaid now = m_Edit.RowOf(index, row);
      if (!now.There || (now == before))
        continue;
      // (One that's as high as any says nothing of it.)
      const bool high = now.Fixed || now.Height != s.DefaultHeight || (before.There && before.Height >= 0 && !before.Measured);
      out.Rows[row] = {high ? now.Height : -1, now.Fixed, now.Hidden, now.Look};
      out.Cells.try_emplace(row);
    }
    if (!was.Columns.empty()) {
      const std::vector<CellEdit::ColumnSaid> all = m_Edit.ColumnsOf(index);
      for (const auto &[column, before] : was.Columns) {
        const CellEdit::ColumnSaid &now = all[column];
        if (before && now == *before)
          continue;
        const bool usual = !before && now == CellEdit::ColumnSaid{s.DefaultWidth, false, false, -1};
        out.Columns[column] = {std::ceil(now.Width / 0.75 / m_Book.DigitWidth * 256) / 256, usual, now.Fixed, now.Hidden, now.Look};
      }
    }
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
    xmlDoc *doc = DOCX::Parse(xml);
    xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
    xmlNode *looks = const_cast<xmlNode *>(XLSX::Sub(root, "cellXfs"));
    if (!looks) {
      if (doc)
        xmlFreeDoc(doc);
      return;
    }
    auto X = [](const char *text) { return reinterpret_cast<const xmlChar *>(text); };
    auto add = [&](xmlNode *to, const char *name) { return xmlNewChild(to, to->ns, X(name), nullptr); };
    // A list there may be none of: it goes before the ones after it.
    auto listOf = [&](const char *name, std::initializer_list<const char *> later) {
      if (const xmlNode *n = XLSX::Sub(root, name))
        return const_cast<xmlNode *>(n);
      xmlNode *made = xmlNewNode(root->ns, X(name));
      for (const char *l : later)
        if (const xmlNode *n = XLSX::Sub(root, l))
          return xmlAddPrevSibling(const_cast<xmlNode *>(n), made);
      return xmlAddChild(root, made);
    };
    auto all = [](const xmlNode *list, const char *name) {
      std::vector<const xmlNode *> out;
      for (const xmlNode *n = XLSX::Sub(list, name); n; n = XLSX::After(n, name))
        out.push_back(n);
      return out;
    };
    auto counted = [&](xmlNode *list, const char *name) { Set(list, "count", std::to_string(all(list, name).size())); };
    if (!m_Book.MadeFormats.empty()) {
      xmlNode *formats = listOf("numFmts", {"fonts", "fills", "borders", "cellStyleXfs", "cellXfs"});
      for (const auto &[id, code] : m_Book.MadeFormats) {
        xmlNode *n = add(formats, "numFmt");
        Set(n, "numFmtId", std::to_string(id));
        Set(n, "formatCode", code);
      }
      counted(formats, "numFmt");
    }
    const std::vector<const xmlNode *> own = all(looks, "xf");
    xmlNode *fonts = nullptr, *fills = nullptr;
    std::vector<const xmlNode *> ownFonts;
    std::vector<std::pair<std::pair<long, LookEdit>, size_t>> madeFonts;
    std::map<int32_t, size_t> madeFills;
    size_t fontCount = 0, fillCount = 0;
    for (const Workbook::MadeLook &made : m_Book.MadeLooks) {
      const LookEdit &is = made.Is;
      xmlNode *x = made.Base < own.size() ? xmlCopyNode(const_cast<xmlNode *>(own[made.Base]), 1) : xmlNewNode(looks->ns, X("xf"));
      xmlAddChild(looks, x);
      for (const char *name : {"numFmtId", "fontId", "fillId", "borderId"})
        if (!XLSX::Text(x, name))
          Set(x, name, "0");
      if (is.Format)
        Set(x, "numFmtId", std::to_string(*is.Format)), Set(x, "applyNumberFormat", "1");
      if (is.HasFont()) {
        if (!fonts) {
          fonts = listOf("fonts", {"fills", "borders", "cellStyleXfs", "cellXfs"});
          ownFonts = all(fonts, "font");
          fontCount = ownFonts.size();
        }
        // The same font made of the same one is there once.
        LookEdit font;
        font.Bold = is.Bold, font.Italic = is.Italic, font.Strike = is.Strike, font.Underline = is.Underline;
        font.Script = is.Script, font.Family = is.Family, font.Size = is.Size, font.Colour = is.Colour;
        const long base = XLSX::Whole(x, "fontId").value_or(0);
        auto it = std::find_if(madeFonts.begin(), madeFonts.end(), [&](const auto &f) { return f.first.first == base && f.first.second == font; });
        if (it == madeFonts.end()) {
          xmlNode *f = base >= 0 && static_cast<size_t>(base) < ownFonts.size() ? xmlCopyNode(const_cast<xmlNode *>(ownFonts[static_cast<size_t>(base)]), 1)
                                                                               : xmlNewNode(fonts->ns, X("font"));
          xmlAddChild(fonts, f);
          EditFont(f, font);
          madeFonts.push_back({{base, font}, fontCount++});
          it = std::prev(madeFonts.end());
        }
        Set(x, "fontId", std::to_string(it->second)), Set(x, "applyFont", "1");
      }
      if (is.Back) {
        if (!fills) {
          fills = listOf("fills", {"borders", "cellStyleXfs", "cellXfs"});
          fillCount = all(fills, "fill").size();
          // (The first two are always these.)
          for (const char *usual : {"none", "gray125"})
            if (fillCount < 2 && (fillCount == 1 || std::string_view(usual) == "none"))
              Set(add(add(fills, "fill"), "patternFill"), "patternType", usual), ++fillCount;
        }
        size_t id = 0;
        if (*is.Back >= 0) {
          const auto [it, isNew] = madeFills.try_emplace(*is.Back, fillCount);
          id = it->second;
          if (isNew) {
            ++fillCount;
            xmlNode *p = add(add(fills, "fill"), "patternFill");
            Set(p, "patternType", "solid");
            Set(add(p, "fgColor"), "rgb", Colour(*is.Back));
            Set(add(p, "bgColor"), "indexed", "64");
          }
        }
        Set(x, "fillId", std::to_string(id)), Set(x, "applyFill", "1");
      }
      if (is.Wrap || is.H || is.Indent) {
        Set(x, "applyAlignment", "1");
        xmlNode *a = const_cast<xmlNode *>(XLSX::Sub(x, "alignment"));
        if (!a) {
          a = xmlNewNode(x->ns, X("alignment"));
          x->children ? xmlAddPrevSibling(x->children, a) : xmlAddChild(x, a);
        }
        auto set = [&](const char *name, const std::string &value) {
          if (value.empty())
            xmlUnsetProp(a, X(name));
          else
            Set(a, name, value);
        };
        if (is.Wrap)
          set("wrapText", *is.Wrap ? "1" : "");
        if (is.Indent)
          set("indent", *is.Indent ? std::to_string(*is.Indent) : "");
        if (is.H)
          set("horizontal", *is.H == XLSX::Across::Left      ? "left"
                            : *is.H == XLSX::Across::Center  ? "center"
                            : *is.H == XLSX::Across::Right   ? "right"
                            : *is.H == XLSX::Across::Justify ? "justify"
                                                             : "");
      }
    }
    counted(looks, "xf");
    if (fonts)
      counted(fonts, "font");
    if (fills)
      counted(fills, "fill");
    xmlChar *text = nullptr;
    int size = 0;
    xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
    if (text)
      m_Out.Parts[part].assign(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
    xmlFree(text);
    xmlFreeDoc(doc);
  }

  static std::string Colour(int32_t colour) {
    char code[16];
    std::snprintf(code, sizeof code, "FF%06X", static_cast<unsigned>(colour) & 0xFFFFFF);
    return code;
  }

  // A font's elements are in this order.
  static void EditFont(xmlNode *f, const LookEdit &is) {
    static const char *order[] = {"b", "i", "strike", "condense", "extend", "outline", "shadow", "u", "vertAlign", "sz", "color", "name", "family", "charset", "scheme"};
    auto drop = [&](const char *name) {
      if (xmlNode *n = const_cast<xmlNode *>(XLSX::Sub(f, name)))
        xmlUnlinkNode(n), xmlFreeNode(n);
    };
    auto put = [&](const char *name) {
      drop(name);
      xmlNode *made = xmlNewNode(f->ns, reinterpret_cast<const xmlChar *>(name));
      bool after = false;
      for (const char *o : order) {
        if (after)
          if (const xmlNode *n = XLSX::Sub(f, o))
            return xmlAddPrevSibling(const_cast<xmlNode *>(n), made);
        after |= std::string_view(o) == name;
      }
      return xmlAddChild(f, made);
    };
    auto flag = [&](const char *name, const std::optional<bool> &on) {
      if (on)
        *on ? void(put(name)) : drop(name);
    };
    flag("b", is.Bold);
    flag("i", is.Italic);
    flag("strike", is.Strike);
    if (is.Underline) {
      drop("u");
      if (*is.Underline)
        if (xmlNode *u = put("u"); *is.Underline == 2)
          Set(u, "val", "double");
    }
    if (is.Script) {
      drop("vertAlign");
      if (*is.Script)
        Set(put("vertAlign"), "val", *is.Script > 0 ? "superscript" : "subscript");
    }
    if (is.Size)
      Set(put("sz"), "val", NumberText(*is.Size));
    if (is.Colour) {
      drop("color");
      if (*is.Colour >= 0)
        Set(put("color"), "rgb", Colour(*is.Colour));
    }
    if (is.Family) {
      drop("scheme"), drop("family"), drop("charset");
      Set(put("name"), "val", *is.Family);
    }
  }

  // A text with fonts of its own, as the file has them.
  static std::string RunsText(const XLSX::CellText &text, const std::string &p) {
    std::string out;
    size_t at = 0;
    auto run = [&](size_t length, const XLSX::Font *f) {
      const std::string words = Escaped(text.Text.substr(at, length));
      at += length;
      out += "<" + p + "r>";
      if (f && !f->Family.empty()) {
        out += "<" + p + "rPr>";
        for (const auto &[on, name] : {std::pair(f->Bold, "b"), {f->Italic, "i"}, {f->Strike, "strike"}})
          if (on)
            out += "<" + p + name + "/>";
        out += "<" + p + "sz val=\"" + NumberText(f->Size) + "\"/>";
        if (f->Colour >= 0)
          out += "<" + p + "color rgb=\"" + Colour(f->Colour) + "\"/>";
        out += "<" + p + "rFont val=\"" + Escaped(f->Family) + "\"/>";
        if (f->Underline)
          out += "<" + p + "u" + (f->Underline == 2 ? " val=\"double\"" : "") + "/>";
        if (f->Script)
          out += "<" + p + "vertAlign val=\"" + (f->Script > 0 ? "superscript" : "subscript") + "\"/>";
        out += "</" + p + "rPr>";
      }
      out += "<" + p + "t xml:space=\"preserve\">" + words + "</" + p + "t></" + p + "r>";
    };
    for (const XLSX::TextRun &r : text.Runs)
      run(r.Length, &r.Style);
    if (at < text.Text.size())
      run(text.Text.size() - at, nullptr);
    return out;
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

  // A part as it is now.
  std::optional<std::string> Bytes(const std::string &part) const {
    if (const auto it = m_Out.Parts.find(part); it != m_Out.Parts.end())
      return it->second;
    return m_Book.Package.Read(part);
  }
  void Put(const std::string &part, std::optional<std::string> bytes) {
    if (bytes)
      m_Out.Parts[part] = std::move(*bytes);
  }

  // A new part's kind: the same as another's, or the one given.
  void Declare(const std::string &part, const std::string &like, std::string type = "") {
    size_t from = 0, to = 0;
    if (ElementWith(Types(), "PartName=\"/" + part + "\"", from, to))
      return;
    if (!like.empty() && ElementWith(Types(), "PartName=\"/" + like + "\"", from, to)) {
      const std::string is = Types().substr(from, to - from);
      if (const size_t at = is.find("ContentType=\""); at != std::string::npos)
        type = is.substr(at + 13, is.find('"', at + 13) - at - 13);
    }
    const size_t end = Types().rfind("</");
    if (type.empty() || end == std::string::npos)
      return; // As its ending says
    const size_t colon = Types().find(':', end), close = Types().find('>', end);
    Types().insert(end, "<" + (colon < close ? Types().substr(end + 2, colon - end - 1) : std::string()) + "Override PartName=\"/" + part +
                            "\" ContentType=\"" + type + "\"/>");
    m_Out.Parts["[Content_Types].xml"] = Types();
  }

  // A name like another part's that nothing has.
  std::string FreshPart(const std::string &like) {
    const size_t dot = like.rfind('.');
    std::string stem = like.substr(0, dot);
    while (!stem.empty() && std::isdigit(static_cast<unsigned char>(stem.back())))
      stem.pop_back();
    for (int n = 1;; ++n) {
      const std::string part = stem + std::to_string(n) + (dot == std::string::npos ? "" : like.substr(dot));
      if (!m_Book.Package.Files().Has(part) && !m_Out.Parts.count(part) && !m_Book.Package.Added().count(part) && m_Taken.insert(part).second)
        return part;
    }
  }

  // From one part's folder to another part.
  static std::string PathFrom(const std::string &, const std::string &part) { return "/" + part; }

  // A part (or an address) told of in another's relationships, by an id
  // that's given, or one of its own.
  std::string RelateTo(const std::string &from, const std::string &type, const std::string &target, bool external, std::string id = "") {
    const std::string path = DOCX::Package::RelsPath(from);
    std::string links = Bytes(path).value_or("");
    size_t end = links.rfind("</");
    if (end == std::string::npos) {
      links = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"></Relationships>";
      end = links.rfind("</");
    }
    for (int n = 1; id.empty() || links.find("\"" + id + "\"") != std::string::npos; ++n)
      id = "rId" + std::to_string(n);
    const std::string space = type == "chartEx" ? "http://schemas.microsoft.com/office/2014/relationships/"
                              : Links().find("purl.oclc.org") != std::string::npos ? "http://purl.oclc.org/ooxml/officeDocument/relationships/"
                                                                                   : "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    const size_t colon = links.find(':', end), close = links.find('>', end);
    links.insert(end, "<" + (colon < close ? links.substr(end + 2, colon - end - 1) : std::string()) + "Relationship Id=\"" + id + "\" Type=\"" + space + type +
                          "\" Target=\"" + (external ? Escaped(target) + "\" TargetMode=\"External" : PathFrom(from, target)) + "\"/>");
    m_Out.Parts[path] = std::move(links);
    return id;
  }

  // A sheet's drawing (at, or of the file's part) with what it uses.
  void Drawn(const Drawing &now, const std::string &part, const std::string &at, const Follower &follower, bool copy) {
    if (now.Changed || part.empty())
      m_Out.Parts[at] = now.Written();
    else if (copy)
      m_Out.Parts[at] = m_Book.Package.Read(part).value_or("");
    const std::set<std::string> used = LinksIn(xmlDocGetRootElement(now.Doc));
    if (!part.empty()) {
      std::set<std::string> gone;
      if (now.Changed)
        for (const auto &[id, rel] : m_Book.Package.RelationshipsOf(part))
          if (!used.count(id))
            gone.insert(id);
      Used(part, at, follower, copy, nullptr, nullptr, gone);
    }
    for (const auto &[id, rel] : now.More) {
      if (!used.count(id))
        continue;
      std::string target = rel.Target;
      if (!rel.External && rel.Type != "image") {
        if (copy || m_Out.Parts.count(target))
          target = FreshPart(target);
        const auto bytes = m_Book.Package.Read(rel.Target);
        if (!bytes)
          continue;
        const auto followed = ChartAfter(*bytes, follower, rel.Target);
        m_Out.Parts[target] = followed ? *followed : *bytes;
        if (const auto own = m_Book.Package.Read(DOCX::Package::RelsPath(rel.Target)))
          m_Out.Parts[DOCX::Package::RelsPath(target)] = *own;
        Declare(target, "", rel.Type == "chartEx" ? "application/vnd.ms-office.chartex+xml" : "application/vnd.openxmlformats-officedocument.drawingml.chart+xml");
      } else if (const auto &added = m_Book.Package.Added(); !rel.External && added.count(target)) {
        m_Out.Parts[target] = added.at(target);
        const std::string end = target.substr(target.rfind('.') + 1);
        Declare(target, "", "image/" + end);
      }
      RelateTo(at, rel.Type, target, rel.External, id);
    }
  }

  // What's told of a part by where it's used.
  void Follow(const std::string &type, const std::string &part, const std::string &to, const Follower &follower) {
    // (As it was: a copy's follows from there, whatever the other's did.)
    const auto bytes = m_Book.Package.Read(part);
    if (!bytes)
      return;
    std::optional<std::string> now;
    if (type == "chart" || type == "chartEx")
      now = ChartAfter(*bytes, follower, part);
    else if (type == "comments" || type == "threadedComment")
      now = CommentsAfter(*bytes, follower);
    else if (type == "vmlDrawing")
      now = NotesDrawingAfter(*bytes, follower);
    else if (type == "pivotTable")
      now = PivotAfter(*bytes, follower, [&]() -> const XLSX::Pivot * {
        for (const XLSX::Pivot &p : m_Book.Pivots)
          if (p.Part == part && m_Book.Sheets[p.Sheet].Id == follower.Id())
            return &p;
        return nullptr;
      }());
    else if (type == "ctrlProp")
      now = ControlAfter(*bytes, follower);
    if (now)
      m_Out.Parts[to] = std::move(*now);
    else if (to != part)
      m_Out.Parts[to] = *bytes;
  }

  // The parts one uses, for it or a copy of it (to): each followed, or
  // copied too.
  void Used(const std::string &part, const std::string &to, const Follower &follower, bool copy, const Sheet *sheet, SheetPart *how, std::set<std::string> gone = {}) {
    const DOCX::Relationships &rels = m_Book.Package.RelationshipsOf(part);
    if (rels.empty())
      return;
    const std::string path = DOCX::Package::RelsPath(part);
    std::map<std::string, std::string> targets; // By their ids, for a copy
    for (const auto &[id, rel] : rels) {
      if (rel.External || gone.count(id))
        continue;
      if (rel.Type == "table" && sheet) {
        const auto t = std::find_if(sheet->Tables.begin(), sheet->Tables.end(), [&](const XLSX::Table &x) { return x.Part == rel.Target; });
        if (t == sheet->Tables.end()) {
          if (const auto bytes = m_Book.Package.Read(rel.Target); bytes && how)
            gone.insert(id), how->TablesGone.insert(id);
          continue;
        }
        const std::string at = copy ? FreshPart(rel.Target) : rel.Target;
        const auto bytes = m_Book.Package.Read(rel.Target);
        TablePart is{*t, "", copy, m_Book.From1904};
        if (copy) {
          const DOCX::ParsedPart parsed(m_Book.Package, rel.Target);
          is.Was = parsed ? XLSX::Text(xmlDocGetRootElement(parsed.Doc()), "displayName").value_or("") : "";
        }
        const uint32_t index = static_cast<uint32_t>(sheet - m_Book.Sheets.data());
        const auto now = bytes ? TableAfter(*bytes, follower, is, [&](xmlNode *column, uint32_t i) { return Total(column, index, {t->Where.Row1, t->Where.Column0 + i}); })
                               : std::nullopt;
        if (now)
          m_Out.Parts[at] = *now;
        else if (copy && bytes)
          m_Out.Parts[at] = *bytes;
        if (copy)
          targets[id] = at, Declare(at, rel.Target);
        continue;
      }
      if (copy && (rel.Type == "slicer" || rel.Type == "timeline" || rel.Type == "queryTable")) {
        gone.insert(id);
        continue;
      }
      // (Pictures and what pivot tables have read are shared.)
      const bool shared = rel.Type == "image" || rel.Type == "pivotCacheDefinition";
      if (shared)
        continue;
      if (rel.Type == "drawing" && sheet) {
        if (const auto now = DrawingAfter(m_Book.Package.Read(rel.Target), follower, copy)) {
          const std::string at = copy ? FreshPart(rel.Target) : rel.Target;
          Drawn(*now, rel.Target, at, follower, copy);
          if (copy)
            targets[id] = at, Declare(at, rel.Target);
        }
        continue;
      }
      const std::string at = copy ? FreshPart(rel.Target) : rel.Target;
      Follow(rel.Type, rel.Target, at, follower);
      if (copy)
        targets[id] = at, Declare(at, rel.Target);
      if (rel.Type != "slicer")
        Used(rel.Target, at, follower, copy, nullptr, nullptr);
    }
    if (!copy && gone.empty())
      return;
    const auto bytes = m_Book.Package.Read(path);
    xmlDoc *doc = bytes ? DOCX::Parse(*bytes) : nullptr;
    if (!doc)
      return;
    const std::string folder = part.substr(0, part.rfind('/') + 1);
    for (xmlNode *n = xmlDocGetRootElement(doc)->children; n;) {
      xmlNode *next = n->next;
      if (n->type == XML_ELEMENT_NODE) {
        const std::string id = XLSX::Text(n, "Id").value_or("");
        if (gone.count(id)) {
          xmlUnlinkNode(n);
          xmlFreeNode(n);
        } else if (const auto it = targets.find(id); it != targets.end()) {
          Set(n, "Target", PathFrom(to, it->second));
        }
      }
      n = next;
    }
    xmlChar *text = nullptr;
    int size = 0;
    xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
    if (text)
      m_Out.Parts[DOCX::Package::RelsPath(to)].assign(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
    xmlFree(text);
    xmlFreeDoc(doc);
  }

  void Around(const Sheet &s, const Follower &follower, bool copy, SheetPart &how) {
    const std::string own = copy ? s.SavedAs : s.Part;
    Used(s.Part, own, follower, copy, &s, &how);
    if (!m_Book.Package.Related(s.Part, "drawing").empty())
      return;
    // Its first, if there's anything over its cells now.
    const auto now = DrawingAfter(std::nullopt, follower, copy);
    if (!now || now->Keys.empty())
      return;
    const size_t slash = m_Main.rfind('/');
    const std::string at = FreshPart((slash == std::string::npos ? "" : m_Main.substr(0, slash + 1)) + "drawings/drawing1.xml");
    Drawn(*now, "", at, follower, copy);
    Declare(at, "", "application/vnd.openxmlformats-officedocument.drawing+xml");
    how.Drawing = RelateTo(own, "drawing", at, false);
  }

  // What's chosen in the slicers of pivot tables that were filtered.
  void Slicers() {
    if (std::none_of(m_Book.Pivots.begin(), m_Book.Pivots.end(), [](const XLSX::Pivot &p) { return p.Refiltered; }))
      return;
    std::vector<long> numbers; // The sheets' own, in the file's order
    const DOCX::ParsedPart book(m_Book.Package, m_Main);
    for (const xmlNode *s = book ? XLSX::Sub(XLSX::Sub(xmlDocGetRootElement(book.Doc()), "sheets"), "sheet") : nullptr; s; s = XLSX::After(s, "sheet"))
      numbers.push_back(XLSX::Whole(s, "sheetId").value_or(-1));
    for (const auto &[id, rel] : m_Book.Package.RelationshipsOf(m_Main))
      if (rel.Type == "slicerCache" && !rel.External)
        if (const auto bytes = Bytes(rel.Target))
          Put(rel.Target, SlicerCacheAfter(*bytes, [&](long sheet, const std::string &name) -> const XLSX::Pivot * {
                for (const XLSX::Pivot &p : m_Book.Pivots)
                  if (const uint32_t place = m_Book.Sheets[p.Sheet].Id; p.Name == name && place < numbers.size() && numbers[place] == sheet)
                    return &p;
                return nullptr;
              }));
  }

  // Where pivot tables read what they show from.
  void Sources() {
    for (const auto &[id, rel] : m_Book.Package.RelationshipsOf(m_Main))
      if (rel.Type == "pivotCacheDefinition" && !rel.External)
        if (const auto bytes = Bytes(rel.Target))
          Put(rel.Target, PivotSourceAfter(*bytes, m_Edit.Log()));
  }

  // The workbook's list of sheets, and its names.
  void Book() {
    const auto bytes = Bytes(m_Main);
    xmlDoc *doc = bytes ? DOCX::Parse(*bytes) : nullptr;
    xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
    xmlNode *list = const_cast<xmlNode *>(XLSX::Sub(root, "sheets"));
    if (!list) {
      if (doc)
        xmlFreeDoc(doc);
      return;
    }
    const std::vector<Move> &log = m_Edit.Log();
    std::vector<xmlNode *> old; // By the sheets' ids: their order in the file
    long number = 0;
    for (const xmlNode *n = XLSX::Sub(list, "sheet"); n; n = XLSX::After(n, "sheet")) {
      old.push_back(const_cast<xmlNode *>(n));
      number = std::max(number, XLSX::Whole(n, "sheetId").value_or(0));
    }
    std::map<uint32_t, uint32_t> place; // Where each sheet is now
    std::vector<xmlNode *> order;
    for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i) {
      const Sheet &s = m_Book.Sheets[i];
      place[s.Id] = i;
      xmlNode *n = s.Id < old.size() ? old[s.Id] : nullptr;
      if (!n) {
        n = xmlNewNode(list->ns, reinterpret_cast<const xmlChar *>("sheet"));
        Set(n, "sheetId", std::to_string(++number));
        const std::string id = Relate("worksheet", s.SavedAs.empty() ? s.Part : s.SavedAs);
        xmlNs *r = xmlSearchNsByHref(doc, root, reinterpret_cast<const xmlChar *>("http://schemas.openxmlformats.org/officeDocument/2006/relationships"));
        if (!r) // (Or this kind of file's own spelling of it.)
          r = xmlSearchNsByHref(doc, root, reinterpret_cast<const xmlChar *>("http://purl.oclc.org/ooxml/officeDocument/relationships"));
        if (!r)
          r = xmlNewNs(root, reinterpret_cast<const xmlChar *>("http://schemas.openxmlformats.org/officeDocument/2006/relationships"), reinterpret_cast<const xmlChar *>("r"));
        xmlSetNsProp(n, r, reinterpret_cast<const xmlChar *>("id"), reinterpret_cast<const xmlChar *>(id.c_str()));
      }
      if (XLSX::Text(n, "name") != s.Name)
        Set(n, "name", s.Name);
      const bool hidden = XLSX::Text(n, "state").value_or("visible") != "visible";
      if (s.Hidden && !hidden)
        Set(n, "state", "hidden");
      else if (!s.Hidden && hidden)
        xmlUnsetProp(n, reinterpret_cast<const xmlChar *>("state"));
      order.push_back(n);
    }
    for (uint32_t id = 0; id < old.size(); ++id) {
      xmlUnlinkNode(old[id]);
      if (place.count(id))
        continue;
      if (const auto r = DOCX::Attr(old[id], DOCX::Ns::R, "id")) {
        size_t from = 0, to = 0;
        if (ElementWith(Links(), "Id=\"" + *r + "\"", from, to))
          Links().erase(from, to - from), m_Out.Parts[DOCX::Package::RelsPath(m_Main)] = Links();
      }
      xmlFreeNode(old[id]);
    }
    for (xmlNode *n : order)
      xmlAddChild(list, n);

    // Names: those of a sheet's own say which by its place.
    if (xmlNode *names = const_cast<xmlNode *>(XLSX::Sub(root, "definedNames"))) {
      auto set = [](xmlNode *n, const std::string &text) {
        xmlNodeSetContent(n, nullptr);
        xmlNodeAddContent(n, reinterpret_cast<const xmlChar *>(text.c_str()));
      };
      std::vector<std::pair<uint32_t, xmlNode *>> copies;
      for (xmlNode *n = const_cast<xmlNode *>(XLSX::Sub(names, "definedName")); n;) {
        xmlNode *next = const_cast<xmlNode *>(XLSX::After(n, "definedName"));
        const std::string was = DOCX::TextOf(n), name = XLSX::Text(n, "name").value_or("");
        const auto local = XLSX::Whole(n, "localSheetId");
        if (local)
          for (const Sheet &s : m_Book.Sheets) {
            if (s.SavedAs.empty())
              continue;
            // Which sheet of the file it was first a copy of.
            if (long(SourceOf(log, s.Id)) != *local)
              continue;
            const std::string text = FormulaNow(log, s.Id, was, true);
            if (name.rfind("_xlnm.", 0) == 0 && text.find("#REF!") != std::string::npos)
              continue;
            xmlNode *copy = xmlCopyNode(n, 1);
            set(copy, text);
            copies.emplace_back(place[s.Id], copy);
          }
        const auto at = local ? place.find(static_cast<uint32_t>(*local)) : place.end();
        const std::string text = FormulaNow(log, NoSheet, was, false);
        if ((local && at == place.end()) || (text != was && name.rfind("_xlnm.", 0) == 0 && text.find("#REF!") != std::string::npos)) {
          xmlUnlinkNode(n);
          xmlFreeNode(n);
        } else {
          if (text != was)
            set(n, text);
          if (local && long(at->second) != *local)
            Set(n, "localSheetId", std::to_string(at->second));
        }
        n = next;
      }
      for (const auto &[at, copy] : copies) {
        Set(copy, "localSheetId", std::to_string(at));
        xmlAddChild(names, copy);
      }
      if (!XLSX::Sub(names, "definedName")) {
        xmlUnlinkNode(names);
        xmlFreeNode(names);
      }
    }
    for (const xmlNode *v = XLSX::Sub(XLSX::Sub(root, "bookViews"), "workbookView"); v; v = XLSX::After(v, "workbookView")) {
      xmlNode *view = const_cast<xmlNode *>(v);
      const long was = XLSX::Whole(v, "activeTab").value_or(0);
      if (m_Edit.SheetsChanged() && was != long(m_Book.Active))
        Set(view, "activeTab", std::to_string(m_Book.Active));
      if (m_Edit.SheetsChanged())
        xmlUnsetProp(view, reinterpret_cast<const xmlChar *>("firstSheet"));
    }
    xmlChar *text = nullptr;
    int size = 0;
    xmlDocDumpMemoryEnc(doc, &text, &size, "UTF-8");
    if (text)
      m_Out.Parts[m_Main].assign(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
    xmlFree(text);
    xmlFreeDoc(doc);
  }

  // The workbook made to use a part; the relationship's id.
  std::string Relate(const std::string &relation, const std::string &part) {
    std::string id;
    for (int n = 1; id.empty() || Links().find("\"" + id + "\"") != std::string::npos; ++n)
      id = "rIdSheet" + std::to_string(n);
    const size_t end = Links().rfind("</");
    if (end == std::string::npos)
      return id;
    const size_t colon = Links().find(':', end), close = Links().find('>', end);
    Links().insert(end, "<" + (colon < close ? Links().substr(end + 2, colon - end - 1) : std::string()) + "Relationship Id=\"" + id +
                            "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" + relation + "\" Target=\"/" + part + "\"/>");
    m_Out.Parts[DOCX::Package::RelsPath(m_Main)] = Links();
    return id;
  }

  // Parts only what's gone used go with it.
  void Sweep() {
    auto reach = [&](bool now) {
      std::set<std::string> seen;
      std::vector<std::string> next{""};
      while (!next.empty()) {
        const std::string part = next.back();
        next.pop_back();
        const std::string path = part.empty() ? "_rels/.rels" : DOCX::Package::RelsPath(part);
        const auto bytes = now ? Bytes(path) : m_Book.Package.Files().Read(path);
        xmlDoc *doc = bytes ? DOCX::Parse(*bytes) : nullptr;
        for (const xmlNode *n = doc ? xmlDocGetRootElement(doc)->children : nullptr; n; n = n->next) {
          if (n->type != XML_ELEMENT_NODE || XLSX::Text(n, "TargetMode") == "External")
            continue;
          const std::string target = DOCX::ResolvePart(part, XLSX::Text(n, "Target").value_or(""));
          if (seen.insert(target).second)
            next.push_back(target);
        }
        if (doc)
          xmlFreeDoc(doc);
      }
      return seen;
    };
    const std::set<std::string> before = reach(false), after = reach(true);
    bool any = false;
    for (const std::string &part : before) {
      if (after.count(part) || !m_Book.Package.Files().Has(part))
        continue;
      m_Out.Gone.insert(part);
      m_Out.Gone.insert(DOCX::Package::RelsPath(part));
      m_Out.Parts.erase(part);
      m_Out.Parts.erase(DOCX::Package::RelsPath(part));
      size_t from = 0, to = 0;
      if (ElementWith(Types(), "PartName=\"/" + part + "\"", from, to))
        Types().erase(from, to - from), any = true;
    }
    if (any)
      m_Out.Parts["[Content_Types].xml"] = Types();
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
    std::string xml = Bytes(m_Main).value_or("");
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
  std::set<std::string> m_Taken; // Names given to new parts
  int m_Dynamic = -1;
};

} // namespace

bool ChangesOf(const CellEdit &edit, const std::filesystem::path &path, ChangedParts &out, std::string &error) {
  Assembler assembler(edit, out);
  assembler.Sheets();
  return assembler.Kind(path, error);
}

} // namespace XLSXEdit
