#include "XLSXEdit/PivotMake.h"

#include "XLSX/Formula.h"
#include "XLSX/Nodes.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace XLSXEdit {

using XLSX::After;
using XLSX::CellKind;
using XLSX::Flag;
using XLSX::Named;
using XLSX::Real;
using XLSX::Sub;
using XLSX::Text;
using XLSX::Whole;
using Line = XLSX::Pivot::Line;

// ---------------------------------------------------------------------------
// What it read

static PivotValue ValueOf(const xmlNode *n, bool from1904) {
  PivotValue v;
  const std::string text = Text(n, "v").value_or("");
  if (Named(n, "n"))
    v.Kind = CellKind::Number, v.Number = DOCX::Real(text).value_or(0);
  else if (Named(n, "d"))
    v.Kind = CellKind::Number, v.Number = XLSX::IsoDate(text, from1904);
  else if (Named(n, "b"))
    v.Kind = CellKind::Bool, v.Number = DOCX::IsTrue(text);
  else if (Named(n, "e"))
    v.Kind = CellKind::Error, v.Text = text;
  else if (Named(n, "s"))
    v.Kind = CellKind::Text, v.Text = XLSX::Unmarked(text);
  return v;
}

int PivotCache::ItemOf(size_t field, size_t record) const {
  const Field &f = Fields[field];
  if (f.Groups.empty())
    return record < f.Records.size() && static_cast<size_t>(f.Records[record]) < f.Shared ? f.Records[record] : -1;
  const Field &base = Fields[f.Base];
  if (record >= base.Records.size())
    return -1;
  const size_t value = static_cast<size_t>(base.Records[record]);
  return value < f.GroupOf.size() ? f.GroupOf[value] : -1;
}

// Which group of a field's a value is in: before the first, one of them,
// or after the last.
static int GroupFor(const PivotValue &v, const xmlNode *range, size_t groups, bool from1904) {
  if (v.Kind == CellKind::Empty)
    return 0; // (It's called so, then.)
  if (v.Kind != CellKind::Number || groups < 2)
    return -1;
  const int last = static_cast<int>(groups) - 1;
  const std::string by = Text(range, "groupBy").value_or("range");
  const double step = std::max(1e-9, Real(range, "groupInterval").value_or(1));
  if (by == "range") {
    const double from = Real(range, "startNum").value_or(0), to = Real(range, "endNum").value_or(0);
    if (v.Number < from)
      return 0;
    return v.Number > to ? last : std::min(last, 1 + static_cast<int>(std::floor((v.Number - from) / step + 1e-9)));
  }
  const double from = XLSX::IsoDate(Text(range, "startDate").value_or(""), from1904), to = XLSX::IsoDate(Text(range, "endDate").value_or(""), from1904);
  if (v.Number < from)
    return 0;
  if (v.Number >= to)
    return last;
  if (by == "days" && step > 1)
    return std::min(last, 1 + static_cast<int>(std::floor((v.Number - from) / step + 1e-9)));
  const double whole = std::floor(v.Number + 1e-9);
  auto day = [&](double serial) {
    GDate d;
    g_date_clear(&d, 1);
    // (Day 60 of 1900 is one there never was.)
    g_date_set_julian(&d, static_cast<guint32>(serial + (from1904 ? 695056 : serial < 60 ? 693595 : 693594)));
    return d;
  };
  const GDate d = day(whole);
  const long seconds = std::lround((v.Number - whole) * 86400);
  int at = -1;
  if (by == "seconds")
    at = 1 + static_cast<int>(seconds % 60);
  else if (by == "minutes")
    at = 1 + static_cast<int>(seconds / 60 % 60);
  else if (by == "hours")
    at = 1 + static_cast<int>(seconds / 3600 % 24);
  else if (by == "days") {
    // (Every year as if it had a 29 February.)
    static const int before[] = {0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335};
    at = before[g_date_get_month(&d) - 1] + g_date_get_day(&d);
  } else if (by == "months")
    at = g_date_get_month(&d);
  else if (by == "quarters")
    at = (g_date_get_month(&d) + 2) / 3;
  else if (by == "years") {
    const GDate first = day(std::floor(from));
    at = 1 + g_date_get_year(&d) - g_date_get_year(&first);
  }
  return at < 0 || at > last ? -1 : at;
}

std::shared_ptr<PivotCache> ReadPivotCache(const DOCX::Package &package, const std::string &part, bool from1904) {
  auto out = std::make_shared<PivotCache>();
  const DOCX::ParsedPart definition(package, part);
  const xmlNode *root = definition ? xmlDocGetRootElement(definition.Doc()) : nullptr;
  const DOCX::ParsedPart records(package, package.Related(part, "pivotCacheRecords"));
  if (!root || !records) {
    out->Fault = "the workbook doesn't keep what it's made from";
    return out;
  }
  if (Sub(root, "calculatedItems")) {
    out->Fault = "it has items worked out by formulas";
    return out;
  }
  std::vector<size_t> stored; // Those the records have
  std::vector<const xmlNode *> groups;
  for (const xmlNode *f = Sub(Sub(root, "cacheFields"), "cacheField"); f; f = After(f, "cacheField")) {
    PivotCache::Field field;
    field.Name = Text(f, "name").value_or("");
    field.Formula = Text(f, "formula").has_value();
    const xmlNode *shared = Sub(f, "sharedItems");
    for (const xmlNode *n = shared ? shared->children : nullptr; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE)
        field.Values.push_back(ValueOf(n, from1904));
    field.Shared = field.Values.size();
    if (Flag(f, "databaseField", true))
      stored.push_back(out->Fields.size());
    groups.push_back(Sub(f, "fieldGroup"));
    out->Fields.push_back(std::move(field));
  }
  for (const xmlNode *r = Sub(xmlDocGetRootElement(records.Doc()), "r"); r; r = After(r, "r")) {
    size_t i = 0;
    for (const xmlNode *n = r->children; n && i < stored.size(); n = n->next) {
      if (n->type != XML_ELEMENT_NODE)
        continue;
      PivotCache::Field &f = out->Fields[stored[i++]];
      if (Named(n, "x")) {
        f.Records.push_back(static_cast<int>(std::clamp<long>(Whole(n, "v").value_or(0), 0, std::max<long>(0, long(f.Shared) - 1))));
        continue;
      }
      f.Records.push_back(static_cast<int>(f.Values.size()));
      f.Values.push_back(ValueOf(n, from1904));
    }
    for (; i < stored.size(); ++i) {
      PivotCache::Field &f = out->Fields[stored[i]];
      f.Records.push_back(static_cast<int>(f.Values.size()));
      f.Values.emplace_back();
    }
    ++out->Count;
  }
  for (size_t i = 0; i < groups.size(); ++i) {
    const xmlNode *items = Sub(groups[i], "groupItems");
    if (!items)
      continue;
    PivotCache::Field &f = out->Fields[i];
    for (const xmlNode *n = items->children; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE)
        f.Groups.push_back(ValueOf(n, from1904));
    f.Base = static_cast<size_t>(std::clamp<long>(Whole(groups[i], "base").value_or(long(i)), 0, long(out->Fields.size()) - 1));
    const std::vector<PivotValue> &values = out->Fields[f.Base].Values;
    if (const xmlNode *pairs = Sub(groups[i], "discretePr")) {
      for (const xmlNode *x = Sub(pairs, "x"); x; x = After(x, "x"))
        f.GroupOf.push_back(static_cast<int>(Whole(x, "v").value_or(0)));
    } else {
      for (const PivotValue &v : values)
        f.GroupOf.push_back(GroupFor(v, Sub(groups[i], "rangePr"), f.Groups.size(), from1904));
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// What it's to show

bool PivotMaker::Open(const std::string &xml, std::shared_ptr<PivotCache> cache, std::string &error) {
  m_Cache = std::move(cache);
  const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(xml), xmlFreeDoc);
  const xmlNode *root = doc ? xmlDocGetRootElement(doc.get()) : nullptr;
  auto no = [&](const std::string &why) {
    error = "This pivot table can't be worked out again here: " + why;
    return false;
  };
  if (!root)
    return no("it's damaged");
  if (!m_Cache->Fault.empty())
    return no(m_Cache->Fault);
  if (Sub(root, "filters"))
    return no("it has filters by value or by label");
  if (Flag(root, "mergeItem", false))
    return no("its labels are in merged cells");
  if (const auto grand = Text(root, "grandTotalCaption"))
    m_Words.Grand = *grand;
  const xmlNode *location = Sub(root, "location");
  m_FirstRow = static_cast<uint32_t>(std::clamp<long>(Whole(location, "firstDataRow").value_or(1), 0, 1000));
  m_FirstColumn = static_cast<uint32_t>(std::clamp<long>(Whole(location, "firstDataCol").value_or(1), 0, 1000));

  for (const xmlNode *f = Sub(Sub(root, "pivotFields"), "pivotField"); f; f = After(f, "pivotField")) {
    const size_t at = m_Fields.size();
    if (at >= m_Cache->Fields.size())
      return no("its fields aren't those it was made from");
    Field field;
    field.Compact = Flag(f, "compact", true);
    field.Outline = Flag(f, "outline", true);
    field.Top = Flag(f, "subtotalTop", true);
    field.Gap = Flag(f, "insertBlankRow", false);
    const bool used = Text(f, "axis").has_value();
    for (const xmlNode *e = Sub(Sub(f, "extLst"), "ext"); e; e = After(e, "ext"))
      field.Repeats |= Flag(Sub(e, "pivotField"), "fillDownLabels", false);
    if (used && Flag(f, "autoShow", false))
      return no("it only shows its top items");
    for (const xmlNode *i = Sub(Sub(f, "items"), "item"); i; i = After(i, "item")) {
      const std::string type = Text(i, "t").value_or("data");
      if (type == "default") {
        field.Subtotal = true;
        continue;
      }
      if (type != "data")
        return no("it has subtotals of its own kinds");
      Item item;
      item.Value = static_cast<int>(Whole(i, "x").value_or(-1));
      item.Name = Text(i, "n").value_or("");
      item.Open = Flag(i, "sd", true);
      if (Flag(i, "h", false))
        m_Filter[at].insert(item.Value);
      field.Items.push_back(std::move(item));
    }
    if (const xmlNode *by = Sub(Sub(f, "autoSortScope"), "pivotArea")) {
      const xmlNode *of = Sub(Sub(by, "references"), "reference");
      if (!of || After(of, "reference") || Text(of, "field").value_or("") != "4294967294")
        return no("it's sorted by one of its columns");
      field.SortBy = static_cast<int>(Whole(Sub(of, "x"), "v").value_or(0));
      field.Descending = Text(f, "sortType").value_or("") == "descending";
    }
    m_Fields.push_back(std::move(field));
  }
  for (const xmlNode *d = Sub(Sub(root, "dataFields"), "dataField"); d; d = After(d, "dataField")) {
    Datum datum{Text(d, "name").value_or(""), Text(d, "subtotal").value_or("sum"), Text(d, "showDataAs").value_or("normal"),
                static_cast<size_t>(std::max(0l, Whole(d, "fld").value_or(0)))};
    if (datum.Field >= m_Cache->Fields.size())
      return no("it's damaged");
    if (m_Cache->Fields[datum.Field].Formula)
      return no("it has a field worked out by a formula");
    if (datum.As != "normal" && datum.As != "percentOfTotal" && datum.As != "percentOfRow" && datum.As != "percentOfCol")
      return no("it shows values as differences or running totals");
    if (Sub(d, "extLst"))
      for (const xmlNode *e = Sub(Sub(d, "extLst"), "ext"); e; e = After(e, "ext"))
        if (Text(Sub(e, "dataField"), "pivotShowAs"))
          return no("it shows values as shares of others");
    m_Data.push_back(std::move(datum));
  }
  auto axis = [&](const char *name, std::vector<int> &out) {
    for (const xmlNode *f = Sub(Sub(root, name), "field"); f; f = After(f, "field")) {
      const long x = Whole(f, "x").value_or(0);
      if (x != -2 && (x < 0 || static_cast<size_t>(x) >= m_Fields.size()))
        return false;
      out.push_back(static_cast<int>(x));
    }
    return true;
  };
  if (!axis("rowFields", m_Rows) || !axis("colFields", m_Columns))
    return no("it's damaged");
  // The data fields themselves, among the rows: as the table is.
  Field data;
  data.Compact = Flag(root, "compact", true);
  data.Outline = Flag(root, "outline", false);
  m_Fields.push_back(std::move(data));
  auto total = [&](const char *name) {
    for (const xmlNode *i = Sub(Sub(root, name), "i"); i; i = After(i, "i"))
      if (Text(i, "t").value_or("") == "grand")
        return true;
    return false;
  };
  m_RowTotal = total("rowItems");
  m_ColumnTotal = total("colItems");
  // One item of a page's field is all it shows.
  for (const xmlNode *p = Sub(Sub(root, "pageFields"), "pageField"); p; p = After(p, "pageField")) {
    const long f = Whole(p, "fld").value_or(-1);
    const auto one = Whole(p, "item");
    if (f < 0 || static_cast<size_t>(f) + 1 >= m_Fields.size())
      return no("it's damaged");
    if (!one)
      continue;
    const std::vector<Item> &items = m_Fields[static_cast<size_t>(f)].Items;
    if (*one < 0 || static_cast<size_t>(*one) >= items.size())
      return no("it's damaged");
    std::set<int> &hidden = m_Filter[static_cast<size_t>(f)];
    hidden.clear();
    for (const Item &i : items)
      if (i.Value != items[static_cast<size_t>(*one)].Value)
        hidden.insert(i.Value);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Working it out

struct PivotMaker::Sum {
  size_t Any = 0, Numbers = 0; // Not empty; and numbers
  double Total = 0, Mean = 0, Spread = 0, Least = std::numeric_limits<double>::infinity(), Most = -std::numeric_limits<double>::infinity(), Product = 1;
  std::string Fault;

  void Add(const PivotValue &v) {
    if (v.Kind == CellKind::Empty)
      return;
    ++Any;
    if (v.Kind == CellKind::Error && Fault.empty())
      Fault = v.Text;
    if (v.Kind != CellKind::Number)
      return;
    ++Numbers;
    Total += v.Number;
    const double off = v.Number - Mean;
    Mean += off / double(Numbers);
    Spread += off * (v.Number - Mean);
    Least = std::min(Least, v.Number), Most = std::max(Most, v.Number);
    Product *= v.Number;
  }
  PivotValue Of(const std::string &how) const {
    PivotValue v;
    if (!Any)
      return v;
    v.Kind = CellKind::Number;
    auto fault = [&](const std::string &text) { v.Kind = CellKind::Error, v.Text = text; };
    const double n = double(Numbers);
    if (how == "count")
      v.Number = double(Any);
    else if (how == "countNums")
      v.Number = n;
    else if (!Fault.empty())
      fault(Fault);
    else if (how == "sum")
      v.Number = Total;
    else if (how == "average")
      Numbers ? void(v.Number = Total / n) : fault("#DIV/0!");
    else if (how == "min")
      v.Number = Numbers ? Least : 0;
    else if (how == "max")
      v.Number = Numbers ? Most : 0;
    else if (how == "product")
      v.Number = Numbers ? Product : 0;
    else if (how == "stdDev")
      Numbers > 1 ? void(v.Number = std::sqrt(Spread / (n - 1))) : fault("#DIV/0!");
    else if (how == "var")
      Numbers > 1 ? void(v.Number = Spread / (n - 1)) : fault("#DIV/0!");
    else if (how == "stdDevp")
      Numbers ? void(v.Number = std::sqrt(Spread / n)) : fault("#DIV/0!");
    else if (how == "varp")
      Numbers ? void(v.Number = Spread / n) : fault("#DIV/0!");
    return v;
  }
};

// The rows, or the columns: the items there are, each inside another, and
// the lines they're laid out in.
struct PivotMaker::Side {
  bool Down = false;
  const std::vector<int> &Fields; // -2 where the data fields are
  struct Node {
    std::map<int, size_t> In; // By where the item is in its field
  };
  std::vector<Node> Nodes = std::vector<Node>(1);
  std::vector<Line> Lines;
  std::vector<size_t> Of;       // Lines' nodes
  std::vector<char> Shows;      // Whether a line has values
  std::function<double(size_t node, int datum)> Weight; // To sort by
  std::map<std::vector<int>, size_t> Was;               // Which line some items came first in
};

void PivotMaker::Lay(Side &side, size_t level, size_t node, Line &line) const {
  const int which = side.Fields[level];
  const bool last = level + 1 == side.Fields.size();
  const Field &f = which == -2 ? m_Fields.back() : m_Fields[static_cast<size_t>(which)];
  const bool outline = side.Down && f.Outline;
  auto put = [&](size_t of, char type, bool shows) {
    Line made = line;
    std::fill(made.Items.begin() + long(level) + 1, made.Items.end(), -1);
    made.Type = type;
    made.Total = type != 'd';
    side.Lines.push_back(std::move(made));
    side.Of.push_back(of);
    side.Shows.push_back(shows);
  };
  // Whether the data fields are farther in.
  const bool data = std::find(side.Fields.begin() + long(level) + 1, side.Fields.end(), -2) != side.Fields.end();
  if (which == -2) {
    for (size_t d = 0; d < m_Data.size(); ++d) {
      line.Items[level] = static_cast<int>(d);
      line.Data = static_cast<int>(d);
      if (last) {
        put(node, 'd', true);
        continue;
      }
      if (outline)
        put(node, 'd', true);
      Lay(side, level + 1, node, line);
    }
    line.Data = 0;
    return;
  }
  std::vector<std::pair<int, size_t>> in(side.Nodes[node].In.begin(), side.Nodes[node].In.end());
  if (f.SortBy >= 0) {
    // (Excel leaves those with the same value in the order they were in.)
    std::map<size_t, double> weight;
    std::map<size_t, size_t> was;
    std::vector<int> items(line.Items.begin(), line.Items.begin() + long(level) + 1);
    for (const auto &[item, child] : in) {
      items[level] = item;
      const auto it = side.Was.find(items);
      was[child] = it == side.Was.end() ? SIZE_MAX : it->second;
      weight[child] = side.Weight(child, f.SortBy);
    }
    std::stable_sort(in.begin(), in.end(), [&](const auto &a, const auto &b) { return was[a.second] < was[b.second]; });
    std::stable_sort(in.begin(), in.end(), [&](const auto &a, const auto &b) {
      return f.Descending ? weight[a.second] > weight[b.second] : weight[a.second] < weight[b.second];
    });
  }
  const int datum = line.Data;
  for (const auto &[item, child] : in) {
    line.Items[level] = item;
    line.Data = datum;
    if (last || !f.Items[static_cast<size_t>(item)].Open) {
      put(child, 'd', true);
      continue;
    }
    const bool top = outline && f.Top && !data;
    if (outline)
      put(child, 'd', top && f.Subtotal);
    Lay(side, level + 1, child, line);
    line.Items[level] = item;
    if (f.Subtotal && !top)
      for (size_t d = 0; d < (data ? m_Data.size() : 1); ++d) {
        line.Data = data ? static_cast<int>(d) : datum;
        put(child, 's', true);
      }
    line.Data = datum;
    if (f.Gap && side.Down)
      put(child, 'b', false);
  }
}

std::set<int> PivotMaker::WithoutData(const PivotFilter &filter, size_t field) const {
  std::set<int> out;
  for (size_t i = 0; i < m_Cache->ItemsOf(field).size(); ++i)
    out.insert(static_cast<int>(i));
  for (size_t r = 0; r < m_Cache->Count; ++r) {
    bool in = true;
    for (const auto &[f, hidden] : filter)
      in = in && (f == field || !hidden.count(m_Cache->ItemOf(f, r)));
    if (in)
      out.erase(m_Cache->ItemOf(field, r));
  }
  return out;
}

std::vector<uint32_t> PivotMaker::Places() const {
  std::vector<uint32_t> out;
  uint32_t at = 0;
  for (int f : m_Rows) {
    out.push_back(at);
    const Field &field = f < 0 ? m_Fields.back() : m_Fields[static_cast<size_t>(f)];
    at += field.Compact && field.Outline ? 0 : 1;
  }
  return out;
}

void PivotMaker::Learn(const XLSX::Pivot &now, const std::function<std::string(uint32_t, uint32_t)> &text) {
  const std::vector<uint32_t> place = Places();
  const uint32_t heads = static_cast<uint32_t>(m_Columns.size());
  for (const bool down : {true, false}) {
    const std::vector<int> &fields = down ? m_Rows : m_Columns;
    const std::vector<Line> &lines = down ? now.Rows : now.Columns;
    if (fields.empty() || (!down && heads > m_FirstRow) || (m_Data.size() > 1 && std::find(fields.begin(), fields.end(), -2) != fields.end()))
      continue;
    auto label = [&](size_t n, size_t field) {
      return down ? text(m_FirstRow + static_cast<uint32_t>(n), place[field]) : text(m_FirstRow - heads + static_cast<uint32_t>(field), m_FirstColumn + static_cast<uint32_t>(n));
    };
    for (size_t n = 0; n < lines.size(); ++n) {
      const Line &line = lines[n];
      size_t depth = 0;
      while (depth < line.Items.size() && line.Items[depth] >= 0)
        ++depth;
      if (line.Type == 'g') {
        if (const std::string is = label(n, 0); !is.empty())
          m_Words.Grand = is;
        continue;
      }
      if (!depth || depth > fields.size() || fields[depth - 1] < 0)
        continue;
      const Field &f = m_Fields[static_cast<size_t>(fields[depth - 1])];
      const size_t item = static_cast<size_t>(line.Items[depth - 1]);
      if (item >= f.Items.size() || !f.Items[item].Name.empty())
        continue;
      const std::vector<PivotValue> &all = m_Cache->ItemsOf(static_cast<size_t>(fields[depth - 1]));
      const int value = f.Items[item].Value;
      const PivotValue is = value >= 0 && static_cast<size_t>(value) < all.size() ? all[static_cast<size_t>(value)] : PivotValue();
      const std::string shown = label(n, depth - 1);
      if (line.Type == 'd' && is.Kind == CellKind::Empty && !shown.empty())
        m_Words.Blank = shown;
      else if (line.Type == 's' && is.Kind == CellKind::Text && shown.size() > is.Text.size() + 1 && shown.starts_with(is.Text + " "))
        m_Words.Total = shown.substr(is.Text.size() + 1);
    }
  }
}

bool PivotMaker::Make(const XLSX::Pivot &like, const PivotFilter &filter, PivotMade &out, std::string &error) const {
  auto no = [&](const std::string &why) {
    error = "This pivot table can't be worked out again here: " + why;
    return false;
  };
  Side rows{true, m_Rows}, columns{false, m_Columns};
  for (Side *side : {&rows, &columns}) {
    const std::vector<Line> &were = side->Down ? (like.RowsWere.empty() ? like.Rows : like.RowsWere) : like.ColumnsWere.empty() ? like.Columns : like.ColumnsWere;
    for (size_t n = 0; n < were.size(); ++n)
      for (size_t k = 0; k < were[n].Items.size() && were[n].Items[k] >= 0; ++k)
        side->Was.try_emplace(std::vector<int>(were[n].Items.begin(), were[n].Items.begin() + long(k) + 1), n);
  }
  // Where each item is in its field.
  std::vector<std::map<int, int>> places(m_Fields.size());
  for (const Side *side : {&rows, &columns})
    for (int f : side->Fields)
      if (f >= 0)
        for (size_t i = 0; i < m_Fields[static_cast<size_t>(f)].Items.size(); ++i)
          places[static_cast<size_t>(f)].emplace(m_Fields[static_cast<size_t>(f)].Items[i].Value, static_cast<int>(i));
  std::map<std::pair<size_t, size_t>, std::vector<Sum>> sums; // By a row's node and a column's
  for (size_t r = 0; r < m_Cache->Count; ++r) {
    bool in = true;
    for (const auto &[f, hidden] : filter)
      in = in && !hidden.count(m_Cache->ItemOf(f, r));
    if (!in)
      continue;
    auto path = [&](Side &side) {
      std::vector<size_t> all{0};
      for (int f : side.Fields) {
        if (f < 0)
          continue;
        const auto at = places[static_cast<size_t>(f)].find(m_Cache->ItemOf(static_cast<size_t>(f), r));
        if (at == places[static_cast<size_t>(f)].end())
          return std::vector<size_t>();
        const auto [it, isNew] = side.Nodes[all.back()].In.try_emplace(at->second, side.Nodes.size());
        const size_t next = it->second;
        if (isNew)
          side.Nodes.emplace_back();
        all.push_back(next);
      }
      return all;
    };
    const std::vector<size_t> down = path(rows), across = path(columns);
    if (down.empty() || across.empty())
      return no("it has records it doesn't know");
    for (size_t a : down)
      for (size_t b : across) {
        std::vector<Sum> &sum = sums[{a, b}];
        sum.resize(m_Data.size());
        for (size_t d = 0; d < m_Data.size(); ++d) {
          const PivotCache::Field &f = m_Cache->Fields[m_Data[d].Field];
          if (r < f.Records.size())
            sum[d].Add(f.Values[static_cast<size_t>(f.Records[r])]);
        }
      }
  }
  auto plain = [&](size_t a, size_t b, size_t d) -> PivotValue {
    const auto it = sums.find({a, b});
    return it == sums.end() ? PivotValue() : it->second[d].Of(m_Data[d].How);
  };
  auto value = [&](size_t a, size_t b, size_t d) {
    PivotValue v = plain(a, b, d);
    const std::string &as = m_Data[d].As;
    if (as == "normal" || v.Kind == CellKind::Error)
      return v;
    const PivotValue whole = plain(as == "percentOfRow" ? a : 0, as == "percentOfCol" ? b : 0, d);
    if (whole.Kind != CellKind::Number || whole.Number == 0) {
      v = PivotValue();
      if (whole.Kind == CellKind::Number)
        v.Kind = CellKind::Error, v.Text = "#DIV/0!";
      return v;
    }
    v.Number = (v.Kind == CellKind::Number ? v.Number : 0) / whole.Number;
    v.Kind = CellKind::Number;
    return v;
  };
  rows.Weight = [&](size_t node, int d) { return static_cast<size_t>(d) < m_Data.size() ? plain(node, 0, static_cast<size_t>(d)).Number : 0; };
  columns.Weight = [&](size_t node, int d) { return static_cast<size_t>(d) < m_Data.size() ? plain(0, node, static_cast<size_t>(d)).Number : 0; };
  for (Side *side : {&rows, &columns}) {
    Line line;
    line.Items.assign(side->Fields.size(), -1);
    const bool data = std::find(side->Fields.begin(), side->Fields.end(), -2) != side->Fields.end();
    if (side->Fields.empty()) {
      side->Lines.push_back(line), side->Of.push_back(0), side->Shows.push_back(true);
      continue;
    }
    if (!side->Nodes[0].In.empty() || side->Fields[0] == -2)
      Lay(*side, 0, 0, line);
    std::fill(line.Items.begin(), line.Items.end(), -1);
    line.Type = 'g', line.Total = true;
    if (side->Down ? m_RowTotal : m_ColumnTotal)
      for (size_t d = 0; d < (data ? m_Data.size() : 1); ++d)
        line.Data = static_cast<int>(d), side->Lines.push_back(line), side->Of.push_back(0), side->Shows.push_back(true);
  }

  // Where each of the rows' fields has its labels.
  const std::vector<uint32_t> place = Places();
  if (!place.empty() && place.back() + 1 != m_FirstColumn)
    return no("its labels aren't where they're expected");
  const uint32_t heads = static_cast<uint32_t>(m_Columns.size());
  if (heads > m_FirstRow)
    return no("its headings aren't where they're expected");

  out = PivotMade();
  out.Rows = rows.Lines;
  out.Columns = columns.Lines;
  const uint32_t body = std::max<uint32_t>(1, static_cast<uint32_t>(rows.Lines.size())), wide = m_Data.empty() && !heads ? 0 : std::max<uint32_t>(1, static_cast<uint32_t>(columns.Lines.size()));
  if (uint64_t(body) * wide > 5000000 || body > 1000000 || wide > 16000)
    return no("it would be too big");
  out.Height = m_FirstRow + body;
  out.Width = m_FirstColumn + wide;
  out.Cells.resize(size_t(out.Height) * out.Width);

  auto caption = [&](int field, int item) -> PivotValue {
    PivotValue v;
    v.Kind = CellKind::Text;
    if (field == -2) {
      v.Text = m_Data[static_cast<size_t>(item)].Name;
      return v;
    }
    const Item &i = m_Fields[static_cast<size_t>(field)].Items[static_cast<size_t>(item)];
    if (!i.Name.empty()) {
      v.Text = i.Name;
      return v;
    }
    const std::vector<PivotValue> &all = m_Cache->ItemsOf(static_cast<size_t>(field));
    if (i.Value >= 0 && static_cast<size_t>(i.Value) < all.size())
      v = all[static_cast<size_t>(i.Value)];
    if (v.Kind == CellKind::Empty)
      v.Kind = CellKind::Text, v.Text = m_Words.Blank;
    return v;
  };
  auto words = [](const PivotValue &v) {
    return v.Kind == CellKind::Number ? XLSX::NumberText(v.Number) : v.Kind == CellKind::Bool ? std::string(v.Number != 0 ? "TRUE" : "FALSE") : v.Text;
  };
  auto text = [](std::string t) {
    PivotValue v;
    v.Kind = CellKind::Text, v.Text = std::move(t);
    return v;
  };
  // The labels of a line, for those of its fields that are new in it.
  auto labels = [&](const Side &side, size_t n, const std::function<void(size_t field, PivotValue)> &put) {
    const Line &line = side.Lines[n];
    const bool data = m_Data.size() > 1 && std::find(side.Fields.begin(), side.Fields.end(), -2) != side.Fields.end();
    if (side.Fields.empty() || line.Type == 'b')
      return;
    const std::string of = data ? m_Data[static_cast<size_t>(line.Data)].Name : "";
    if (line.Type == 'g') {
      put(0, text(data ? "Total " + of : m_Words.Grand));
      return;
    }
    size_t depth = 0;
    while (depth < line.Items.size() && line.Items[depth] >= 0)
      ++depth;
    if (line.Type == 's') {
      put(depth - 1, text(words(caption(side.Fields[depth - 1], line.Items[depth - 1])) + " " + (data ? of : m_Words.Total)));
      return;
    }
    const size_t from = LineStart(side.Lines, n);
    for (size_t k = 0; k < depth; ++k)
      if (k >= from || (side.Down && side.Fields[k] >= 0 && m_Fields[static_cast<size_t>(side.Fields[k])].Repeats))
        put(k, caption(side.Fields[k], line.Items[k]));
  };

  auto kind = [](const Side &side, size_t n) {
    if (n >= side.Lines.size())
      return std::string("-");
    const Line &line = side.Lines[n];
    const long depth = std::count_if(line.Items.begin(), line.Items.end(), [](int i) { return i >= 0; });
    return std::string(1, line.Type) + std::to_string(depth) + "/" + std::to_string(line.Data);
  };
  auto own = [&](const Side &side, size_t n) {
    std::string name = kind(side, n);
    if (n < side.Lines.size())
      for (size_t k = 0; k < side.Fields.size(); ++k) {
        const int item = side.Lines[n].Items[k];
        name += "," + (item < 0 ? "-" : side.Fields[k] < 0 ? std::to_string(item) : "v" + std::to_string(m_Fields[static_cast<size_t>(side.Fields[k])].Items[static_cast<size_t>(item)].Value));
      }
    return name;
  };
  for (uint32_t r = 0; r < out.Height; ++r) {
    const bool head = r < m_FirstRow;
    const std::string down = head ? "h" + std::to_string(r) : kind(rows, r - m_FirstRow) + (r == m_FirstRow ? "f" : "");
    const std::string whose = head ? down : own(rows, r - m_FirstRow);
    for (uint32_t c = 0; c < out.Width; ++c) {
      const bool side = c < m_FirstColumn;
      PivotMade::Cell &cell = out.Cells[size_t(r) * out.Width + c];
      const std::string across = side ? "s" + std::to_string(c) : kind(columns, c - m_FirstColumn) + (c == m_FirstColumn ? "f" : "");
      cell.Own = whose + "|" + (side ? across : own(columns, c - m_FirstColumn));
      cell.Like = down + "|" + across;
      cell.Loose = (head ? down : kind(rows, r - m_FirstRow)) + "|" + (side ? across : kind(columns, c - m_FirstColumn));
      cell.Fixed = head && (side || r < m_FirstRow - heads);
      if (heads == 0 && r + 1 == m_FirstRow)
        cell.Fixed = true;
      if (!head && side && m_Rows.empty())
        cell.Fixed = true;
      if (!head && !side && r - m_FirstRow < rows.Lines.size() && c - m_FirstColumn < columns.Lines.size() && !m_Data.empty()) {
        const size_t a = r - m_FirstRow, b = c - m_FirstColumn;
        const bool onRows = std::find(m_Rows.begin(), m_Rows.end(), -2) != m_Rows.end();
        const size_t d = static_cast<size_t>(onRows ? rows.Lines[a].Data : columns.Lines[b].Data);
        // (Shares are said even where there'd be no subtotal.)
        if (d < m_Data.size() && ((rows.Shows[a] && columns.Shows[b]) || (m_Data[d].As != "normal" && rows.Lines[a].Type == 'd')))
          cell.Is = value(rows.Of[a], columns.Of[b], d);
      }
    }
  }
  for (size_t n = 0; n < rows.Lines.size(); ++n)
    labels(rows, n, [&](size_t field, PivotValue v) { out.Cells[size_t(m_FirstRow + n) * out.Width + place[field]].Is = std::move(v); });
  for (size_t n = 0; n < columns.Lines.size(); ++n)
    labels(columns, n, [&](size_t field, PivotValue v) { out.Cells[size_t(m_FirstRow - heads + field) * out.Width + m_FirstColumn + n].Is = std::move(v); });
  return true;
}

// How many of a line's items are the same as the line's before.
size_t LineStart(const std::vector<Line> &lines, size_t n) {
  const Line &line = lines[n];
  size_t depth = 0;
  while (depth < line.Items.size() && line.Items[depth] >= 0)
    ++depth;
  size_t same = 0;
  if (n > 0)
    while (same + 1 < depth && line.Items[same] == lines[n - 1].Items[same])
      ++same;
  return same;
}

} // namespace XLSXEdit
