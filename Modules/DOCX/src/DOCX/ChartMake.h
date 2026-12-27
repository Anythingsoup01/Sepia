#pragma once

#include "DocumentCore/FlowText.h"

#include <libxml/tree.h>

#include <string>

// Making and changing charts (c:chartSpace parts), for the Word and
// PowerPoint editors. A chart part holds what it shows and the numbers it
// was last drawn from (c:strCache, c:numCache); beside it is a workbook (an
// .xlsx in embeddings), which Office opens to edit the data. Changing the
// data changes both: the editor writes a new workbook and points the
// chart's relationship at it.
namespace DOCX {

// Data to start a new chart from, the same as Office's.
DocumentCore::ChartData SampleChart(DocumentCore::ChartType type);
// Whether data can be a chart's; its rows are made all the same length.
bool CheckChart(DocumentCore::ChartData &data, std::string &error);
// What a chart part shows; false if it's no chart this knows.
bool ReadChartData(xmlDoc *doc, DocumentCore::ChartData &out);
// The id of its relationship to its workbook, or empty.
std::string ChartWorkbookId(xmlDoc *doc);

// A whole chart part for data, in Office's default look; its text's size in
// points, or 0 for the usual one.
std::string MakeChart(const DocumentCore::ChartData &data, bool strict, const std::string &workbookId,
                      float textSize = 0);
// The data as a workbook: categories down column A, a series in each
// column after it, names in row 1.
std::string ChartWorkbook(const DocumentCore::ChartData &data);
// Changes a chart to show data (that CheckChart has passed). The same kind
// of chart is changed where it is, keeping its look, and doc given back;
// for another kind, a new document, and doc is left to the caller. Null,
// with error, if it can't be.
xmlDoc *ChangeChart(xmlDoc *doc, const DocumentCore::ChartData &data, const std::string &workbookId,
                    std::string &error);

} // namespace DOCX
