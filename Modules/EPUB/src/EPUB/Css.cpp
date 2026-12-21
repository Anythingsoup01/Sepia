#include "EPUB/Css.h"

#include <algorithm>
#include <cctype>

namespace EPUB {

static std::string Trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
    ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
    --b;
  return s.substr(a, b - a);
}

static std::string Lower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

static std::string StripComments(const std::string &css) {
  std::string out;
  out.reserve(css.size());
  for (size_t i = 0; i < css.size(); ++i) {
    if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
      const size_t end = css.find("*/", i + 2);
      if (end == std::string::npos)
        break;
      i = end + 1;
      out += ' ';
    } else {
      out += css[i];
    }
  }
  return out;
}

// The index just past the brace that closes the one at open.
static size_t SkipBlock(const std::string &s, size_t open) {
  int depth = 0;
  for (size_t i = open; i < s.size(); ++i) {
    if (s[i] == '{')
      ++depth;
    else if (s[i] == '}' && --depth == 0)
      return i + 1;
  }
  return s.size();
}

static bool ParseCompound(const std::string &text, Selector::Compound &out) {
  size_t i = 0;
  auto name = [&]() {
    const size_t start = i;
    while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) ||
                               text[i] == '-' || text[i] == '_' ||
                               static_cast<unsigned char>(text[i]) >= 0x80))
      ++i;
    return text.substr(start, i - start);
  };
  if (i < text.size() && text[i] == '*')
    ++i;
  else
    out.Tag = Lower(name());
  while (i < text.size()) {
    const char c = text[i++];
    if (c == '.') {
      std::string cls = name();
      if (cls.empty())
        return false;
      out.Classes.push_back(cls);
    } else if (c == '#') {
      out.Id = name();
      if (out.Id.empty())
        return false;
    } else {
      return false; // [attribute], :pseudo, namespace|tag
    }
  }
  return true;
}

static bool ParseSelector(const std::string &text, Selector &out) {
  std::string part;
  auto flush = [&]() {
    if (part.empty())
      return true;
    Selector::Compound compound;
    if (!ParseCompound(part, compound))
      return false;
    out.Parts.push_back(compound);
    part.clear();
    return true;
  };
  for (char c : text) {
    if (std::isspace(static_cast<unsigned char>(c)) || c == '>') {
      // A child is treated as a descendant: close enough.
      if (!flush())
        return false;
    } else if (c == '+' || c == '~') {
      return false;
    } else {
      part += c;
    }
  }
  return flush() && !out.Parts.empty();
}

std::vector<Declaration> ParseDeclarations(const std::string &text) {
  std::vector<Declaration> out;
  size_t start = 0;
  int parens = 0;
  char quote = 0;
  for (size_t i = 0; i <= text.size(); ++i) {
    const char c = i < text.size() ? text[i] : ';';
    if (quote) {
      if (c == quote)
        quote = 0;
      continue;
    }
    if (c == '"' || c == '\'')
      quote = c;
    else if (c == '(')
      ++parens;
    else if (c == ')')
      parens = std::max(0, parens - 1);
    else if (c == ';' && parens == 0) {
      const std::string item = text.substr(start, i - start);
      start = i + 1;
      const size_t colon = item.find(':');
      if (colon == std::string::npos)
        continue;
      Declaration d;
      d.Property = Lower(Trim(item.substr(0, colon)));
      d.Value = Trim(item.substr(colon + 1));
      const size_t important = Lower(d.Value).find("!important");
      if (important != std::string::npos)
        d.Value = Trim(d.Value.substr(0, important));
      if (!d.Property.empty() && !d.Value.empty())
        out.push_back(d);
    }
  }
  return out;
}

StyleSheet ParseStyleSheet(const std::string &source) {
  StyleSheet sheet;
  const std::string css = StripComments(source);
  size_t i = 0;
  while (i < css.size()) {
    while (i < css.size() && std::isspace(static_cast<unsigned char>(css[i])))
      ++i;
    if (i >= css.size())
      break;
    if (css[i] == '@') {
      // @import ...; or @media ... { ... }
      const size_t semi = css.find(';', i), brace = css.find('{', i);
      if (brace != std::string::npos && (semi == std::string::npos || brace < semi))
        i = SkipBlock(css, brace);
      else
        i = semi == std::string::npos ? css.size() : semi + 1;
      continue;
    }
    const size_t brace = css.find('{', i);
    if (brace == std::string::npos)
      break;
    const size_t end = css.find('}', brace);
    const std::string prelude = css.substr(i, brace - i);
    const std::string body =
        css.substr(brace + 1, (end == std::string::npos ? css.size() : end) - brace - 1);
    i = end == std::string::npos ? css.size() : end + 1;

    Rule rule;
    size_t from = 0;
    while (from <= prelude.size()) {
      size_t comma = prelude.find(',', from);
      if (comma == std::string::npos)
        comma = prelude.size();
      Selector selector;
      if (ParseSelector(Trim(prelude.substr(from, comma - from)), selector))
        rule.Selectors.push_back(selector);
      from = comma + 1;
    }
    if (rule.Selectors.empty())
      continue;
    rule.Declarations = ParseDeclarations(body);
    if (!rule.Declarations.empty())
      sheet.Rules.push_back(std::move(rule));
  }
  return sheet;
}

static bool MatchesOne(const Selector::Compound &c, const ElementInfo &e) {
  if (!c.Tag.empty() && c.Tag != e.Tag)
    return false;
  if (!c.Id.empty() && c.Id != e.Id)
    return false;
  for (const std::string &cls : c.Classes)
    if (std::find(e.Classes.begin(), e.Classes.end(), cls) == e.Classes.end())
      return false;
  return true;
}

bool Matches(const Selector &selector, const std::vector<ElementInfo> &chain) {
  if (chain.empty() || selector.Parts.empty() ||
      !MatchesOne(selector.Parts.back(), chain.back()))
    return false;
  // The rest, each matched by some ancestor, in order going up.
  size_t ancestor = chain.size() - 1;
  for (size_t p = selector.Parts.size() - 1; p-- > 0;) {
    bool found = false;
    while (ancestor-- > 0)
      if (MatchesOne(selector.Parts[p], chain[ancestor])) {
        found = true;
        break;
      }
    if (!found)
      return false;
  }
  return true;
}

} // namespace EPUB
