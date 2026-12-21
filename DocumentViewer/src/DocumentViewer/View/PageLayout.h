#pragma once

#include "DocumentCore/Document.h"

#include <algorithm>
#include <vector>

namespace DocumentViewer {

// Page sizes and where each page sits in a vertical strip, shared by the main
// view and the thumbnails. Positions are worked out from running totals of
// row heights, so any page is found in a few steps however many there are.
//
// Pages go one to a row, or two side by side (a spread, as in a book): then
// the first page has a row of its own, as a cover. In a strip drawn at
// `scale` view units per point, each row has `gap` units above it and
// `extra` units below it (room for a label, say), and the strip ends with
// one more gap. Pages in a row are `gap` apart.
class PageLayout {
public:
  void Build(std::vector<DocumentCore::PageSize> sizes, bool spreads = false) {
    m_Sizes = std::move(sizes);
    m_Spreads = spreads;
    m_RowOf.assign(m_Sizes.size(), 0);
    m_RowFirst.clear();
    m_HeightsBefore.clear();
    m_MaxWidth = 0.0f;
    m_MaxColumns = 1;
    double height = 0.0;
    for (uint32_t page = 0; page < m_Sizes.size();) {
      // The cover alone, then pairs.
      uint32_t count = spreads && page > 0 && page + 1 < m_Sizes.size() ? 2 : 1;
      float rowWidth = 0.0f, rowHeight = 0.0f;
      for (uint32_t i = page; i < page + count; ++i) {
        m_RowOf[i] = static_cast<uint32_t>(m_RowFirst.size());
        rowWidth += m_Sizes[i].Width;
        rowHeight = std::max(rowHeight, m_Sizes[i].Height);
      }
      m_RowFirst.push_back(page);
      m_HeightsBefore.push_back(height);
      height += rowHeight;
      if (rowWidth > m_MaxWidth) {
        m_MaxWidth = rowWidth;
        m_MaxColumns = count;
      }
      page += count;
    }
    m_RowFirst.push_back(static_cast<uint32_t>(m_Sizes.size()));
    m_HeightsBefore.push_back(height); // Total, for the strip's height
  }

  void Clear() { Build({}); }

  uint32_t GetCount() const { return static_cast<uint32_t>(m_Sizes.size()); }
  bool IsEmpty() const { return m_Sizes.empty(); }
  bool HasSpreads() const { return m_Spreads; }
  const DocumentCore::PageSize &GetSize(uint32_t page) const {
    return m_Sizes[page];
  }
  // The widest row's pages, side by side, in points; gaps between them
  // aren't included (see GetMaxColumns).
  float GetMaxWidth() const { return m_MaxWidth; }
  uint32_t GetMaxColumns() const { return m_MaxColumns; }

  // The first page of page's row, and the page after its last.
  uint32_t GetRowStart(uint32_t page) const {
    return m_RowFirst[m_RowOf[page]];
  }
  uint32_t GetRowEnd(uint32_t page) const {
    return m_RowFirst[m_RowOf[page] + 1];
  }
  float GetRowHeight(uint32_t page) const {
    uint32_t row = m_RowOf[page];
    return static_cast<float>(m_HeightsBefore[row + 1] - m_HeightsBefore[row]);
  }
  float GetRowWidth(uint32_t page) const {
    float width = 0.0f;
    for (uint32_t i = GetRowStart(page); i < GetRowEnd(page); ++i)
      width += m_Sizes[i].Width;
    return width;
  }

  // The top of page's row.
  float GetTop(uint32_t page, float scale, float gap, float extra = 0.0f) const {
    uint32_t row = page < m_RowOf.size() ? m_RowOf[page]
                                         : static_cast<uint32_t>(RowCount());
    return gap * static_cast<float>(row + 1) + extra * static_cast<float>(row) +
           static_cast<float>(m_HeightsBefore[row]) * scale;
  }

  float GetTotalHeight(float scale, float gap, float extra = 0.0f) const {
    return GetTop(GetCount(), scale, gap, extra);
  }

  // The first page of the last row whose top is at or above y.
  uint32_t GetPageAt(float y, float scale, float gap, float extra = 0.0f) const {
    size_t low = 0, high = RowCount();
    while (high - low > 1) {
      size_t mid = (low + high) / 2;
      if (RowTop(mid, scale, gap, extra) <= y)
        low = mid;
      else
        high = mid;
    }
    return m_RowFirst.empty() || IsEmpty() ? 0 : m_RowFirst[low];
  }

private:
  size_t RowCount() const {
    return m_RowFirst.empty() ? 0 : m_RowFirst.size() - 1;
  }
  float RowTop(size_t row, float scale, float gap, float extra) const {
    return gap * static_cast<float>(row + 1) + extra * static_cast<float>(row) +
           static_cast<float>(m_HeightsBefore[row]) * scale;
  }

  std::vector<DocumentCore::PageSize> m_Sizes;
  bool m_Spreads = false;
  std::vector<uint32_t> m_RowOf;    // Each page's row
  std::vector<uint32_t> m_RowFirst; // Each row's first page, then the count
  std::vector<double> m_HeightsBefore; // Sum of row heights above each row
  float m_MaxWidth = 0.0f;
  uint32_t m_MaxColumns = 1;
};

} // namespace DocumentViewer
