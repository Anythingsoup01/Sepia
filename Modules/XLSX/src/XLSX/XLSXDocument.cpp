#include "XLSX/XLSXDocument.h"

#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace XLSX {

using DocumentCore::GridCell;
using DocumentCore::GridMatch;
using DocumentCore::GridSheet;
using DocumentCore::GridTotals;
using DocumentCore::OpenError;
using DocumentCore::PageBitmap;

static constexpr size_t KeptPictures = 24;

XLSXDocument::XLSXDocument() {
  m_FontMap = pango_cairo_font_map_new();
  cairo_font_options_t *options = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(options, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(options, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
  for (PangoContext **context : {&m_Context, &m_ChartContext}) {
    *context = pango_font_map_create_context(m_FontMap);
    // A point is a unit at every zoom, as in the Word module: text laid out
    // the same for every size it's drawn at.
    pango_cairo_context_set_resolution(*context, 72.0);
    pango_cairo_context_set_font_options(*context, options);
    pango_context_set_round_glyph_positions(*context, FALSE);
  }
  cairo_font_options_destroy(options);
  m_Layout = pango_layout_new(m_Context);
}

XLSXDocument::~XLSXDocument() {
  for (auto &[part, surface] : m_Pictures)
    if (surface)
      cairo_surface_destroy(surface);
  g_object_unref(m_Layout);
  g_object_unref(m_Context);
  g_object_unref(m_ChartContext);
  g_object_unref(m_FontMap);
#ifdef __GLIBC__
  m_Book.Sheets = {};
  m_Book.Texts = {};
  malloc_trim(0);
#endif
}

std::unique_ptr<XLSXDocument> XLSXDocument::Open(const std::filesystem::path &path, OpenError &error,
                                                 std::string &message) {
  std::unique_ptr<XLSXDocument> doc(new XLSXDocument());
  XLSXDocument *self = doc.get();
  doc->m_Measuring.Height = [self](const CellText &text, const Look &look, float width) {
    return self->HeightOf(text, look, width);
  };
  doc->m_Measuring.Digit = [self](const Font &font) { return self->DigitWidth(font); };
  if (!doc->m_Book.Open(path, doc->m_Measuring, error, message))
    return nullptr;
  doc->m_FileName = path.filename().string();
  doc->m_Book.FileName = doc->m_FileName;
  doc->m_Calc.Changed = [self](uint32_t sheet, CellRef at, const std::optional<Cell> &) { self->m_Filled.push_back({sheet, at}); };
  doc->m_Calc.FillMissing();
  doc->m_Calc.Changed = nullptr;
  doc->m_Facts.resize(doc->m_Book.Sheets.size());
  for (size_t i = 0; i < doc->m_Facts.size(); ++i)
    doc->m_Facts[i].resize(doc->m_Book.Sheets[i].Rules.size());
  doc->Paginate();
  error = OpenError::None;
  return doc;
}

uint32_t XLSXDocument::GetPageCount() const {
  if (m_PagesOld)
    const_cast<XLSXDocument *>(this)->Paginate();
  return static_cast<uint32_t>(m_Pages.size());
}

void XLSXDocument::CellsChanged() {
  m_Facts.assign(m_Book.Sheets.size(), {});
  for (size_t i = 0; i < m_Facts.size(); ++i)
    m_Facts[i].resize(m_Book.Sheets[i].Rules.size());
  m_Rules.clear();
  m_Charts.clear();
  m_Held.clear();
  m_FindKnown.clear();
  m_PagesOld = true;
}

bool XLSXDocument::FitRow(uint32_t sheet, uint32_t index, bool shrink) {
  Sheet &s = m_Book.Sheets[sheet];
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), index, [](const Row &r, uint32_t i) { return r.Index < i; });
  if (row == s.Rows.end() || row->Index != index || row->Fixed || row->Hidden)
    return false;
  const float before = row->Height;
  const bool measured = row->Measured;
  row->Measured = true;
  m_Book.MeasureRow(s, *row, m_Measuring);
  if (row->Height == before || (row->Height < before && !shrink)) {
    row->Height = before;
    row->Measured = measured;
    return false;
  }
  return true;
}

double XLSXDocument::WidthFor(uint32_t sheet, const Cell &cell) {
  const Look &look = m_Book.Looks[cell.Look];
  Set(m_Book.ShownOf(m_Book.Sheets[sheet], cell, look).Text, {}, look.Text);
  pango_layout_set_width(m_Layout, -1);
  int width = 0;
  pango_layout_get_size(m_Layout, &width, nullptr);
  return double(width) / PANGO_SCALE + 2 * Pad + 1.5;
}

cairo_surface_t *XLSXDocument::Picture(const std::string &part) {
  for (auto it = m_Pictures.begin(); it != m_Pictures.end(); ++it)
    if (it->first == part) {
      m_Pictures.splice(m_Pictures.begin(), m_Pictures, it);
      return it->second;
    }
  cairo_surface_t *surface = nullptr;
  if (auto bytes = m_Book.Package.Read(part)) {
    int w = 0, h = 0, channels = 0;
    stbi_uc *pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(bytes->data()),
                                            static_cast<int>(bytes->size()), &w, &h, &channels, 4);
    if (pixels && w > 0 && h > 0) {
      surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
      if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
        cairo_surface_flush(surface);
        unsigned char *data = cairo_image_surface_get_data(surface);
        const int stride = cairo_image_surface_get_stride(surface);
        for (int y = 0; y < h; ++y) {
          uint32_t *row = reinterpret_cast<uint32_t *>(data + size_t(y) * size_t(stride));
          const stbi_uc *in = pixels + size_t(y) * size_t(w) * 4;
          for (int x = 0; x < w; ++x) {
            const uint32_t a = in[x * 4 + 3];
            auto pre = [&](uint32_t c) { return (c * a + 127) / 255; };
            row[x] = (a << 24) | (pre(in[x * 4]) << 16) | (pre(in[x * 4 + 1]) << 8) | pre(in[x * 4 + 2]);
          }
        }
        cairo_surface_mark_dirty(surface);
      } else {
        cairo_surface_destroy(surface);
        surface = nullptr;
      }
    }
    if (pixels)
      stbi_image_free(pixels);
  }
  m_Pictures.emplace_front(part, surface);
  while (m_Pictures.size() > KeptPictures) {
    if (m_Pictures.back().second)
      cairo_surface_destroy(m_Pictures.back().second);
    m_Pictures.pop_back();
  }
  return surface;
}

// ---------------------------------------------------------------------------
// The sheets, for the app

GridSheet XLSXDocument::GetSheet(uint32_t index) {
  GridSheet out;
  if (index >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[index];
  out.Name = s.Name;
  out.Id = s.Id;
  out.Hidden = s.Hidden;
  out.TabColour = s.TabColour;
  out.Headings = s.Headings && !s.Chart;
  out.Zoom = s.Zoom;
  out.Rows = s.Down;
  out.Columns = s.Along;
  out.UsedRows = s.UsedRows;
  out.UsedColumns = s.UsedColumns;
  out.FrozenRows = s.FrozenRows;
  out.FrozenColumns = s.FrozenColumns;
  out.SplitX = s.SplitX, out.SplitY = s.SplitY;
  out.Corner = s.First, out.SplitCorner = s.Last;
  out.Selected = s.Selected;
  out.Merged = s.Merged;
  return out;
}

cairo_surface_t *SurfaceFor(PageBitmap &out, uint32_t w, uint32_t h) {
  out.Reset();
  if (!w || !h || w > 32000 || h > 32000 ||
      cairo_format_stride_for_width(CAIRO_FORMAT_RGB24, static_cast<int>(w)) != static_cast<int>(w * 4))
    return nullptr;
  out.Pixels.resize(size_t(w) * h * 4);
  cairo_surface_t *surface = cairo_image_surface_create_for_data(
      out.Pixels.data(), CAIRO_FORMAT_RGB24, static_cast<int>(w), static_cast<int>(h), static_cast<int>(w * 4));
  if (cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS)
    return surface;
  cairo_surface_destroy(surface);
  out.Reset();
  return nullptr;
}

void Finish(cairo_surface_t *surface, PageBitmap &out, uint32_t w, uint32_t h) {
  cairo_surface_flush(surface);
  cairo_surface_destroy(surface);
  out.Width = w;
  out.Height = h;
  uint8_t *data = out.Pixels.data();
  for (size_t i = 0; i < size_t(w) * h; ++i) {
    uint32_t px;
    std::memcpy(&px, data + i * 4, 4);
    data[i * 4 + 0] = static_cast<uint8_t>(px >> 16);
    data[i * 4 + 1] = static_cast<uint8_t>(px >> 8);
    data[i * 4 + 2] = static_cast<uint8_t>(px);
    data[i * 4 + 3] = 255;
  }
}

bool XLSXDocument::RenderArea(uint32_t sheet, int64_t x, int64_t y, uint32_t width, uint32_t height, float scale,
                              PageBitmap &out) {
  out.Reset();
  if (sheet >= m_Book.Sheets.size() || !(scale > 0))
    return false;
  cairo_surface_t *surface = SurfaceFor(out, width, height);
  if (!surface)
    return false;
  Canvas c;
  c.Cr = cairo_create(surface);
  cairo_set_source_rgb(c.Cr, 1, 1, 1);
  cairo_paint(c.Cr);
  c.Scale = scale;
  c.X = x;
  c.Y = y;
  c.Width = static_cast<int>(width);
  c.Height = static_cast<int>(height);
  const Sheet &s = m_Book.Sheets[sheet];
  c.Within = {0, 0, s.Down.GetCount() - 1, s.Along.GetCount() - 1};
  c.Gridlines = s.Gridlines && !s.Chart;
  Draw(c, sheet);
  cairo_destroy(c.Cr);
  Finish(surface, out, width, height);
  return true;
}

GridCell XLSXDocument::GetCell(uint32_t sheet, CellRef at) {
  GridCell out;
  if (sheet >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[sheet];
  if (const CellRange *merged = s.MergedAt(at))
    at = {merged->Row0, merged->Column0};
  if (const Cell *cell = s.CellAt(at)) {
    out.Text = m_Book.ShownOf(s, *cell, m_Book.Looks[cell->Look]).Text;
    out.Input = m_Book.InputOf(s, *cell);
  }
  for (const Comment &c : s.Comments)
    if (c.At == at)
      out.Comment = c.Text;
  for (const Link &l : s.Links) {
    if (!l.Where.Contains(at))
      continue;
    out.Uri = l.Uri;
    if (!l.Uri.empty() || l.Place.empty())
      break;
    // "'My Sheet'!A1", or a name given to a place.
    std::string place = l.Place[0] == '#' ? l.Place.substr(1) : l.Place;
    if (const auto name = m_Book.Names.find(place); name != m_Book.Names.end())
      place = name->second;
    uint32_t to = sheet;
    if (const size_t mark = place.rfind('!'); mark != std::string::npos) {
      std::string name = place.substr(0, mark);
      if (name.size() > 1 && name.front() == '\'' && name.back() == '\'')
        name = name.substr(1, name.size() - 2);
      for (size_t i = 0; (i = name.find("''", i)) != std::string::npos; ++i)
        name.erase(i, 1);
      place = place.substr(mark + 1);
      to = UINT32_MAX;
      for (uint32_t i = 0; i < m_Book.Sheets.size(); ++i)
        if (g_ascii_strcasecmp(m_Book.Sheets[i].Name.c_str(), name.c_str()) == 0)
          to = i;
    }
    if (const auto range = DocumentCore::ReadCellName(place); range && to != UINT32_MAX)
      out.Target = {to, {range->Row0, range->Column0}};
    break;
  }
  return out;
}

std::string XLSXDocument::GetText(uint32_t sheet, const CellRange &range) {
  std::string out;
  if (sheet >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[sheet];
  // As far as there's anything, of whole rows and columns.
  const uint32_t lastRow = std::min(range.Row1, std::max(range.Row0, s.UsedRows ? s.UsedRows - 1 : 0));
  const uint32_t lastColumn = std::min(range.Column1, std::max(range.Column0, s.UsedColumns ? s.UsedColumns - 1 : 0));
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), range.Row0,
                              [](const Row &r, uint32_t i) { return r.Index < i; });
  for (uint32_t r = range.Row0; r <= lastRow; ++r) {
    if (r > range.Row0)
      out += '\n';
    const bool here = row != s.Rows.end() && row->Index == r;
    uint32_t column = range.Column0;
    if (here)
      for (const Cell &cell : row->Cells) {
        if (cell.Column < range.Column0 || cell.Column > lastColumn)
          continue;
        for (; column < cell.Column; ++column)
          out += '\t';
        std::string text = m_Book.ShownOf(s, cell, m_Book.Looks[cell.Look]).Text;
        // One with tabs or lines in it is quoted, as Excel copies it.
        if (range.Row0 != range.Row1 || range.Column0 != range.Column1)
          if (text.find_first_of("\t\n\"") != std::string::npos && text.find_first_of("\t\n") != std::string::npos) {
            for (size_t i = 0; (i = text.find('"', i)) != std::string::npos; i += 2)
              text.insert(i, 1, '"');
            text = '"' + text + '"';
          }
        out += text;
      }
    for (; column < lastColumn; ++column)
      out += '\t';
    if (here)
      ++row;
  }
  return out;
}

GridTotals XLSXDocument::GetTotals(uint32_t sheet, const CellRange &range) {
  GridTotals out;
  if (sheet >= m_Book.Sheets.size())
    return out;
  const Sheet &s = m_Book.Sheets[sheet];
  const NumberFormat *format = nullptr;
  auto row = std::lower_bound(s.Rows.begin(), s.Rows.end(), range.Row0,
                              [](const Row &r, uint32_t i) { return r.Index < i; });
  for (; row != s.Rows.end() && row->Index <= range.Row1; ++row) {
    if (row->Hidden)
      continue;
    for (const Cell &cell : row->Cells) {
      if (cell.Column < range.Column0 || cell.Column > range.Column1 || cell.Kind == CellKind::Empty)
        continue;
      ++out.Filled;
      if (cell.Kind != CellKind::Number)
        continue;
      if (!out.Numbers++) {
        out.Min = out.Max = cell.Number;
        format = &m_Book.Formats[m_Book.Looks[cell.Look].Format];
      }
      out.Sum += cell.Number;
      out.Min = std::min(out.Min, cell.Number);
      out.Max = std::max(out.Max, cell.Number);
    }
  }
  if (format) {
    auto text = [&](double v) {
      const Shown shown = format->Number(v, m_Book.From1904);
      return shown.Impossible || shown.Text.empty() ? General(v) : shown.Text;
    };
    out.SumText = text(out.Sum);
    out.AverageText = text(out.Sum / double(out.Numbers));
    out.MinText = text(out.Min);
    out.MaxText = text(out.Max);
  }
  return out;
}

CellRef XLSXDocument::GetEdge(uint32_t sheet, CellRef at, int rows, int columns) {
  if (sheet >= m_Book.Sheets.size() || (!rows && !columns))
    return at;
  const Sheet &s = m_Book.Sheets[sheet];
  // The filled cells along the way, in order of going.
  std::vector<uint32_t> filled;
  if (columns) {
    if (const Row *row = s.RowAt(at.Row))
      for (const Cell &cell : row->Cells)
        if (cell.Kind != CellKind::Empty)
          filled.push_back(cell.Column);
  } else {
    for (const Row &row : s.Rows) {
      auto it = std::lower_bound(row.Cells.begin(), row.Cells.end(), at.Column,
                                 [](const Cell &c, uint32_t i) { return c.Column < i; });
      if (it != row.Cells.end() && it->Column == at.Column && it->Kind != CellKind::Empty)
        filled.push_back(row.Index);
    }
  }
  const uint32_t from = columns ? at.Column : at.Row;
  const bool on = (columns ? columns : rows) > 0;
  uint32_t to = on ? (columns ? s.Along.GetCount() : s.Down.GetCount()) - 1 : 0;
  auto has = [&](uint32_t i) { return std::binary_search(filled.begin(), filled.end(), i); };
  const uint32_t next = on ? from + 1 : from - 1;
  if (from != to) {
    if (has(from) && has(next)) {
      to = next;
      while (has(on ? to + 1 : to - 1))
        to = on ? to + 1 : to - 1;
    } else if (on) {
      if (auto it = std::upper_bound(filled.begin(), filled.end(), from); it != filled.end())
        to = *it;
    } else if (auto it = std::lower_bound(filled.begin(), filled.end(), from); it != filled.begin()) {
      to = *(it - 1);
    }
  }
  return columns ? CellRef{at.Row, to} : CellRef{to, at.Column};
}

bool XLSXDocument::Find(const std::string &text, bool matchCase, GridSearch &place, std::vector<GridMatch> &out) {
  auto folded = [&](const std::string &s) {
    if (matchCase)
      return s;
    // Quickly for plain letters, which most are.
    std::string low(s);
    bool plain = true;
    for (char &c : low) {
      plain &= !(c & 0x80);
      c = g_ascii_tolower(c);
    }
    if (plain)
      return low;
    char *f = g_utf8_casefold(s.c_str(), static_cast<gssize>(s.size()));
    low = f;
    g_free(f);
    return low;
  };
  const std::string wanted = folded(text);
  if (wanted.empty())
    return false;
  // The same texts are in many cells: each looked through once.
  std::vector<int8_t> &known = m_FindKnown;
  if ((place.Sheet == 0 && place.Row == 0) || known.size() != m_Book.Texts.size())
    known.assign(m_Book.Texts.size(), -1);
  size_t left = 50000; // Cells to look at before letting others in
  for (; place.Sheet < m_Book.Sheets.size(); ++place.Sheet, place.Row = 0) {
    const uint32_t i = place.Sheet;
    const Sheet &s = m_Book.Sheets[i];
    if (s.Hidden)
      continue;
    for (; place.Row < s.Rows.size(); ++place.Row) {
      const Row &row = s.Rows[place.Row];
      if (left == 0)
        return true;
      left -= std::min(left, row.Cells.size() + 1);
      for (const Cell &cell : row.Cells) {
        if (cell.Kind == CellKind::Empty)
          continue;
        bool found = false;
        if (cell.Kind == CellKind::Text) {
          int8_t &k = known[cell.Text];
          if (k < 0)
            k = folded(m_Book.Texts[cell.Text].Text).find(wanted) != std::string::npos;
          found = k > 0;
        } else {
          found = folded(m_Book.ShownOf(s, cell, m_Book.Looks[cell.Look]).Text).find(wanted) != std::string::npos;
        }
        if (found)
          out.push_back({i, {row.Index, cell.Column}});
      }
    }
  }
  known = {};
  return false;
}

// ---------------------------------------------------------------------------
// The module

bool XLSXModule::CanOpen(const std::filesystem::path &path) const {
  std::ifstream in(path, std::ios::binary);
  char head[4] = {};
  in.read(head, sizeof(head));
  return in.gcount() == 4 &&
         (std::memcmp(head, "PK\x03\x04", 4) == 0 || std::memcmp(head, "\xD0\xCF\x11\xE0", 4) == 0);
}

DocumentCore::OpenResult XLSXModule::Open(const std::filesystem::path &path, const std::string &password) {
  (void)password;
  DocumentCore::OpenResult result;
  result.Document = XLSXDocument::Open(path, result.Error, result.Message);
  if (!result.Document && result.Error == OpenError::None)
    result.Error = OpenError::Unknown;
  return result;
}

} // namespace XLSX
