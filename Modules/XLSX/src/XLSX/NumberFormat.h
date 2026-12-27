#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Excel's number formats ("#,##0.00;[Red]-#,##0.00", "d mmm yyyy"): what a
// cell's value looks like. A format has up to four sections, for positive
// and negative numbers, zero and text, or sections with conditions.
namespace XLSX {

struct Shown {
  std::string Text;
  int32_t Colour = -1; // 0xRRGGBB the format asks for, or -1
  // Where a character repeats to fill the cell ("$" at the left, the number
  // at the right): the text's split there, or npos.
  size_t Fill = std::string::npos;
  std::string FillWith;
  bool General = false; // Made to fit the cell, if it's too wide
  bool Impossible = false; // A date before 1900: only ##### shows
};

class NumberFormat {
public:
  explicit NumberFormat(const std::string &code = "General");

  Shown Number(double value, bool from1904 = false) const;
  Shown Text(const std::string &text) const;
  bool IsDate() const; // Its number is a date or time
  bool IsPercent() const;
  const std::string &Code() const { return m_Code; }

  // The code of one of the formats known by number (14 is a date).
  static std::string BuiltIn(uint32_t id);

private:
  enum class Kind : uint8_t {
    Literal, Fill, General, Text,
    Digit,    // 0, # or ? (Value)
    Point, Percent,
    Exponent, // E+ or E- (Value '+' or '-')
    Slash,    // Of a fraction
    Year, Month, Day, Hour, Minute, Second, Fraction, AmPm, // Value: how many letters
    Hours, Minutes, Seconds, // [h]: all of them, not only what a clock shows
  };
  struct Token {
    Kind Type;
    std::string Text;
    int Value = 0;
  };
  struct Section {
    std::vector<Token> Tokens;
    int32_t Colour = -1;
    char Condition = 0; // '<', '>', '=', 'l' (<=), 'g' (>=), 'n' (<>)
    double Against = 0;
    bool Date = false, General = false, HasText = false, HasFraction = false, HasExponent = false;
    bool Clock12 = false, Grouped = false;
    int Percents = 0, Thousands = 0;
    int Whole = 0, Decimals = 0; // Digit places before and after the point
  };
  static Section Read(const std::string &code);
  void ShowNumber(const Section &s, double value, Shown &out) const;
  void ShowDate(const Section &s, double value, bool from1904, Shown &out) const;
  void ShowFraction(const Section &s, double value, Shown &out) const;

  std::string m_Code;
  std::vector<Section> m_Sections;
};

// A number as General shows it, in at most digits digits (11 in a cell).
std::string General(double value, int digits = 11);
// The digits of value rounded to a number of decimals, as Excel rounds: from
// the 15 digits it keeps, halves away from zero. No sign.
std::string Rounded(double value, int decimals);

struct Date {
  int Year = 1900, Month = 1, Day = 1, Weekday = 0; // 0 is Sunday
  int Hour = 0, Minute = 0;
  double Second = 0;
};
// A date from Excel's count of days, its 29 February 1900 included.
// decimals: how many of a second's are shown, to round to.
bool DateOf(double value, bool from1904, int decimals, Date &out);

} // namespace XLSX
