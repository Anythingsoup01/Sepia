// What goes with a sheet in parts of its own: tables, comments, and the
// pictures, charts and shapes over its cells.
#include "XLSX/Formula.h"
#include "XLSX/Nodes.h"
#include "XLSX/Workbook.h"

#include <glib.h>

#include <algorithm>
#include <cstdio>
#include <tuple>
#include <cmath>

namespace XLSX {

static ColumnFilter ReadColumnFilter(const xmlNode *column, bool from1904);

void Workbook::ReadExtras(Sheet &sheet) {
  const DOCX::Relationships &rels = Package.RelationshipsOf(sheet.Part);
  std::vector<Comment> threads;
  std::string drawing; // Last: what's in it may be of the sheet's tables
  for (const auto &[id, rel] : rels) {
    if (rel.External)
      continue;
    if (rel.Type == "pivotTable") {
      ReadPivot(static_cast<uint32_t>(&sheet - Sheets.data()), rel.Target);
      continue;
    }
    if (rel.Type == "drawing") {
      drawing = rel.Target;
      continue;
    }
    const bool table = rel.Type == "table", thread = rel.Type == "threadedComment";
    if (!table && !thread && rel.Type != "comments")
      continue;
    const DOCX::ParsedPart parsed(Package, rel.Target);
    const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
    if (!root)
      continue;
    if (table) {
      const auto where = DocumentCore::ReadCellName(Text(root, "ref").value_or(""));
      if (!where)
        continue;
      Table t;
      t.Where = *where;
      t.Part = rel.Target;
      t.Id = Whole(root, "id").value_or(0);
      t.Name = Text(root, "displayName").value_or(Text(root, "name").value_or(""));
      for (const xmlNode *c = Sub(Sub(root, "tableColumns"), "tableColumn"); c; c = After(c, "tableColumn")) {
        // (A line's end in a heading is spelled out.)
        std::string name = Text(c, "name").value_or("");
        for (size_t i = 0; (i = name.find("_x000a_", i)) != std::string::npos; ++i)
          name.replace(i, 7, "\n");
        t.Columns.push_back(std::move(name));
        t.ColumnIds.push_back(Whole(c, "id").value_or(0));
      }
      ReadFilter(sheet, Sub(root, "autoFilter"));
      for (const xmlNode *f = Sub(Sub(root, "autoFilter"), "filterColumn"); f; f = After(f, "filterColumn"))
        if (const size_t at = static_cast<size_t>(std::max(0l, Whole(f, "colId").value_or(0))); at < t.ColumnIds.size())
          if (ColumnFilter filter = ReadColumnFilter(f, From1904); filter.Type != ColumnFilter::None) {
            filter.Column = t.ColumnIds[at];
            t.Filters.push_back(std::move(filter));
          }
      t.Header = Whole(root, "headerRowCount").value_or(1) > 0;
      t.Totals = Whole(root, "totalsRowCount").value_or(0) > 0;
      const xmlNode *style = Sub(root, "tableStyleInfo");
      t.Style = Text(style, "name").value_or("");
      t.RowBands = Flag(style, "showRowStripes", false);
      t.ColumnBands = Flag(style, "showColumnStripes", false);
      t.First = Flag(style, "showFirstColumn", false);
      t.Last = Flag(style, "showLastColumn", false);
      sheet.UsedRows = std::max(sheet.UsedRows, where->Row1 + 1);
      sheet.UsedColumns = std::max(sheet.UsedColumns, where->Column1 + 1);
      sheet.Tables.push_back(std::move(t));
    } else if (thread) {
      // Newer comments: a conversation, a line to each.
      for (const xmlNode *c = Sub(root, "threadedComment"); c; c = After(c, "threadedComment"))
        if (const auto at = DocumentCore::ReadCellName(Text(c, "ref").value_or(""))) {
          const std::string text = DOCX::TextOf(Sub(c, "text"));
          const CellRef cell{at->Row0, at->Column0};
          auto it = std::find_if(threads.begin(), threads.end(), [&](const Comment &t) { return t.At == cell; });
          if (it == threads.end())
            threads.push_back({cell, text});
          else
            it->Text += "\n" + text;
        }
    } else {
      for (const xmlNode *c = Sub(Sub(root, "commentList"), "comment"); c; c = After(c, "comment"))
        if (const auto at = DocumentCore::ReadCellName(Text(c, "ref").value_or("")))
          sheet.Comments.push_back({{at->Row0, at->Column0}, RichText(Sub(c, "text")).Text});
    }
  }
  if (!drawing.empty())
    ReadDrawing(sheet, drawing);
  // (They're in the old kind too, with a note saying so.)
  for (Comment &t : threads) {
    auto it = std::find_if(sheet.Comments.begin(), sheet.Comments.end(), [&](const Comment &c) { return c.At == t.At; });
    if (it == sheet.Comments.end())
      sheet.Comments.push_back(std::move(t));
    else
      it->Text = std::move(t.Text);
  }
}

static ColumnFilter ReadColumnFilter(const xmlNode *column, bool from1904) {
  ColumnFilter out;
  if (const xmlNode *values = Sub(column, "filters")) {
    out.Type = ColumnFilter::Values;
    out.Blank = Flag(values, "blank", false);
    for (const xmlNode *f = Sub(values, "filter"); f; f = After(f, "filter"))
      out.Texts.push_back(Folded(Unmarked(Text(f, "val").value_or(""))));
    for (const xmlNode *d = Sub(values, "dateGroupItem"); d; d = After(d, "dateGroupItem")) {
      const std::string by = Text(d, "dateTimeGrouping").value_or("day");
      long y = Whole(d, "year").value_or(1900), m = Whole(d, "month").value_or(1), day = Whole(d, "day").value_or(1);
      const long clock = Whole(d, "hour").value_or(0) * 3600 + Whole(d, "minute").value_or(0) * 60 + Whole(d, "second").value_or(0);
      auto serial = [&](long year, long month, long dayOf) {
        year += (month - 1) / 12, month = (month - 1) % 12 + 1;
        char iso[40];
        std::snprintf(iso, sizeof iso, "%04ld-%02ld-01T00:00:00", year, month);
        return IsoDate(iso, from1904) + double(dayOf - 1);
      };
      const double from = serial(y, m, day) + double(clock) / 86400;
      const double to = by == "year" ? serial(y + 1, 1, 1) : by == "month" ? serial(y, m + 1, 1) : from + (by == "hour" ? 3600.0 : by == "minute" ? 60.0 : by == "second" ? 1.0 : 86400.0) / 86400;
      out.Dates.emplace_back(from, to);
    }
  } else if (const xmlNode *tests = Sub(column, "customFilters")) {
    out.Type = ColumnFilter::Tests;
    out.Both = Flag(tests, "and", false);
    for (const xmlNode *f = Sub(tests, "customFilter"); f; f = After(f, "customFilter"))
      out.Compared.emplace_back(Text(f, "operator").value_or("equal"), Text(f, "val").value_or(""));
  } else {
    for (const xmlNode *n = column->children; n; n = n->next)
      if (n->type == XML_ELEMENT_NODE && !Named(n, "extLst"))
        out.Type = ColumnFilter::Other;
  }
  return out;
}

std::optional<bool> Passes(const ColumnFilter &filter, const Cell *cell, const std::string &shown) {
  const bool empty = !cell || cell->Kind == CellKind::Empty || shown.empty();
  switch (filter.Type) {
  case ColumnFilter::None: return true;
  case ColumnFilter::Other: return {};
  case ColumnFilter::Values:
    if (empty)
      return filter.Blank;
    if (std::find(filter.Texts.begin(), filter.Texts.end(), shown) != filter.Texts.end())
      return true;
    return cell->Kind == CellKind::Number && std::any_of(filter.Dates.begin(), filter.Dates.end(), [&](const auto &d) {
             return cell->Number > d.first - 1e-6 && cell->Number < d.second - 1e-6;
           });
  case ColumnFilter::Tests: break;
  }
  bool any = false, all = true;
  for (const auto &[how, what] : filter.Compared) {
    const auto number = DOCX::Real(what);
    bool is = false;
    if (how == "equal" || how == "notEqual") {
      // (A space is how "not empty" is said.)
      if (what == " " || what.empty())
        is = empty;
      else if (cell && cell->Kind == CellKind::Number && number)
        is = cell->Number == *number;
      else
        is = g_pattern_match_simple(Folded(what).c_str(), shown.c_str());
      is = is == (how == "equal");
    } else if (!empty) {
      int order = 0;
      if (cell->Kind == CellKind::Number && number)
        order = cell->Number < *number ? -1 : cell->Number > *number;
      else if (cell->Kind == CellKind::Number || number)
        order = 2; // Never
      else
        order = std::clamp(g_utf8_collate(shown.c_str(), Folded(what).c_str()), -1, 1);
      is = order != 2 && (how == "lessThan" ? order < 0 : how == "lessThanOrEqual" ? order <= 0 : how == "greaterThan" ? order > 0 : order >= 0);
    }
    any |= is, all &= is;
  }
  return filter.Both ? all : any;
}

void Workbook::ReadPivot(uint32_t sheet, const std::string &part) {
  const DOCX::ParsedPart parsed(Package, part);
  const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
  const xmlNode *location = Sub(root, "location");
  const auto where = DocumentCore::ReadCellName(Text(location, "ref").value_or(""));
  const DOCX::ParsedPart cache(Package, Package.Related(part, "pivotCacheDefinition"));
  const xmlNode *fields = cache ? Sub(xmlDocGetRootElement(cache.Doc()), "cacheFields") : nullptr;
  if (!where || !fields)
    return;
  Pivot p;
  p.Sheet = sheet;
  p.Where = *where;
  p.Part = part;
  p.Name = Text(root, "name").value_or("");
  p.FirstRow = static_cast<uint32_t>(std::clamp<long>(Whole(location, "firstDataRow").value_or(1), 0, 1000));
  p.FirstColumn = static_cast<uint32_t>(std::clamp<long>(Whole(location, "firstDataCol").value_or(1), 0, 1000));
  std::vector<std::vector<std::string>> shared;
  for (const xmlNode *f = Sub(fields, "cacheField"); f; f = After(f, "cacheField")) {
    const xmlNode *items = Sub(Sub(f, "fieldGroup"), "groupItems");
    if (!items)
      items = Sub(f, "sharedItems");
    std::vector<std::string> all;
    for (const xmlNode *i = items ? items->children : nullptr; i; i = i->next) {
      if (i->type != XML_ELEMENT_NODE)
        continue;
      std::string text = Text(i, "v").value_or("");
      if (Named(i, "n"))
        text = NumberText(DOCX::Real(text).value_or(0));
      else if (Named(i, "b"))
        text = DOCX::IsTrue(text) ? "TRUE" : "FALSE";
      else if (Named(i, "d"))
        text = NumberText(IsoDate(text, From1904));
      all.push_back(std::move(text));
    }
    shared.push_back(std::move(all));
    p.Fields.push_back({Text(f, "name").value_or(""), {}});
  }
  size_t at = 0;
  for (const xmlNode *f = Sub(Sub(root, "pivotFields"), "pivotField"); f && at < p.Fields.size(); f = After(f, "pivotField"), ++at)
    for (const xmlNode *i = Sub(Sub(f, "items"), "item"); i; i = After(i, "item")) {
      const long x = Whole(i, "x").value_or(-1);
      std::string text = x >= 0 && static_cast<size_t>(x) < shared[at].size() ? shared[at][static_cast<size_t>(x)] : "";
      if (Text(i, "t").value_or("data") != "data")
        text = "\1"; // A subtotal: no item's
      p.Fields[at].Items.push_back(Text(i, "n").value_or(text));
    }
  for (const xmlNode *d = Sub(Sub(root, "dataFields"), "dataField"); d; d = After(d, "dataField"))
    p.Data.push_back({Text(d, "name").value_or(""), static_cast<size_t>(std::max(0l, Whole(d, "fld").value_or(0)))});
  auto side = [&](const char *names, const char *items, std::vector<int> &of, std::vector<Pivot::Line> &lines) {
    for (const xmlNode *f = Sub(Sub(root, names), "field"); f; f = After(f, "field"))
      of.push_back(static_cast<int>(Whole(f, "x").value_or(0)));
    for (const xmlNode *i = Sub(Sub(root, items), "i"); i; i = After(i, "i")) {
      Pivot::Line line;
      line.Items.assign(of.size(), -1);
      line.Data = static_cast<int>(Whole(i, "i").value_or(0));
      const std::string type = Text(i, "t").value_or("data");
      line.Total = type != "data";
      line.Type = type == "data" ? 'd' : type == "grand" ? 'g' : type == "blank" ? 'b' : 's';
      // As many as r are the same as the line before's.
      size_t k = static_cast<size_t>(std::clamp<long>(Whole(i, "r").value_or(0), 0, long(of.size())));
      if (!lines.empty())
        std::copy_n(lines.back().Items.begin(), k, line.Items.begin());
      for (const xmlNode *x = Sub(i, "x"); x && k < of.size() && type != "grand"; x = After(x, "x"))
        line.Items[k++] = static_cast<int>(Whole(x, "v").value_or(0));
      lines.push_back(std::move(line));
    }
  };
  side("rowFields", "rowItems", p.RowFields, p.Rows);
  side("colFields", "colItems", p.ColumnFields, p.Columns);
  Pivots.push_back(std::move(p));
}

// Data types: a cell says which value it has (vm), that's one of a list,
// and what each is and has as fields is in parts of their own.
void Workbook::ReadRich() {
  const std::string main = Package.MainPart();
  const DOCX::ParsedPart metadata(Package, Package.Related(main, "sheetMetadata"));
  const DOCX::ParsedPart values(Package, Package.Related(main, "rdRichValue"));
  const DOCX::ParsedPart structures(Package, Package.Related(main, "rdRichValueStructure"));
  if (!metadata || !values || !structures)
    return;
  std::vector<std::vector<std::pair<std::string, std::string>>> kinds;
  for (const xmlNode *s = Sub(xmlDocGetRootElement(structures.Doc()), "s"); s; s = After(s, "s")) {
    kinds.emplace_back();
    for (const xmlNode *k = Sub(s, "k"); k; k = After(k, "k"))
      kinds.back().emplace_back(Text(k, "n").value_or(""), Text(k, "t").value_or("d"));
  }
  struct Raw {
    size_t Kind = 0;
    std::vector<std::string> Values;
  };
  std::vector<Raw> raw;
  for (const xmlNode *v = Sub(xmlDocGetRootElement(values.Doc()), "rv"); v; v = After(v, "rv")) {
    raw.push_back({static_cast<size_t>(std::max(0l, Whole(v, "s").value_or(0))), {}});
    for (const xmlNode *x = Sub(v, "v"); x; x = After(x, "v"))
      raw.back().Values.push_back(DOCX::TextOf(x));
  }
  const xmlNode *root = xmlDocGetRootElement(metadata.Doc());
  // Which kind of metadata is a value's, and which value each block is.
  long kind = 0, at = 0;
  for (const xmlNode *t = Sub(Sub(root, "metadataTypes"), "metadataType"); t; t = After(t, "metadataType")) {
    ++at;
    if (Text(t, "name") == "XLRICHVALUE")
      kind = at;
  }
  std::vector<long> blocks;
  for (const xmlNode *f = Sub(root, "futureMetadata"); f; f = After(f, "futureMetadata"))
    if (Text(f, "name") == "XLRICHVALUE")
      for (const xmlNode *b = Sub(f, "bk"); b; b = After(b, "bk"))
        blocks.push_back(Whole(Sub(Sub(Sub(b, "extLst"), "ext"), "rvb"), "i").value_or(-1));
  for (const xmlNode *b = Sub(Sub(root, "valueMetadata"), "bk"); b; b = After(b, "bk")) {
    std::pair<std::string, std::vector<RichField>> out;
    const xmlNode *rc = Sub(b, "rc");
    const long v = Whole(rc, "v").value_or(-1);
    long which = Whole(rc, "t") == kind && v >= 0 && static_cast<size_t>(v) < blocks.size() ? blocks[static_cast<size_t>(v)] : -1;
    for (int hop = 0; hop < 4 && which >= 0 && static_cast<size_t>(which) < raw.size(); ++hop) {
      const Raw &r = raw[static_cast<size_t>(which)];
      which = -1;
      if (r.Kind >= kinds.size())
        break;
      for (size_t i = 0; i < std::min(r.Values.size(), kinds[r.Kind].size()); ++i) {
        const auto &[name, type] = kinds[r.Kind][i];
        if (name == "%cvi") // Only says which other one it is
          which = DOCX::Number(r.Values[i]).value_or(-1);
        else if (name == "_DisplayString")
          out.first = r.Values[i];
        else if (name[0] != '%' && name[0] != '_' && (type == "d" || type == "s" || type == "b" || type == "e"))
          out.second.push_back({name, r.Values[i], DOCX::Real(r.Values[i]).value_or(0), type[0]});
      }
    }
    m_RichValues.push_back(std::move(out));
  }
}

std::shared_ptr<Slicer> Workbook::ReadSlicer(const Sheet &sheet, const std::string &name) {
  auto out = std::make_shared<Slicer>();
  std::string cache;
  for (const auto &[id, rel] : Package.RelationshipsOf(sheet.Part)) {
    if (rel.Type != "slicer" || rel.External)
      continue;
    const DOCX::ParsedPart parsed(Package, rel.Target);
    for (const xmlNode *s = parsed ? Sub(xmlDocGetRootElement(parsed.Doc()), "slicer") : nullptr; s; s = After(s, "slicer")) {
      if (Text(s, "name").value_or("") != name)
        continue;
      cache = Text(s, "cache").value_or("");
      out->Caption = Text(s, "caption").value_or(name);
      out->Columns = static_cast<int>(std::clamp<long>(Whole(s, "columnCount").value_or(1), 1, 100));
      out->RowHeight = std::clamp(Whole(s, "rowHeight").value_or(257175) / 12700.0, 6.0, 400.0);
      if (!Flag(s, "showCaption", true))
        out->Caption.clear();
    }
  }
  if (cache.empty())
    return nullptr;
  const DOCX::Relationships &rels = Package.RelationshipsOf(Package.MainPart());
  for (const auto &[id, rel] : rels) {
    if (rel.Type != "slicerCache" || rel.External)
      continue;
    const DOCX::ParsedPart parsed(Package, rel.Target);
    const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
    if (Text(root, "name").value_or("") != cache)
      continue;
    const std::string field = Text(root, "sourceName").value_or("");
    out->Cache = rel.Target;
    out->Field = field;
    if (const xmlNode *pivots = Sub(root, "pivotTables")) {
      // (Sheets' own numbers, in the file's order.)
      const DOCX::ParsedPart book(Package, Package.MainPart());
      for (const xmlNode *p = Sub(pivots, "pivotTable"); p; p = After(p, "pivotTable")) {
        uint32_t place = 0;
        for (const xmlNode *s = book ? Sub(Sub(xmlDocGetRootElement(book.Doc()), "sheets"), "sheet") : nullptr; s; s = After(s, "sheet"), ++place)
          if (Text(s, "sheetId") == Text(p, "tabId"))
            out->Pivots.emplace_back(place, Text(p, "name").value_or(""));
      }
    }
    if (const xmlNode *items = Sub(Sub(Sub(root, "data"), "tabular"), "items")) {
      // A pivot table's: numbers of its cache's values.
      std::vector<std::string> values;
      const std::string id = Text(Sub(Sub(root, "data"), "tabular"), "pivotCacheId").value_or("");
      bool right = false;
      for (const auto &[i, r] : rels) {
        if (r.Type != "pivotCacheDefinition" || r.External || right)
          continue;
        const DOCX::ParsedPart definition(Package, r.Target);
        const xmlNode *top = definition ? xmlDocGetRootElement(definition.Doc()) : nullptr;
        const xmlNode *f = Sub(Sub(top, "cacheFields"), "cacheField");
        while (f && Text(f, "name").value_or("") != field)
          f = After(f, "cacheField");
        if (!f)
          continue;
        for (const xmlNode *e = Sub(Sub(top, "extLst"), "ext"); e; e = After(e, "ext"))
          right |= Text(Sub(e, "pivotCacheDefinition"), "pivotCacheId").value_or("") == id;
        values.clear();
        const xmlNode *shared = Sub(f, "sharedItems");
        for (const xmlNode *v = shared ? shared->children : nullptr; v; v = v->next)
          if (v->type == XML_ELEMENT_NODE)
            values.push_back(Named(v, "m") ? "(blank)" : Named(v, "b") ? (Flag(v, "v", false) ? "TRUE" : "FALSE") : Text(v, "v").value_or(""));
      }
      for (const xmlNode *i = Sub(items, "i"); i; i = After(i, "i")) {
        const long x = Whole(i, "x").value_or(-1);
        if (x >= 0 && static_cast<size_t>(x) < values.size())
          out->Items.push_back({values[static_cast<size_t>(x)], Flag(i, "s", false), Flag(i, "nd", false), static_cast<int>(x), {}, false});
      }
      // As it was filtered since.
      for (const Pivot &p : Pivots)
        if (p.Refiltered && std::find(out->Pivots.begin(), out->Pivots.end(), std::pair(Sheets[p.Sheet].Id, p.Name)) != out->Pivots.end())
          for (size_t f = 0; f < p.Fields.size(); ++f)
            if (p.Fields[f].Name == field) {
              const auto hidden = p.Hidden.find(f), idle = p.Idle.find(f);
              for (Slicer::Item &i : out->Items) {
                i.Chosen = hidden == p.Hidden.end() || !hidden->second.count(i.Value);
                i.Empty = idle != p.Idle.end() && idle->second.count(i.Value);
              }
            }
      if (Text(Sub(Sub(root, "data"), "tabular"), "crossFilter").value_or("showItemsWithDataAtTop") == "showItemsWithDataAtTop")
        std::stable_partition(out->Items.begin(), out->Items.end(), [](const Slicer::Item &i) { return !i.Empty; });
      return out;
    }
    // A table's: what's in its column, chosen where it isn't filtered out.
    for (const xmlNode *e = Sub(Sub(root, "extLst"), "ext"); e; e = After(e, "ext")) {
      const xmlNode *of = Sub(e, "tableSlicerCache");
      const long column = Whole(of, "column").value_or(0), id = Whole(of, "tableId").value_or(-1);
      for (const Sheet &s : Sheets)
        for (const Table &t : s.Tables) {
          if (!of || t.Id != id || column < 1 || static_cast<size_t>(column) > t.Columns.size())
            continue;
          const size_t at = t.Where.Column0 + static_cast<size_t>(std::find(t.ColumnIds.begin(), t.ColumnIds.end(), column) - t.ColumnIds.begin());
          out->Table = id, out->Column = column;
          const ColumnFilter *own = nullptr;
          for (const ColumnFilter &f : t.Filters)
            if (f.Column == column)
              own = &f;
          // Numbers and dates in their order, before texts; what's empty last.
          std::map<std::tuple<int, double, std::string>, Slicer::Item> found;
          for (uint32_t r = t.Where.Row0 + t.Header; r + t.Totals <= t.Where.Row1; ++r) {
            const Row *row = s.RowAt(r);
            const Cell *cell = s.CellAt({r, static_cast<uint32_t>(at)});
            const std::string text = cell && cell->Kind != CellKind::Empty ? ShownOf(s, *cell, Looks[cell->Look]).Text : "";
            const std::string folded = Folded(text);
            const bool number = cell && cell->Kind == CellKind::Number && !text.empty();
            Slicer::Item *item = nullptr;
            const std::tuple key{text.empty() ? 2 : number ? 0 : 1, number ? cell->Number : 0.0, folded};
            // (Those that say the same are one, whatever they're exactly.)
            for (auto &[k, i] : found)
              if (number && std::get<0>(k) == 0 && std::get<2>(k) == folded) {
                item = &i;
                break;
              }
            if (!item)
              item = &found.try_emplace(key, Slicer::Item{text.empty() ? "(blank)" : text, false, true, -1, {}, text.empty()}).first->second;
            if (number && Formats[Looks[cell->Look].Format].IsDate())
              item->Dates.push_back(cell->Number);
            item->Chosen |= own ? Passes(*own, cell, folded).value_or(!row || !row->Hidden) : true;
            bool others = true;
            for (const ColumnFilter &f : t.Filters)
              if (&f != own) {
                const auto c = std::find(t.ColumnIds.begin(), t.ColumnIds.end(), f.Column) - t.ColumnIds.begin();
                const Cell *other = s.CellAt({r, t.Where.Column0 + static_cast<uint32_t>(c)});
                others = others && Passes(f, other, other && other->Kind != CellKind::Empty ? Folded(ShownOf(s, *other, Looks[other->Look]).Text) : "").value_or(true);
              }
            item->Empty = item->Empty && !others;
          }
          for (auto &[key, item] : found)
            out->Items.push_back(std::move(item));
          if (Text(of, "crossFilter").value_or("showItemsWithDataAtTop") == "showItemsWithDataAtTop")
            std::stable_partition(out->Items.begin(), out->Items.end(), [](const Slicer::Item &i) { return !i.Empty; });
          return out;
        }
    }
  }
  return out->Items.empty() ? nullptr : out;
}

static double Points(const std::optional<long> &emu) { return emu.value_or(0) / 12700.0; }

// Of the newer charts, the ones there's a way to draw here.
bool Workbook::IsHistogram(const std::string &part) const {
  const DOCX::ParsedPart parsed(Package, part);
  const xmlNode *area = parsed ? Sub(Sub(Sub(xmlDocGetRootElement(parsed.Doc()), "chart"), "plotArea"), "plotAreaRegion") : nullptr;
  const xmlNode *series = Sub(area, "series");
  return Text(series, "layoutId").value_or("") == "clusteredColumn" && Sub(Sub(series, "layoutPr"), "binning");
}

void Workbook::ReadDrawing(Sheet &sheet, const std::string &part) {
  const std::unique_ptr<DrawingNow> now = DrawingOf ? DrawingOf(sheet, part) : nullptr;
  if (DrawingOf && !now)
    return;
  const DOCX::ParsedPart parsed(Package, now ? std::string() : part);
  xmlDoc *doc = now ? now->Doc : parsed.Doc();
  const xmlNode *root = doc ? xmlDocGetRootElement(doc) : nullptr;
  if (!root)
    return;
  const DOCX::Relationships &rels = Package.RelationshipsOf(part);
  auto target = [&](const xmlNode *n, const char *attribute) -> std::string {
    const auto id = n ? DOCX::Attr(n, DOCX::Ns::R, attribute) : std::nullopt;
    if (now && id)
      if (const auto it = now->More.find(*id); it != now->More.end())
        return it->second.Target;
    const auto it = id ? rels.find(*id) : rels.end();
    return it == rels.end() || it->second.External ? "" : it->second.Target;
  };
  auto corner = [&](const xmlNode *marker) {
    auto number = [&](const char *name) { return DOCX::Number(DOCX::TextOf(Sub(marker, name))).value_or(0); };
    return Corner{static_cast<uint32_t>(std::clamp<long>(number("col"), 0, 16383)), static_cast<uint32_t>(std::clamp<long>(number("row"), 0, 1048575)),
                  number("colOff"), number("rowOff")};
  };
  auto place = [&](const Corner &c, double &x, double &y) {
    x = sheet.Along.StartOf(c.Column) + std::clamp<double>(double(c.X) / 12700.0, 0, sheet.Along.SizeOf(c.Column));
    y = sheet.Down.StartOf(c.Row) + std::clamp<double>(double(c.Y) / 12700.0, 0, sheet.Down.SizeOf(c.Row));
    return CellRef{c.Row, c.Column};
  };

  // What's in an anchor, at its box; a group's in their share of it.
  auto add = [&](auto &self, const xmlNode *n, Object box, int depth) -> void {
    const std::string name = reinterpret_cast<const char *>(n->name);
    const xmlNode *props = Sub(n, "spPr");
    const xmlNode *xfrm = Sub(props, "xfrm");
    if (name == "grpSp" && depth < 8) {
      const xmlNode *g = Sub(Sub(n, "grpSpPr"), "xfrm");
      const xmlNode *off = Sub(g, "chOff"), *ext = Sub(g, "chExt");
      const double w = Points(Whole(ext, "cx")), h = Points(Whole(ext, "cy"));
      for (const xmlNode *c = n->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
          continue;
        const xmlNode *own = Sub(Sub(c, Named(c, "grpSp") ? "grpSpPr" : "spPr"), "xfrm");
        if (!own)
          own = Sub(c, "xfrm");
        if (!own || w <= 0 || h <= 0)
          continue;
        const xmlNode *o = Sub(own, "off"), *e = Sub(own, "ext");
        Object in;
        in.X = box.X + (Points(Whole(o, "x")) - Points(Whole(off, "x"))) / w * box.Width;
        in.Y = box.Y + (Points(Whole(o, "y")) - Points(Whole(off, "y"))) / h * box.Height;
        in.Width = Points(Whole(e, "cx")) / w * box.Width;
        in.Height = Points(Whole(e, "cy")) / h * box.Height;
        self(self, c, in, depth + 1);
      }
      return;
    }
    box.Turn = static_cast<float>(Whole(xfrm, "rot").value_or(0) / 60000.0);
    box.FlipH = Flag(xfrm, "flipH", false);
    box.FlipV = Flag(xfrm, "flipV", false);
    if (name == "pic") {
      const xmlNode *fill = Sub(n, "blipFill");
      box.Type = Object::Picture;
      box.Part = target(Sub(fill, "blip"), "embed");
      if (const xmlNode *crop = Sub(fill, "srcRect")) {
        int i = 0;
        for (const char *side : {"l", "t", "r", "b"})
          box.Crop[i++] = static_cast<float>(std::clamp(Whole(crop, side).value_or(0) / 100000.0, 0.0, 0.99));
      }
      if (!box.Part.empty())
        sheet.Objects.push_back(std::move(box));
    } else if (name == "graphicFrame") {
      const xmlNode *data = Sub(Sub(n, "graphic"), "graphicData");
      if (const xmlNode *slicer = Sub(data, "slicer")) {
        if (!sheet.SavedAs.empty())
          return; // A copy has none
        box.Type = Object::Slicer;
        box.Buttons = ReadSlicer(sheet, Text(slicer, "name").value_or(""));
        if (box.Buttons)
          sheet.Objects.push_back(std::move(box));
        return;
      }
      box.Type = Object::Chart;
      box.Part = target(Sub(data, "chart"), "id");
      if (!box.Part.empty())
        sheet.Objects.push_back(std::move(box));
    } else if (name == "sp" || name == "cxnSp") {
      box.Type = Object::Shape;
      box.Outline = std::make_shared<PPTX::Outline>();
      const xmlNode *preset = Sub(props, "prstGeom"), *custom = Sub(props, "custGeom");
      if (!(custom && PPTX::CustomOutline(custom, box.Width, box.Height, *box.Outline)) &&
          !PPTX::PresetOutline(Text(preset, "prst").value_or(name == "sp" ? "rect" : "line"), Sub(preset, "avLst"),
                               box.Width, box.Height, *box.Outline))
        PPTX::RectOutline(box.Width, box.Height, *box.Outline);
      const xmlNode *style = Sub(n, "style"), *line = Sub(props, "ln");
      auto ink = [&](const xmlNode *own, const char *reference) {
        if (Sub(own, "noFill"))
          return -1;
        if (const xmlNode *solid = Sub(own, "solidFill"))
          return DOCX::ReadColour(solid, Theme);
        const xmlNode *r = Sub(style, reference);
        return r && Whole(r, "idx").value_or(0) > 0 ? DOCX::ReadColour(r, Theme) : -1;
      };
      box.Fill = name == "sp" ? ink(props, "fillRef") : -1;
      box.Line = ink(line, "lnRef");
      if (const auto width = Whole(line, "w"))
        box.LineWidth = static_cast<float>(std::clamp(*width / 12700.0, 0.0, 100.0));
      if (box.Fill >= 0)
        for (const xmlNode *c = Sub(props, "solidFill") ? Sub(props, "solidFill")->children : nullptr; c; c = c->next)
          if (const xmlNode *alpha = Sub(c, "alpha"))
            box.Opacity = static_cast<float>(std::clamp(Whole(alpha, "val").value_or(100000) / 100000.0, 0.0, 1.0));
      box.OtherFill = name == "sp" && (Sub(props, "gradFill") || Sub(props, "blipFill") || Sub(props, "pattFill"));
      if (const std::string dash = Text(Sub(line, "prstDash"), "val").value_or("solid"); dash != "solid") {
        using DocumentCore::LineDash;
        box.Dash = dash.find("DashDot") != std::string::npos || dash == "dashDot" ? LineDash::DashDot
                   : dash == "lgDash"                                             ? LineDash::LongDashes
                   : dash.find("ot") != std::string::npos                         ? LineDash::Dots
                                                                                  : LineDash::Dashes;
      }
      box.HeadAtStart = Text(Sub(line, "headEnd"), "type").value_or("none") != "none";
      box.HeadAtEnd = Text(Sub(line, "tailEnd"), "type").value_or("none") != "none";
      if (const xmlNode *font = Sub(style, "fontRef"))
        box.TextColour = std::max(0, DOCX::ReadColour(font, Theme));
      const xmlNode *body = Sub(n, "txBody");
      box.Anchor = Text(Sub(body, "bodyPr"), "anchor").value_or("t")[0];
      for (const xmlNode *p = Sub(body, "p"); p; p = After(p, "p")) {
        CellText text;
        for (const xmlNode *r = p->children; r; r = r->next) {
          if (Named(r, "br")) {
            text.Text += "\n";
            text.Runs.push_back({1, Font{}});
          }
          if (!Named(r, "r") && !Named(r, "fld"))
            continue;
          const xmlNode *look = Sub(r, "rPr");
          Font font;
          font.Family = Theme.Minor;
          if (const auto face = Text(Sub(look, "latin"), "typeface"); face && !face->empty() && (*face)[0] != '+')
            font.Family = *face;
          font.Size = static_cast<float>(std::clamp(Whole(look, "sz").value_or(1100) / 100.0, 1.0, 400.0));
          font.Bold = Flag(look, "b", false);
          font.Italic = Flag(look, "i", false);
          font.Underline = Text(look, "u").value_or("none") != "none";
          font.Strike = Text(look, "strike").value_or("noStrike") != "noStrike";
          const long raised = Whole(look, "baseline").value_or(0);
          font.Script = static_cast<int8_t>(raised > 0 ? 1 : raised < 0 ? -1 : 0);
          if (const xmlNode *solid = Sub(look, "solidFill"))
            font.Colour = DOCX::ReadColour(solid, Theme);
          const std::string words = DOCX::TextOf(Sub(r, "t"));
          if (!words.empty())
            text.Runs.push_back({static_cast<uint32_t>(words.size()), font});
          text.Text += words;
        }
        const std::string align = Text(Sub(p, "pPr"), "algn").value_or("l");
        box.Paragraphs.emplace_back(std::move(text), align == "ctr" ? 'c' : align == "r" ? 'r' : 'l');
      }
      sheet.Objects.push_back(std::move(box));
    }
  };

  uint32_t anchor = 0;
  for (const xmlNode *a = root->children; a; a = a->next) {
    if (a->type != XML_ELEMENT_NODE)
      continue;
    const uint32_t key = now && anchor < now->Keys.size() ? now->Keys[anchor] : anchor;
    ++anchor;
    Object box;
    const xmlNode *from = Sub(a, "from"), *to = Sub(a, "to"), *ext = Sub(a, "ext");
    CellRef last;
    const Corner start = corner(from), end = to ? corner(to) : start;
    if (from)
      last = place(start, box.X, box.Y);
    else if (const xmlNode *pos = Sub(a, "pos"))
      box.X = Points(Whole(pos, "x")), box.Y = Points(Whole(pos, "y"));
    if (to) {
      double x = 0, y = 0;
      last = place(end, x, y);
      box.Width = x - box.X;
      box.Height = y - box.Y;
    } else {
      box.Width = Points(Whole(ext, "cx"));
      box.Height = Points(Whole(ext, "cy"));
      last = {sheet.Down.At(box.Y + box.Height), sheet.Along.At(box.X + box.Width)};
    }
    if (box.Width < 0 || box.Height < 0 || box.Width > 1e6 || box.Height > 1e6)
      continue;
    const size_t before = sheet.Objects.size();
    Placed placed;
    placed.Key = key;
    placed.Locked = Flag(Sub(a, "clientData"), "fLocksWithSheet", true);
    bool whole = false;
    for (const xmlNode *n = a->children; n; n = n->next) {
      const xmlNode *what = n;
      // Newer things have an older one beside them: the first known.
      if (Named(n, "AlternateContent")) {
        what = Sub(Sub(n, "Choice"), "graphicFrame");
        const xmlNode *data = Sub(Sub(what, "graphic"), "graphicData"), *chart = Sub(data, "chart");
        const std::string part = target(chart, "id");
        bool known = !part.empty() && (DOCX::NamespaceOf(chart) == DOCX::Ns::C || IsHistogram(part));
        if (const xmlNode *slicer = Sub(data, "slicer"))
          known = ReadSlicer(sheet, Text(slicer, "name").value_or("")) != nullptr;
        if (!known)
          what = Sub(n, "Fallback") ? Sub(n, "Fallback")->children : nullptr;
        while (what && what->type != XML_ELEMENT_NODE)
          what = what->next;
      }
      if (!what || what->type != XML_ELEMENT_NODE || Named(what, "from") || Named(what, "to") || Named(what, "clientData") ||
          Named(what, "pos") || Named(what, "ext"))
        continue;
      if (!whole) {
        whole = true;
        // One turned on its side is anchored by the box it'd have lying down.
        const xmlNode *own = Sub(Sub(what, Named(what, "grpSp") ? "grpSpPr" : "spPr"), "xfrm");
        placed.Turn = static_cast<float>(std::fmod(std::fmod(Whole(own, "rot").value_or(0) / 60000.0, 360) + 360, 360));
        placed.FlipH = Flag(own, "flipH", false), placed.FlipV = Flag(own, "flipV", false);
        if (IsSideways(placed.Turn)) {
          box.X += (box.Width - box.Height) / 2, box.Y += (box.Height - box.Width) / 2;
          std::swap(box.Width, box.Height);
        }
        placed.X = box.X, placed.Y = box.Y, placed.Width = box.Width, placed.Height = box.Height;
        for (const char *props : {"nvSpPr", "nvPicPr", "nvGraphicFramePr", "nvGrpSpPr", "nvCxnSpPr"})
          if (const xmlNode *name = Sub(Sub(what, props), "cNvPr"))
            placed.Name = Text(name, "name").value_or("");
        const std::string outline = Text(Sub(Sub(what, "spPr"), "prstGeom"), "prst").value_or("");
        placed.Type = Named(what, "pic") ? Placed::Picture : Named(what, "grpSp") ? Placed::Group
                      : Named(what, "cxnSp") || outline == "line" ? Placed::Line : Named(what, "sp") ? Placed::Shape : Placed::Other;
      }
      add(add, what, box, 0);
    }
    if (sheet.Objects.size() > before) {
      placed.First = before, placed.Count = sheet.Objects.size() - before;
      for (size_t i = before; i < sheet.Objects.size(); ++i)
        sheet.Objects[i].Key = key;
      if (placed.Type == Placed::Other)
        placed.Type = sheet.Objects[before].Type == Object::Chart ? Placed::Chart : sheet.Objects[before].Type == Object::Slicer ? Placed::Slicer : Placed::Other;
      sheet.Placings.push_back(std::move(placed));
      sheet.UsedRows = std::max(sheet.UsedRows, last.Row + 1);
      sheet.UsedColumns = std::max(sheet.UsedColumns, last.Column + 1);
    }
  }
}

} // namespace XLSX
