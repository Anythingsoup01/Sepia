#include "XLSX/Calculate.h"
#include "XLSX/Formula.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <tuple>

namespace XLSX {

static constexpr uint32_t LastRow = 1048575, LastColumn = 16383;
static constexpr int DeepestTree = 200, DeepestName = 12;

static const std::pair<Fault, const char *> Faults[] = {
    {Fault::Null, "#NULL!"}, {Fault::Div, "#DIV/0!"}, {Fault::Value, "#VALUE!"}, {Fault::Ref, "#REF!"},
    {Fault::Name, "#NAME?"}, {Fault::Num, "#NUM!"},   {Fault::NA, "#N/A"},       {Fault::Spill, "#SPILL!"},
    {Fault::Calc, "#CALC!"}, {Fault::Data, "#GETTING_DATA"}};

const char *FaultText(Fault fault) {
  for (const auto &[f, text] : Faults)
    if (f == fault)
      return text;
  return "#VALUE!";
}

std::optional<Fault> FaultOf(const std::string &text) {
  for (const auto &[f, name] : Faults)
    if (strcasecmp(text.c_str(), name) == 0)
      return f;
  return {};
}

static std::string Upper(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

namespace {

struct Bad {
  std::string Why;
};

class Parser {
public:
  Parser(const std::string &text, const Parsing &how, Program &out) : m_Text(text), m_How(how), m_Out(out) {}

  Node All() {
    Node n = Expression(0);
    Skip();
    if (m_At < m_Text.size())
      throw Bad{m_Text[m_At] == ')' ? "There's a \")\" too many" : "There's something wrong at \"" + Near() + "\""};
    return n;
  }

  // What's typed otherwise than files have it, in order of place.
  struct Fix {
    size_t At, Length;
    std::string With;
  };
  std::vector<Fix> Fixes;
  int Unclosed = 0; // Brackets left open at the end, which is forgiven

private:
  const std::string &m_Text;
  const Parsing &m_How;
  Program &m_Out;
  size_t m_At = 0;
  int m_Depth = 0;
  std::vector<std::string> m_Variables; // LET's, in small letters

  std::string Near() const {
    size_t end = std::min(m_Text.size(), m_At + 12);
    while (end < m_Text.size() && (m_Text[end] & 0xC0) == 0x80)
      ++end;
    return m_Text.substr(m_At, end - m_At);
  }
  char Peek(size_t on = 0) const { return m_At + on < m_Text.size() ? m_Text[m_At + on] : 0; }
  void Skip() {
    while (m_At < m_Text.size() && std::isspace(static_cast<unsigned char>(m_Text[m_At])))
      ++m_At;
  }
  static bool IsWord(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '$' || c == '\\' || c == '?' ||
           (c & 0x80);
  }
  void Unknown(const std::string &what) {
    m_Out.Known = false;
    if (m_Out.Unknown.empty())
      m_Out.Unknown = what;
  }
  void Correct(size_t at, size_t length, const std::string &with) {
    if (m_How.Typed && m_Text.compare(at, length, with) != 0)
      Fixes.push_back({at, length, with});
  }
  static Node Wrong(Fault fault) {
    Node n;
    n.Type = Node::Kind::Error;
    n.Error = fault;
    return n;
  }

  // Comparisons, then &, + -, * / and ^, each before those after it... the
  // later the tighter.
  static int Level(char op) {
    switch (op) {
    case '=': case 'n': case '<': case '>': case 'l': case 'g': return 1;
    case '&': return 2;
    case '+': case '-': return 3;
    case '*': case '/': return 4;
    case '^': return 5;
    }
    return 0;
  }
  char Operator(size_t &length) const {
    const char c = Peek(), next = Peek(1);
    length = 1;
    if (c == '<' && (next == '>' || next == '=')) {
      length = 2;
      return next == '>' ? 'n' : 'l';
    }
    if (c == '>' && next == '=') {
      length = 2;
      return 'g';
    }
    return c && std::strchr("=<>&+-*/^", c) ? c : 0;
  }

  struct Deeper {
    int &Depth;
    explicit Deeper(int &depth) : Depth(depth) {
      if (++Depth > DeepestTree)
        throw Bad{"The formula has too many things inside each other"};
    }
    ~Deeper() { --Depth; }
  };

  Node Expression(int above) {
    const Deeper deeper(m_Depth);
    Node left = Prefix();
    for (;;) {
      Skip();
      size_t length = 0;
      const char op = Operator(length);
      const int level = Level(op);
      if (!op || level <= above)
        return left;
      m_At += length;
      Node n;
      n.Type = Node::Kind::Binary;
      n.Op = op;
      n.Args.push_back(std::move(left));
      n.Args.push_back(Expression(level));
      left = std::move(n);
    }
  }

  // A sign binds tighter than ^: -2^2 is 4.
  Node Prefix() {
    Skip();
    const char c = Peek();
    if (c == '-' || c == '+') {
      const Deeper deeper(m_Depth);
      ++m_At;
      Node n;
      n.Type = c == '-' ? Node::Kind::Negative : Node::Kind::Plus;
      n.Args.push_back(Prefix());
      return n;
    }
    if (c == '@') {
      const Deeper deeper(m_Depth);
      const size_t start = m_At++;
      Node n = Of("SINGLE", Cells());
      Correct(start, 1, "_xlfn.SINGLE(");
      Correct(m_At, 0, ")");
      return n;
    }
    const size_t start = m_At;
    Node n = Cells();
    for (;;) {
      Skip();
      if (Peek() == '%') {
        ++m_At;
        Node p;
        p.Type = Node::Kind::Percent;
        p.Args.push_back(std::move(n));
        n = std::move(p);
      } else if (Peek() == '#' && !std::isalpha(static_cast<unsigned char>(Peek(1)))) {
        n = Of("ANCHORARRAY", std::move(n));
        Correct(start, 0, "_xlfn.ANCHORARRAY(");
        Correct(m_At++, 1, ")");
      } else {
        return n;
      }
    }
  }

  static Node Of(const char *function, Node inside) {
    Node n;
    n.Type = Node::Kind::Call;
    n.What = FindFunction(function);
    n.Text = function;
    n.Args.push_back(std::move(inside));
    return n;
  }

  static bool GivesCells(const Node &n) {
    return n.Type == Node::Kind::Ref || n.Type == Node::Kind::Name || n.Type == Node::Kind::Range ||
           n.Type == Node::Kind::Union || n.Type == Node::Kind::Meet || n.Type == Node::Kind::Call ||
           (n.Type == Node::Kind::Error && n.Error == Fault::Ref);
  }

  // A1:B2, and cells in common: A1:B9 B2:C3.
  Node Cells() {
    Node left = Range();
    for (;;) {
      const size_t before = m_At;
      Skip();
      const char c = Peek();
      if (m_At == before || !GivesCells(left) || !(std::isalpha(static_cast<unsigned char>(c)) || c == '$' || c == '\'' || c == '('))
        return left;
      Node n;
      n.Type = Node::Kind::Meet;
      n.Args.push_back(std::move(left));
      n.Args.push_back(Range());
      left = std::move(n);
    }
  }
  static bool IsCell(const Node &n) {
    return n.Type == Node::Kind::Ref && n.Ref.Where.Row0 == n.Ref.Where.Row1 && n.Ref.Where.Column0 == n.Ref.Where.Column1 &&
           !n.Ref.ThisRow;
  }
  Node Range() {
    Node left = Primary();
    while (Peek() == ':' && GivesCells(left)) {
      ++m_At;
      Node right = Primary();
      if (!GivesCells(right))
        throw Bad{"There's no cell after \":\""};
      if (IsCell(left) && IsCell(right) && right.Ref.Sheet < 0) {
        Reference &a = left.Ref;
        const Reference &b = right.Ref;
        a.Where.Row1 = b.Where.Row0, a.FixedRow1 = b.FixedRow0;
        a.Where.Column1 = b.Where.Column0, a.FixedColumn1 = b.FixedColumn0;
        Order(a);
        continue;
      }
      Node n;
      n.Type = Node::Kind::Range;
      n.Args.push_back(std::move(left));
      n.Args.push_back(std::move(right));
      left = std::move(n);
    }
    return left;
  }
  static void Order(Reference &r) {
    if (r.Where.Row0 > r.Where.Row1)
      std::swap(r.Where.Row0, r.Where.Row1), std::swap(r.FixedRow0, r.FixedRow1);
    if (r.Where.Column0 > r.Where.Column1)
      std::swap(r.Where.Column0, r.Where.Column1), std::swap(r.FixedColumn0, r.FixedColumn1);
  }

  std::string Quoted(char mark) {
    std::string out;
    for (++m_At;; ++m_At) {
      if (m_At >= m_Text.size())
        throw Bad{mark == '"' ? "A text isn't closed with \"" : "A sheet's name isn't closed with '"};
      if (m_Text[m_At] == mark) {
        if (Peek(1) != mark)
          break;
        ++m_At;
      }
      out += m_Text[m_At];
    }
    ++m_At;
    return out;
  }

  Node Primary() {
    Skip();
    const char c = Peek();
    if (!c)
      throw Bad{"The formula isn't finished"};
    if (c == '"') {
      Node n;
      n.Type = Node::Kind::Text;
      n.Text = Quoted('"');
      return n;
    }
    if (c == '(') {
      const Deeper deeper(m_Depth);
      ++m_At;
      Node n = Expression(0);
      Skip();
      while (Peek() == ',') {
        ++m_At;
        Node both;
        both.Type = Node::Kind::Union;
        both.Args.push_back(std::move(n));
        both.Args.push_back(Expression(0));
        if (!GivesCells(both.Args[0]) || !GivesCells(both.Args[1]))
          throw Bad{"There's a \",\" where none can be"};
        n = std::move(both);
        Skip();
      }
      Close(')');
      return n;
    }
    if (c == '{')
      return ArrayOf();
    if (c == '#') {
      size_t end = m_At + 1;
      while (end < m_Text.size() && (std::isalnum(static_cast<unsigned char>(m_Text[end])) || m_Text[end] == '/' || m_Text[end] == '_'))
        ++end;
      if (end < m_Text.size() && (m_Text[end] == '!' || m_Text[end] == '?'))
        ++end;
      const auto fault = FaultOf(m_Text.substr(m_At, end - m_At));
      if (!fault)
        throw Bad{"There's something wrong at \"" + Near() + "\""};
      m_At = end;
      return Wrong(*fault);
    }
    if (c == '\'') {
      const std::string name = Quoted('\'');
      if (Peek() != '!')
        throw Bad{"There's no \"!\" after a sheet's name"};
      ++m_At;
      return OnSheet(name);
    }
    if (c == '[') {
      // Another workbook's ("[1]Sheet1!A1"), or the table's it's in.
      size_t end = m_At + 1;
      while (end < m_Text.size() && m_Text[end] != ']')
        ++end;
      size_t word = end + 1;
      while (word < m_Text.size() && IsWord(m_Text[word]))
        ++word;
      if (word < m_Text.size() && m_Text[word] == '!') {
        Unknown("another workbook");
        m_At = word + 1;
        Node n = Primary();
        return Wrong(Fault::Ref);
      }
      return InTable("", m_At);
    }
    if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && std::isdigit(static_cast<unsigned char>(Peek(1)))))
      return NumberOrRows();
    if (IsWord(c))
      return Word();
    throw Bad{"There's something wrong at \"" + Near() + "\""};
  }

  void Close(char bracket) {
    Skip();
    if (Peek() == bracket) {
      ++m_At;
      return;
    }
    if (m_At >= m_Text.size() && m_How.Typed && bracket == ')') {
      ++Unclosed;
      return;
    }
    throw Bad{std::string("There's no \"") + bracket + "\"" +
              (m_At < m_Text.size() ? " before \"" + Near() + "\"" : " at the end")};
  }

  Node ArrayOf() {
    ++m_At;
    Node n;
    n.Type = Node::Kind::Array;
    size_t columns = 0, inRow = 0;
    for (;;) {
      Skip();
      Node v = Prefix();
      if (v.Type == Node::Kind::Negative && v.Args[0].Type == Node::Kind::Number) {
        const double x = v.Args[0].Number;
        v = Node{};
        v.Type = Node::Kind::Number;
        v.Number = -x;
      }
      if (v.Type != Node::Kind::Number && v.Type != Node::Kind::Text && v.Type != Node::Kind::Bool && v.Type != Node::Kind::Error)
        throw Bad{"Only values can be between { and }"};
      n.Args.push_back(std::move(v));
      ++inRow;
      Skip();
      const char c = Peek();
      if (c == ',') {
        ++m_At;
        continue;
      }
      if (columns && inRow != columns)
        throw Bad{"The rows between { and } aren't as long as each other"};
      columns = inRow;
      inRow = 0;
      if (c == ';') {
        ++m_At;
        continue;
      }
      Close('}');
      n.Number = double(columns);
      return n;
    }
  }

  Node NumberOrRows() {
    // "1:3" are rows.
    size_t end = m_At;
    while (end < m_Text.size() && std::isdigit(static_cast<unsigned char>(m_Text[end])))
      ++end;
    if (end < m_Text.size() && m_Text[end] == ':')
      if (auto rows = Lines(-1, -1))
        return *rows;
    const char *start = m_Text.c_str() + m_At;
    size_t i = m_At;
    auto digits = [&] {
      while (i < m_Text.size() && std::isdigit(static_cast<unsigned char>(m_Text[i])))
        ++i;
    };
    digits();
    if (i < m_Text.size() && m_Text[i] == '.')
      ++i, digits();
    if (i < m_Text.size() && (m_Text[i] == 'E' || m_Text[i] == 'e')) {
      const size_t before = i++;
      if (i < m_Text.size() && (m_Text[i] == '+' || m_Text[i] == '-'))
        ++i;
      const size_t from = i;
      digits();
      if (i == from)
        i = before;
    }
    Node n;
    n.Type = Node::Kind::Number;
    n.Number = std::strtod(std::string(start, i - m_At).c_str(), nullptr);
    m_At = i;
    if (IsWord(Peek()))
      throw Bad{"There's something wrong at \"" + Near() + "\""};
    return n;
  }

  // A cell's name at a place, moving past it.
  static bool ReadCell(const std::string &s, size_t &i, uint32_t &row, uint32_t &column, bool &fixedRow, bool &fixedColumn) {
    size_t k = i;
    fixedColumn = k < s.size() && s[k] == '$';
    k += fixedColumn;
    uint64_t c = 0, r = 0;
    const size_t letters = k;
    for (; k < s.size() && std::isalpha(static_cast<unsigned char>(s[k])) && k - letters < 4; ++k)
      c = c * 26 + static_cast<uint64_t>(std::toupper(static_cast<unsigned char>(s[k])) - 'A' + 1);
    if (k == letters)
      return false;
    fixedRow = k < s.size() && s[k] == '$';
    k += fixedRow;
    const size_t digits = k;
    for (; k < s.size() && std::isdigit(static_cast<unsigned char>(s[k])) && k - digits < 8; ++k)
      r = r * 10 + static_cast<uint64_t>(s[k] - '0');
    if (k == digits || !r || r > LastRow + 1 || c > LastColumn + 1 || (k < s.size() && IsWord(s[k])))
      return false;
    row = static_cast<uint32_t>(r - 1), column = static_cast<uint32_t>(c - 1);
    i = k;
    return true;
  }

  // Whole columns or rows: "A:C", "$1:$3".
  std::optional<Node> Lines(int32_t sheet, int32_t last) {
    size_t k = m_At;
    uint64_t ends[2] = {0, 0};
    bool fixed[2] = {false, false}, letters = false;
    for (int side = 0; side < 2; ++side) {
      if (side && (k >= m_Text.size() || m_Text[k++] != ':'))
        return {};
      fixed[side] = k < m_Text.size() && m_Text[k] == '$';
      k += fixed[side];
      const bool letter = k < m_Text.size() && std::isalpha(static_cast<unsigned char>(m_Text[k]));
      if (side && letter != letters)
        return {};
      letters = letter;
      const size_t from = k;
      for (; k < m_Text.size() && k - from < 8; ++k) {
        const unsigned char c = static_cast<unsigned char>(m_Text[k]);
        if (letters ? !std::isalpha(c) : !std::isdigit(c))
          break;
        ends[side] = letters ? ends[side] * 26 + static_cast<uint64_t>(std::toupper(c) - 'A' + 1) : ends[side] * 10 + (c - '0');
      }
      if (k == from || !ends[side] || ends[side] > (letters ? LastColumn + 1 : LastRow + 1))
        return {};
    }
    if (k < m_Text.size() && (IsWord(m_Text[k]) || m_Text[k] == '(' || m_Text[k] == '!'))
      return {};
    Node n;
    n.Type = Node::Kind::Ref;
    n.Ref.Sheet = sheet, n.Ref.LastSheet = last;
    const uint32_t a = static_cast<uint32_t>(ends[0] - 1), b = static_cast<uint32_t>(ends[1] - 1);
    if (letters) {
      n.Ref.Where = {0, a, LastRow, b};
      n.Ref.FixedRow0 = n.Ref.FixedRow1 = true;
      n.Ref.FixedColumn0 = fixed[0], n.Ref.FixedColumn1 = fixed[1];
      Correct(m_At, k - m_At, Upper(m_Text.substr(m_At, k - m_At)));
    } else {
      n.Ref.Where = {a, 0, b, LastColumn};
      n.Ref.FixedColumn0 = n.Ref.FixedColumn1 = true;
      n.Ref.FixedRow0 = fixed[0], n.Ref.FixedRow1 = fixed[1];
    }
    Order(n.Ref);
    m_At = k;
    return n;
  }

  // What's after "Sheet1!".
  Node OnSheet(const std::string &name) {
    int32_t first = -1, last = -1;
    if (name.find('[') != std::string::npos) {
      Unknown("another workbook");
    } else {
      auto find = [&](const std::string &one) {
        const std::string low = Folded(one);
        for (size_t i = 0; i < m_How.Book.Sheets.size(); ++i)
          if (Folded(m_How.Book.Sheets[i].Name) == low)
            return static_cast<int32_t>(i);
        return int32_t(-1);
      };
      first = find(name);
      if (const size_t colon = name.find(':'); first < 0 && colon != std::string::npos) {
        first = find(name.substr(0, colon));
        last = find(name.substr(colon + 1));
        if (last < 0)
          first = -1;
        else if (last < first)
          std::swap(first, last);
      }
      if (first < 0 && m_How.Typed)
        throw Bad{"There's no sheet called \"" + name + "\""};
      if (first < 0)
        Unknown("the sheet " + name);
    }
    if (Peek() == '#') {
      if (name == "#REF")
        m_Out.Known = true;
      Primary();
      return Wrong(Fault::Ref);
    }
    Node n;
    if (auto lines = Lines(first, last)) {
      n = std::move(*lines);
    } else {
      size_t i = m_At;
      if (ReadCell(m_Text, i, n.Ref.Where.Row0, n.Ref.Where.Column0, n.Ref.FixedRow0, n.Ref.FixedColumn0)) {
        n.Type = Node::Kind::Ref;
        n.Ref.Sheet = first, n.Ref.LastSheet = last;
        n.Ref.Where.Row1 = n.Ref.Where.Row0, n.Ref.Where.Column1 = n.Ref.Where.Column0;
        n.Ref.FixedRow1 = n.Ref.FixedRow0, n.Ref.FixedColumn1 = n.Ref.FixedColumn0;
        Correct(m_At, i - m_At, Upper(m_Text.substr(m_At, i - m_At)));
        m_At = i;
      } else {
        // A name of that sheet's, or of the workbook's.
        size_t end = m_At;
        while (end < m_Text.size() && IsWord(m_Text[end]))
          ++end;
        if (end == m_At)
          throw Bad{"There's no cell after \"" + name + "!\""};
        const std::string word = m_Text.substr(m_At, end - m_At);
        m_At = end;
        return first < 0 ? Wrong(Fault::Ref) : NameOf(word, static_cast<uint32_t>(first));
      }
    }
    return first < 0 ? Wrong(Fault::Ref) : n;
  }

  Node NameOf(const std::string &name, uint32_t sheet) {
    const std::string low = Folded(name);
    const std::string *text = nullptr;
    if (sheet < m_How.Book.Sheets.size())
      if (const auto it = m_How.Book.Sheets[sheet].Names.find(low); it != m_How.Book.Sheets[sheet].Names.end())
        text = &it->second;
    if (!text)
      if (const auto it = m_How.Book.FoldedNames.find(low); it != m_How.Book.FoldedNames.end())
        text = &it->second;
    if (!text) {
      // (One in a file may be something this can't read.)
      if (!m_How.Typed)
        Unknown(name);
      return Wrong(Fault::Name);
    }
    Parsing how{m_How.Book, sheet, {0, 0}, false, m_How.Depth + 1};
    std::string error;
    std::shared_ptr<const Program> program;
    if (how.Depth < DeepestName)
      program = ReadFormula(*text, how, error);
    if (!program) {
      Unknown(name);
      return Wrong(Fault::Name);
    }
    if (!program->Known)
      Unknown(program->Unknown);
    m_Out.Volatile |= program->Volatile;
    Node n;
    n.Type = Node::Kind::Name;
    n.Text = name;
    n.Named = std::move(program);
    return n;
  }

  Node Word() {
    const size_t start = m_At;
    size_t end = m_At;
    while (end < m_Text.size() && IsWord(m_Text[end]))
      ++end;
    const std::string word = m_Text.substr(start, end - start);
    const char next = end < m_Text.size() ? m_Text[end] : 0;
    if (next == '(') {
      m_At = end + 1;
      return CallOf(word, start);
    }
    if (next == '!') {
      m_At = end + 1;
      return OnSheet(word);
    }
    if (next == ':') { // Jan:Mar!A1
      size_t second = end + 1;
      while (second < m_Text.size() && IsWord(m_Text[second]))
        ++second;
      if (second < m_Text.size() && m_Text[second] == '!') {
        const std::string both = m_Text.substr(start, second - start);
        m_At = second + 1;
        return OnSheet(both);
      }
    }
    if (next == '[') {
      m_At = end;
      return InTable(word, start);
    }
    if (auto lines = Lines(-1, -1))
      return *lines;
    Node n;
    if (size_t i = m_At; ReadCell(m_Text, i, n.Ref.Where.Row0, n.Ref.Where.Column0, n.Ref.FixedRow0, n.Ref.FixedColumn0)) {
      n.Type = Node::Kind::Ref;
      n.Ref.Where.Row1 = n.Ref.Where.Row0, n.Ref.Where.Column1 = n.Ref.Where.Column0;
      n.Ref.FixedRow1 = n.Ref.FixedRow0, n.Ref.FixedColumn1 = n.Ref.FixedColumn0;
      Correct(start, i - start, Upper(word));
      m_At = i;
      return n;
    }
    m_At = end;
    const std::string upper = Upper(word);
    if (upper == "TRUE" || upper == "FALSE") {
      n.Type = Node::Kind::Bool;
      n.Number = upper == "TRUE";
      Correct(start, word.size(), upper);
      return n;
    }
    std::string low = Folded(word);
    if (low.starts_with("_xlpm."))
      low = low.substr(6);
    if (std::find(m_Variables.begin(), m_Variables.end(), low) != m_Variables.end()) {
      n.Type = Node::Kind::Variable;
      n.Text = low;
      if (!word.starts_with("_xlpm."))
        Correct(start, word.size(), "_xlpm." + word);
      return n;
    }
    // A table's name alone is its cells.
    for (const Sheet &s : m_How.Book.Sheets)
      for (const Table &t : s.Tables)
        if (Folded(t.Name) == low)
          return TablePart(t, static_cast<int32_t>(&s - m_How.Book.Sheets.data()), {}, false, false, true, false, false);
    return NameOf(word, m_How.Sheet);
  }

  Node CallOf(const std::string &word, size_t start) {
    const Deeper deeper(m_Depth);
    std::string name = Upper(word);
    for (const char *prefix : {"_XLFN.", "_XLWS.", "_XLUDF."})
      if (name.starts_with(prefix))
        name = name.substr(std::strlen(prefix));
    Node n;
    n.Type = Node::Kind::Call;
    n.What = FindFunction(name);
    n.Text = name;
    if (!n.What) {
      if (m_How.Typed && IsKnownElsewhere(name))
        throw Bad{name + " can't be worked out here yet"};
      Unknown(name);
    } else {
      if (n.What->Flags & Function_Volatile)
        m_Out.Volatile = true;
      Correct(start, word.size(), (n.What->Flags & Function_Newer ? "_xlfn._xlws." : n.What->Flags & Function_New ? "_xlfn." : "") + name);
    }
    const size_t variables = m_Variables.size();
    const bool let = n.What && n.What->Lazy == Special::Let;
    Skip();
    if (Peek() == ')') {
      ++m_At;
    } else {
      for (;;) {
        Skip();
        if (let && n.Args.size() % 2 == 0) {
          size_t end = m_At;
          while (end < m_Text.size() && IsWord(m_Text[end]))
            ++end;
          size_t after = end;
          while (after < m_Text.size() && m_Text[after] == ' ')
            ++after;
          if (end > m_At && after < m_Text.size() && m_Text[after] == ',') {
            std::string named = m_Text.substr(m_At, end - m_At), low = Folded(named);
            if (low.starts_with("_xlpm."))
              low = low.substr(6);
            else
              Correct(m_At, end - m_At, "_xlpm." + named);
            m_Variables.push_back(low);
            Node v;
            v.Type = Node::Kind::Variable;
            v.Text = low;
            n.Args.push_back(std::move(v));
            m_At = after + 1;
            continue;
          }
        }
        if (Peek() == ',' || Peek() == ')' || (m_At >= m_Text.size() && m_How.Typed))
          n.Args.emplace_back(); // Left out
        else
          n.Args.push_back(Expression(0));
        Skip();
        if (Peek() == ',') {
          ++m_At;
          continue;
        }
        Close(')');
        break;
      }
    }
    m_Variables.resize(variables);
    if (n.What && (static_cast<int>(n.Args.size()) < n.What->Least || static_cast<int>(n.Args.size()) > n.What->Most)) {
      if (m_How.Typed)
        throw Bad{std::string(static_cast<int>(n.Args.size()) < n.What->Least ? "Too little" : "Too much") + " is given to " + name};
      Unknown(name);
    }
    return n;
  }

  // Sales[Price], Sales[[#This Row],[Price]], Sales[@Price], [@Price].
  Node InTable(const std::string &name, size_t start) {
    const Table *table = nullptr;
    int32_t sheet = -1;
    for (size_t i = 0; i < m_How.Book.Sheets.size() && !table; ++i)
      for (const Table &t : m_How.Book.Sheets[i].Tables)
        if (name.empty() ? i == m_How.Sheet && t.Where.Contains(m_How.At) : Folded(t.Name) == Folded(name)) {
          table = &t;
          sheet = static_cast<int32_t>(i);
          break;
        }
    // Its brackets: those of one inside are columns or items (#All).
    std::vector<std::string> columns;
    bool all = false, headers = false, data = false, totals = false, row = false, span = false;
    ++m_At;
    auto plain = [&](bool stopAtColon) {
      std::string out;
      for (;; ++m_At) {
        if (m_At >= m_Text.size())
          throw Bad{"There's no \"]\" at the end"};
        const char c = m_Text[m_At];
        if (c == '\'' && m_At + 1 < m_Text.size()) {
          out += m_Text[++m_At];
          continue;
        }
        if (c == ']' || (stopAtColon && (c == ':' || c == ',')))
          break;
        out += c;
      }
      return out;
    };
    auto item = [&](const std::string &s) {
      const std::string u = Upper(s);
      if (u == "#ALL")
        all = true;
      else if (u == "#HEADERS")
        headers = true;
      else if (u == "#DATA")
        data = true;
      else if (u == "#TOTALS")
        totals = true;
      else if (u == "#THIS ROW")
        row = true;
      else
        columns.push_back(s);
    };
    Skip();
    bool at = false;
    if (Peek() == '@') {
      at = row = true;
      ++m_At;
      Skip();
    }
    while (Peek() != ']') {
      if (m_At >= m_Text.size())
        throw Bad{"There's no \"]\" at the end"};
      if (Peek() == '[') {
        ++m_At;
        item(plain(false));
        ++m_At;
      } else {
        item(plain(false));
        continue;
      }
      Skip();
      if (Peek() == ',' || Peek() == ':') {
        span |= Peek() == ':';
        ++m_At;
        Skip();
      }
    }
    ++m_At;
    if (!table) {
      if (m_How.Typed)
        throw Bad{name.empty() ? "This cell isn't in a table" : "There's no table called \"" + name + "\""};
      return Wrong(Fault::Ref);
    }
    if (m_How.Typed && (at || name.empty())) {
      // The whole of it, as files have it.
      auto spelled = [](const std::string &s) {
        std::string out;
        for (char c : s) {
          if (std::strchr("[]#'", c))
            out += '\'';
          out += c;
        }
        return out;
      };
      std::string full = table->Name;
      const bool items = row || all || headers || data || totals;
      if (!items && columns.size() == 1) {
        full += "[" + spelled(columns[0]) + "]";
      } else if (row && columns.empty()) {
        full += "[#This Row]";
      } else {
        full += "[";
        for (const auto &[on, text] : {std::pair{row, "[#This Row],"}, {all, "[#All],"}, {headers, "[#Headers],"}, {data, "[#Data],"}, {totals, "[#Totals],"}})
          if (on)
            full += text;
        for (size_t i = 0; i < columns.size(); ++i)
          full += (i ? ":[" : "[") + spelled(columns[i]) + "]";
        if (full.back() == ',')
          full.pop_back();
        full += "]";
      }
      Correct(start, m_At - start, full);
    }
    return TablePart(*table, sheet, columns, all, headers, data, totals, row);
  }

  Node TablePart(const Table &t, int32_t sheet, const std::vector<std::string> &columns, bool all, bool headers, bool data,
                 bool totals, bool row) {
    CellRange w = t.Where;
    if (!columns.empty()) {
      auto find = [&](const std::string &name) -> std::optional<uint32_t> {
        const std::string low = Folded(name);
        for (uint32_t i = 0; i < t.Columns.size() && t.Where.Column0 + i <= t.Where.Column1; ++i)
          if (Folded(t.Columns[i]) == low)
            return t.Where.Column0 + i;
        return {};
      };
      const auto first = find(columns.front()), last = find(columns.back());
      if (!first || !last) {
        if (m_How.Typed)
          throw Bad{"The table has no column called \"" + (first ? columns.back() : columns.front()) + "\""};
        return Wrong(Fault::Ref);
      }
      w.Column0 = std::min(*first, *last), w.Column1 = std::max(*first, *last);
    }
    const uint32_t top = t.Where.Row0, body = top + t.Header;
    const uint32_t bottom = t.Where.Row1, end = t.Totals && bottom > top ? bottom - 1 : bottom;
    if (!all) {
      const bool both = data || (!headers && !totals && !row);
      if (row) {
        w.Row0 = body, w.Row1 = end;
      } else if (headers && totals && !both) {
        return Wrong(Fault::Ref);
      } else {
        w.Row0 = headers ? top : both ? body : bottom;
        w.Row1 = totals ? bottom : both ? end : top;
        if ((headers && !t.Header) || (totals && !t.Totals))
          return Wrong(Fault::Ref);
      }
    }
    Node n;
    n.Type = Node::Kind::Ref;
    n.Ref.Sheet = sheet;
    n.Ref.Where = w;
    n.Ref.ThisRow = row;
    n.Ref.FixedRow0 = n.Ref.FixedRow1 = n.Ref.FixedColumn0 = n.Ref.FixedColumn1 = true;
    return n;
  }
};

} // namespace

std::shared_ptr<const Program> ReadFormula(const std::string &text, const Parsing &how, std::string &error) {
  auto program = std::make_shared<Program>();
  program->Base = how.At;
  try {
    Parser parser(text, how, *program);
    program->Root = parser.All();
  } catch (const Bad &bad) {
    error = bad.Why;
    return nullptr;
  }
  return program;
}

bool FormulaFromTyped(const std::string &typed, const Parsing &how, std::string &out, std::string &error) {
  Program program;
  try {
    Parser parser(typed, how, program);
    parser.All();
    if (program.Unknown == "another workbook") {
      error = "Cells of another workbook can't be used here";
      return false;
    }
    out = typed;
    std::sort(parser.Fixes.begin(), parser.Fixes.end(), [](const auto &a, const auto &b) { return a.At != b.At ? a.At > b.At : a.Length > b.Length; });
    for (const Parser::Fix &fix : parser.Fixes)
      out.replace(fix.At, fix.Length, fix.With);
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back())))
      out.pop_back();
    out.append(static_cast<size_t>(parser.Unclosed), ')');
    return true;
  } catch (const Bad &bad) {
    error = bad.Why;
    return false;
  }
}

bool TypedFormula(const std::string &typed, const Parsing &how) {
  if (typed.size() < 2)
    return false;
  if (typed[0] == '=')
    return true;
  if ((typed[0] != '+' && typed[0] != '-') || ReadTyped(typed, how.Book.From1904).Kind != CellKind::Text)
    return false;
  std::string error;
  const auto program = ReadFormula(typed, how, error);
  return program && program->Known;
}

std::string FormulaToShow(const std::string &formula) {
  if (formula.find("_xl") == std::string::npos && formula.find("[#This Row]") == std::string::npos)
    return formula;
  std::string out;
  for (size_t i = 0; i < formula.size();) {
    const char c = formula[i];
    if (c == '"' || c == '\'') {
      const size_t end = std::min(formula.find(c, i + 1), formula.size() - 1);
      out.append(formula, i, end - i + 1);
      i = end + 1;
      continue;
    }
    // F2# and @A1:A9 are functions in files.
    bool skipped = false;
    for (const auto &[name, before, after] : {std::tuple{"_xlfn.ANCHORARRAY(", "", "#"}, {"_xlfn.SINGLE(", "@", ""}})
      if (const size_t length = std::strlen(name); formula.compare(i, length, name) == 0) {
        int depth = 1;
        size_t end = i + length;
        bool quoted = false;
        for (; end < formula.size() && depth; ++end) {
          quoted ^= formula[end] == '"' || formula[end] == '\'';
          depth += quoted ? 0 : formula[end] == '(' ? 1 : formula[end] == ')' ? -1 : 0;
        }
        out += before + FormulaToShow(formula.substr(i + length, end - i - length - 1)) + after;
        i = end;
        skipped = true;
        break;
      }
    if (skipped)
      continue;
    for (const char *prefix : {"_xlfn.", "_xlws.", "_xlpm."})
      if (formula.compare(i, 6, prefix) == 0) {
        i += 6;
        skipped = true;
        break;
      }
    if (skipped)
      continue;
    if (formula.compare(i, 14, "[[#This Row],[") == 0) {
      // Sales[[#This Row],[Price]] is Sales[@Price].
      const size_t end = formula.find(']', i + 14);
      if (end != std::string::npos && end + 1 < formula.size() && formula[end + 1] == ']') {
        const std::string column = formula.substr(i + 14, end - i - 14);
        const bool simple = std::all_of(column.begin(), column.end(), [](char x) { return std::isalnum(static_cast<unsigned char>(x)) || x == '_' || (x & 0x80); });
        out += simple ? "[@" + column + "]" : "[@[" + column + "]]";
        i = end + 2;
        continue;
      }
    }
    out += c;
    ++i;
  }
  return out;
}

} // namespace XLSX
