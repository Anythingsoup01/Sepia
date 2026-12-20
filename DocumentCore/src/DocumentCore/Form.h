#pragma once

#include "DocumentCore/Geometry.h"

#include <cstdint>
#include <string>
#include <vector>

namespace DocumentCore {

// Kinds of form field the viewer can fill in. Buttons that only run actions
// and signature fields aren't listed.
enum class FormFieldType : uint8_t {
  Text,
  CheckBox,
  Radio,    // One of a group: each of its widgets is one choice
  ComboBox, // A drop down list
  ListBox,
};

// A form field: a value with one or more widgets showing it.
struct FormField {
  FormFieldType Type = FormFieldType::Text;
  std::string Name;  // Fully qualified, "address.city"
  std::string Value; // Text, or the chosen option's value; "Off" for none
  // Choices: shown to the user, and the value each sets (often the same).
  std::vector<std::string> Options;
  std::vector<std::string> OptionValues;
  bool ReadOnly = false;
  bool Multiline = false; // Text
  bool Password = false;  // Text
  uint32_t MaxLength = 0; // Text, in characters; 0 is no limit
};

// Where a field is shown: one box on one page. A radio group has one per
// choice, and a field may also be shown on several pages.
struct FormWidget {
  uint32_t Field = 0; // Index in the fields
  uint32_t Page = 0;
  Rect Box; // Display coordinates, as Annotation's
  // Check boxes and radio buttons: the value this one sets when chosen, and
  // whether it's chosen now.
  std::string OnValue;
  bool Checked = false;
};

} // namespace DocumentCore
