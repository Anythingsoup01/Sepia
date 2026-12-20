#pragma once

#include "DocumentCore/Document.h"

#include <algorithm>
#include <vector>

namespace DocumentViewer {

// Page sizes and where each page sits in a vertical strip, shared by the main
// view and the thumbnails. Positions are worked out from running totals of
// page heights, so any page is found in a few steps however many there are.
//
// In a strip drawn at `scale` view units per point, each page has `gap` units
// above it and `extra` units below it (room for a label, say), and the strip
// ends with one more gap.
class PageLayout {
public:
  void Build(std::vector<DocumentCore::PageSize> sizes) {
    m_Sizes = std::move(sizes);
    m_HeightsBefore.clear();
    m_HeightsBefore.reserve(m_Sizes.size() + 1);
    m_MaxWidth = 0.0f;
    double height = 0.0;
    for (const DocumentCore::PageSize &size : m_Sizes) {
      m_HeightsBefore.push_back(height);
      height += size.Height;
      m_MaxWidth = std::max(m_MaxWidth, size.Width);
    }
    m_HeightsBefore.push_back(height); // Total, for the strip's height
  }

  void Clear() { Build({}); }

  uint32_t GetCount() const { return static_cast<uint32_t>(m_Sizes.size()); }
  bool IsEmpty() const { return m_Sizes.empty(); }
  const DocumentCore::PageSize &GetSize(uint32_t page) const {
    return m_Sizes[page];
  }
  float GetMaxWidth() const { return m_MaxWidth; }

  float GetTop(uint32_t page, float scale, float gap, float extra = 0.0f) const {
    return gap * static_cast<float>(page + 1) +
           extra * static_cast<float>(page) +
           static_cast<float>(m_HeightsBefore[page]) * scale;
  }

  float GetTotalHeight(float scale, float gap, float extra = 0.0f) const {
    return GetTop(GetCount(), scale, gap, extra);
  }

  // The last page whose top is at or above y.
  uint32_t GetPageAt(float y, float scale, float gap, float extra = 0.0f) const {
    uint32_t low = 0, high = GetCount();
    while (high - low > 1) {
      uint32_t mid = (low + high) / 2;
      if (GetTop(mid, scale, gap, extra) <= y)
        low = mid;
      else
        high = mid;
    }
    return low;
  }

private:
  std::vector<DocumentCore::PageSize> m_Sizes;
  std::vector<double> m_HeightsBefore; // Sum of page heights above each page
  float m_MaxWidth = 0.0f;
};

} // namespace DocumentViewer
