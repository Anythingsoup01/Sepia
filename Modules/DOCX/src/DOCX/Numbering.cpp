#include "DOCX/Numbering.h"

#include "DOCX/Xml.h"

namespace DOCX {

static std::string Roman(int n, bool upper) {
  if (n <= 0 || n >= 4000)
    return std::to_string(n);
  static const struct {
    int Value;
    const char *Text;
  } parts[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
               {90, "xc"},  {50, "l"},   {40, "xl"}, {10, "x"},   {9, "ix"},
               {5, "v"},    {4, "iv"},   {1, "i"}};
  std::string out;
  for (const auto &p : parts)
    while (n >= p.Value) {
      out += p.Text;
      n -= p.Value;
    }
  if (upper)
    for (char &c : out)
      c = static_cast<char>(c - 'a' + 'A');
  return out;
}

// Word's letters: a..z, then aa..zz, then aaa...
static std::string Letters(int n, bool upper) {
  if (n <= 0)
    return std::to_string(n);
  const char letter = static_cast<char>((upper ? 'A' : 'a') + (n - 1) % 26);
  return std::string(static_cast<size_t>((n - 1) / 26 + 1), letter);
}

std::string FormatNumber(int n, const std::string &format) {
  if (format == "lowerRoman")
    return Roman(n, false);
  if (format == "upperRoman")
    return Roman(n, true);
  if (format == "lowerLetter")
    return Letters(n, false);
  if (format == "upperLetter")
    return Letters(n, true);
  if (format == "decimalZero")
    return (n < 10 && n >= 0 ? "0" : "") + std::to_string(n);
  if (format == "ordinal") {
    const int t = n % 100, u = n % 10;
    const char *suffix = (t >= 11 && t <= 13) ? "th"
                         : u == 1             ? "st"
                         : u == 2             ? "nd"
                         : u == 3             ? "rd"
                                              : "th";
    return std::to_string(n) + suffix;
  }
  if (format == "none")
    return {};
  return std::to_string(n); // decimal, and those not written out yet
}

static ListLevel ReadLevel(const xmlNode *lvl, const Theme &theme) {
  ListLevel l;
  l.Defined = true;
  if (auto f = ChildVal(lvl, "numFmt"))
    l.Format = *f;
  if (auto t = ChildVal(lvl, "lvlText"))
    l.Text = *t;
  else
    l.Text.clear();
  if (auto s = Number(ChildVal(lvl, "start")))
    l.Start = static_cast<int>(*s);
  if (auto r = Number(ChildVal(lvl, "lvlRestart")))
    l.Restart = static_cast<int>(*r);
  if (auto legal = OnOff(lvl, "isLgl"))
    l.Legal = *legal;
  if (auto s = ChildVal(lvl, "suff"))
    l.Suffix = *s;
  l.Para = ReadParaProps(Child(lvl, Ns::W, "pPr"));
  l.Run = ReadRunProps(Child(lvl, Ns::W, "rPr"), theme);
  return l;
}

void Numbering::Read(const Package &package, const Theme &theme) {
  const std::string part = package.Related(package.MainPart(), "numbering");
  auto bytes = part.empty() ? std::nullopt : package.Read(part);
  if (!bytes)
    return;
  xmlDoc *doc = Parse(*bytes);
  if (!doc)
    return;
  const xmlNode *root = xmlDocGetRootElement(doc);
  for (const xmlNode *a = Child(root, Ns::W, "abstractNum"); a;
       a = Next(a, Ns::W, "abstractNum")) {
    auto id = Number(Attr(a, Ns::W, "abstractNumId"));
    if (!id)
      continue;
    Abstract abs;
    for (const xmlNode *lvl = Child(a, Ns::W, "lvl"); lvl; lvl = Next(lvl, Ns::W, "lvl")) {
      auto i = Number(Attr(lvl, Ns::W, "ilvl"));
      if (i && *i >= 0 && *i < 9)
        abs.Levels[static_cast<size_t>(*i)] = ReadLevel(lvl, theme);
    }
    m_Abstract[static_cast<int>(*id)] = abs;
  }
  for (const xmlNode *n = Child(root, Ns::W, "num"); n; n = Next(n, Ns::W, "num")) {
    auto id = Number(Attr(n, Ns::W, "numId"));
    if (!id)
      continue;
    Instance inst;
    if (auto a = Number(ChildVal(n, "abstractNumId")))
      inst.AbstractId = static_cast<int>(*a);
    for (const xmlNode *o = Child(n, Ns::W, "lvlOverride"); o;
         o = Next(o, Ns::W, "lvlOverride")) {
      auto i = Number(Attr(o, Ns::W, "ilvl"));
      if (!i || *i < 0 || *i >= 9)
        continue;
      if (auto s = Number(ChildVal(o, "startOverride")))
        inst.StartOverride[static_cast<int>(*i)] = static_cast<int>(*s);
      if (const xmlNode *lvl = Child(o, Ns::W, "lvl"))
        inst.LevelOverride[static_cast<int>(*i)] = ReadLevel(lvl, theme);
    }
    m_Instances[static_cast<int>(*id)] = inst;
  }
  xmlFreeDoc(doc);
}

const ListLevel *Numbering::Level(int numId, int level) const {
  if (level < 0 || level >= 9)
    return nullptr;
  auto inst = m_Instances.find(numId);
  if (inst == m_Instances.end())
    return nullptr;
  auto over = inst->second.LevelOverride.find(level);
  if (over != inst->second.LevelOverride.end())
    return &over->second;
  auto abs = m_Abstract.find(inst->second.AbstractId);
  if (abs == m_Abstract.end() || !abs->second.Levels[static_cast<size_t>(level)].Defined)
    return nullptr;
  return &abs->second.Levels[static_cast<size_t>(level)];
}

std::string Numbering::NextMarker(int numId, int level) {
  const ListLevel *lvl = Level(numId, level);
  if (!lvl)
    return {};
  const Instance &inst = m_Instances[numId];
  const int key = inst.StartOverride.empty() ? inst.AbstractId : -numId - 1;
  Counter &counter = m_Counters[key];

  auto startOf = [&](int i) {
    auto s = inst.StartOverride.find(i);
    if (s != inst.StartOverride.end())
      return s->second;
    const ListLevel *l = Level(numId, i);
    return l ? l->Start : 1;
  };
  const size_t at = static_cast<size_t>(level);
  if (!counter.Used[at])
    counter.Value[at] = startOf(level);
  else
    ++counter.Value[at];
  counter.Used[at] = true;
  // Deeper levels start again below this item.
  for (int deeper = level + 1; deeper < 9; ++deeper) {
    const ListLevel *l = Level(numId, deeper);
    if (!l || l->Restart < 0 || l->Restart > level)
      counter.Used[static_cast<size_t>(deeper)] = false;
  }

  std::string out;
  const std::string &text = lvl->Text;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 1 < text.size() && text[i + 1] >= '1' && text[i + 1] <= '9') {
      const int which = text[i + 1] - '1';
      const ListLevel *l = Level(numId, which);
      const size_t w = static_cast<size_t>(which);
      const int value = counter.Used[w] ? counter.Value[w] : startOf(which);
      const std::string format =
          (lvl->Legal && l && l->Format != "none") ? "decimal" : (l ? l->Format : "decimal");
      out += FormatNumber(value, format == "bullet" ? "decimal" : format);
      ++i;
    } else {
      out += text[i];
    }
  }
  return out;
}

} // namespace DOCX
