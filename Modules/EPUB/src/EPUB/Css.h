#pragma once

#include <string>
#include <vector>

// A small CSS reader: enough of it for the stylesheets e-books use. Rules
// with tag, class and id selectors, and descendant ones made of those, are
// kept; selectors with anything else (attributes, pseudo-classes, sibling
// combinators) and @ rules (@media, @font-face) are left out.
namespace EPUB {

struct Declaration {
  std::string Property; // Lowercase
  std::string Value;    // Trimmed, without !important
};

// An element as selectors see it.
struct ElementInfo {
  std::string Tag; // Lowercase
  std::vector<std::string> Classes;
  std::string Id;
};

struct Selector {
  // Tag, classes and id that one element must have; an empty tag is any.
  using Compound = ElementInfo;
  std::vector<Compound> Parts; // Ancestors first; the last is the element
};

struct Rule {
  std::vector<Selector> Selectors;
  std::vector<Declaration> Declarations;
};

struct StyleSheet {
  std::vector<Rule> Rules;
};

StyleSheet ParseStyleSheet(const std::string &css);
// A style attribute's declarations.
std::vector<Declaration> ParseDeclarations(const std::string &text);
// chain: the element's ancestors from the root, ending with the element.
bool Matches(const Selector &selector, const std::vector<ElementInfo> &chain);

} // namespace EPUB
