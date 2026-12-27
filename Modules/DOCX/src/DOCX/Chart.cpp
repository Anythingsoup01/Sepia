// Reading charts' cached numbers and drawing them: bars and columns
// (clustered, stacked, 100%), lines, areas, pies and doughnuts, scatter and
// radar plots, with their title, legend, axes and gridlines, close to how
// Office draws them by default.
#include "DOCX/Chart.h"
#include "DOCX/Styles.h"
#include "DOCX/Xml.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>

namespace DOCX {

static const double NaN = std::numeric_limits<double>::quiet_NaN();

static std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), ::tolower);
  return s;
}

// Office's palette (2013 on), for charts without a theme.
static const uint32_t OfficePalette[] = {0x4472C4, 0xED7D31, 0xA5A5A5,
                                         0xFFC000, 0x5B9BD5, 0x70AD47};

// ---------------------------------------------------------------------------
// Reading

static std::string ValOf(const xmlNode *n) {
  return Plain(n, "val").value_or("");
}

// A c:strRef/c:numRef/c:strLit/c:numLit's points, by index.
static std::vector<std::string> Points(const xmlNode *source,
                                       std::string *format = nullptr) {
  std::vector<std::string> out;
  if (!source)
    return out;
  const xmlNode *cache = nullptr;
  for (const char *name : {"numRef", "strRef", "multiLvlStrRef"})
    if (const xmlNode *ref = Child(source, Ns::C, name)) {
      cache = Child(ref, Ns::C, "numCache");
      if (!cache)
        cache = Child(ref, Ns::C, "strCache");
      if (!cache)
        if (const xmlNode *multi = Child(ref, Ns::C, "multiLvlStrCache"))
          cache = Child(multi, Ns::C, "lvl"); // The innermost level
    }
  if (!cache)
    cache = Child(source, Ns::C, "numLit");
  if (!cache)
    cache = Child(source, Ns::C, "strLit");
  if (!cache)
    return out;
  if (format)
    if (const xmlNode *code = Child(cache, Ns::C, "formatCode"))
      *format = TextOf(code);
  size_t count = 0;
  if (auto n = Number(Plain(Child(cache, Ns::C, "ptCount"), "val")))
    count = static_cast<size_t>(std::clamp<long>(*n, 0, 100000));
  for (const xmlNode *pt = Child(cache, Ns::C, "pt"); pt;
       pt = Next(pt, Ns::C, "pt")) {
    const size_t idx = static_cast<size_t>(
        std::clamp<long>(Number(Plain(pt, "idx")).value_or(0), 0, 100000));
    if (idx >= out.size())
      out.resize(idx + 1);
    out[idx] = TextOf(Child(pt, Ns::C, "v"));
  }
  if (out.size() < count)
    out.resize(count);
  return out;
}

// The cells a source names ("Sheet1!$A$1:$A$9"), or "".
static std::string CellsOf(const xmlNode *source) {
  for (const char *name : {"numRef", "strRef", "multiLvlStrRef"})
    if (const xmlNode *ref = source ? Child(source, Ns::C, name) : nullptr)
      return TextOf(Child(ref, Ns::C, "f"));
  return {};
}

static std::vector<double> Numbers(const xmlNode *source,
                                   std::string *format = nullptr) {
  std::vector<double> out;
  for (const std::string &s : Points(source, format)) {
    char *end = nullptr;
    const double v = s.empty() ? NaN : std::strtod(s.c_str(), &end);
    out.push_back(s.empty() || end == s.c_str() ? NaN : v);
  }
  return out;
}

static int32_t FillOf(const xmlNode *spPr, const Theme &theme) {
  if (!spPr)
    return -1;
  if (const xmlNode *fill = Child(spPr, Ns::A, "solidFill"))
    return ReadColour(fill, theme);
  if (const xmlNode *grad = Child(spPr, Ns::A, "gradFill"))
    if (const xmlNode *list = Child(grad, Ns::A, "gsLst"))
      if (const xmlNode *gs = Child(list, Ns::A, "gs"))
        return ReadColour(gs, theme);
  return -1;
}

static int32_t LineOf(const xmlNode *spPr, const Theme &theme) {
  const xmlNode *ln = spPr ? Child(spPr, Ns::A, "ln") : nullptr;
  if (!ln)
    return -1;
  if (const xmlNode *fill = Child(ln, Ns::A, "solidFill"))
    return ReadColour(fill, theme);
  return -1;
}

static std::string RichText(const xmlNode *tx) {
  std::string out;
  const xmlNode *rich = tx ? Child(tx, Ns::C, "rich") : nullptr;
  if (!rich)
    return out;
  for (const xmlNode *p = Child(rich, Ns::A, "p"); p; p = Next(p, Ns::A, "p")) {
    if (!out.empty())
      out += '\n';
    for (const xmlNode *r = p->children; r; r = r->next)
      if (Is(r, Ns::A, "r") || Is(r, Ns::A, "fld"))
        out += TextOf(Child(r, Ns::A, "t"));
  }
  return out;
}

bool ReadChart(xmlDoc *doc, const Theme &theme, Chart &out) {
  out = Chart();
  const xmlNode *space = doc ? xmlDocGetRootElement(doc) : nullptr;
  if (!Is(space, Ns::C, "chartSpace"))
    return false;
  out.Pivot = Child(space, Ns::C, "pivotSource") != nullptr;
  const xmlNode *chart = Child(space, Ns::C, "chart");
  const xmlNode *plotArea = chart ? Child(chart, Ns::C, "plotArea") : nullptr;
  if (!plotArea)
    return false;
  for (const char *accent :
       {"accent1", "accent2", "accent3", "accent4", "accent5", "accent6"}) {
    auto it = theme.Colours.find(accent);
    out.Palette.push_back(it != theme.Colours.end()
                              ? it->second
                              : OfficePalette[out.Palette.size() % 6]);
  }

  // Its title: written, or (one series, not deleted) the series' name.
  const xmlNode *title = Child(chart, Ns::C, "title");
  const bool deleted = IsTrue(ValOf(Child(chart, Ns::C, "autoTitleDeleted")));
  if (title) {
    out.HasTitle = true;
    out.Title = RichText(Child(title, Ns::C, "tx"));
    if (out.Title.empty()) {
      const std::vector<std::string> ref = Points(Child(title, Ns::C, "tx"));
      out.TitleFrom = CellsOf(Child(title, Ns::C, "tx"));
      out.Title = ref.empty() ? "" : ref[0];
    }
  }

  for (const xmlNode *n = plotArea->children; n; n = n->next) {
    if (n->type != XML_ELEMENT_NODE || NamespaceOf(n) != Ns::C)
      continue;
    const std::string name = reinterpret_cast<const char *>(n->name);
    ChartPlot plot;
    if (name == "barChart" || name == "bar3DChart")
      plot.Kind = ChartKind::Bar;
    else if (name == "lineChart" || name == "line3DChart" ||
             name == "stockChart")
      plot.Kind = ChartKind::Line;
    else if (name == "areaChart" || name == "area3DChart")
      plot.Kind = ChartKind::Area;
    else if (name == "pieChart" || name == "pie3DChart" || name == "ofPieChart")
      plot.Kind = ChartKind::Pie;
    else if (name == "doughnutChart")
      plot.Kind = ChartKind::Doughnut;
    else if (name == "scatterChart" || name == "bubbleChart")
      plot.Kind = ChartKind::Scatter;
    else if (name == "radarChart")
      plot.Kind = ChartKind::Radar;
    else
      continue;
    plot.Horizontal = ValOf(Child(n, Ns::C, "barDir")) == "bar";
    const std::string grouping = ValOf(Child(n, Ns::C, "grouping"));
    plot.Grouping = grouping == "stacked" ? ChartGrouping::Stacked
                    : grouping == "percentStacked"
                        ? ChartGrouping::PercentStacked
                        : ChartGrouping::Clustered;
    plot.VaryColours = IsTrue(ValOf(Child(n, Ns::C, "varyColors")));
    if (auto gap = Number(Plain(Child(n, Ns::C, "gapWidth"), "val")))
      plot.GapWidth =
          static_cast<float>(std::clamp<long>(*gap, 0, 500)) / 100.0f;
    if (auto overlap = Number(Plain(Child(n, Ns::C, "overlap"), "val")))
      plot.Overlap =
          static_cast<float>(std::clamp<long>(*overlap, -100, 100)) / 100.0f;
    else if (plot.Grouping != ChartGrouping::Clustered)
      plot.Overlap = 1;
    if (auto first = Number(Plain(Child(n, Ns::C, "firstSliceAng"), "val")))
      plot.FirstSlice = static_cast<float>(*first);
    if (auto hole = Number(Plain(Child(n, Ns::C, "holeSize"), "val")))
      plot.Hole = static_cast<float>(std::clamp<long>(*hole, 10, 90)) / 100.0f;
    if (const xmlNode *labels = Child(n, Ns::C, "dLbls")) {
      plot.ShowValues = IsTrue(ValOf(Child(labels, Ns::C, "showVal")));
      plot.ShowPercent = IsTrue(ValOf(Child(labels, Ns::C, "showPercent")));
    }
    const std::string scatterStyle = ValOf(Child(n, Ns::C, "scatterStyle"));
    const bool lineMarkers =
        !Child(n, Ns::C, "marker") || IsTrue(ValOf(Child(n, Ns::C, "marker")));
    for (const xmlNode *ser = Child(n, Ns::C, "ser"); ser;
         ser = Next(ser, Ns::C, "ser")) {
      ChartSeries s;
      const xmlNode *tx = Child(ser, Ns::C, "tx");
      if (tx) {
        const std::vector<std::string> names = Points(tx);
        s.Name = !names.empty() ? names[0] : TextOf(Child(tx, Ns::C, "v"));
        s.NameFrom = CellsOf(tx);
      }
      const xmlNode *spPr = Child(ser, Ns::C, "spPr");
      s.Colour = plot.Kind == ChartKind::Line ||
                         plot.Kind == ChartKind::Scatter ||
                         plot.Kind == ChartKind::Radar
                     ? LineOf(spPr, theme)
                     : FillOf(spPr, theme);
      if (s.Colour < 0)
        s.Colour = FillOf(spPr, theme);
      std::string format;
      if (plot.Kind == ChartKind::Scatter) {
        s.X = Numbers(Child(ser, Ns::C, "xVal"));
        s.Values = Numbers(Child(ser, Ns::C, "yVal"), &format);
        s.XFrom = CellsOf(Child(ser, Ns::C, "xVal"));
        s.ValuesFrom = CellsOf(Child(ser, Ns::C, "yVal"));
        if (s.X.empty() || std::all_of(s.X.begin(), s.X.end(), [](double v) {
              return std::isnan(v);
            })) {
          s.X.clear();
          for (size_t i = 0; i < s.Values.size(); ++i)
            s.X.push_back(static_cast<double>(i + 1));
        }
      } else {
        s.Values = Numbers(Child(ser, Ns::C, "val"), &format);
        s.ValuesFrom = CellsOf(Child(ser, Ns::C, "val"));
        if (out.Categories.empty()) {
          out.Categories = Points(Child(ser, Ns::C, "cat"));
          out.CategoriesFrom = CellsOf(Child(ser, Ns::C, "cat"));
          // Numbers as categories (dates, years) in their format.
          std::string catFormat;
          std::vector<double> nums =
              Numbers(Child(ser, Ns::C, "cat"), &catFormat);
          if (!catFormat.empty() && catFormat != "General")
            for (size_t i = 0; i < out.Categories.size() && i < nums.size();
                 ++i)
              if (!std::isnan(nums[i]))
                out.Categories[i] = FormatChartNumber(nums[i], catFormat);
        }
      }
      if (!format.empty() && out.NumberFormat == "General")
        out.NumberFormat = format;
      const xmlNode *marker = Child(ser, Ns::C, "marker");
      const std::string symbol = ValOf(Child(marker, Ns::C, "symbol"));
      s.Markers =
          symbol.empty()
              ? (plot.Kind == ChartKind::Scatter
                     ? scatterStyle.find("Marker") != std::string::npos ||
                           scatterStyle.empty() || scatterStyle == "marker"
                     : lineMarkers)
              : symbol != "none";
      if (s.Colour < 0 && plot.Kind != ChartKind::Bar)
        s.Colour = FillOf(Child(marker, Ns::C, "spPr"), theme);
      s.Joined = !Child(Child(spPr, Ns::A, "ln"), Ns::A, "noFill");
      s.Smooth = IsTrue(ValOf(Child(ser, Ns::C, "smooth")));
      for (const xmlNode *dPt = Child(ser, Ns::C, "dPt"); dPt;
           dPt = Next(dPt, Ns::C, "dPt")) {
        const size_t idx = static_cast<size_t>(std::clamp<long>(
            Number(Plain(Child(dPt, Ns::C, "idx"), "val")).value_or(0), 0,
            10000));
        if (idx >= s.PointColours.size())
          s.PointColours.resize(idx + 1, -1);
        s.PointColours[idx] = FillOf(Child(dPt, Ns::C, "spPr"), theme);
      }
      plot.Series.push_back(std::move(s));
    }
    if (!plot.Series.empty())
      out.Plots.push_back(std::move(plot));
  }
  if (out.Plots.empty())
    return false;

  // A single series names an untitled chart, as Office shows it.
  size_t series = 0;
  for (const ChartPlot &p : out.Plots)
    series += p.Series.size();
  if (title && out.Title.empty()) {
    // A title with no text of its own: a pie's (or one series') name, or
    // Office's placeholder.
    out.TitleIsName = series == 1 && !out.Plots[0].Series[0].Name.empty();
    out.Title = out.TitleIsName
                    ? out.Plots[0].Series[0].Name
                    : "Chart Title";
  }
  if (!title && !deleted && series == 1 &&
      !out.Plots[0].Series[0].Name.empty()) {
    out.HasTitle = out.TitleIsName = true;
    out.Title = out.Plots[0].Series[0].Name;
  }
  // Text sizes: the chart's own (c:txPr on the chart space), then each
  // part's.
  std::function<std::optional<double>(const xmlNode *)> sizeOf = [&](const xmlNode *n) -> std::optional<double> {
    for (const xmlNode *c = n ? n->children : nullptr; c; c = c->next) {
      if (c->type != XML_ELEMENT_NODE)
        continue;
      if (Is(c, Ns::A, "defRPr") || Is(c, Ns::A, "rPr"))
        if (auto sz = Number(Plain(c, "sz")))
          return *sz / 100.0;
      if (Is(c, Ns::C, "ser") || Is(c, Ns::C, "dLbl"))
        continue;
      if (auto inner = sizeOf(c))
        return inner;
    }
    return std::nullopt;
  };
  if (auto base = sizeOf(Child(xmlDocGetRootElement(doc), Ns::C, "txPr"))) {
    out.TitleSize = static_cast<float>(*base * 1.2);
    out.AxisSize = out.LegendSize = out.LabelSize = static_cast<float>(*base);
  }
  if (const xmlNode *t = Child(chart, Ns::C, "title"))
    if (auto v = sizeOf(t))
      out.TitleSize = static_cast<float>(*v);
  for (const char *axis : {"catAx", "valAx", "dateAx"})
    if (auto v = sizeOf(Child(Child(plotArea, Ns::C, axis), Ns::C, "txPr"))) {
      out.AxisSize = static_cast<float>(*v);
      break;
    }
  if (auto v = sizeOf(Child(Child(chart, Ns::C, "legend"), Ns::C, "txPr")))
    out.LegendSize = static_cast<float>(*v);
  for (const xmlNode *p = plotArea->children; p; p = p->next)
    if (auto v = sizeOf(Child(Child(Child(p, Ns::C, "ser"), Ns::C, "dLbls"), Ns::C, "txPr"))) {
      out.LabelSize = static_cast<float>(*v);
      break;
    }
  if (const xmlNode *legend = Child(chart, Ns::C, "legend")) {
    out.Legend = true;
    const std::string at = ValOf(Child(legend, Ns::C, "legendPos"));
    out.LegendAt = at.empty() ? 'r' : at[0];
  }
  // The value axis: its gridlines, scale and number format.
  // (A scatter plot has two, the one up its side being the values'.)
  const xmlNode *values = Child(plotArea, Ns::C, "valAx"), *across = nullptr;
  for (const char *axis : {"catAx", "dateAx", "serAx"})
    if (!across)
      across = Child(plotArea, Ns::C, axis);
  if (!across)
    if (const xmlNode *second = Next(values, Ns::C, "valAx")) {
      const std::string at = ValOf(Child(second, Ns::C, "axPos"));
      const bool side = at == "l" || at == "r";
      across = side ? values : second;
      values = side ? second : values;
    }
  auto named = [&](const xmlNode *ax) {
    const xmlNode *t = ax && !IsTrue(ValOf(Child(ax, Ns::C, "delete"))) ? Child(ax, Ns::C, "title") : nullptr;
    if (!t)
      return std::string();
    const std::vector<std::string> ref = Points(Child(t, Ns::C, "tx"));
    const std::string text = RichText(Child(t, Ns::C, "tx"));
    return !text.empty() ? text : !ref.empty() ? ref[0] : std::string("Axis Title");
  };
  out.XTitle = named(across);
  out.YTitle = named(values);
  for (const xmlNode *ax : {values})
    if (ax) {
      out.Gridlines = Child(ax, Ns::C, "majorGridlines") != nullptr;
      out.Between = ValOf(Child(ax, Ns::C, "crossBetween")) != "midCat";
      if (const xmlNode *scaling = Child(ax, Ns::C, "scaling")) {
        if (auto v = Real(Plain(Child(scaling, Ns::C, "min"), "val"))) {
          out.Min = *v;
          out.FixedMin = true;
        }
        if (auto v = Real(Plain(Child(scaling, Ns::C, "max"), "val"))) {
          out.Max = *v;
          out.FixedMax = true;
        }
      }
      if (const xmlNode *fmt = Child(ax, Ns::C, "numFmt")) {
        const std::string code = Plain(fmt, "formatCode").value_or("");
        const bool linked = IsTrue(Plain(fmt, "sourceLinked").value_or("0"));
        if (!code.empty() && !linked)
          out.NumberFormat = code;
      }
    }
  return true;
}

// ---------------------------------------------------------------------------
// Numbers

namespace {

// The bytes of the UTF-8 character starting at i.
size_t CharLength(const std::string &s, size_t i) {
  size_t n = 1;
  while (i + n < s.size() &&
         (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80)
    ++n;
  return n;
}

} // namespace

std::string FormatChartNumber(double value, const std::string &format) {
  if (std::isnan(value))
    return {};
  std::string f = format;
  // The positive part of a format with sections; quoted text and colours
  // aside.
  if (const size_t semi = f.find(';'); semi != std::string::npos)
    f = f.substr(0, semi);
  std::string prefix, suffix, code;
  for (size_t i = 0; i < f.size(); ++i) {
    const char c = f[i];
    if (c == '"') {
      const size_t end = f.find('"', i + 1);
      (code.empty() ? prefix : suffix) += f.substr(
          i + 1, end == std::string::npos ? std::string::npos : end - i - 1);
      i = end == std::string::npos ? f.size() : end;
    } else if (c == '[') {
      const size_t end = f.find(']', i);
      const std::string inside =
          f.substr(i + 1, end == std::string::npos ? 0 : end - i - 1);
      if (inside.size() > 1 && inside[0] == '$') // [$€-x]: a currency sign
        (code.empty() ? prefix : suffix) +=
            inside.substr(1, inside.find('-') - 1);
      i = end == std::string::npos ? f.size() : end;
    } else if (c == '\\' && i + 1 < f.size()) {
      const size_t n = CharLength(f, i + 1);
      (code.empty() ? prefix : suffix) += f.substr(i + 1, n);
      i += n;
    } else if (c == '0' || c == '#' || c == '.' || c == ',' || c == '%' ||
               c == '?') {
      code += c;
    } else if (c == '$' || c == ' ' || c == '-' || c == '(' || c == ')') {
      (code.empty() ? prefix : suffix) += c;
    } else if (c == '_' || c == '*') {
      ++i; // Room for a character, or filling: nothing
    }
  }
  // Dates: days since 1900 (Excel's count, with its 29 February 1900).
  {
    const std::string lower = Lower(f);
    bool date = false;
    for (size_t i = 0; i < lower.size(); ++i) {
      if (lower[i] == '"') {
        i = lower.find('"', i + 1);
        if (i == std::string::npos)
          break;
        continue;
      }
      if (lower[i] == 'y' || lower[i] == 'd' ||
          (lower[i] == 'm' && lower.find("am/pm") == std::string::npos))
        date = true;
    }
    if (date && value >= 1 && value < 2958466) {
      long days = static_cast<long>(value);
      if (days > 59)
        --days; // The day that wasn't
      // 1900-01-01 is day 1: its Julian day number is 2415021.
      const long jd = days + 2415020;
      long a2 = jd + 32044, b2 = (4 * a2 + 3) / 146097,
           c2 = a2 - 146097 * b2 / 4;
      long d2 = (4 * c2 + 3) / 1461, e2 = c2 - 1461 * d2 / 4,
           m2 = (5 * e2 + 2) / 153;
      const int day = static_cast<int>(e2 - (153 * m2 + 2) / 5 + 1);
      const int month = static_cast<int>(m2 + 3 - 12 * (m2 / 10));
      const long year = 100 * b2 + d2 - 4800 + m2 / 10;
      static const char *names[] = {"January", "February", "March",
                                    "April",   "May",      "June",
                                    "July",    "August",   "September",
                                    "October", "November", "December"};
      std::string outText;
      for (size_t i = 0; i < f.size();) {
        const char c =
            static_cast<char>(std::tolower(static_cast<unsigned char>(f[i])));
        size_t run = 1;
        while (i + run < f.size() &&
               std::tolower(static_cast<unsigned char>(f[i + run])) == c)
          ++run;
        char buf[32];
        if (c == 'y') {
          std::snprintf(buf, sizeof buf, run <= 2 ? "%02ld" : "%04ld",
                        run <= 2 ? year % 100 : year);
          outText += buf;
        } else if (c == 'm') {
          if (run >= 4)
            outText += names[month - 1];
          else if (run == 3)
            outText += std::string(names[month - 1]).substr(0, 3);
          else {
            std::snprintf(buf, sizeof buf, run == 2 ? "%02d" : "%d", month);
            outText += buf;
          }
        } else if (c == 'd') {
          std::snprintf(buf, sizeof buf, run == 2 ? "%02d" : "%d", day);
          outText += run >= 3 ? "" : buf;
        } else if (c == '"') {
          const size_t end = f.find('"', i + 1);
          outText +=
              f.substr(i + 1, end == std::string::npos ? std::string::npos
                                                       : end - i - 1);
          run = (end == std::string::npos ? f.size() : end + 1) - i;
        } else if (c == '[') {
          const size_t end = f.find(']', i);
          run = (end == std::string::npos ? f.size() : end + 1) - i;
        } else if (c == '\\' && i + 1 < f.size()) {
          run = 1 + CharLength(f, i + 1);
          outText += f.substr(i + 1, run - 1);
        } else if (c == '/' || c == '-' || c == ' ' || c == '.' || c == ',') {
          outText.append(run, f[i]);
        }
        i += run;
      }
      return outText;
    }
  }
  if (code.empty() || Lower(format).find("general") != std::string::npos) {
    // As few digits as it takes.
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.10g", value);
    std::string s = buf;
    if (std::fabs(value) >= 1e15 || (std::fabs(value) < 1e-9 && value != 0))
      std::snprintf(buf, sizeof buf, "%.2E", value), s = buf;
    return prefix + s + suffix;
  }
  const bool percent = code.find('%') != std::string::npos;
  if (percent)
    value *= 100;
  const size_t dot = code.find('.');
  int decimals = 0;
  if (dot != std::string::npos)
    for (size_t i = dot + 1;
         i < code.size() && (code[i] == '0' || code[i] == '#'); ++i)
      ++decimals;
  const bool thousands = code.find(',') != std::string::npos &&
                         (dot == std::string::npos || code.find(',') < dot);
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.*f", decimals, std::fabs(value));
  std::string digits = buf;
  if (thousands) {
    const size_t point = digits.find('.');
    std::string whole = digits.substr(0, point),
                rest = point == std::string::npos ? "" : digits.substr(point);
    for (int i = static_cast<int>(whole.size()) - 3; i > 0; i -= 3)
      whole.insert(static_cast<size_t>(i), ",");
    digits = whole + rest;
  }
  const bool negative = value < 0 && std::stod(buf) != 0;
  return prefix + (negative ? "-" : "") + digits + (percent ? "%" : "") +
         suffix;
}

// ---------------------------------------------------------------------------
// Drawing

namespace {

void SetColour(cairo_t *cr, uint32_t rgb, double alpha = 1.0) {
  cairo_set_source_rgba(cr, ((rgb >> 16) & 0xFF) / 255.0,
                        ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0,
                        alpha);
}

// Office's text grey, and its gridlines'.
constexpr uint32_t TextGrey = 0x595959, GridGrey = 0xD9D9D9;

struct Text {
  PangoLayout *Layout = nullptr;
  double W = 0, H = 0;
  // With a width: wrapped to it (two lines at most) and placed in it as
  // align says; Show's x is then the width's left.
  Text(PangoContext *context, const std::string &s, double size,
       bool bold = false, double width = -1,
       PangoAlignment align = PANGO_ALIGN_CENTER) {
    Layout = pango_layout_new(context);
    PangoFontDescription *font =
        pango_font_description_from_string("Calibri, Carlito, Sans");
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    if (bold)
      pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(Layout, font);
    pango_font_description_free(font);
    if (width > 0) {
      pango_layout_set_width(Layout, static_cast<int>(width * PANGO_SCALE));
      pango_layout_set_alignment(Layout, align);
      pango_layout_set_ellipsize(Layout, PANGO_ELLIPSIZE_END);
      pango_layout_set_height(Layout, -2); // At most two lines
    }
    pango_layout_set_text(Layout, s.c_str(), -1);
    int w = 0, h = 0;
    pango_layout_get_size(Layout, &w, &h);
    W = static_cast<double>(w) / PANGO_SCALE;
    H = static_cast<double>(h) / PANGO_SCALE;
  }
  ~Text() { g_object_unref(Layout); }
  Text(const Text &) = delete;
  Text &operator=(const Text &) = delete;
  void Show(cairo_t *cr, double x, double y, uint32_t colour = TextGrey) const {
    cairo_save(cr);
    SetColour(cr, colour);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, Layout);
    cairo_restore(cr);
  }
};

// Round numbers to put on an axis from lo to hi.
struct Scale {
  double Lo = 0, Hi = 1, Step = 0.2;
};

Scale NiceScale(double lo, double hi, bool fixedLo, bool fixedHi, int ticks) {
  if (!(hi > lo)) {
    hi = lo + 1;
    if (lo > 0 && !fixedLo)
      lo = 0;
  }
  // Values all above zero start at zero, as Office's do (unless far from it).
  if (!fixedLo && lo > 0 && lo < hi * 0.83)
    lo = 0;
  if (!fixedHi && hi < 0 && hi > lo * 0.83)
    hi = 0;
  // Office leaves room above the highest (and below the lowest) value.
  if (!fixedHi && hi > 0)
    hi += (hi - lo) * 0.05;
  if (!fixedLo && lo < 0)
    lo -= (hi - lo) * 0.05;
  const double raw = (hi - lo) / std::max(ticks, 1);
  const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
  double step = magnitude;
  for (double m : {1.0, 2.0, 5.0, 10.0})
    if (magnitude * m >= raw) {
      step = magnitude * m;
      break;
    }
  Scale s;
  s.Step = step;
  s.Lo = fixedLo ? lo : std::floor(lo / step) * step;
  s.Hi = fixedHi ? hi : std::ceil(hi / step - 1e-9) * step;
  if (!fixedHi && s.Hi <= hi - 1e-12 * std::fabs(hi))
    s.Hi += step;
  if (s.Hi <= s.Lo)
    s.Hi = s.Lo + step;
  return s;
}

uint32_t SeriesColour(const Chart &chart, const ChartSeries &s, size_t index) {
  if (s.Colour >= 0)
    return static_cast<uint32_t>(s.Colour);
  const std::vector<uint32_t> &palette = chart.Palette;
  if (palette.empty())
    return OfficePalette[index % 6];
  // Past the accents: darker, then lighter, as Office goes on.
  const uint32_t base = palette[index % palette.size()];
  const size_t round = index / palette.size();
  if (round == 0)
    return base;
  const double f = round % 2 ? 0.6 : 1.4;
  auto channel = [&](int shift) {
    const double c = ((base >> shift) & 0xFF) * f;
    return static_cast<uint32_t>(std::clamp(c, 0.0, 255.0)) << shift;
  };
  return channel(16) | channel(8) | channel(0);
}

uint32_t PointColour(const Chart &chart, const ChartPlot &plot,
                     const ChartSeries &s, size_t series, size_t point) {
  if (point < s.PointColours.size() && s.PointColours[point] >= 0)
    return static_cast<uint32_t>(s.PointColours[point]);
  if (plot.VaryColours &&
      (plot.Kind == ChartKind::Pie || plot.Kind == ChartKind::Doughnut ||
       plot.Series.size() == 1)) {
    ChartSeries none;
    return SeriesColour(chart, none, point);
  }
  return SeriesColour(chart, s, series);
}

// A pie, or a doughnut: a ring for each series, the first inside.
void DrawPie(cairo_t *cr, PangoContext *context, const Chart &chart,
             const ChartPlot &plot, double x, double y, double w, double h) {
  const bool ring = plot.Kind == ChartKind::Doughnut;
  const size_t rings = ring ? plot.Series.size() : 1;
  const double r = std::max(4.0, std::min(w, h) / 2 - 4);
  const double cx = x + w / 2, cy = y + h / 2;
  for (size_t k = 0; k < rings; ++k) {
    const ChartSeries &s = plot.Series[k];
    double total = 0;
    for (double v : s.Values)
      if (!std::isnan(v) && v > 0)
        total += v;
    if (total <= 0)
      continue;
    const double hole = ring ? r * plot.Hole : 0, wide = (r - hole) / rings;
    const double inner = hole + k * wide, outer = inner + wide;
    double angle = (plot.FirstSlice - 90) * M_PI / 180;
    for (size_t i = 0; i < s.Values.size(); ++i) {
      const double v = s.Values[i];
      if (std::isnan(v) || v <= 0)
        continue;
      const double sweep = v / total * 2 * M_PI;
      cairo_new_path(cr);
      if (ring) {
        cairo_arc(cr, cx, cy, outer, angle, angle + sweep);
        cairo_arc_negative(cr, cx, cy, inner, angle + sweep, angle);
      } else {
        cairo_move_to(cr, cx, cy);
        cairo_arc(cr, cx, cy, r, angle, angle + sweep);
      }
      cairo_close_path(cr);
      SetColour(cr, PointColour(chart, plot, s, k, i));
      cairo_fill_preserve(cr);
      SetColour(cr, 0xFFFFFF);
      cairo_set_line_width(cr, 1.0);
      cairo_stroke(cr);
      if (plot.ShowValues || plot.ShowPercent) {
        const double mid = angle + sweep / 2;
        const double at = ring ? (inner + outer) / 2 : r * 0.65;
        const std::string label =
            plot.ShowPercent ? FormatChartNumber(v / total, "0%")
                             : FormatChartNumber(v, chart.NumberFormat);
        Text t(context, label, chart.LabelSize);
        t.Show(cr, cx + std::cos(mid) * at - t.W / 2,
               cy + std::sin(mid) * at - t.H / 2, 0xFFFFFF);
      }
      angle += sweep;
    }
  }
}

} // namespace

void DrawChart(cairo_t *cr, PangoContext *context, const Chart &chart, double x,
               double y, double w, double h) {
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  // A white chart area with a light border, as Office's default.
  cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
  SetColour(cr, 0xFFFFFF);
  cairo_fill_preserve(cr);
  SetColour(cr, GridGrey);
  cairo_set_line_width(cr, 0.75);
  cairo_stroke(cr);

  const double pad = std::min(9.0, std::min(w, h) * 0.04);
  double left = x + pad, top = y + pad, right = x + w - pad,
         bottom = y + h - pad;
  if (chart.HasTitle && !chart.Title.empty()) {
    Text title(context, chart.Title, chart.TitleSize, false, right - left);
    title.Show(cr, left, top);
    top += title.H + 4;
  }

  // The legend: each series (or a pie's each slice) and its colour.
  const ChartPlot &first = chart.Plots.front();
  const bool pie =
      first.Kind == ChartKind::Pie || first.Kind == ChartKind::Doughnut;
  struct Entry {
    std::string Label;
    uint32_t Colour;
    bool Line;
    bool Dot = false;
  };
  std::vector<Entry> entries;
  if (chart.Legend) {
    if (pie) {
      const ChartSeries &s = first.Series.front();
      for (size_t i = 0; i < s.Values.size(); ++i)
        entries.push_back({i < chart.Categories.size() ? chart.Categories[i]
                                                       : std::to_string(i + 1),
                           PointColour(chart, first, s, 0, i), false});
    } else {
      size_t index = 0;
      for (const ChartPlot &p : chart.Plots)
        for (const ChartSeries &s : p.Series) {
          entries.push_back(
              {s.Name.empty() ? "Series" + std::to_string(index + 1) : s.Name,
               SeriesColour(chart, s, index),
               p.Kind == ChartKind::Line || p.Kind == ChartKind::Radar ||
                   (p.Kind == ChartKind::Scatter && s.Joined),
               p.Kind == ChartKind::Scatter && !s.Joined});
          ++index;
        }
    }
  }
  if (!entries.empty()) {
    const double swatch = 7, gap = 4, spacing = 10;
    std::vector<std::unique_ptr<Text>> labels;
    double widest = 0, total = 0, lineH = 0;
    for (const Entry &e : entries) {
      labels.push_back(std::make_unique<Text>(context, e.Label, chart.LegendSize));
      widest = std::max(widest, labels.back()->W);
      total += swatch + gap + labels.back()->W + spacing;
      lineH = std::max(lineH, labels.back()->H);
    }
    auto drawSwatch = [&](const Entry &e, double sx, double sy) {
      SetColour(cr, e.Colour);
      if (e.Dot) {
        cairo_new_path(cr);
        cairo_arc(cr, sx + swatch / 2, sy + lineH / 2, 2.75, 0, 2 * M_PI);
        cairo_fill(cr);
      } else if (e.Line) {
        cairo_set_line_width(cr, 2);
        cairo_move_to(cr, sx - 2, sy + lineH / 2);
        cairo_line_to(cr, sx + swatch + 2, sy + lineH / 2);
        cairo_stroke(cr);
      } else {
        cairo_rectangle(cr, sx, sy + (lineH - swatch) / 2, swatch, swatch);
        cairo_fill(cr);
      }
    };
    if (chart.LegendAt == 't' || chart.LegendAt == 'b') {
      // In a row (rows), centred.
      const double room = right - left;
      std::vector<std::pair<size_t, size_t>> rows; // [from, to)
      double used = 0;
      size_t from = 0;
      for (size_t i = 0; i < entries.size(); ++i) {
        const double need = swatch + gap + labels[i]->W + spacing;
        if (i > from && used + need > room) {
          rows.push_back({from, i});
          from = i;
          used = 0;
        }
        used += need;
      }
      rows.push_back({from, entries.size()});
      const double height = rows.size() * (lineH + 2);
      double ly = chart.LegendAt == 'b' ? bottom - height : top;
      for (const auto &[a, b] : rows) {
        double width = 0;
        for (size_t i = a; i < b; ++i)
          width += swatch + gap + labels[i]->W + (i + 1 < b ? spacing : 0);
        double lx = left + (room - width) / 2;
        for (size_t i = a; i < b; ++i) {
          drawSwatch(entries[i], lx, ly);
          labels[i]->Show(cr, lx + swatch + gap, ly);
          lx += swatch + gap + labels[i]->W + spacing;
        }
        ly += lineH + 2;
      }
      if (chart.LegendAt == 'b')
        bottom -= height + 4;
      else
        top += height + 4;
    } else {
      // A column, at the side, middle.
      const double width =
          std::min(swatch + gap + widest, (right - left) * 0.4);
      const double height = entries.size() * (lineH + 3);
      const double lx = chart.LegendAt == 'l' ? left : right - width;
      double ly = top + std::max(0.0, (bottom - top - height) / 2);
      cairo_save(cr);
      cairo_rectangle(cr, lx - 3, top, width + 6, bottom - top);
      cairo_clip(cr);
      for (size_t i = 0; i < entries.size(); ++i) {
        drawSwatch(entries[i], lx, ly);
        labels[i]->Show(cr, lx + swatch + gap, ly);
        ly += lineH + 3;
      }
      cairo_restore(cr);
      if (chart.LegendAt == 'l')
        left += width + 8;
      else
        right -= width + 8;
    }
  }
  if (pie) {
    DrawPie(cr, context, chart, first, left, top, right - left, bottom - top);
    cairo_restore(cr);
    return;
  }

  // Plots on axes: the values' range, stacked where they stack.
  const size_t categories = [&] {
    size_t n = chart.Categories.size();
    for (const ChartPlot &p : chart.Plots)
      for (const ChartSeries &s : p.Series)
        n = std::max(n, p.Kind == ChartKind::Scatter ? size_t(0)
                                                     : s.Values.size());
    return std::max<size_t>(n, 1);
  }();
  bool scatter = false;
  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  double xlo = lo, xhi = -lo;
  bool percent = false;
  for (const ChartPlot &p : chart.Plots) {
    if (p.Kind == ChartKind::Scatter) {
      scatter = true;
      for (const ChartSeries &s : p.Series)
        for (size_t i = 0; i < s.Values.size(); ++i) {
          if (!std::isnan(s.Values[i])) {
            lo = std::min(lo, s.Values[i]);
            hi = std::max(hi, s.Values[i]);
          }
          if (i < s.X.size() && !std::isnan(s.X[i])) {
            xlo = std::min(xlo, s.X[i]);
            xhi = std::max(xhi, s.X[i]);
          }
        }
      continue;
    }
    if (p.Grouping == ChartGrouping::PercentStacked) {
      percent = true;
      lo = std::min(lo, 0.0);
      hi = std::max(hi, 1.0);
      continue;
    }
    if (p.Grouping == ChartGrouping::Stacked) {
      for (size_t c = 0; c < categories; ++c) {
        double up = 0, down = 0;
        for (const ChartSeries &s : p.Series)
          if (c < s.Values.size() && !std::isnan(s.Values[c]))
            (s.Values[c] >= 0 ? up : down) += s.Values[c];
        lo = std::min(lo, down);
        hi = std::max(hi, up);
      }
      continue;
    }
    for (const ChartSeries &s : p.Series)
      for (double v : s.Values)
        if (!std::isnan(v)) {
          lo = std::min(lo, v);
          hi = std::max(hi, v);
        }
  }
  if (!std::isfinite(lo)) {
    lo = 0;
    hi = 1;
  }
  if (chart.FixedMin)
    lo = chart.Min;
  if (chart.FixedMax)
    hi = chart.Max;
  const bool horizontal = !scatter &&
                          chart.Plots.front().Kind == ChartKind::Bar &&
                          chart.Plots.front().Horizontal;
  const bool radar = chart.Plots.front().Kind == ChartKind::Radar;
  const double valueLength = horizontal ? right - left : bottom - top;
  const Scale scale =
      NiceScale(lo, hi, chart.FixedMin, chart.FixedMax,
                std::clamp(static_cast<int>(valueLength / 18), 3, 12));
  const std::string format = percent ? "0%" : chart.NumberFormat;

  if (radar) {
    // Spokes for the categories, rings for the values.
    const double cx = (left + right) / 2, cy = (top + bottom) / 2;
    const double r =
        std::max(4.0, std::min(right - left, bottom - top) / 2 - 14);
    auto spoke = [&](size_t c) {
      return -M_PI / 2 + 2 * M_PI * c / categories;
    };
    SetColour(cr, GridGrey);
    cairo_set_line_width(cr, 0.75);
    for (double v = scale.Lo; v <= scale.Hi + scale.Step / 2; v += scale.Step) {
      const double rr = r * (v - scale.Lo) / (scale.Hi - scale.Lo);
      for (size_t c = 0; c <= categories; ++c) {
        const double a = spoke(c % categories);
        (c ? cairo_line_to : cairo_move_to)(cr, cx + std::cos(a) * rr,
                                            cy + std::sin(a) * rr);
      }
      cairo_stroke(cr);
    }
    for (size_t c = 0; c < categories; ++c) {
      const double a = spoke(c);
      cairo_move_to(cr, cx, cy);
      cairo_line_to(cr, cx + std::cos(a) * r, cy + std::sin(a) * r);
      cairo_stroke(cr);
      if (c < chart.Categories.size()) {
        Text t(context, chart.Categories[c], chart.AxisSize);
        t.Show(cr, cx + std::cos(a) * (r + 8) - t.W / 2,
               cy + std::sin(a) * (r + 8) - t.H / 2);
      }
    }
    size_t index = 0;
    for (const ChartPlot &p : chart.Plots)
      for (const ChartSeries &s : p.Series) {
        SetColour(cr, SeriesColour(chart, s, index++));
        cairo_set_line_width(cr, 2);
        bool started = false;
        for (size_t c = 0; c <= categories && c <= s.Values.size(); ++c) {
          const double v = s.Values[c % std::max<size_t>(s.Values.size(), 1)];
          if (std::isnan(v))
            continue;
          const double a = spoke(c % categories);
          const double rr =
              r * std::clamp((v - scale.Lo) / (scale.Hi - scale.Lo), 0.0, 1.0);
          (started ? cairo_line_to : cairo_move_to)(cr, cx + std::cos(a) * rr,
                                                    cy + std::sin(a) * rr);
          started = true;
        }
        cairo_stroke(cr);
      }
    cairo_restore(cr);
    return;
  }

  // Room for the axes' labels.
  double valueLabelW = 0, valueLabelH = 0;
  for (double v = scale.Lo; v <= scale.Hi + scale.Step / 2; v += scale.Step) {
    Text t(context,
           FormatChartNumber(std::fabs(v) < scale.Step * 1e-9 ? 0 : v, format),
           chart.AxisSize);
    valueLabelW = std::max(valueLabelW, t.W);
    valueLabelH = std::max(valueLabelH, t.H);
  }
  double categoryLabelH = valueLabelH, categoryLabelW = 0;
  if (!scatter)
    for (const std::string &c : chart.Categories) {
      Text t(context, c, chart.AxisSize);
      categoryLabelW = std::max(categoryLabelW, t.W);
    }
  // The axes' own titles, under them and up the side.
  const std::string &under = horizontal ? chart.YTitle : chart.XTitle, &beside = horizontal ? chart.XTitle : chart.YTitle;
  std::unique_ptr<Text> underText, besideText;
  if (!under.empty()) {
    underText = std::make_unique<Text>(context, under, chart.AxisSize + 1, false, right - left);
    bottom -= underText->H + 3;
  }
  const double besideAt = left;
  if (!beside.empty()) {
    besideText = std::make_unique<Text>(context, beside, chart.AxisSize + 1, false, std::max(20.0, bottom - top));
    left += besideText->H + 4;
  }
  double tilt = 0;     // Of the labels under an axis, when they're crowded
  size_t eachLabel = 1; // Then only so many of them, if need be
  double plotL = left, plotR = right, plotT = top + valueLabelH / 2,
         plotB = bottom;
  Scale xscale;
  if (scatter) {
    if (!std::isfinite(xlo)) {
      xlo = 0;
      xhi = 1;
    }
    xscale =
        NiceScale(xlo, xhi, false, false,
                  std::clamp(static_cast<int>((right - left) / 60), 2, 10));
    plotL += valueLabelW + 6;
    plotB -= valueLabelH + 4;
  } else if (horizontal) {
    plotL += std::min(categoryLabelW, (right - left) * 0.35) + 6;
    plotB -= valueLabelH + 4;
    plotR -= valueLabelW / 2;
  } else {
    plotL += valueLabelW + 6;
    // Category labels: two lines at most, as wide as a slot.
    double tallest = 0, widest = 0;
    const double slot = (right - plotL) / categories;
    for (const std::string &c : chart.Categories) {
      Text t(context, c, chart.AxisSize, false, slot);
      tallest = std::max(tallest, t.H);
      // The longest word, that can't be on two lines.
      for (size_t from = 0; from < c.size();) {
        const size_t to = std::min(c.find(' ', from), c.size());
        widest = std::max(widest, Text(context, c.substr(from, to - from), chart.AxisSize).W);
        from = to + 1;
      }
    }
    if (widest > std::max(slot, 20.0) && !chart.Categories.empty()) {
      // Slanted, or upright where there's less room still.
      tilt = slot >= valueLabelH * 1.5 ? 45 : 90;
      eachLabel = std::max<size_t>(1, static_cast<size_t>(std::ceil(valueLabelH * 0.95 / slot)));
      tallest = std::min(categoryLabelW, (bottom - plotT) * 0.4);
      if (tilt == 45)
        tallest = std::min((tallest + valueLabelH) * M_SQRT1_2, (bottom - plotT) * 0.4);
    }
    categoryLabelH = std::max(categoryLabelH, tallest);
    plotB -= categoryLabelH + 4;
  }
  if (plotR - plotL < 10 || plotB - plotT < 10) {
    cairo_restore(cr);
    return;
  }

  if (underText)
    underText->Show(cr, (plotL + plotR) / 2 - (right - besideAt) / 2, bottom + 3);
  if (besideText) {
    cairo_save(cr);
    cairo_translate(cr, besideAt, (plotT + plotB) / 2 + (bottom - top) / 2);
    cairo_rotate(cr, -M_PI / 2);
    besideText->Show(cr, 0, 0);
    cairo_restore(cr);
  }

  auto valuePos = [&](double v) {
    const double f = (v - scale.Lo) / (scale.Hi - scale.Lo);
    return horizontal ? plotL + f * (plotR - plotL)
                      : plotB - f * (plotB - plotT);
  };
  auto xPos = [&](double v) {
    return plotL + (v - xscale.Lo) / (xscale.Hi - xscale.Lo) * (plotR - plotL);
  };

  // Gridlines and value labels.
  cairo_set_line_width(cr, 0.75);
  for (double v = scale.Lo; v <= scale.Hi + scale.Step / 2; v += scale.Step) {
    const double at = valuePos(v);
    if (chart.Gridlines) {
      SetColour(cr, GridGrey);
      if (horizontal) {
        cairo_move_to(cr, std::round(at) + 0.5, plotT);
        cairo_line_to(cr, std::round(at) + 0.5, plotB);
      } else {
        cairo_move_to(cr, plotL, std::round(at) + 0.5);
        cairo_line_to(cr, plotR, std::round(at) + 0.5);
      }
      cairo_stroke(cr);
    }
    Text t(context,
           FormatChartNumber(std::fabs(v) < scale.Step * 1e-9 ? 0 : v, format),
           chart.AxisSize);
    if (horizontal)
      t.Show(cr, at - t.W / 2, plotB + 4);
    else
      t.Show(cr, plotL - 6 - t.W, at - t.H / 2);
  }
  if (scatter) {
    for (double v = xscale.Lo; v <= xscale.Hi + xscale.Step / 2;
         v += xscale.Step) {
      Text t(context,
             FormatChartNumber(std::fabs(v) < xscale.Step * 1e-9 ? 0 : v,
                               "General"),
             chart.AxisSize);
      t.Show(cr, xPos(v) - t.W / 2, plotB + 4);
    }
  }
  // The category axis line, at zero.
  const double zero = valuePos(std::clamp(0.0, scale.Lo, scale.Hi));
  SetColour(cr, GridGrey);
  if (horizontal) {
    cairo_move_to(cr, std::round(zero) + 0.5, plotT);
    cairo_line_to(cr, std::round(zero) + 0.5, plotB);
  } else {
    cairo_move_to(cr, plotL, std::round(zero) + 0.5);
    cairo_line_to(cr, plotR, std::round(zero) + 0.5);
  }
  cairo_stroke(cr);

  // Category labels, each in its slot.
  const double slots = static_cast<double>(categories);
  const double length = horizontal ? plotB - plotT : plotR - plotL;
  const double slot = length / slots;
  bool between = chart.Between; // In their slots (bars always), or on the ticks
  for (const ChartPlot &p : chart.Plots)
    between = between || p.Kind == ChartKind::Bar;
  auto categoryCentre = [&](size_t c) {
    const double at = between || categories == 1
                          ? (c + 0.5) * slot
                          : c * (length / std::max<double>(slots - 1, 1));
    return horizontal ? plotB - at : plotL + at;
  };
  if (!scatter)
    for (size_t c = 0; c < chart.Categories.size() && c < categories; ++c) {
      if (horizontal) {
        const double width = std::max(plotL - left - 6, 10.0);
        Text t(context, chart.Categories[c], chart.AxisSize, false, width,
               PANGO_ALIGN_RIGHT);
        t.Show(cr, plotL - 6 - width, categoryCentre(c) - t.H / 2);
      } else if (tilt > 0) {
        if (c % eachLabel)
          continue;
        // Its end under its place.
        const double angle = tilt * M_PI / 180;
        const double room = tilt == 45 ? (bottom - plotB - 4) / M_SQRT1_2 - valueLabelH : bottom - plotB - 4;
        Text t(context, chart.Categories[c], chart.AxisSize);
        if (t.W > room) {
          pango_layout_set_width(t.Layout, static_cast<int>(std::max(room, 4.0) * PANGO_SCALE));
          pango_layout_set_ellipsize(t.Layout, PANGO_ELLIPSIZE_END);
          t.W = room;
        }
        cairo_save(cr);
        cairo_translate(cr, categoryCentre(c), plotB + 4);
        cairo_rotate(cr, -angle);
        t.Show(cr, -t.W, tilt == 45 ? 0 : -t.H / 2);
        cairo_restore(cr);
      } else {
        const double width = std::max(slot, 20.0);
        Text t(context, chart.Categories[c], chart.AxisSize, false, width);
        t.Show(cr, categoryCentre(c) - width / 2, plotB + 4);
      }
    }

  // The plots: areas first, then bars, then lines over them.
  size_t seriesIndex = 0;
  std::vector<std::pair<const ChartPlot *, size_t>>
      order; // Plot, its first series' index
  for (const ChartPlot &p : chart.Plots) {
    order.push_back({&p, seriesIndex});
    seriesIndex += p.Series.size();
  }
  std::stable_sort(
      order.begin(), order.end(), [](const auto &a, const auto &b) {
        auto rank = [](ChartKind k) {
          return k == ChartKind::Area ? 0 : k == ChartKind::Bar ? 1 : 2;
        };
        return rank(a.first->Kind) < rank(b.first->Kind);
      });
  cairo_save(cr);
  cairo_rectangle(cr, plotL - 4, plotT - 4, plotR - plotL + 8,
                  plotB - plotT + 8);
  cairo_clip(cr);
  for (const auto &[plotPtr, firstIndex] : order) {
    const ChartPlot &p = *plotPtr;
    const size_t n = p.Series.size();
    // Each category's total, for 100% stacking.
    std::vector<double> totals(categories, 0.0);
    if (p.Grouping == ChartGrouping::PercentStacked)
      for (const ChartSeries &s : p.Series)
        for (size_t c = 0; c < categories && c < s.Values.size(); ++c)
          if (!std::isnan(s.Values[c]))
            totals[c] += std::fabs(s.Values[c]);
    auto valueOf = [&](const ChartSeries &s, size_t c) {
      double v = c < s.Values.size() ? s.Values[c] : NaN;
      if (!std::isnan(v) && p.Grouping == ChartGrouping::PercentStacked)
        v = totals[c] > 0 ? v / totals[c] : 0;
      return v;
    };
    std::vector<double> up(categories, 0.0), down(categories, 0.0);
    const bool stacked = p.Grouping != ChartGrouping::Clustered;
    if (p.Kind == ChartKind::Bar) {
      // In each slot: the group of bars, with gaps between groups.
      const double groupWidth = slot / (1 + p.GapWidth);
      const double bars = stacked ? 1 : n - (n - 1) * std::max(0.0f, p.Overlap);
      const double barWidth = groupWidth / std::max(bars, 1.0);
      const double step = stacked ? 0 : barWidth * (1 - p.Overlap);
      for (size_t si = 0; si < n; ++si) {
        const ChartSeries &s = p.Series[si];
        for (size_t c = 0; c < categories; ++c) {
          const double v = valueOf(s, c);
          if (std::isnan(v))
            continue;
          double base = 0, end = v;
          if (stacked) {
            double &acc = v >= 0 ? up[c] : down[c];
            base = acc;
            acc += v;
            end = acc;
          }
          const double centre =
              horizontal ? plotB - (c + 0.5) * slot : plotL + (c + 0.5) * slot;
          // (Bars across go up from the first, as the categories do.)
          const double along = si * step - groupWidth / 2;
          const double offset = horizontal ? -along - barWidth : along;
          const double a = valuePos(std::clamp(base, scale.Lo, scale.Hi));
          const double b = valuePos(std::clamp(end, scale.Lo, scale.Hi));
          SetColour(cr, PointColour(chart, p, s, firstIndex + si, c));
          if (horizontal)
            cairo_rectangle(cr, std::min(a, b), centre + offset,
                            std::fabs(b - a), barWidth);
          else
            cairo_rectangle(cr, centre + offset, std::min(a, b), barWidth,
                            std::fabs(b - a));
          cairo_fill(cr);
          if (p.ShowValues) {
            Text t(context,
                   FormatChartNumber(c < s.Values.size() ? s.Values[c] : v,
                                     format),
                   chart.LabelSize);
            if (horizontal)
              t.Show(cr, std::max(a, b) + 2,
                     centre + offset + (barWidth - t.H) / 2);
            else
              t.Show(cr, centre + offset + (barWidth - t.W) / 2,
                     std::min(a, b) - t.H - 1);
          }
        }
      }
    } else if (p.Kind == ChartKind::Area) {
      std::vector<double> base(categories, 0.0);
      for (size_t si = 0; si < n; ++si) {
        const ChartSeries &s = p.Series[si];
        std::vector<double> top(categories, 0.0);
        for (size_t c = 0; c < categories; ++c) {
          double v = valueOf(s, c);
          if (std::isnan(v))
            v = 0;
          top[c] = stacked ? base[c] + v : v;
        }
        cairo_new_path(cr);
        for (size_t c = 0; c < categories; ++c)
          (c ? cairo_line_to
             : cairo_move_to)(cr, categoryCentre(c),
                              valuePos(std::clamp(top[c], scale.Lo, scale.Hi)));
        for (size_t c = categories; c-- > 0;)
          cairo_line_to(cr, categoryCentre(c),
                        valuePos(std::clamp(stacked ? base[c] : 0.0, scale.Lo,
                                            scale.Hi)));
        cairo_close_path(cr);
        SetColour(cr, SeriesColour(chart, s, firstIndex + si));
        cairo_fill(cr);
        if (stacked)
          base = top;
      }
    } else {
      // Lines (and scatter plots): each series' points joined.
      for (size_t si = 0; si < n; ++si) {
        const ChartSeries &s = p.Series[si];
        const uint32_t colour = SeriesColour(chart, s, firstIndex + si);
        std::vector<std::pair<double, double>> points;
        for (size_t c = 0;
             c < (p.Kind == ChartKind::Scatter ? s.Values.size() : categories);
             ++c) {
          double v = valueOf(s, c);
          if (std::isnan(v)) {
            points.push_back({NaN, NaN});
            continue;
          }
          if (stacked) {
            up[c] += v;
            v = up[c];
          }
          const double px = p.Kind == ChartKind::Scatter
                                ? (c < s.X.size() ? xPos(s.X[c]) : NaN)
                                : categoryCentre(c);
          points.push_back({px, valuePos(std::clamp(v, scale.Lo, scale.Hi))});
        }
        if (s.Joined) {
          SetColour(cr, colour);
          cairo_set_line_width(cr, 2.25);
          cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
          cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
          cairo_new_path(cr);
          bool pen = false;
          for (size_t i = 0; i < points.size(); ++i) {
            const auto [px, py] = points[i];
            if (std::isnan(px)) {
              pen = false;
              continue;
            }
            if (pen && s.Smooth && i >= 1) {
              const auto [qx, qy] = points[i - 1];
              const double dx = (px - qx) / 3;
              cairo_curve_to(cr, qx + dx, qy, px - dx, py, px, py);
            } else {
              (pen ? cairo_line_to : cairo_move_to)(cr, px, py);
            }
            pen = true;
          }
          cairo_stroke(cr);
        }
        if (s.Markers)
          for (const auto &[px, py] : points) {
            if (std::isnan(px))
              continue;
            cairo_new_path(cr);
            cairo_arc(cr, px, py, 2.75, 0, 2 * M_PI);
            SetColour(cr, colour);
            cairo_fill(cr);
          }
      }
    }
  }
  cairo_restore(cr);
  cairo_restore(cr);
}

} // namespace DOCX
