#include "XLSXEdit/Parts.h"

#include "XLSX/Formula.h"
#include "XLSX/Nodes.h"
#include "XLSX/NumberFormat.h"
#include "XLSX/SheetScan.h"
#include "XLSXEdit/PivotMake.h"
#include "XLSXEdit/SheetWriter.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <tuple>

namespace XLSXEdit {

using XLSX::After;
using XLSX::Named;
using XLSX::Sub;
using XLSX::Text;
using XLSX::Whole;

// ---------------------------------------------------------------------------

std::optional<CellRange> Follower::Range(CellRange range) const {
  bool there = true;
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) {
    if (!there || on != move.Id)
      return;
    const auto now = RangeAfter(move, range);
    there = now.has_value();
    if (now)
      range = *now;
  });
  return there ? std::optional(range) : std::nullopt;
}

std::optional<CellRange> Follower::Columns(uint32_t first, uint32_t last) const {
  // (As if of one row, that no rows are put in before or taken out with.)
  CellRange range{0, first, 0, last};
  bool there = true;
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) {
    if (!there || on != move.Id || !move.IsLines() || move.IsRows())
      return;
    const auto now = RangeAfter(move, range);
    there = now.has_value();
    if (now)
      range = *now;
  });
  return there ? std::optional(range) : std::nullopt;
}

std::optional<uint32_t> Follower::Line(uint32_t line, bool rows) const {
  bool there = true;
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) {
    if (!there || on != move.Id || !move.IsLines() || move.IsRows() != rows)
      return;
    const auto now = LineAfter(move, line);
    there = now.has_value();
    line = now.value_or(0);
  });
  return there ? std::optional(line) : std::nullopt;
}

bool Follower::Anchor(Corner &from, Corner &to, bool sizes) const {
  bool there = true;
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) { there = there && (on != move.Id || AnchorAfter(move, from, to, sizes)); });
  return there;
}

bool Follower::Rule(std::vector<CellRange> &where, const std::vector<std::string *> &formulas) const {
  bool there = true;
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) { there = there && RuleAfter(move, where, formulas, on); });
  return there;
}

std::string Follower::SheetName(std::string name, size_t since) const {
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) {
    if (static_cast<size_t>(&move - m_Log.data()) < since)
      return;
    const bool copied = move.What == Move::Kind::CopySheet && on == move.ToId;
    if ((move.What == Move::Kind::Rename || copied) && XLSX::Folded(move.Sheet) == XLSX::Folded(name))
      name = move.Name;
  });
  return name;
}

bool Follower::HasLines(bool rows) const {
  bool any = false;
  Through(m_Log, m_Id, [&](const Move &move, uint32_t on) { any |= on == move.Id && move.IsLines() && move.IsRows() == rows; });
  return any;
}

// ---------------------------------------------------------------------------
// XML as a tree, for what isn't cells

namespace {

struct Tree {
  explicit Tree(const std::string &xml) : Doc(DOCX::Parse(xml)) {}
  ~Tree() {
    if (Doc)
      xmlFreeDoc(Doc);
  }
  Tree(const Tree &) = delete;
  Tree &operator=(const Tree &) = delete;
  xmlNode *Root() const { return Doc ? xmlDocGetRootElement(Doc) : nullptr; }
  std::optional<std::string> Written() const {
    if (!Doc || !Changed)
      return {};
    xmlChar *text = nullptr;
    int size = 0;
    xmlDocDumpMemoryEnc(Doc, &text, &size, "UTF-8");
    if (!text)
      return {};
    std::string out(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
    xmlFree(text);
    return out;
  }
  xmlDoc *Doc = nullptr;
  bool Changed = false;
};

xmlNode *Mutable(const xmlNode *n) { return const_cast<xmlNode *>(n); }
const xmlChar *X(const std::string &s) { return reinterpret_cast<const xmlChar *>(s.c_str()); }
std::string Local(const xmlNode *n) { return reinterpret_cast<const char *>(n->name); }

void Remove(xmlNode *n) {
  xmlUnlinkNode(n);
  xmlFreeNode(n);
}
void SetText(xmlNode *n, const std::string &text) {
  xmlNodeSetContent(n, nullptr);
  xmlNodeAddContent(n, X(text));
}
void SetNumber(const xmlNode *n, const std::string &value) { SetText(Mutable(n), value); }

std::vector<CellRange> RangesOf(const std::string &text) {
  std::vector<CellRange> out;
  for (size_t i = 0; i < text.size();) {
    const size_t end = std::min(text.find_first_of(" \n\t", i), text.size());
    if (const auto r = DocumentCore::ReadCellName(text.substr(i, end - i)))
      out.push_back(*r);
    i = end + 1;
  }
  return out;
}
std::string NamesOf(const std::vector<CellRange> &all) {
  std::string out;
  for (const CellRange &r : all)
    out += (out.empty() ? "" : " ") + RangeName(r);
  return out;
}

// Every element, without those in one that was taken out by each.
template <typename F> void Walk(xmlNode *n, F &&each) {
  for (xmlNode *c = n ? n->children : nullptr; c;) {
    xmlNode *next = c->next;
    if (c->type == XML_ELEMENT_NODE && each(c))
      Walk(c, each);
    c = next;
  }
}

// How many there are of what a list says how many it has; one with none
// left is taken out.
void Recount(Tree &tree, const xmlNode *list, const char *what) {
  if (!list)
    return;
  int count = 0;
  for (const xmlNode *n = Sub(list, what); n; n = After(n, what))
    ++count;
  if (!count)
    Remove(Mutable(list)), tree.Changed = true;
  else if (Text(list, "count") && Whole(list, "count") != count)
    xmlSetProp(Mutable(list), X("count"), X(std::to_string(count))), tree.Changed = true;
}

} // namespace

// ---------------------------------------------------------------------------
// A sheet

static void Columns(Tree &tree, xmlNode *cols, const Follower &follower) {
  for (xmlNode *c = cols->children; c;) {
    xmlNode *next = c->next;
    if (c->type == XML_ELEMENT_NODE && Named(c, "col")) {
      const long first = Whole(c, "min").value_or(1), last = Whole(c, "max").value_or(first);
      if (first >= 1 && last >= first && last <= long(LastColumn) + 1) {
        const auto now = follower.Columns(static_cast<uint32_t>(first - 1), static_cast<uint32_t>(last - 1));
        if (!now) {
          Remove(c), tree.Changed = true;
        } else if (now->Column0 != static_cast<uint32_t>(first - 1) || now->Column1 != static_cast<uint32_t>(last - 1)) {
          xmlSetProp(c, X("min"), X(std::to_string(now->Column0 + 1)));
          xmlSetProp(c, X("max"), X(std::to_string(now->Column1 + 1)));
          tree.Changed = true;
        }
      }
    }
    c = next;
  }
  if (!Sub(cols, "col"))
    Remove(cols), tree.Changed = true;
}

static void Pane(Tree &tree, xmlNode *pane, const Follower &follower) {
  if (Text(pane, "state").value_or("split").rfind("frozen", 0) != 0)
    return;
  for (const bool rows : {true, false}) {
    const char *name = rows ? "ySplit" : "xSplit";
    const long was = Whole(pane, name).value_or(0);
    if (was <= 0)
      continue;
    long now = was;
    Through(follower.Log(), follower.Id(), [&](const Move &move, uint32_t on) {
      if (on != move.Id || !move.IsLines() || move.IsRows() != rows || long(move.At) >= now)
        return;
      now = move.IsDrop() ? now - std::min<long>(move.Count, now - move.At) : now + move.Count;
    });
    if (now == was)
      continue;
    tree.Changed = true;
    if (now > 0)
      xmlSetProp(pane, X(name), X(std::to_string(now)));
    else
      xmlUnsetProp(pane, X(name));
  }
  if (!Text(pane, "xSplit") && !Text(pane, "ySplit"))
    Remove(pane);
}

// A filter's columns, by their place in it.
static void FilterColumns(Tree &tree, xmlNode *filter, const std::function<std::optional<long>(long)> &now) {
  for (xmlNode *f = Mutable(Sub(filter, "filterColumn")); f;) {
    xmlNode *next = Mutable(After(f, "filterColumn"));
    const long was = Whole(f, "colId").value_or(0);
    const auto to = now(was);
    if (!to)
      Remove(f), tree.Changed = true;
    else if (*to != was)
      xmlSetProp(f, X("colId"), X(std::to_string(*to))), tree.Changed = true;
    f = next;
  }
}

// What a sheet is frozen or split at, if its part says otherwise.
static void Panes(Tree &tree, xmlNode *root, const XLSX::Sheet &sheet) {
  xmlNode *view = Mutable(Sub(Sub(root, "sheetViews"), "sheetView"));
  xmlNode *pane = Mutable(Sub(view, "pane"));
  const bool frozen = sheet.FrozenRows || sheet.FrozenColumns, split = !frozen && (sheet.SplitX > 0 || sheet.SplitY > 0);
  auto twips = [](float size, double heading) { return size > 0 ? std::lround((size + heading) * 20) : 0; };
  const long x = frozen ? long(sheet.FrozenColumns) : twips(sheet.SplitX, XLSX::SplitHeadingX);
  const long y = frozen ? long(sheet.FrozenRows) : twips(sheet.SplitY, XLSX::SplitHeadingY);
  const bool was = pane && Text(pane, "state").value_or("split").rfind("frozen", 0) == 0;
  auto near = [&](const char *name, long now) { return std::fabs(XLSX::Real(pane, name).value_or(0) - double(now)) < 1; };
  if (!frozen && !split ? !pane : pane && was == frozen && near("xSplit", x) && near("ySplit", y))
    return;
  if (!view) {
    // After what comes before it in a sheet.
    xmlNode *views = xmlNewNode(root->ns, X("sheetViews"));
    xmlNode *before = Mutable(Sub(root, "dimension") ? Sub(root, "dimension") : Sub(root, "sheetPr"));
    if (before)
      xmlAddNextSibling(before, views);
    else if (root->children)
      xmlAddPrevSibling(root->children, views);
    else
      xmlAddChild(root, views);
    view = xmlNewChild(views, root->ns, X("sheetView"), nullptr);
    xmlSetProp(view, X("workbookViewId"), X("0"));
  }
  tree.Changed = true;
  // Each part has a selection of its own: the last one's is kept.
  std::string cell = "A1", ranges = "A1";
  for (const char *name : {"pane", "selection", "pivotSelection"})
    while (xmlNode *n = Mutable(Sub(view, name))) {
      if (std::string(name) == "selection")
        ranges = Text(n, "sqref").value_or("A1"), cell = Text(n, "activeCell").value_or("A1");
      Remove(n);
    }
  xmlNode *const first = view->children;
  auto add = [&](const char *name) {
    xmlNode *n = xmlNewNode(root->ns, X(name));
    return first ? xmlAddPrevSibling(first, n) : xmlAddChild(view, n);
  };
  std::vector<const char *> parts{nullptr};
  if (frozen || split) {
    pane = add("pane");
    if (x)
      xmlSetProp(pane, X("xSplit"), X(std::to_string(x)));
    if (y)
      xmlSetProp(pane, X("ySplit"), X(std::to_string(y)));
    const CellRef at = frozen ? CellRef{sheet.FrozenRows, sheet.FrozenColumns} : sheet.Last;
    xmlSetProp(pane, X("topLeftCell"), X(DocumentCore::CellName(at)));
    parts = x && y ? std::vector<const char *>{"topRight", "bottomLeft", "bottomRight"} : x ? std::vector<const char *>{"topRight"} : std::vector<const char *>{"bottomLeft"};
    xmlSetProp(pane, X("activePane"), X(parts.back()));
    if (frozen)
      xmlSetProp(pane, X("state"), X("frozen"));
  }
  for (const char *part : parts) {
    xmlNode *n = add("selection");
    if (part)
      xmlSetProp(n, X("pane"), X(part));
    xmlSetProp(n, X("activeCell"), X(cell));
    xmlSetProp(n, X("sqref"), X(ranges));
  }
}

static const char *const Marker = "SEPIA-CELLS";

std::optional<std::string> SheetAfter(const std::string &xml, const Follower &follower, const SheetPart &how) {
  // The cells apart from the rest, as when it's read.
  size_t start = std::string::npos, end = 0;
  for (size_t at = 0; (at = xml.find("sheetData", at)) != std::string::npos; at += 9)
    if (at > 0 && (xml[at - 1] == '<' || xml[at - 1] == ':')) {
      start = xml.find('>', at);
      break;
    }
  std::string rest = xml;
  std::string_view cells;
  if (start != std::string::npos && xml[start - 1] != '/') {
    end = xml.rfind("sheetData>");
    end = end == std::string::npos || end < start ? xml.size() : xml.rfind('<', end);
    cells = std::string_view(xml).substr(start + 1, end - start - 1);
    rest.replace(start + 1, end - start - 1, Marker);
  }
  Tree tree(rest);
  xmlNode *root = tree.Root();
  if (!root)
    return {};
  const bool rows = follower.HasLines(true), columns = follower.HasLines(false);

  auto formula = [&](xmlNode *n, bool follows) {
    const std::string was = DOCX::TextOf(n), now = follower.Formula(was, follows);
    if (was != now)
      SetText(n, now), tree.Changed = true;
  };
  // What a rule is for and says: false if it's gone.
  auto rule = [&](xmlNode *n, const std::vector<xmlNode *> &formulas) {
    const xmlNode *where = Sub(n, "sqref");
    const std::string was = where ? DOCX::TextOf(where) : Text(n, "sqref").value_or("");
    std::vector<CellRange> ranges = RangesOf(was);
    if (ranges.empty())
      return true;
    std::vector<std::string> texts;
    std::vector<std::string *> all;
    texts.reserve(formulas.size());
    for (xmlNode *f : formulas) {
      texts.push_back(DOCX::TextOf(f));
      all.push_back(&texts.back());
    }
    const std::vector<std::string> before = texts;
    const std::vector<CellRange> old = ranges;
    if (!follower.Rule(ranges, all)) {
      Remove(n), tree.Changed = true;
      return false;
    }
    if (ranges != old) {
      tree.Changed = true;
      if (where)
        SetText(Mutable(where), NamesOf(ranges));
      else
        xmlSetProp(n, X("sqref"), X(NamesOf(ranges)));
    }
    for (size_t i = 0; i < formulas.size(); ++i)
      if (texts[i] != before[i])
        SetText(formulas[i], texts[i]), tree.Changed = true;
    return true;
  };

  if (xmlNode *cols = Mutable(Sub(root, "cols")); cols && columns)
    Columns(tree, cols, follower);
  Walk(root, [&](xmlNode *n) {
    const std::string name = Local(n);
    if (name == "sheetData" || name == "cols" || (name == "mergeCells" && how.Merged))
      return false;
    if (name == "conditionalFormatting" || name == "dataValidation") {
      std::vector<xmlNode *> formulas;
      Walk(n, [&](xmlNode *f) {
        const std::string what = Local(f);
        const bool leaf = !Sub(f, "f");
        if ((what == "formula" || what == "formula1" || what == "formula2" || what == "f") && leaf)
          formulas.push_back(f);
        else if (what == "cfvo" && Text(f, "type") == "formula" && Text(f, "val")) {
          const std::string was = *Text(f, "val"), now = follower.Formula(was);
          if (was != now)
            xmlSetProp(f, X("val"), X(now)), tree.Changed = true;
        }
        return true;
      });
      rule(n, formulas);
      return false;
    }
    if (name == "sparkline") {
      if (const xmlNode *f = Sub(n, "f"))
        formula(Mutable(f), true);
      rule(n, {});
      return false;
    }
    if (name == "pane" && (rows || columns)) {
      if (Text(n, "topLeftCell"))
        if (const auto at = DocumentCore::ReadCellName(*Text(n, "topLeftCell"))) {
          const auto now = follower.Range(*at);
          if (!now)
            xmlUnsetProp(n, X("topLeftCell")), tree.Changed = true;
          else if (!(*now == *at))
            xmlSetProp(n, X("topLeftCell"), X(RangeName(*now))), tree.Changed = true;
        }
      Pane(tree, n, follower);
      return false;
    }
    if (name == "selection") {
      const std::string was = Text(n, "sqref").value_or("A1");
      std::vector<CellRange> now;
      for (const CellRange &r : RangesOf(was))
        if (const auto to = follower.Range(r))
          now.push_back(*to);
      if (now.empty())
        now.push_back({0, 0, 0, 0});
      if (const std::string to = NamesOf(now); to != was) {
        xmlSetProp(n, X("sqref"), X(to));
        xmlSetProp(n, X("activeCell"), X(DocumentCore::CellName({now[0].Row0, now[0].Column0})));
        xmlUnsetProp(n, X("activeCellId"));
        tree.Changed = true;
      }
      return false;
    }
    if (name == "sheetView") {
      if (how.Copy && Text(n, "tabSelected"))
        xmlUnsetProp(n, X("tabSelected")), tree.Changed = true;
      if (const auto at = DocumentCore::ReadCellName(Text(n, "topLeftCell").value_or("")))
        if (const auto now = follower.Range(*at); !now || !(*now == *at)) {
          tree.Changed = true;
          if (now)
            xmlSetProp(n, X("topLeftCell"), X(RangeName(*now)));
          else
            xmlUnsetProp(n, X("topLeftCell"));
        }
      return true;
    }
    if (name == "brk") {
      const bool across = n->parent && Named(n->parent, "rowBreaks");
      const long id = Whole(n, "id").value_or(0);
      if (id > 0) {
        const auto now = follower.Line(static_cast<uint32_t>(id), across);
        if (!now)
          Remove(n), tree.Changed = true;
        else if (long(*now) != id)
          xmlSetProp(n, X("id"), X(std::to_string(*now))), tree.Changed = true;
      }
      return false;
    }
    if (name == "tablePart") {
      if (const auto id = DOCX::Attr(n, DOCX::Ns::R, "id"); id && how.TablesGone.count(*id))
        Remove(n), tree.Changed = true;
      return false;
    }
    if (name == "ext" && how.Copy && Sub(n, "slicerList")) {
      Remove(n), tree.Changed = true;
      return false;
    }
    if (name == "f") { // Of a group of small charts
      formula(n, true);
      return false;
    }
    if (name == "hyperlink")
      if (const auto place = Text(n, "location"); place && !DOCX::Attr(n, DOCX::Ns::R, "id"))
        if (const std::string now = follower.Formula(*place); now != *place)
          xmlSetProp(n, X("location"), X(now)), tree.Changed = true;
    for (const char *attribute : {"ref", "sqref"}) {
      const auto was = Text(n, attribute);
      if (!was)
        continue;
      const std::vector<CellRange> old = RangesOf(*was);
      if (old.empty())
        continue;
      if (name == "autoFilter" && columns)
        FilterColumns(tree, n, [&](long id) -> std::optional<long> {
          const auto all = follower.Range(old[0]);
          const auto now = follower.Line(old[0].Column0 + static_cast<uint32_t>(std::max(0l, id)), false);
          return now && all ? std::optional(long(*now) - long(all->Column0)) : std::nullopt;
        });
      std::vector<CellRange> now;
      for (const CellRange &r : old)
        if (const auto to = follower.Range(r); to && (name != "mergeCell" || to->Row0 != to->Row1 || to->Column0 != to->Column1))
          now.push_back(*to);
      if (now == old)
        continue;
      tree.Changed = true;
      if (now.empty() && name != "dimension") {
        Remove(n);
        return false;
      }
      xmlSetProp(n, X(attribute), X(now.empty() ? "A1" : NamesOf(now)));
    }
    return true;
  });
  if (how.Merged) {
    xmlNode *list = Mutable(Sub(root, "mergeCells"));
    std::vector<CellRange> were, now = *how.Merged;
    for (const xmlNode *m = Sub(list, "mergeCell"); m; m = After(m, "mergeCell"))
      if (const auto r = DocumentCore::ReadCellName(Text(m, "ref").value_or("")); r && !(r->Row0 == r->Row1 && r->Column0 == r->Column1))
        were.push_back(*r);
    auto sorted = [](std::vector<CellRange> all) {
      std::sort(all.begin(), all.end(), [](const CellRange &a, const CellRange &b) { return std::tie(a.Row0, a.Column0, a.Row1, a.Column1) < std::tie(b.Row0, b.Column0, b.Row1, b.Column1); });
      return all;
    };
    if (sorted(were) != sorted(now)) {
      tree.Changed = true;
      if (!list && !now.empty()) {
        // After what comes before it in a sheet.
        xmlNode *before = Mutable(Sub(root, "sheetData"));
        for (const char *name : {"sheetCalcPr", "sheetProtection", "protectedRanges", "scenarios", "autoFilter", "sortState", "dataConsolidate", "customSheetViews"})
          if (const xmlNode *n = Sub(root, name))
            before = Mutable(n);
        list = xmlNewNode(root->ns, X("mergeCells"));
        before ? xmlAddNextSibling(before, list) : xmlAddChild(root, list);
      }
      while (xmlNode *m = Mutable(Sub(list, "mergeCell")))
        Remove(m);
      for (const CellRange &r : now)
        xmlSetProp(xmlNewChild(list, root->ns, X("mergeCell"), nullptr), X("ref"), X(RangeName(r)));
    }
  }
  for (const auto &[list, what] : {std::pair("mergeCells", "mergeCell"), {"dataValidations", "dataValidation"}, {"tableParts", "tablePart"},
                                   {"rowBreaks", "brk"}, {"colBreaks", "brk"}, {"hyperlinks", "hyperlink"}, {"ignoredErrors", "ignoredError"},
                                   {"protectedRanges", "protectedRange"}})
    if (const xmlNode *l = Sub(root, list)) {
      Recount(tree, l, what);
      if (const xmlNode *b = Sub(root, list); b && std::string(what) == "brk" && Text(b, "manualBreakCount")) {
        int manual = 0;
        for (const xmlNode *n = Sub(b, "brk"); n; n = After(n, "brk"))
          manual += XLSX::Flag(n, "man", false);
        if (Whole(b, "manualBreakCount") != manual)
          xmlSetProp(Mutable(b), X("manualBreakCount"), X(std::to_string(manual))), tree.Changed = true;
      }
    }
  // Lists among the extensions with nothing left in them.
  Walk(Mutable(Sub(root, "extLst")), [&](xmlNode *n) {
    for (const auto &[list, what] : {std::pair("dataValidations", "dataValidation"), {"conditionalFormattings", "conditionalFormatting"}})
      if (const xmlNode *l = Sub(n, list)) {
        Recount(tree, l, what);
        if (!Sub(n, list)) {
          Remove(n);
          return false;
        }
      }
    if (const xmlNode *groups = Sub(n, "sparklineGroups")) {
      for (xmlNode *g = Mutable(Sub(groups, "sparklineGroup")); g;) {
        xmlNode *next = Mutable(After(g, "sparklineGroup"));
        if (!Sub(Sub(g, "sparklines"), "sparkline"))
          Remove(g), tree.Changed = true;
        g = next;
      }
      if (!Sub(groups, "sparklineGroup")) {
        Remove(n), tree.Changed = true;
        return false;
      }
    }
    return false;
  });
  if (xmlNode *list = Mutable(Sub(root, "extLst")); list && !Sub(list, "ext"))
    Remove(list);
  if (how.Panes)
    Panes(tree, root, *how.Panes);
  if (!how.Drawing.empty() && !Sub(root, "drawing")) {
    const xmlNs *link = nullptr;
    const std::string space = root->ns && root->ns->href && std::string(reinterpret_cast<const char *>(root->ns->href)).find("purl.oclc.org") != std::string::npos
                                  ? "http://purl.oclc.org/ooxml/officeDocument/relationships"
                                  : "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
    link = xmlSearchNsByHref(tree.Doc, root, X(space));
    if (!link || !link->prefix)
      link = xmlNewNs(root, X(space), X(xmlSearchNs(tree.Doc, root, X("r")) ? "rels" : "r"));
    xmlNode *drawing = xmlNewNode(root->ns, X("drawing"));
    xmlSetNsProp(drawing, const_cast<xmlNs *>(link), X("id"), X(how.Drawing));
    xmlNode *next = nullptr;
    for (xmlNode *n = root->children; n && !next; n = n->next)
      for (const char *name : {"legacyDrawing", "legacyDrawingHF", "drawingHF", "picture", "oleObjects", "controls", "webPublishItems", "tableParts", "extLst"})
        if (Named(n, name))
          next = n;
    next ? xmlAddPrevSibling(next, drawing) : xmlAddChild(root, drawing);
    tree.Changed = true;
  }
  if (how.Copy)
    if (xmlNode *properties = Mutable(Sub(root, "sheetPr")); properties && Text(properties, "codeName"))
      xmlUnsetProp(properties, X("codeName")), tree.Changed = true;
  if (how.TabColour) {
    xmlNode *properties = Mutable(Sub(root, "sheetPr"));
    if (!properties && *how.TabColour >= 0) {
      properties = xmlNewNode(root->ns, X("sheetPr"));
      if (root->children)
        xmlAddPrevSibling(root->children, properties);
      else
        xmlAddChild(root, properties);
    }
    if (xmlNode *old = Mutable(Sub(properties, "tabColor")))
      Remove(old);
    if (*how.TabColour >= 0) {
      char code[16];
      std::snprintf(code, sizeof code, "FF%06X", static_cast<unsigned>(*how.TabColour) & 0xFFFFFF);
      xmlNode *colour = xmlNewNode(root->ns, X("tabColor"));
      xmlSetProp(colour, X("rgb"), X(code));
      if (properties->children)
        xmlAddPrevSibling(properties->children, colour); // First of what's there
      else
        xmlAddChild(properties, colour);
    }
    tree.Changed = true;
  }

  const bool moved = rows || columns;
  if (!tree.Changed && !moved)
    return {};
  std::string moving;
  if (moved)
    moving = MovedCells(cells, [&](uint32_t r) { return follower.Line(r, true); }, [&](uint32_t c) { return follower.Line(c, false); },
                        [&](const CellRange &r) { return follower.Range(r); });
  if (!tree.Changed) {
    if (cells.empty())
      return {};
    return xml.substr(0, start + 1) + moving + xml.substr(end);
  }
  std::string out = *tree.Written();
  if (const size_t at = out.find(Marker); at != std::string::npos)
    out.replace(at, std::string_view(Marker).size(), moved ? std::string_view(moving) : cells);
  return out;
}

// ---------------------------------------------------------------------------
// Tables

// A column's filter as it is now, in place of the one there.
static void WriteFilter(xmlNode *filter, long column, const XLSX::ColumnFilter &now, bool from1904) {
  xmlNode *own = nullptr, *before = nullptr;
  for (const xmlNode *f = Sub(filter, "filterColumn"); f; f = After(f, "filterColumn")) {
    const long at = Whole(f, "colId").value_or(0);
    if (at == column)
      own = Mutable(f);
    else if (at > column && !before)
      before = Mutable(f);
  }
  if (now.Type == XLSX::ColumnFilter::None) {
    if (own && (Text(own, "hiddenButton") || Text(own, "showButton")))
      while (own->children)
        Remove(own->children);
    else if (own)
      Remove(own);
    return;
  }
  if (!own) {
    own = xmlNewNode(filter->ns, X("filterColumn"));
    xmlSetProp(own, X("colId"), X(std::to_string(column)));
    if (!before)
      for (const char *name : {"sortState", "extLst"})
        if (const xmlNode *n = Sub(filter, name); n && !before)
          before = Mutable(n);
    before ? xmlAddPrevSibling(before, own) : xmlAddChild(filter, own);
  }
  while (own->children)
    Remove(own->children);
  xmlNode *values = xmlNewChild(own, own->ns, X("filters"), nullptr);
  if (now.Blank)
    xmlSetProp(values, X("blank"), X("1"));
  for (const std::string &text : now.Written)
    xmlSetProp(xmlNewChild(values, own->ns, X("filter"), nullptr), X("val"), X(text));
  for (const auto &[from, to] : now.Dates) {
    xmlNode *d = xmlNewChild(values, own->ns, X("dateGroupItem"), nullptr);
    XLSX::Date parts;
    if (!XLSX::DateOf(from, from1904, 0, parts)) {
      Remove(d);
      continue;
    }
    const bool day = to - from > 0.5;
    xmlSetProp(d, X("year"), X(std::to_string(parts.Year)));
    xmlSetProp(d, X("month"), X(std::to_string(parts.Month)));
    xmlSetProp(d, X("day"), X(std::to_string(parts.Day)));
    if (!day) {
      xmlSetProp(d, X("hour"), X(std::to_string(parts.Hour)));
      xmlSetProp(d, X("minute"), X(std::to_string(parts.Minute)));
      xmlSetProp(d, X("second"), X(std::to_string(static_cast<int>(parts.Second))));
    }
    xmlSetProp(d, X("dateTimeGrouping"), X(day ? "day" : "second"));
  }
}

std::optional<std::string> TableAfter(const std::string &xml, const Follower &follower, const TablePart &how,
                                      const std::function<bool(xmlNode *, uint32_t)> &total) {
  Tree tree(xml);
  xmlNode *root = tree.Root();
  if (!root)
    return {};
  const XLSX::Table &t = how.Table;
  auto set = [&](xmlNode *n, const char *name, const std::string &value) {
    if (Text(n, name) != value)
      xmlSetProp(n, X(name), X(value)), tree.Changed = true;
  };
  const auto was = DocumentCore::ReadCellName(Text(root, "ref").value_or(""));
  if (!was || !(*was == t.Where))
    set(root, "ref", RangeName(t.Where));
  if (how.Copy) {
    set(root, "id", std::to_string(t.Id));
    set(root, "name", t.Name);
    set(root, "displayName", t.Name);
    // Where its rows are fetched from is the other one's.
    if (Text(root, "tableType"))
      xmlUnsetProp(root, X("tableType")), tree.Changed = true;
  }
  const bool totals = Whole(root, "totalsRowCount").value_or(0) > 0;
  if (totals && !t.Totals)
    xmlUnsetProp(root, X("totalsRowCount")), xmlSetProp(root, X("totalsRowShown"), X("0")), tree.Changed = true;

  // Its columns, by their numbers.
  xmlNode *columns = Mutable(Sub(root, "tableColumns"));
  std::vector<std::pair<long, xmlNode *>> old;
  for (const xmlNode *c = Sub(columns, "tableColumn"); c; c = After(c, "tableColumn"))
    old.emplace_back(Whole(c, "id").value_or(0), Mutable(c));
  std::vector<long> ids;
  for (const auto &[id, node] : old)
    ids.push_back(id);
  const bool others = ids != t.ColumnIds && std::set<long>(ids.begin(), ids.end()).size() == ids.size();
  if (columns && others) {
    for (const auto &[id, node] : old)
      if (std::find(t.ColumnIds.begin(), t.ColumnIds.end(), id) == t.ColumnIds.end())
        Remove(node);
    xmlNode *last = nullptr;
    for (long id : t.ColumnIds) {
      const auto it = std::find_if(old.begin(), old.end(), [&](const auto &o) { return o.first == id; });
      xmlNode *node = it == old.end() ? xmlNewNode(columns->ns, X("tableColumn")) : it->second;
      if (it == old.end())
        xmlSetProp(node, X("id"), X(std::to_string(id)));
      else
        xmlUnlinkNode(node);
      if (last)
        xmlAddNextSibling(last, node);
      else if (columns->children)
        xmlAddPrevSibling(columns->children, node);
      else
        xmlAddChild(columns, node);
      last = node;
    }
    xmlSetProp(columns, X("count"), X(std::to_string(t.ColumnIds.size())));
    tree.Changed = true;
  }
  uint32_t i = 0;
  for (const xmlNode *c = Sub(columns, "tableColumn"); c && i < t.Columns.size(); c = After(c, "tableColumn"), ++i) {
    xmlNode *column = Mutable(c);
    std::string name = t.Columns[i];
    for (size_t k = 0; (k = name.find('\n', k)) != std::string::npos; k += 7)
      name.replace(k, 1, "_x000a_");
    set(column, "name", name);
    if (how.Copy && Text(column, "queryTableFieldId"))
      xmlUnsetProp(column, X("queryTableFieldId")), tree.Changed = true;
    for (const char *kind : {"calculatedColumnFormula", "totalsRowFormula"})
      if (const xmlNode *f = Sub(column, kind)) {
        const std::string before = DOCX::TextOf(f);
        std::string now = follower.Formula(before);
        if (how.Copy)
          now = TableRenamed(now, how.Was, t.Name);
        if (now != before)
          SetText(Mutable(f), now), tree.Changed = true;
      }
    if (totals && !t.Totals) {
      for (const char *kind : {"totalsRowLabel", "totalsRowFunction"})
        xmlUnsetProp(column, X(kind));
      if (xmlNode *f = Mutable(Sub(column, "totalsRowFormula")))
        Remove(f);
    } else if (t.Totals) {
      tree.Changed |= total(column, i);
    }
  }
  if (xmlNode *filter = Mutable(Sub(root, "autoFilter"))) {
    CellRange where = t.Where;
    where.Row1 -= t.Totals && where.Row1 > where.Row0;
    const auto now = DocumentCore::ReadCellName(Text(filter, "ref").value_or(""));
    if (!now || !(*now == where))
      set(filter, "ref", RangeName(where));
    if (others)
      FilterColumns(tree, filter, [&](long id) -> std::optional<long> {
        if (id < 0 || static_cast<size_t>(id) >= ids.size())
          return id;
        const auto it = std::find(t.ColumnIds.begin(), t.ColumnIds.end(), ids[static_cast<size_t>(id)]);
        return it == t.ColumnIds.end() ? std::nullopt : std::optional(long(it - t.ColumnIds.begin()));
      });
    for (const XLSX::ColumnFilter &f : t.Filters)
      if (const auto it = std::find(t.ColumnIds.begin(), t.ColumnIds.end(), f.Column); f.Ours && it != t.ColumnIds.end())
        WriteFilter(filter, long(it - t.ColumnIds.begin()), f, how.From1904), tree.Changed = true;
  }
  for (const xmlNode *state : {Sub(root, "sortState"), Sub(Sub(root, "autoFilter"), "sortState")}) {
    if (!state)
      continue;
    bool there = true;
    for (xmlNode *n = Mutable(state); n && there; n = n == state ? Mutable(Sub(state, "sortCondition")) : Mutable(After(n, "sortCondition")))
      if (const auto r = DocumentCore::ReadCellName(Text(n, "ref").value_or(""))) {
        const auto now = follower.Range(*r);
        there = now.has_value();
        if (now && !(*now == *r))
          xmlSetProp(n, X("ref"), X(RangeName(*now))), tree.Changed = true;
      }
    if (!there)
      Remove(Mutable(state)), tree.Changed = true;
  }
  return tree.Written();
}

// ---------------------------------------------------------------------------
// What's over the cells

std::string Drawing::Written() const {
  xmlChar *text = nullptr;
  int size = 0;
  xmlDocDumpMemoryEnc(Doc, &text, &size, "UTF-8");
  std::string out(text ? reinterpret_cast<const char *>(text) : "", static_cast<size_t>(size));
  xmlFree(text);
  return out;
}

std::set<std::string> LinksIn(const xmlNode *node) {
  std::set<std::string> out;
  auto of = [&](const xmlNode *n) {
    for (const xmlAttr *a = n->properties; a; a = a->next)
      if (a->ns && a->ns->href) {
        const std::string space = reinterpret_cast<const char *>(a->ns->href);
        if (space.find("/relationships") != std::string::npos)
          out.insert(DOCX::TextOf(reinterpret_cast<const xmlNode *>(a)));
      }
  };
  if (!node)
    return out;
  of(node);
  Walk(const_cast<xmlNode *>(node), [&](xmlNode *n) { return of(n), true; });
  return out;
}

std::string AnchorXml(const xmlNode *anchor) {
  xmlDoc *doc = xmlNewDoc(X("1.0"));
  xmlNode *copy = xmlDocCopyNode(const_cast<xmlNode *>(anchor), doc, 1);
  xmlDocSetRootElement(doc, copy);
  // Those declared above it too: a prefix can be named in a value.
  if (xmlNs **all = xmlGetNsList(anchor->doc, anchor)) {
    for (xmlNs **n = all; *n; ++n)
      if ((*n)->prefix && !xmlSearchNs(doc, copy, (*n)->prefix))
        xmlNewNs(copy, (*n)->href, (*n)->prefix);
    xmlFree(all);
  }
  xmlBuffer *buffer = xmlBufferCreate();
  xmlNodeDump(buffer, doc, copy, 0, 0);
  std::string out(reinterpret_cast<const char *>(xmlBufferContent(buffer)), static_cast<size_t>(xmlBufferLength(buffer)));
  xmlBufferFree(buffer);
  xmlFreeDoc(doc);
  return out;
}

std::unique_ptr<Drawing> DrawingAfter(const std::optional<std::string> &xml, const Follower &follower, bool copy) {
  auto out = std::make_unique<Drawing>();
  if (xml)
    out->Doc = DOCX::Parse(*xml);
  if (xml && !out->Doc)
    return nullptr;
  xmlNode *root = out->Doc ? xmlDocGetRootElement(out->Doc) : nullptr;
  auto corner = [](const xmlNode *n) {
    auto number = [&](const char *name) { return DOCX::Number(DOCX::TextOf(Sub(n, name))).value_or(0); };
    return Corner{static_cast<uint32_t>(std::max(0l, number("col"))), static_cast<uint32_t>(std::max(0l, number("row"))), number("colOff"), number("rowOff")};
  };
  // Each anchor, and where it is: written down in it at the end.
  struct Anchored {
    xmlNode *Node;
    uint32_t Key;
    size_t Since; // What it says is as it was then
    Corner Start, Stop, From, To;
    bool Moves, Sizes;
  };
  std::vector<Anchored> all;
  auto anchored = [&](xmlNode *n, uint32_t key, size_t since) {
    Anchored a{n, key, since, {}, {}, {}, {}, false, false};
    const xmlNode *from = Sub(n, "from"), *to = Sub(n, "to");
    const std::string moves = Text(n, "editAs").value_or("twoCell");
    a.Moves = from && moves != "absolute";
    a.Sizes = to && moves == "twoCell";
    if (from)
      a.Start = a.From = corner(from), a.Stop = a.To = to ? corner(to) : a.Start;
    return a;
  };
  uint32_t key = 0;
  for (xmlNode *n = root ? root->children : nullptr; n; n = n->next)
    if (n->type == XML_ELEMENT_NODE)
      all.push_back(anchored(n, key++, 0));
  const std::vector<Move> &log = follower.Log();
  Through(log, follower.Id(), [&](const Move &move, uint32_t on) {
    if (on != move.Id)
      return;
    auto found = std::find_if(all.begin(), all.end(), [&](const Anchored &a) { return a.Key == move.Object; });
    switch (move.What) {
    case Move::Kind::Object: {
      xmlDoc *doc = DOCX::Parse(move.Xml);
      xmlNode *made = doc ? xmlDocGetRootElement(doc) : nullptr;
      if (made && !root) {
        // A sheet's first: a drawing as this one's is written.
        out->Doc = xmlNewDoc(X("1.0"));
        out->Doc->standalone = 1;
        root = xmlNewDocNode(out->Doc, nullptr, X("wsDr"), nullptr);
        xmlDocSetRootElement(out->Doc, root);
        if (made->ns)
          xmlSetNs(root, xmlNewNs(root, made->ns->href, X("xdr")));
      }
      if (made) {
        xmlNode *node = xmlDocCopyNode(made, out->Doc, 1);
        const size_t since = static_cast<size_t>(&move - log.data()) + 1;
        if (found != all.end()) {
          xmlAddPrevSibling(found->Node, node);
          Remove(found->Node);
          *found = anchored(node, move.Object, since);
        } else {
          xmlAddChild(root, node);
          all.push_back(anchored(node, move.Object, since));
        }
        out->More.insert(move.Links.begin(), move.Links.end());
        out->Changed = true;
      }
      if (doc)
        xmlFreeDoc(doc);
      return;
    }
    case Move::Kind::ObjectGone:
      if (found != all.end()) {
        Remove(found->Node);
        all.erase(found);
        out->Changed = true;
      }
      return;
    case Move::Kind::ObjectOrder: {
      std::vector<Anchored> now;
      for (uint32_t k : move.Keys)
        for (const Anchored &a : all)
          if (a.Key == k)
            now.push_back(a);
      for (const Anchored &a : all)
        if (std::find(move.Keys.begin(), move.Keys.end(), a.Key) == move.Keys.end())
          now.push_back(a);
      for (const Anchored &a : now) {
        xmlUnlinkNode(a.Node);
        xmlAddChild(root, a.Node);
      }
      all = std::move(now);
      out->Changed = true;
      return;
    }
    default:
      std::erase_if(all, [&](Anchored &a) {
        if (!a.Moves || AnchorAfter(move, a.From, a.To, a.Sizes))
          return false;
        Remove(a.Node);
        out->Changed = true;
        return true;
      });
    }
  });
  if (!root)
    return nullptr;
  auto put = [&](const xmlNode *n, const Corner &was, const Corner &now) {
    if (was.Column != now.Column)
      SetNumber(Sub(n, "col"), std::to_string(now.Column)), out->Changed = true;
    if (was.Row != now.Row)
      SetNumber(Sub(n, "row"), std::to_string(now.Row)), out->Changed = true;
    if (was.X != now.X && Sub(n, "colOff"))
      SetNumber(Sub(n, "colOff"), std::to_string(now.X)), out->Changed = true;
    if (was.Y != now.Y && Sub(n, "rowOff"))
      SetNumber(Sub(n, "rowOff"), std::to_string(now.Y)), out->Changed = true;
  };
  for (Anchored &a : all) {
    bool slicer = false;
    if (copy)
      Walk(a.Node, [&](xmlNode *n) { return slicer |= Local(n) == "slicer" || Local(n) == "timeslicer", !slicer; });
    if (slicer) {
      Remove(a.Node), out->Changed = true;
      continue;
    }
    if (a.Moves) {
      put(Sub(a.Node, "from"), a.Start, a.From);
      if (const xmlNode *to = Sub(a.Node, "to"))
        put(to, a.Stop, a.To);
    }
    Walk(a.Node, [&](xmlNode *n) {
      if (const auto link = Text(n, "textlink"); link && !link->empty())
        if (const std::string now = follower.Formula(*link, true, a.Since); now != *link)
          xmlSetProp(n, X("textlink"), X(now)), out->Changed = true;
      return true;
    });
    out->Keys.push_back(a.Key);
  }
  return out;
}

std::optional<std::string> ChartAfter(const std::string &given, const Follower &follower, const std::string &part) {
  // From what it was last made, if it was.
  const std::vector<Move> &log = follower.Log();
  const std::string *xml = &given;
  size_t since = 0;
  Through(log, follower.Id(), [&](const Move &move, uint32_t on) {
    if (move.What == Move::Kind::Chart && on == move.Id && move.Name == part)
      xml = &move.Xml, since = static_cast<size_t>(&move - log.data()) + 1;
  });
  Tree tree(*xml);
  Walk(tree.Root(), [&](xmlNode *n) {
    const std::string name = Local(n);
    if (name == "f") {
      const std::string was = DOCX::TextOf(n), now = follower.Formula(was, true, since);
      if (was != now)
        SetText(n, now), tree.Changed = true;
      return false;
    }
    if (name == "pivotSource") { // "[Book.xlsx]Sheet1!PivotTable1"
      if (const xmlNode *source = Sub(n, "name")) {
        const std::string was = DOCX::TextOf(source);
        const size_t open = was.find(']'), mark = was.rfind('!');
        if (open != std::string::npos && mark != std::string::npos && mark > open)
          if (const std::string sheet = was.substr(open + 1, mark - open - 1), now = follower.SheetName(sheet, since); now != sheet)
            SetText(Mutable(source), was.substr(0, open + 1) + now + was.substr(mark)), tree.Changed = true;
      }
      return false;
    }
    return true;
  });
  auto written = tree.Written();
  return !written && since ? std::optional(*xml) : written;
}

std::optional<std::string> CommentsAfter(const std::string &xml, const Follower &follower) {
  Tree tree(xml);
  Walk(tree.Root(), [&](xmlNode *n) {
    if (Local(n) != "comment" && Local(n) != "threadedComment")
      return true;
    const auto at = DocumentCore::ReadCellName(Text(n, "ref").value_or(""));
    if (!at)
      return false;
    const auto now = follower.Range(*at);
    if (!now)
      Remove(n), tree.Changed = true;
    else if (!(*now == *at))
      xmlSetProp(n, X("ref"), X(RangeName(*now))), tree.Changed = true;
    return false;
  });
  return tree.Written();
}

// The boxes of notes and old controls: not always XML as it should be, so
// taken as text.
std::optional<std::string> NotesDrawingAfter(const std::string &vml, const Follower &follower) {
  std::string out;
  bool changed = false;
  size_t copied = 0;
  for (size_t at = 0; (at = vml.find("<v:shape ", at)) != std::string::npos;) {
    size_t end = vml.find("</v:shape>", at);
    if (end == std::string::npos)
      break;
    end += 10;
    std::string shape = vml.substr(at, end - at);
    auto inside = [&](const std::string &name, size_t &from, size_t &to) {
      from = shape.find("<x:" + name + ">");
      if (from == std::string::npos)
        return false;
      from += name.size() + 4;
      to = shape.find('<', from);
      return to != std::string::npos;
    };
    size_t from = 0, to = 0;
    bool there = true, touched = false;
    size_t r0 = 0, r1 = 0, c0 = 0, c1 = 0;
    if (inside("Row", r0, r1) && inside("Column", c0, c1)) {
      const CellRef cell{static_cast<uint32_t>(std::max(0l, std::atol(shape.c_str() + r0))), static_cast<uint32_t>(std::max(0l, std::atol(shape.c_str() + c0)))};
      const auto now = follower.Range({cell.Row, cell.Column, cell.Row, cell.Column});
      there = now.has_value();
      if (now && !(CellRef{now->Row0, now->Column0} == cell)) {
        touched = true;
        // (The later one first, so that the other's place stays.)
        if (r0 > c0) {
          shape.replace(r0, r1 - r0, std::to_string(now->Row0));
          shape.replace(c0, c1 - c0, std::to_string(now->Column0));
        } else {
          shape.replace(c0, c1 - c0, std::to_string(now->Column0));
          shape.replace(r0, r1 - r0, std::to_string(now->Row0));
        }
      }
    }
    if (there && inside("Anchor", from, to)) {
      long n[8] = {};
      if (std::sscanf(shape.c_str() + from, " %ld , %ld , %ld , %ld , %ld , %ld , %ld , %ld", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5], &n[6], &n[7]) == 8 &&
          std::all_of(n, n + 8, [](long v) { return v >= 0; })) {
        const Corner a{static_cast<uint32_t>(n[0]), static_cast<uint32_t>(n[2]), n[1], n[3]}, b{static_cast<uint32_t>(n[4]), static_cast<uint32_t>(n[6]), n[5], n[7]};
        Corner x = a, y = b;
        follower.Anchor(x, y, false);
        if (x.Column != a.Column || x.Row != a.Row || y.Column != b.Column || y.Row != b.Row || x.X != a.X || x.Y != a.Y) {
          touched = true;
          std::string text;
          for (const int64_t v : {int64_t(x.Column), x.X, int64_t(x.Row), x.Y, int64_t(y.Column), y.X, int64_t(y.Row), y.Y})
            text += (text.empty() ? "" : ", ") + std::to_string(v);
          shape.replace(from, to - from, text);
        }
      }
    }
    if (touched || !there) {
      changed = true;
      out.append(vml, copied, at - copied);
      if (there)
        out += shape;
      copied = end;
    }
    at = end;
  }
  if (!changed)
    return {};
  out.append(vml, copied, std::string::npos);
  return out;
}

// What a pivot table's lines are, as its part says them.
static void WriteLines(xmlNode *root, const char *name, const std::vector<XLSX::Pivot::Line> &lines) {
  xmlNode *list = Mutable(Sub(root, name));
  if (!list)
    return;
  while (list->children)
    Remove(list->children);
  if (lines.empty()) {
    Remove(list);
    return;
  }
  xmlSetProp(list, X("count"), X(std::to_string(lines.size())));
  for (size_t n = 0; n < lines.size(); ++n) {
    const XLSX::Pivot::Line &line = lines[n];
    xmlNode *i = xmlNewChild(list, list->ns, X("i"), nullptr);
    if (line.Type != 'd')
      xmlSetProp(i, X("t"), X(line.Type == 'g' ? "grand" : line.Type == 'b' ? "blank" : "default"));
    const size_t same = line.Type == 'g' ? 0 : LineStart(lines, n);
    if (same)
      xmlSetProp(i, X("r"), X(std::to_string(same)));
    if (line.Data)
      xmlSetProp(i, X("i"), X(std::to_string(line.Data)));
    for (size_t k = same; k < line.Items.size() && (line.Items[k] >= 0 || (line.Type == 'g' && k == 0)); ++k) {
      xmlNode *x = xmlNewChild(i, list->ns, X("x"), nullptr);
      if (line.Items[k] > 0)
        xmlSetProp(x, X("v"), X(std::to_string(line.Items[k])));
    }
  }
}

// What's filtered out of a pivot table, and what it shows for that.
static void Refilter(Tree &tree, const XLSX::Pivot &pivot) {
  xmlNode *root = tree.Root();
  tree.Changed = true;
  if (xmlNode *location = Mutable(Sub(root, "location")))
    xmlSetProp(location, X("ref"), X(RangeName(pivot.Where)));
  size_t at = 0;
  for (const xmlNode *n = Sub(Sub(root, "pivotFields"), "pivotField"); n; n = After(n, "pivotField"), ++at) {
    xmlNode *field = Mutable(n);
    const auto it = pivot.Hidden.find(at);
    const bool some = it != pivot.Hidden.end() && !it->second.empty();
    xmlNode *items = Mutable(Sub(field, "items"));
    const auto idle = pivot.Idle.find(at);
    if (!items && some && idle != pivot.Idle.end()) {
      // (Its items weren't listed: nothing was asked of them yet.)
      items = xmlNewNode(field->ns, X("items"));
      if (field->children)
        xmlAddPrevSibling(field->children, items);
      else
        xmlAddChild(field, items);
      const size_t count = at < pivot.Counts.size() ? pivot.Counts[at] : 0;
      for (size_t i = 0; i < count; ++i)
        xmlSetProp(xmlNewChild(items, field->ns, X("item"), nullptr), X("x"), X(std::to_string(i)));
      const bool total = DOCX::IsTrue(Text(field, "defaultSubtotal").value_or("1"));
      if (total)
        xmlSetProp(xmlNewChild(items, field->ns, X("item"), nullptr), X("t"), X("default"));
      xmlSetProp(items, X("count"), X(std::to_string(count + total)));
    }
    if (!items)
      continue;
    xmlNode *page = nullptr;
    for (const xmlNode *p = Sub(Sub(root, "pageFields"), "pageField"); p; p = After(p, "pageField"))
      if (Whole(p, "fld") == static_cast<long>(at))
        page = Mutable(p);
    long place = 0, shown = 0, only = -1;
    for (const xmlNode *i = Sub(items, "item"); i; i = After(i, "item"), ++place)
      if (Text(i, "t").value_or("data") == "data" && (!some || !it->second.count(static_cast<int>(Whole(i, "x").value_or(-1)))))
        ++shown, only = place;
    // A page's field that shows one item says just which.
    const bool one = page && some && shown == 1;
    if (page) {
      if (one)
        xmlSetProp(page, X("item"), X(std::to_string(only)));
      else
        xmlUnsetProp(page, X("item"));
      if (one)
        xmlUnsetProp(field, X("multipleItemSelectionAllowed"));
      else if (some)
        xmlSetProp(field, X("multipleItemSelectionAllowed"), X("1"));
    }
    for (const xmlNode *i = Sub(items, "item"); i; i = After(i, "item"))
      if (some && !one && Text(i, "t").value_or("data") == "data" && it->second.count(static_cast<int>(Whole(i, "x").value_or(-1))))
        xmlSetProp(Mutable(i), X("h"), X("1"));
      else
        xmlUnsetProp(Mutable(i), X("h"));
  }
  WriteLines(root, "rowItems", pivot.Rows);
  WriteLines(root, "colItems", pivot.Columns);
}

std::optional<std::string> SlicerCacheAfter(const std::string &xml, const std::function<const XLSX::Pivot *(long, const std::string &)> &pivots) {
  Tree tree(xml);
  const xmlNode *root = tree.Root();
  const std::string field = Text(root, "sourceName").value_or("");
  for (const xmlNode *p = Sub(Sub(root, "pivotTables"), "pivotTable"); p; p = After(p, "pivotTable")) {
    const XLSX::Pivot *pivot = pivots(Whole(p, "tabId").value_or(-1), Text(p, "name").value_or(""));
    if (!pivot || !pivot->Refiltered)
      continue;
    for (size_t f = 0; f < pivot->Fields.size(); ++f) {
      if (pivot->Fields[f].Name != field)
        continue;
      const auto hidden = pivot->Hidden.find(f), idle = pivot->Idle.find(f);
      auto flag = [&](xmlNode *n, const char *name, bool on) {
        if (on == DOCX::IsTrue(Text(n, name).value_or("0")))
          return;
        on ? (void)xmlSetProp(n, X(name), X("1")) : (void)xmlUnsetProp(n, X(name));
        tree.Changed = true;
      };
      for (const xmlNode *i = Sub(Sub(Sub(Sub(root, "data"), "tabular"), "items"), "i"); i; i = After(i, "i")) {
        const int x = static_cast<int>(Whole(i, "x").value_or(-1));
        flag(Mutable(i), "s", hidden == pivot->Hidden.end() || !hidden->second.count(x));
        if (idle != pivot->Idle.end())
          flag(Mutable(i), "nd", idle->second.count(x) > 0);
      }
    }
  }
  return tree.Written();
}

std::optional<std::string> PivotAfter(const std::string &xml, const Follower &follower, const XLSX::Pivot *pivot) {
  Tree tree(xml);
  xmlNode *location = Mutable(Sub(tree.Root(), "location"));
  const auto at = DocumentCore::ReadCellName(Text(location, "ref").value_or(""));
  if (at)
    if (const auto now = follower.Range(*at); now && !(*now == *at))
      xmlSetProp(location, X("ref"), X(RangeName(*now))), tree.Changed = true;
  if (pivot && pivot->Refiltered && tree.Root())
    Refilter(tree, *pivot);
  return tree.Written();
}

std::optional<std::string> PivotSourceAfter(const std::string &xml, const std::vector<Move> &log) {
  Tree tree(xml);
  xmlNode *source = Mutable(Sub(Sub(tree.Root(), "cacheSource"), "worksheetSource"));
  const auto sheet = Text(source, "sheet"), ref = Text(source, "ref");
  if (!sheet || DOCX::Attr(source, DOCX::Ns::R, "id"))
    return {};
  const std::string was = QuotedSheet(*sheet) + "!" + ref.value_or("A1"), now = FormulaNow(log, NoSheet, was, false);
  const size_t mark = now.rfind('!');
  if (now == was || now.find("#REF!") != std::string::npos || mark == std::string::npos)
    return {};
  std::string name = now.substr(0, mark);
  if (name.size() > 1 && name.front() == '\'') {
    name = name.substr(1, name.size() - 2);
    for (size_t i = 0; (i = name.find("''", i)) != std::string::npos; ++i)
      name.erase(i, 1);
  }
  xmlSetProp(source, X("sheet"), X(name));
  if (ref)
    xmlSetProp(source, X("ref"), X(now.substr(mark + 1)));
  tree.Changed = true;
  return tree.Written();
}

std::optional<std::string> ControlAfter(const std::string &xml, const Follower &follower) {
  Tree tree(xml);
  xmlNode *root = tree.Root();
  for (const char *name : {"fmlaLink", "fmlaRange", "fmlaGroup", "fmlaTxbx"})
    if (const auto was = Text(root, name))
      if (const std::string now = follower.Formula(*was); now != *was)
        xmlSetProp(root, X(name), X(now)), tree.Changed = true;
  return tree.Written();
}

} // namespace XLSXEdit
