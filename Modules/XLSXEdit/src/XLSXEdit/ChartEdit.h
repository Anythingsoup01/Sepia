#pragma once

#include "DOCX/Chart.h"
#include "XLSX/XLSXDocument.h"

#include <functional>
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
// A chart part that draws nothing yet, in the look Excel gives a new one.
std::string EmptyChart(DocumentCore::ChartType type, bool strict);

} // namespace XLSXEdit
