#pragma once

#include <algorithm>
#include <string_view>

// A sheet's XML gone through tag by tag, without making a tree of it: there
// can be millions of cells.
namespace XLSX {

// One tag of the cells' XML.
struct Tag {
  std::string_view Name; // Without its prefix
  bool Closes = false, Empty = false;
  std::string_view Attributes;

  std::string_view Get(std::string_view name) const {
    size_t i = 0;
    const std::string_view a = Attributes;
    while (i < a.size()) {
      while (i < a.size() && (a[i] == ' ' || a[i] == '\n' || a[i] == '\r' || a[i] == '\t'))
        ++i;
      const size_t equals = a.find('=', i);
      if (equals == std::string_view::npos || equals + 1 >= a.size())
        return {};
      std::string_view key = a.substr(i, equals - i);
      while (!key.empty() && key.back() == ' ')
        key.remove_suffix(1);
      const size_t open = a.find_first_of("\"'", equals);
      if (open == std::string_view::npos)
        return {};
      const size_t close = a.find(a[open], open + 1);
      if (close == std::string_view::npos)
        return {};
      if (key == name)
        return a.substr(open + 1, close - open - 1);
      i = close + 1;
    }
    return {};
  }
};

class Scanner {
public:
  explicit Scanner(std::string_view xml) : m_Xml(xml) {}
  // The next tag; Before is what came before it. False at the end.
  bool Next(Tag &tag) {
    size_t from = m_At;
    for (;;) {
      const size_t open = m_Xml.find('<', m_At);
      if (open == std::string_view::npos || open + 1 >= m_Xml.size())
        return false;
      Before = m_Xml.substr(from, open - from);
      if (m_Xml[open + 1] == '!' || m_Xml[open + 1] == '?') { // A comment, or CDATA
        const bool data = m_Xml.compare(open, 9, "<![CDATA[") == 0;
        const std::string_view end = data ? "]]>" : m_Xml[open + 1] == '?' ? "?>" : "-->";
        const size_t close = m_Xml.find(end, open);
        if (close == std::string_view::npos)
          return false;
        m_At = close + end.size();
        if (!data)
          from = m_At;
        continue;
      }
      // The end isn't inside an attribute's quotes.
      size_t close = open + 1;
      char quote = 0;
      for (; close < m_Xml.size() && (quote || m_Xml[close] != '>'); ++close)
        if (quote ? m_Xml[close] == quote : m_Xml[close] == '"' || m_Xml[close] == '\'')
          quote = quote ? 0 : m_Xml[close];
      if (close >= m_Xml.size())
        return false;
      std::string_view in = m_Xml.substr(open + 1, close - open - 1);
      Start = open;
      m_At = close + 1;
      tag.Closes = !in.empty() && in.front() == '/';
      if (tag.Closes)
        in.remove_prefix(1);
      tag.Empty = !in.empty() && in.back() == '/';
      if (tag.Empty)
        in.remove_suffix(1);
      const size_t space = std::min(in.find_first_of(" \n\r\t"), in.size());
      tag.Name = in.substr(0, space);
      if (const size_t colon = tag.Name.find(':'); colon != std::string_view::npos)
        tag.Name.remove_prefix(colon + 1);
      tag.Attributes = in.substr(space);
      return true;
    }
  }
  size_t At() const { return m_At; }
  std::string_view Before;
  size_t Start = 0; // Of the tag

private:
  std::string_view m_Xml;
  size_t m_At = 0;
};

} // namespace XLSX
