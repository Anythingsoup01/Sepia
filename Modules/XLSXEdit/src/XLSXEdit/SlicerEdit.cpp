// Slicers clicked: what they filter worked out again. A pivot table gets
// other rows and columns, and the charts of it with it; a table's rows are
// hidden.
#include "XLSXEdit/CellEdit.h"

#include "XLSX/Nodes.h"
#include "XLSXEdit/ChartEdit.h"
#include "XLSXEdit/PivotMake.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace XLSXEdit {

using XLSX::After;
using XLSX::Cell;
using XLSX::CellKind;
using XLSX::Object;
using XLSX::Pivot;
using XLSX::Sheet;
using XLSX::Slicer;
using XLSX::Sub;
using XLSX::Text;
using XLSX::Whole;

static const char *const Outdated = "This pivot table doesn't show what it was last read from, so it can't be filtered here before it's refreshed in Excel";

std::vector<uint32_t> CellEdit::SlicerSheets() const {
  std::vector<uint32_t> out;
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i)
    if (const auto &all = m_Book.Sheets[i].Objects; std::any_of(all.begin(), all.end(), [](const Object &o) { return o.Type == Object::Slicer; }))
      out.push_back(i);
  return out;
}

// One of the pivot tables with these of a field's items left out, not put in.
bool CellEdit::Filtered(size_t at, const std::string &field, const std::set<int> &hidden, Repivot &out, std::string &error) {
  const Pivot &p = m_Book.Pivots[at];
  const Sheet &s = m_Book.Sheets[p.Sheet];
  if (s.Protected) {
    error = "The pivot table is on a protected sheet, \"" + s.Name + "\"";
    return false;
  }
  const std::string part = m_Book.Package.Related(p.Part, "pivotCacheDefinition"), xml = m_Book.Package.Read(p.Part).value_or("");
  std::shared_ptr<PivotCache> &cache = m_PivotCaches[part];
  if (!cache)
    cache = ReadPivotCache(m_Book.Package, part, m_Book.From1904);
  PivotMaker maker;
  if (!maker.Open(xml, cache, error))
    return false;
  const auto named = std::find_if(p.Fields.begin(), p.Fields.end(), [&](const Pivot::Field &f) { return f.Name == field; });
  if (named == p.Fields.end() || static_cast<size_t>(named - p.Fields.begin()) >= cache->Fields.size()) {
    error = "The pivot table hasn't got the field this slicer is for";
    return false;
  }
  const size_t f = static_cast<size_t>(named - p.Fields.begin());
  auto cell = [&](uint32_t row, uint32_t column) { return s.CellAt({p.Where.Row0 + row, p.Where.Column0 + column}); };
  auto said = [&](const Cell *c) {
    PivotValue v;
    if (c)
      v.Kind = c->Kind, v.Number = c->Number;
    if (v.Kind == CellKind::Text || v.Kind == CellKind::Error)
      v.Text = m_Book.Texts[c->Text].Text;
    return v;
  };
  maker.Learn(p, [&](uint32_t row, uint32_t column) {
    const PivotValue v = said(cell(row, column));
    return v.Kind == CellKind::Text ? v.Text : std::string();
  });

  // As it is first: it has to come to what's there.
  PivotFilter filter = p.Refiltered ? p.Hidden : maker.Filter();
  PivotMade was, now;
  if (!maker.Make(p, filter, was, error))
    return false;
  bool same = was.Height == p.Where.Row1 - p.Where.Row0 + 1 && was.Width == p.Where.Column1 - p.Where.Column0 + 1;
  for (uint32_t r = 0; r < was.Height && same; ++r)
    for (uint32_t c = 0; c < was.Width && same; ++c) {
      const PivotMade::Cell &made = was.At(r, c);
      if (made.Fixed)
        continue;
      const PivotValue is = said(cell(r, c));
      same = is.Kind == made.Is.Kind && (is.Kind == CellKind::Number || is.Kind == CellKind::Bool
                                             ? std::fabs(is.Number - made.Is.Number) <= 1e-9 * std::max(1.0, std::fabs(is.Number))
                                             : is.Text == made.Is.Text);
    }
  if (!same) {
    error = Outdated;
    return false;
  }
  if (hidden.empty())
    filter.erase(f);
  else
    filter[f] = hidden;
  if (!maker.Make(p, filter, now, error))
    return false;

  out.At = at;
  out.Now = p;
  out.Now.Where = {p.Where.Row0, p.Where.Column0, p.Where.Row0 + now.Height - 1, p.Where.Column0 + now.Width - 1};
  if (out.Now.Where.Row1 > LastRow || out.Now.Where.Column1 > LastColumn) {
    error = "The pivot table would go past the end of its sheet";
    return false;
  }
  out.Now.Rows = now.Rows, out.Now.Columns = now.Columns;
  out.Now.Refiltered = true;
  out.Now.Hidden = filter;
  out.Now.Counts.clear();
  for (size_t k = 0; k < cache->Fields.size(); ++k)
    out.Now.Counts.push_back(cache->ItemsOf(k).size());
  if (p.RowsWere.empty())
    out.Now.RowsWere = p.Rows;
  if (p.ColumnsWere.empty())
    out.Now.ColumnsWere = p.Columns;
  // What the other slicers of it have nothing for now.
  for (uint32_t i : SlicerSheets())
    for (const Object &o : m_Book.Sheets[i].Objects)
      if (o.Type == Object::Slicer && std::find(o.Buttons->Pivots.begin(), o.Buttons->Pivots.end(), std::pair(s.Id, p.Name)) != o.Buttons->Pivots.end())
        for (size_t k = 0; k < p.Fields.size() && k < cache->Fields.size(); ++k)
          if (p.Fields[k].Name == o.Buttons->Field)
            out.Now.Idle[k] = maker.WithoutData(filter, k);

  // Looks: each cell's own if it's been seen, else that of one like it.
  std::map<std::string, uint16_t> &looks = m_PivotLooks[{s.Id, p.Part}];
  std::map<std::string, uint16_t> seen;
  for (uint32_t r = 0; r < was.Height; ++r)
    for (uint32_t c = 0; c < was.Width; ++c) {
      const PivotMade::Cell &made = was.At(r, c);
      const uint16_t look = m_Book.LookIdAt(s, {p.Where.Row0 + r, p.Where.Column0 + c});
      seen["o" + made.Own] = look;
      seen.try_emplace("l" + made.Like, look);
      seen.try_emplace("a" + made.Loose, look);
    }
  for (const auto &[key, look] : seen)
    looks[key] = look;
  for (uint32_t r = 0; r < now.Height; ++r)
    for (uint32_t c = 0; c < now.Width; ++c) {
      const PivotMade::Cell &made = now.At(r, c);
      if (made.Fixed && r < was.Height && c < was.Width)
        continue;
      Entry e;
      e.At = {p.Where.Row0 + r, p.Where.Column0 + c};
      e.Cell.Column = static_cast<uint16_t>(e.At.Column);
      e.Cell.Look = UsualLook(p.Sheet, e.At);
      for (const std::string &key : {"o" + made.Own, "l" + made.Like, "a" + made.Loose})
        if (const auto it = looks.find(key); it != looks.end()) {
          e.Cell.Look = it->second;
          break;
        }
      e.Cell.Kind = made.Is.Kind;
      e.Cell.Number = made.Is.Number;
      if (made.Is.Kind == CellKind::Text || made.Is.Kind == CellKind::Error)
        e.Cell.Text = m_Book.TextId(made.Is.Text);
      out.Cells.push_back(std::move(e));
    }

  // The cell over it that says what a page's field shows.
  const DOCX::ParsedPart parsed(m_Book.Package, p.Part);
  const xmlNode *root = parsed ? xmlDocGetRootElement(parsed.Doc()) : nullptr;
  const xmlNode *pages = Sub(root, "pageFields");
  uint32_t count = 0, mine = UINT32_MAX;
  for (const xmlNode *n = Sub(pages, "pageField"); n; n = After(n, "pageField"), ++count)
    if (Whole(n, "fld") == static_cast<long>(f))
      mine = count;
  if (mine != UINT32_MAX && Whole(Sub(root, "location"), "colPageCount").value_or(1) <= 1 && p.Where.Row0 >= count + 1) {
    const CellRef label{p.Where.Row0 - 1 - count + mine, p.Where.Column0}, value{label.Row, label.Column + 1};
    if (const Cell *c = s.CellAt(value); c && said(s.CellAt(label)).Kind == CellKind::Text) {
      Entry e;
      e.At = value;
      e.Cell = *c;
      e.Cell.Number = 0;
      PivotValue v;
      v.Kind = CellKind::Text;
      const std::vector<PivotValue> &items = cache->ItemsOf(f);
      v.Text = hidden.empty() ? "(All)" : "(Multiple Items)";
      if (hidden.size() + 1 == items.size())
        for (size_t i = 0; i < items.size(); ++i)
          if (!hidden.count(static_cast<int>(i)))
            v = items[i];
      if (v.Kind == CellKind::Empty)
        v.Kind = CellKind::Text, v.Text = "(blank)";
      e.Cell.Kind = v.Kind, e.Cell.Number = v.Number;
      if (v.Kind == CellKind::Text || v.Kind == CellKind::Error)
        e.Cell.Text = m_Book.TextId(v.Text);
      out.Cells.push_back(std::move(e));
    }
  }
  return true;
}

// The charts of a pivot table, once its cells are what they'll be.
void CellEdit::Rechart(const Pivot &was, const Pivot &now, std::vector<std::pair<uint32_t, Move>> &out) {
  const Sheet &of = m_Book.Sheets[was.Sheet];
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i) {
    std::set<std::string> done;
    for (const Object &o : m_Book.Sheets[i].Objects) {
      if (o.Type != Object::Chart || o.Part.empty() || !done.insert(o.Part).second)
        continue;
      const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(DOCX::Parse(ChartXml(i, o.Part)), xmlFreeDoc);
      const xmlNode *source = doc ? Sub(Sub(xmlDocGetRootElement(doc.get()), "pivotSource"), "name") : nullptr;
      std::string name = source ? DOCX::TextOf(source) : "";
      if (const size_t book = name.rfind(']'); book != std::string::npos)
        name.erase(0, book + 1);
      const size_t mark = name.rfind('!');
      if (mark == std::string::npos || name.substr(mark + 1) != was.Name)
        continue;
      std::string sheet = name.substr(0, mark);
      std::erase(sheet, '\'');
      std::string called = of.Name;
      std::erase(called, '\'');
      if (sheet != called)
        continue;
      const bool followed = FollowPivot(doc.get(), was, now, [&](CellRef at) {
        XLSX::XLSXDocument::ChartPoint p;
        p.Number = std::nan("");
        if (const Cell *c = of.CellAt(at); c && c->Kind != CellKind::Empty) {
          p.Text = m_Book.ShownOf(of, *c, m_Book.Looks[c->Look]).Text;
          p.Format = m_Book.Looks[c->Look].Format;
          p.IsNumber = c->Kind == CellKind::Number;
          p.Number = p.IsNumber ? c->Number : 0;
        }
        return p;
      }, m_SeriesSeen[{m_Book.Sheets[i].Id, o.Part}]);
      if (!followed)
        continue;
      Move move;
      move.What = Move::Kind::Chart;
      move.Object = o.Key;
      move.Name = o.Part;
      xmlChar *text = nullptr;
      int size = 0;
      xmlDocDumpMemoryEnc(doc.get(), &text, &size, "UTF-8");
      move.Xml.assign(reinterpret_cast<const char *>(text), static_cast<size_t>(size));
      xmlFree(text);
      out.emplace_back(i, std::move(move));
    }
  }
}

bool CellEdit::FilterTable(uint32_t sheet, const Slicer &slicer, const std::vector<bool> &chosen, std::string &error) {
  uint32_t on = UINT32_MAX;
  size_t index = 0;
  for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i)
    for (size_t t = 0; t < m_Book.Sheets[i].Tables.size() && on == UINT32_MAX; ++t)
      if (m_Book.Sheets[i].Tables[t].Id == slicer.Table)
        on = i, index = t;
  if (on == UINT32_MAX) {
    error = "The table this slicer is for isn't there any more";
    return false;
  }
  if (m_Book.Sheets[on].Protected) {
    error = "The table is on a protected sheet";
    return false;
  }
  XLSX::ColumnFilter mine;
  mine.Column = slicer.Column;
  mine.Ours = true;
  if (std::find(chosen.begin(), chosen.end(), false) != chosen.end()) {
    mine.Type = XLSX::ColumnFilter::Values;
    for (size_t i = 0; i < chosen.size(); ++i) {
      if (!chosen[i])
        continue;
      const Slicer::Item &item = slicer.Items[i];
      if (item.IsBlank) {
        mine.Blank = true;
      } else if (item.Dates.empty() || *std::min_element(item.Dates.begin(), item.Dates.end()) < 1) {
        // (Times by themselves are on no day.)
        mine.Texts.push_back(XLSX::Folded(item.Text));
        mine.Written.push_back(item.Text);
      } else {
        // By their days, or to the second for those with a time.
        for (double d : item.Dates) {
          const bool day = d == std::floor(d);
          const double from = day ? d : std::round(d * 86400) / 86400;
          const std::pair one{from, from + (day ? 1.0 : 1.0 / 86400)};
          if (std::find(mine.Dates.begin(), mine.Dates.end(), one) == mine.Dates.end())
            mine.Dates.push_back(one);
        }
      }
    }
  }
  std::vector<XLSX::ColumnFilter> filters = m_Book.Sheets[on].Tables[index].Filters;
  std::erase_if(filters, [&](const XLSX::ColumnFilter &f) { return f.Column == slicer.Column; });
  filters.push_back(mine);
  for (const XLSX::ColumnFilter &f : filters)
    if (f.Type == XLSX::ColumnFilter::Other) {
      error = "The table is filtered in a way that can't be worked out here (by colour, by average or by its top values, say)";
      return false;
    }

  Begin(sheet, m_Book.Sheets[sheet].Selected);
  m_Step.Where.Objects = true;
  Keep(on);
  const std::vector<uint32_t> slicers = SlicerSheets();
  for (uint32_t i : slicers)
    Keep(i);
  Sheet &s = m_Book.Sheets[on];
  XLSX::Table &t = s.Tables[index];
  t.Filters = filters;
  std::vector<uint32_t> places; // The filters' columns
  for (const XLSX::ColumnFilter &f : filters)
    places.push_back(t.Where.Column0 + static_cast<uint32_t>(std::find(t.ColumnIds.begin(), t.ColumnIds.end(), f.Column) - t.ColumnIds.begin()));
  for (uint32_t r = t.Where.Row0 + t.Header; r + t.Totals <= t.Where.Row1; ++r) {
    bool in = true;
    for (size_t k = 0; k < filters.size() && in; ++k) {
      const Cell *c = s.CellAt({r, places[k]});
      in = XLSX::Passes(filters[k], c, c && c->Kind != CellKind::Empty ? XLSX::Folded(m_Book.ShownOf(s, *c, m_Book.Looks[c->Look]).Text) : "").value_or(true);
    }
    RowSaid said = RowOf(on, r);
    if (said.Hidden == !in)
      continue;
    if (!said.There)
      said = {true, s.DefaultHeight, true, false, false, -1};
    said.Hidden = !in;
    if (in && said.Height <= 0)
      said.Height = s.DefaultHeight, said.Measured = true;
    SetRow(on, r, said);
  }
  CellRange where = t.Where;
  where.Row1 -= t.Totals && where.Row1 > where.Row0;
  std::erase_if(s.Filtered, [&](const XLSX::FilteredRows &f) { return static_cast<const CellRange &>(f) == where; });
  XLSX::FilteredRows rows{where, {}};
  for (size_t k = 0; k < filters.size(); ++k)
    if (filters[k].Type != XLSX::ColumnFilter::None)
      rows.Columns.push_back(places[k]);
  if (!rows.Columns.empty())
    s.Filtered.push_back(std::move(rows));
  Settle();
  m_Book.PlaceAll(s);
  m_Book.PlaceObjects(s);
  for (uint32_t i : slicers)
    if (i != on)
      m_Book.PlaceObjects(m_Book.Sheets[i]);
  End();
  return true;
}

bool CellEdit::FilterSlicer(uint32_t sheet, uint32_t id, const std::vector<bool> &chosen, std::string &error) {
  if (!CheckObjects(sheet, {id}, error))
    return false;
  std::shared_ptr<Slicer> slicer;
  for (const Object &o : m_Book.Sheets[sheet].Objects)
    if (o.Key == id && o.Type == Object::Slicer)
      slicer = o.Buttons;
  if (!slicer || chosen.size() != slicer->Items.size()) {
    error = slicer ? "What's in this slicer has changed" : "That isn't a slicer";
    return false;
  }
  std::vector<bool> now = chosen;
  if (std::find(now.begin(), now.end(), true) == now.end())
    now.assign(now.size(), true);
  bool same = true;
  for (size_t i = 0; i < now.size(); ++i)
    same = same && now[i] == slicer->Items[i].Chosen;
  if (same)
    return true;
  if (slicer->Table >= 0)
    return FilterTable(sheet, *slicer, now, error);

  std::set<int> hidden;
  for (size_t i = 0; i < now.size(); ++i)
    if (!now[i] && slicer->Items[i].Value >= 0)
      hidden.insert(slicer->Items[i].Value);
  std::vector<Repivot> all;
  for (size_t i = 0; i < m_Book.Pivots.size(); ++i) {
    const Pivot &p = m_Book.Pivots[i];
    if (std::find(slicer->Pivots.begin(), slicer->Pivots.end(), std::pair(m_Book.Sheets[p.Sheet].Id, p.Name)) == slicer->Pivots.end())
      continue;
    all.emplace_back();
    if (!Filtered(i, slicer->Field, hidden, all.back(), error))
      return false;
  }
  if (all.empty()) {
    error = "The pivot table this slicer is for isn't there any more";
    return false;
  }

  // Room for those that get bigger.
  auto one = [&](size_t at) -> const Pivot & {
    for (const Repivot &r : all)
      if (r.At == at)
        return r.Now;
    return m_Book.Pivots[at];
  };
  for (const Repivot &r : all) {
    const Sheet &s = m_Book.Sheets[r.Now.Sheet];
    const CellRange &where = r.Now.Where;
    auto full = [&](const std::string &what) {
      error = "The pivot table on \"" + s.Name + "\" would run into " + what;
      return false;
    };
    for (size_t i = 0; i < m_Book.Pivots.size(); ++i)
      if (i != r.At && m_Book.Pivots[i].Sheet == r.Now.Sheet && one(i).Where.Meets(where))
        return full("another pivot table");
    for (const XLSX::Table &t : s.Tables)
      if (t.Where.Meets(where))
        return full("a table");
    for (const CellRange &m : s.Merged)
      if (m.Meets(where) && !m.Meets(m_Book.Pivots[r.At].Where))
        return full("merged cells");
    for (const XLSX::Row &row : s.Rows) {
      if (row.Index < where.Row0 || row.Index > where.Row1)
        continue;
      for (const Cell &c : row.Cells)
        if ((c.Kind != CellKind::Empty || c.Formula) && where.Contains({row.Index, c.Column}) &&
            std::none_of(all.begin(), all.end(), [&](const Repivot &x) { return x.Now.Sheet == r.Now.Sheet && m_Book.Pivots[x.At].Where.Contains({row.Index, c.Column}); }))
          return full("cells that have something in them, at " + DocumentCore::CellName({row.Index, c.Column}));
    }
  }

  Begin(sheet, m_Book.Sheets[sheet].Selected);
  m_Step.Where.Objects = true;
  Shape &shape = Moving();
  std::set<uint32_t> placed;
  for (uint32_t i : SlicerSheets())
    placed.insert(i);
  for (const Repivot &r : all)
    placed.insert(r.Now.Sheet);
  for (uint32_t i : placed)
    Keep(i);
  std::map<uint32_t, std::map<std::pair<uint32_t, uint32_t>, Entry>> cells;
  for (const Repivot &r : all) {
    const CellRange &was = m_Book.Pivots[r.At].Where, &where = r.Now.Where;
    for (uint32_t row = was.Row0; row <= was.Row1; ++row)
      for (uint32_t column = was.Column0; column <= was.Column1; ++column)
        if (!where.Contains({row, column})) {
          Entry e;
          e.At = {row, column};
          e.Cell.Column = static_cast<uint16_t>(column);
          e.Cell.Look = UsualLook(r.Now.Sheet, e.At);
          cells[r.Now.Sheet].insert_or_assign({row, column}, std::move(e));
        }
  }
  std::vector<Pivot> before;
  for (Repivot &r : all) {
    for (Entry &e : r.Cells)
      cells[r.Now.Sheet].insert_or_assign({e.At.Row, e.At.Column}, std::move(e));
    before.push_back(m_Book.Pivots[r.At]);
    m_Book.Pivots[r.At] = r.Now;
  }
  for (auto &[on, some] : cells) {
    std::vector<Entry> entries;
    for (auto &[at, e] : some)
      entries.push_back(std::move(e));
    if (!Enter(on, entries, error)) {
      Abort();
      return false;
    }
  }
  std::vector<std::pair<uint32_t, Move>> charts;
  for (size_t i = 0; i < all.size(); ++i)
    Rechart(before[i], all[i].Now, charts);
  for (auto &[on, move] : charts) {
    Keep(on);
    placed.insert(on);
    move.Id = m_Book.Sheets[on].Id;
    move.Sheet = m_Book.Sheets[on].Name;
    shape.Moves.push_back(move);
    m_Log.push_back(std::move(move));
  }
  Settle();
  for (uint32_t i : placed) {
    m_Book.PlaceAll(m_Book.Sheets[i]);
    m_Book.PlaceObjects(m_Book.Sheets[i]);
  }
  End();
  return true;
}

} // namespace XLSXEdit
