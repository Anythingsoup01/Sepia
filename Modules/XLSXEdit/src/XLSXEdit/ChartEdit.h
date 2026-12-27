#pragma once

#include "DOCX/Chart.h"
#include "XLSX/XLSXDocument.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

// Charts over a sheet's cells made and changed: their parts name the cells
// they're drawn from, and keep what those last had in them.
namespace XLSXEdit {

using DocumentCore::GridChart;
// What's in some cells; false for a formula that isn't cells.
using PointReader = std::function<bool(const std::string &formula, std::vector<XLSX::XLSXDocument::ChartPoint> &)>;

// What a chart part draws; false if it's no chart this knows.
bool ReadGridChart(xmlDoc *doc, const DOCX::Theme &theme, const PointReader &read, GridChart &out);
// Changes a chart, from what it was read as; nothing else of it. False,
// with error, if it can't be, and then doc isn't to be used.
bool ChangeGridChart(xmlDoc *doc, const GridChart &was, const GridChart &now, const PointReader &read, std::string &error);
// Which series a chart has had, to give one that comes back its look: by what
// it's of, the chart it was in and its place there.
using SeriesSeen = std::map<std::string, std::pair<std::string, size_t>>;
// Makes a pivot table's chart follow it: its cells are elsewhere, and more or
// fewer. False if nothing of it is the table's.
bool FollowPivot(xmlDoc *doc, const XLSX::Pivot &was, const XLSX::Pivot &now,
                 const std::function<XLSX::XLSXDocument::ChartPoint(DocumentCore::CellRef)> &read, SeriesSeen &seen);
// A chart part that draws nothing yet, in the look Excel gives a new one.
std::string EmptyChart(DocumentCore::ChartType type, bool strict);

} // namespace XLSXEdit
