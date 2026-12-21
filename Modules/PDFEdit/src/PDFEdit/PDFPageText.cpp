#include "PDFEdit/PDFPageText.h"
#include "PDF/PDFGeometry.h"
#include "PDFEdit/PDFText.h"

#include <qpdf/Pl_String.hh>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFTokenizer.hh>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>

namespace PDFEdit::PageText {

using namespace PDF; // Geometry

using DocumentCore::Rect;
using Token = QPDFTokenizer::Token;

static std::string Number(double v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.4f", v);
  std::string s = buffer;
  s.erase(s.find_last_not_of('0') + 1);
  if (!s.empty() && s.back() == '.')
    s.pop_back();
  return s == "-0" ? "0" : s;
}

// ---------------------------------------------------------------------------
// Matrices, as PDF writes them: [a b c d e f]

struct Matrix {
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};

// m, then n.
static Matrix Multiply(const Matrix &m, const Matrix &n) {
  return {m.a * n.a + m.b * n.c,       m.a * n.b + m.b * n.d,
          m.c * n.a + m.d * n.c,       m.c * n.b + m.d * n.d,
          m.e * n.a + m.f * n.c + n.e, m.e * n.b + m.f * n.d + n.f};
}

static std::pair<double, double> Apply(const Matrix &m, double x, double y) {
  return {m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f};
}

static Matrix Translate(double x, double y) { return {1, 0, 0, 1, x, y}; }

// ---------------------------------------------------------------------------
// Fonts: how a string splits into codes, and how far each one moves

// Character codes 128 to 159 in WinAnsi, which differ from Latin-1.
static char32_t FromWinAnsi(unsigned char c) {
  static const char32_t high[32] = {
      0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
      0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
      0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};
  if (c >= 0x80 && c < 0xA0)
    return high[c - 0x80] ? high[c - 0x80] : U'?';
  return c;
}

struct Codespace {
  size_t Length = 1;
  std::string Low, High;
};

struct FontInfo {
  bool Composite = false; // Type0: codes of one or more bytes, by its CMap
  std::vector<Codespace> Codespaces;
  std::map<uint32_t, double> Widths; // Per code (or CID), in text space
                                     // units per unit of size
  double DefaultWidth = 0;
  // A standard font without widths: measured in the installed font with
  // the same metrics.
  std::string StandardFamily;
  bool StandardBold = false, StandardItalic = false;

  double Width(uint32_t code) {
    auto it = Widths.find(code);
    if (it != Widths.end())
      return it->second;
    if (!StandardFamily.empty() && !Composite) {
      double w = Text::AdvanceOf(StandardFamily, StandardBold, StandardItalic,
                                 FromWinAnsi(static_cast<unsigned char>(code))) /
                 1000.0;
      Widths[code] = w;
      return w;
    }
    return DefaultWidth;
  }

  // The codes in a string, each with its byte length.
  std::vector<std::pair<uint32_t, size_t>> Split(const std::string &s) const {
    std::vector<std::pair<uint32_t, size_t>> codes;
    size_t i = 0;
    while (i < s.size()) {
      size_t length = Composite ? 2 : 1;
      if (Composite && !Codespaces.empty()) {
        length = 0;
        for (const Codespace &range : Codespaces) {
          if (i + range.Length > s.size())
            continue;
          bool inside = true;
          for (size_t k = 0; k < range.Length && inside; ++k) {
            unsigned char byte = s[i + k];
            inside = byte >= static_cast<unsigned char>(range.Low[k]) &&
                     byte <= static_cast<unsigned char>(range.High[k]);
          }
          if (inside) {
            length = range.Length;
            break;
          }
        }
        if (length == 0)
          length = 1;
      }
      length = std::min(length, s.size() - i);
      uint32_t code = 0;
      for (size_t k = 0; k < length; ++k)
        code = (code << 8) | static_cast<unsigned char>(s[i + k]);
      codes.push_back({code, length});
      i += length;
    }
    return codes;
  }
};

static double NumberOf(QPDFObjectHandle o, double fallback = 0) {
  return o.isNumber() ? o.getNumericValue() : fallback;
}

// Reads "<lo> <hi>" pairs between begincodespacerange and its end.
static std::vector<Codespace> ReadCodespaces(const std::string &cmap) {
  std::vector<Codespace> ranges;
  size_t at = 0;
  while ((at = cmap.find("begincodespacerange", at)) != std::string::npos) {
    size_t end = cmap.find("endcodespacerange", at);
    if (end == std::string::npos)
      break;
    std::vector<std::string> hex;
    for (size_t i = at; i < end; ++i) {
      if (cmap[i] != '<')
        continue;
      size_t close = cmap.find('>', i);
      if (close == std::string::npos || close > end)
        break;
      std::string digits;
      for (size_t k = i + 1; k < close; ++k)
        if (std::isxdigit(static_cast<unsigned char>(cmap[k])))
          digits += cmap[k];
      std::string bytes;
      for (size_t k = 0; k + 1 < digits.size(); k += 2)
        bytes += static_cast<char>(std::stoi(digits.substr(k, 2), nullptr, 16));
      hex.push_back(bytes);
      i = close;
    }
    for (size_t k = 0; k + 1 < hex.size(); k += 2)
      if (!hex[k].empty() && hex[k].size() == hex[k + 1].size())
        ranges.push_back({hex[k].size(), hex[k], hex[k + 1]});
    at = end;
  }
  // Shorter codes first: a one byte range wins where it applies.
  std::stable_sort(ranges.begin(), ranges.end(),
                   [](const Codespace &a, const Codespace &b) {
                     return a.Length < b.Length;
                   });
  return ranges;
}

static std::string StripSubset(std::string name) {
  if (!name.empty() && name[0] == '/')
    name.erase(0, 1);
  if (name.size() > 7 && name[6] == '+' &&
      std::all_of(name.begin(), name.begin() + 6,
                  [](char c) { return c >= 'A' && c <= 'Z'; }))
    name.erase(0, 7);
  return name;
}

static FontInfo ReadFont(QPDFObjectHandle font) {
  FontInfo info;
  if (!font.isDictionary())
    return info;
  const std::string subtype =
      font.getKey("/Subtype").isName() ? font.getKey("/Subtype").getName() : "";
  if (subtype == "/Type0") {
    info.Composite = true;
    QPDFObjectHandle encoding = font.getKey("/Encoding");
    if (encoding.isStream()) {
      std::shared_ptr<Buffer> data = encoding.getStreamData(qpdf_dl_generalized);
      info.Codespaces = ReadCodespaces(std::string(
          reinterpret_cast<const char *>(data->getBuffer()), data->getSize()));
    }
    QPDFObjectHandle descendants = font.getKey("/DescendantFonts");
    QPDFObjectHandle cid = descendants.isArray() && descendants.getArrayNItems() > 0
                               ? descendants.getArrayItem(0)
                               : QPDFObjectHandle::newNull();
    if (cid.isDictionary()) {
      info.DefaultWidth = NumberOf(cid.getKey("/DW"), 1000) / 1000.0;
      // [first [w1 w2 ...]] or [first last w]
      QPDFObjectHandle w = cid.getKey("/W");
      if (w.isArray()) {
        std::vector<QPDFObjectHandle> items = w.getArrayAsVector();
        for (size_t i = 0; i + 1 < items.size();) {
          if (!items[i].isNumber())
            break;
          uint32_t first = static_cast<uint32_t>(items[i].getNumericValue());
          if (items[i + 1].isArray()) {
            uint32_t code = first;
            for (QPDFObjectHandle width : items[i + 1].aitems())
              info.Widths[code++] = NumberOf(width) / 1000.0;
            i += 2;
          } else if (i + 2 < items.size()) {
            uint32_t last = static_cast<uint32_t>(NumberOf(items[i + 1]));
            double width = NumberOf(items[i + 2]) / 1000.0;
            for (uint32_t code = first; code <= last && code - first < 65536; ++code)
              info.Widths[code] = width;
            i += 3;
          } else {
            break;
          }
        }
      }
    }
    return info;
  }

  // Simple fonts: one byte per code, widths from FirstChar on. Type 3
  // glyphs are in their own units, scaled by the font matrix.
  double scale = 0.001;
  if (subtype == "/Type3") {
    QPDFObjectHandle matrix = font.getKey("/FontMatrix");
    if (matrix.isArray() && matrix.getArrayNItems() >= 1)
      scale = NumberOf(matrix.getArrayItem(0), 0.001);
  }
  QPDFObjectHandle widths = font.getKey("/Widths");
  int first = static_cast<int>(NumberOf(font.getKey("/FirstChar")));
  if (widths.isArray()) {
    int code = first;
    for (QPDFObjectHandle width : widths.aitems())
      info.Widths[static_cast<uint32_t>(code++)] = NumberOf(width) * scale;
    QPDFObjectHandle descriptor = font.getKey("/FontDescriptor");
    info.DefaultWidth =
        descriptor.isDictionary() ? NumberOf(descriptor.getKey("/MissingWidth")) * scale
                                  : 0.0;
  } else {
    // One of the 14 standard fonts, which readers know the widths of.
    std::string name = StripSubset(font.getKey("/BaseFont").isName()
                                       ? font.getKey("/BaseFont").getName()
                                       : "Helvetica");
    bool bold = name.find("Bold") != std::string::npos;
    bool italic = name.find("Italic") != std::string::npos ||
                  name.find("Oblique") != std::string::npos;
    if (name.rfind("Courier", 0) == 0) {
      info.DefaultWidth = 0.6; // Every glyph
    } else {
      info.StandardFamily = name.rfind("Times", 0) == 0 ? "Times" : "Helvetica";
      info.StandardBold = bold;
      info.StandardItalic = italic;
      info.DefaultWidth = 0.5;
    }
  }
  return info;
}

// ---------------------------------------------------------------------------
// Operands, parsed from the tokens before an operator

struct Operand {
  enum Kind { Number, Name, String, Array, Other } Type = Other;
  double Value = 0;
  std::string Text; // Name or string bytes
  std::vector<Operand> Items;
};

static std::vector<Operand> ParseOperands(const std::vector<Token> &tokens) {
  std::vector<std::vector<Operand>> stack(1);
  int skipping = 0; // Inside a dictionary: not needed here
  for (const Token &t : tokens) {
    const QPDFTokenizer::token_type_e type = t.getType();
    if (type == QPDFTokenizer::tt_space || type == QPDFTokenizer::tt_comment)
      continue;
    if (type == QPDFTokenizer::tt_dict_open) {
      if (skipping++ == 0)
        stack.back().push_back(Operand{});
      continue;
    }
    if (type == QPDFTokenizer::tt_dict_close) {
      skipping = std::max(0, skipping - 1);
      continue;
    }
    if (skipping)
      continue;
    Operand o;
    switch (type) {
    case QPDFTokenizer::tt_integer:
    case QPDFTokenizer::tt_real:
      o.Type = Operand::Number;
      o.Value = std::atof(t.getValue().c_str());
      break;
    case QPDFTokenizer::tt_name:
      o.Type = Operand::Name;
      o.Text = t.getValue();
      break;
    case QPDFTokenizer::tt_string:
      o.Type = Operand::String;
      o.Text = t.getValue();
      break;
    case QPDFTokenizer::tt_array_open:
      stack.emplace_back();
      continue;
    case QPDFTokenizer::tt_array_close:
      if (stack.size() > 1) {
        o.Type = Operand::Array;
        o.Items = std::move(stack.back());
        stack.pop_back();
      }
      break;
    default:
      break;
    }
    stack.back().push_back(std::move(o));
  }
  while (stack.size() > 1) { // Unclosed arrays
    Operand o;
    o.Type = Operand::Array;
    o.Items = std::move(stack.back());
    stack.pop_back();
    stack.back().push_back(std::move(o));
  }
  return std::move(stack.front());
}

static std::string Hex(const std::string &bytes) {
  static const char *digits = "0123456789ABCDEF";
  std::string out = "<";
  for (unsigned char c : bytes) {
    out += digits[c >> 4];
    out += digits[c & 15];
  }
  return out + ">";
}

// ---------------------------------------------------------------------------
// The filter: copies the content through, taking glyphs out of text shown
// inside the boxes

struct GraphicsState {
  Matrix CTM;
  double CharSpacing = 0, WordSpacing = 0, Scale = 1, Leading = 0, Rise = 0;
  double FontSize = 0;
  std::string FontName;
  int FillComponents = 1; // Of the fill colour space: 1, 3 or 4
  uint32_t Fill = 0x000000;
};

class Remover : public QPDFObjectHandle::TokenFilter {
public:
  Remover(QPDFObjectHandle fonts, const Geometry &geometry,
          const std::vector<Rect> &boxes, Matrix ctm = Matrix{})
      : m_Fonts(fonts), m_Geometry(geometry), m_Boxes(boxes) {
    m_State.CTM = ctm;
  }

  const Removed &Result() {
    int most = 0;
    for (const auto &[key, look] : m_Looks)
      if (look.Glyphs > most) {
        most = look.Glyphs;
        m_Removed.Font = look.Font;
        m_Removed.Size = look.Size;
        m_Removed.Color = look.Color;
      }
    return m_Removed;
  }

  void handleToken(const Token &token) override {
    if (token.getType() != QPDFTokenizer::tt_word) {
      m_Pending.push_back(token);
      return;
    }
    const std::string op = token.getValue();
    std::vector<Operand> operands = ParseOperands(m_Pending);
    std::string replacement;
    if (Interpret(op, operands, replacement)) {
      write("\n" + replacement + "\n");
      m_Pending.clear();
      return;
    }
    Flush();
    writeToken(token);
  }

  void handleEOF() override { Flush(); }

private:
  void Flush() {
    for (const Token &t : m_Pending)
      writeToken(t);
    m_Pending.clear();
  }

  static double Num(const std::vector<Operand> &o, size_t i) {
    return i < o.size() && o[i].Type == Operand::Number ? o[i].Value : 0.0;
  }

  void SetFill(const std::vector<Operand> &o, int components) {
    auto channel = [](double v) {
      return static_cast<uint32_t>(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5);
    };
    std::vector<double> v;
    for (const Operand &x : o)
      if (x.Type == Operand::Number)
        v.push_back(x.Value);
    if (components == 1 && v.size() >= 1) {
      uint32_t g = channel(v[0]);
      m_State.Fill = (g << 16) | (g << 8) | g;
    } else if (components == 3 && v.size() >= 3) {
      m_State.Fill = (channel(v[0]) << 16) | (channel(v[1]) << 8) | channel(v[2]);
    } else if (components == 4 && v.size() >= 4) {
      double k = v[3];
      m_State.Fill = (channel((1 - v[0]) * (1 - k)) << 16) |
                     (channel((1 - v[1]) * (1 - k)) << 8) |
                     channel((1 - v[2]) * (1 - k));
    }
  }

  void NextLine(double tx, double ty) {
    m_LineMatrix = Multiply(Translate(tx, ty), m_LineMatrix);
    m_TextMatrix = m_LineMatrix;
  }

  FontInfo &Font() {
    auto it = m_FontInfo.find(m_State.FontName);
    if (it == m_FontInfo.end()) {
      QPDFObjectHandle font = m_Fonts.isDictionary()
                                  ? m_Fonts.getKey(m_State.FontName)
                                  : QPDFObjectHandle::newNull();
      it = m_FontInfo.emplace(m_State.FontName, ReadFont(font)).first;
    }
    return it->second;
  }

  bool Inside(double pageX, double pageY) const {
    auto [x, y] = ToView(m_Geometry, pageX, pageY);
    for (const Rect &r : m_Boxes)
      if (x >= r.X0 - 1 && x <= r.X1 + 1 && y >= r.Y0 - 1 && y <= r.Y1 + 1)
        return true;
    return false;
  }

  // Shows text, glyph by glyph. Writes a TJ without the glyphs in the
  // boxes, and returns true, if any were.
  bool Show(const std::vector<Operand> &elements, std::string &out) {
    FontInfo &font = Font();
    const GraphicsState &s = m_State;
    const double size = s.FontSize, scale = s.Scale;
    struct Element {
      bool IsString;
      std::string Bytes;
      double Adjust;
    };
    std::vector<Element> kept;
    bool removed = false;
    auto keepNumber = [&](double n) {
      if (!kept.empty() && !kept.back().IsString)
        kept.back().Adjust += n;
      else
        kept.push_back({false, {}, n});
    };
    auto keepBytes = [&](const std::string &bytes) {
      if (!kept.empty() && kept.back().IsString)
        kept.back().Bytes += bytes;
      else
        kept.push_back({true, bytes, 0});
    };

    for (const Operand &e : elements) {
      if (e.Type == Operand::Number) {
        double tx = -e.Value / 1000.0 * size * scale;
        m_TextMatrix = Multiply(Translate(tx, 0), m_TextMatrix);
        keepNumber(e.Value);
        continue;
      }
      if (e.Type != Operand::String)
        continue;
      size_t offset = 0;
      for (auto [code, length] : font.Split(e.Text)) {
        const std::string bytes = e.Text.substr(offset, length);
        offset += length;
        const double w0 = font.Width(code);
        double tx = (w0 * size + s.CharSpacing +
                     (length == 1 && code == 32 ? s.WordSpacing : 0.0)) *
                    scale;
        // The glyph's middle, a third of the size above its baseline.
        Matrix toPage = Multiply(m_TextMatrix, s.CTM);
        auto [cx, cy] = Apply(toPage, w0 * size * scale * 0.5,
                              s.Rise + size * 0.33);
        const bool take = size != 0 && scale != 0 && Inside(cx, cy) && code != 32;
        if (take) {
          // The size as shown: how tall an em ends up.
          double vx = toPage.c * size, vy = toPage.d * size;
          const double shown = std::sqrt(vx * vx + vy * vy);
          if (m_Removed.Glyphs++ == 0) {
            auto [bx, by] = Apply(toPage, 0, s.Rise);
            auto [dx, dy] = ToView(m_Geometry, bx, by);
            m_Removed.BaselineX = dx;
            m_Removed.BaselineY = dy;
          }
          // Counted per look, so the box takes the one most of the text has.
          char key[64];
          std::snprintf(key, sizeof(key), "%.1f %06X ", shown, s.Fill);
          Look &look = m_Looks[key + s.FontName];
          if (look.Glyphs++ == 0) {
            look.Font = m_Fonts.isDictionary() ? m_Fonts.getKey(s.FontName)
                                               : QPDFObjectHandle::newNull();
            look.Size = shown;
            look.Color = s.Fill;
          }
          removed = true;
          // Its advance stays, so what follows doesn't move.
          keepNumber(-tx * 1000.0 / (size * scale));
        } else {
          keepBytes(bytes);
        }
        m_TextMatrix = Multiply(Translate(tx, 0), m_TextMatrix);
      }
    }
    if (!removed)
      return false;
    out += "[";
    for (const Element &e : kept)
      out += e.IsString ? Hex(e.Bytes) : " " + Number(e.Adjust) + " ";
    out += "] TJ";
    return true;
  }

  // Updates the state for an operator. True, with replacement set, when
  // it's rewritten.
  bool Interpret(const std::string &op, const std::vector<Operand> &o,
                 std::string &replacement) {
    GraphicsState &s = m_State;
    if (op == "q") {
      m_Stack.push_back(s);
    } else if (op == "Q") {
      if (!m_Stack.empty()) {
        s = m_Stack.back();
        m_Stack.pop_back();
      }
    } else if (op == "cm" && o.size() >= 6) {
      s.CTM = Multiply({Num(o, 0), Num(o, 1), Num(o, 2), Num(o, 3), Num(o, 4),
                        Num(o, 5)},
                       s.CTM);
    } else if (op == "BT") {
      m_TextMatrix = m_LineMatrix = Matrix{};
    } else if (op == "Tm" && o.size() >= 6) {
      m_TextMatrix = m_LineMatrix = {Num(o, 0), Num(o, 1), Num(o, 2),
                                     Num(o, 3), Num(o, 4), Num(o, 5)};
    } else if (op == "Td") {
      NextLine(Num(o, 0), Num(o, 1));
    } else if (op == "TD") {
      s.Leading = -Num(o, 1);
      NextLine(Num(o, 0), Num(o, 1));
    } else if (op == "T*") {
      NextLine(0, -s.Leading);
    } else if (op == "TL") {
      s.Leading = Num(o, 0);
    } else if (op == "Tc") {
      s.CharSpacing = Num(o, 0);
    } else if (op == "Tw") {
      s.WordSpacing = Num(o, 0);
    } else if (op == "Tz") {
      s.Scale = Num(o, 0) / 100.0;
    } else if (op == "Ts") {
      s.Rise = Num(o, 0);
    } else if (op == "Tf" && o.size() >= 2) {
      s.FontName = o[0].Type == Operand::Name ? o[0].Text : "";
      s.FontSize = Num(o, 1);
    } else if (op == "g") {
      SetFill(o, 1);
      s.FillComponents = 1;
    } else if (op == "rg") {
      SetFill(o, 3);
      s.FillComponents = 3;
    } else if (op == "k") {
      SetFill(o, 4);
      s.FillComponents = 4;
    } else if (op == "cs" && !o.empty()) {
      const std::string &space = o[0].Text;
      s.FillComponents = space == "/DeviceRGB" || space == "/CalRGB" ? 3
                         : space == "/DeviceCMYK"                    ? 4
                                                                     : 1;
      s.Fill = 0;
    } else if (op == "sc" || op == "scn") {
      SetFill(o, s.FillComponents);
    } else if (op == "Tj" && o.size() >= 1) {
      return Show({o.back()}, replacement);
    } else if (op == "TJ" && o.size() >= 1 && o.back().Type == Operand::Array) {
      return Show(o.back().Items, replacement);
    } else if (op == "'" && o.size() >= 1) {
      NextLine(0, -s.Leading);
      std::string shown;
      if (Show({o.back()}, shown)) {
        replacement = "T* " + shown;
        return true;
      }
    } else if (op == "\"" && o.size() >= 3) {
      s.WordSpacing = Num(o, 0);
      s.CharSpacing = Num(o, 1);
      NextLine(0, -s.Leading);
      std::string shown;
      if (Show({o.back()}, shown)) {
        replacement = Number(Num(o, 0)) + " Tw " + Number(Num(o, 1)) +
                      " Tc T* " + shown;
        return true;
      }
    }
    return false;
  }

  QPDFObjectHandle m_Fonts;
  Geometry m_Geometry;
  const std::vector<Rect> &m_Boxes;
  std::vector<Token> m_Pending; // Operands of the operator to come
  GraphicsState m_State;
  std::vector<GraphicsState> m_Stack;
  Matrix m_TextMatrix, m_LineMatrix;
  std::map<std::string, FontInfo> m_FontInfo;
  struct Look {
    int Glyphs = 0;
    QPDFObjectHandle Font;
    double Size = 0;
    uint32_t Color = 0;
  };
  std::map<std::string, Look> m_Looks; // By size, colour and font
  Removed m_Removed;
};

Removed Remove(QPDF &pdf, uint32_t pageIndex, const std::vector<Rect> &boxes) {
  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  if (pageIndex >= pages.size())
    throw std::runtime_error("That page no longer exists.");
  QPDFPageObjectHelper &page = pages[pageIndex];
  QPDFObjectHandle resources = page.getAttribute("/Resources", false);
  QPDFObjectHandle fonts = resources.isDictionary() ? resources.getKey("/Font")
                                                    : QPDFObjectHandle::newNull();
  Remover remover(fonts, GetGeometry(page), boxes);
  std::string content;
  Pl_String out("page text", nullptr, content);
  page.filterContents(&remover, &out);
  const Removed &result = remover.Result();
  if (result.Glyphs > 0)
    page.getObjectHandle().replaceKey("/Contents",
                                      QPDFObjectHandle::newStream(&pdf, content));
  return result;
}

std::string RemoveGlyphs(QPDF &pdf, const std::string &content,
                        QPDFObjectHandle fonts, const Geometry &geometry,
                        const std::array<double, 6> &ctm,
                        const std::vector<Rect> &boxes, int &removed) {
  Remover remover(fonts, geometry, boxes,
                  Matrix{ctm[0], ctm[1], ctm[2], ctm[3], ctm[4], ctm[5]});
  QPDFObjectHandle stream = QPDFObjectHandle::newStream(&pdf, content);
  std::string out;
  Pl_String pipeline("redacted text", nullptr, out);
  stream.filterAsContents(&remover, &pipeline);
  removed = remover.Result().Glyphs;
  return out;
}

// ---------------------------------------------------------------------------

void DescribeFont(QPDFObjectHandle font, std::string &family, bool &bold,
                  bool &italic) {
  std::string name = "Helvetica";
  QPDFObjectHandle descriptor;
  if (font.isDictionary()) {
    if (font.getKey("/BaseFont").isName())
      name = StripSubset(font.getKey("/BaseFont").getName());
    descriptor = font.getKey("/FontDescriptor");
    QPDFObjectHandle descendants = font.getKey("/DescendantFonts");
    if (!descriptor.isDictionary() && descendants.isArray() &&
        descendants.getArrayNItems() > 0)
      descriptor = descendants.getArrayItem(0).getKey("/FontDescriptor");
  }
  int flags = descriptor.isDictionary()
                  ? static_cast<int>(NumberOf(descriptor.getKey("/Flags")))
                  : 0;
  double weight = descriptor.isDictionary()
                      ? NumberOf(descriptor.getKey("/FontWeight"))
                      : 0;

  // "TimesNewRomanPS-BoldItalicMT": family before the dash or comma, style
  // after.
  size_t cut = name.find_first_of("-,");
  std::string base = name.substr(0, cut);
  std::string styles = cut == std::string::npos ? "" : name.substr(cut + 1);
  for (const char *suffix : {"PSMT", "MT", "PS"}) {
    size_t n = std::strlen(suffix);
    if (base.size() > n && base.compare(base.size() - n, n, suffix) == 0) {
      base.erase(base.size() - n);
      break;
    }
  }
  std::string lowerName = name;
  std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);
  bold = weight >= 600 || (flags & (1 << 18)) ||
         lowerName.find("bold") != std::string::npos ||
         lowerName.find("black") != std::string::npos ||
         lowerName.find("heavy") != std::string::npos ||
         lowerName.find("semibold") != std::string::npos ||
         lowerName.find("demi") != std::string::npos;
  italic = (flags & 64) || lowerName.find("italic") != std::string::npos ||
           lowerName.find("oblique") != std::string::npos;
  (void)styles;

  // Words from capitals: "TimesNewRoman" to "Times New Roman".
  family.clear();
  for (size_t i = 0; i < base.size(); ++i) {
    char c = base[i];
    if (i > 0 && std::isupper(static_cast<unsigned char>(c)) &&
        std::islower(static_cast<unsigned char>(base[i - 1])))
      family += ' ';
    family += c == '_' ? ' ' : c;
  }
  if (family.empty())
    family = (flags & 1) ? "monospace" : (flags & 2) ? "serif" : "sans-serif";
}

} // namespace PDFEdit::PageText
