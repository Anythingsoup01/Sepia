#include "PDFEdit/PDFForms.h"
#include "PDF/PDFGeometry.h"

#include <qpdf/QPDF.hh>
#include <qpdf/QPDFAcroFormDocumentHelper.hh>
#include <qpdf/QPDFAnnotationObjectHelper.hh>
#include <qpdf/QPDFFormFieldObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace PDFEdit::Forms {

using namespace PDF; // Geometry

using DocumentCore::FormField;
using DocumentCore::FormFieldType;
using DocumentCore::FormWidget;

// Field flags (PDF 32000, 12.7.3 and 12.7.4).
static constexpr int FlagReadOnly = 1 << 0;
static constexpr int FlagMultiline = 1 << 12;
static constexpr int FlagPassword = 1 << 13;
static constexpr int FlagCombo = 1 << 17;
// Annotation flags: not shown on screen.
static constexpr int AnnotHidden = 1 << 1, AnnotNoView = 1 << 5;

static bool TypeOf(QPDFFormFieldObjectHelper &field, FormFieldType &type) {
  if (field.isText())
    type = FormFieldType::Text;
  else if (field.isCheckbox())
    type = FormFieldType::CheckBox;
  else if (field.isRadioButton())
    type = FormFieldType::Radio;
  else if (field.isChoice())
    type = (field.getFlags() & FlagCombo) ? FormFieldType::ComboBox
                                          : FormFieldType::ListBox;
  else
    return false; // Push buttons, signatures
  return true;
}

// qpdf may give a widget that is a field's kid (each button of a radio
// group, say) as a field of its own. The field is the nearest one with a
// name.
static QPDFFormFieldObjectHelper Named(QPDFFormFieldObjectHelper field) {
  for (int depth = 0; depth < 32; ++depth) {
    QPDFObjectHandle object = field.getObjectHandle();
    if (object.hasKey("/T") || !object.getKey("/Parent").isDictionary())
      break;
    field = field.getParent();
  }
  return field;
}

// Collects the fields under node, depth first in the form's own order: a
// node whose kids include named fields is a group, the rest are fields.
static void Walk(QPDFObjectHandle node, int depth, std::set<QPDFObjGen> &seen,
                 std::vector<QPDFFormFieldObjectHelper> &out) {
  if (!node.isDictionary() || depth > 32)
    return;
  if (node.isIndirect() && !seen.insert(node.getObjGen()).second)
    return; // A loop
  QPDFObjectHandle kids = node.getKey("/Kids");
  bool group = false;
  if (kids.isArray())
    for (QPDFObjectHandle kid : kids.aitems())
      group = group || (kid.isDictionary() && kid.hasKey("/T"));
  if (!group) {
    out.emplace_back(node);
    return;
  }
  for (QPDFObjectHandle kid : kids.aitems())
    Walk(kid, depth + 1, seen, out);
}

// The fields the viewer lists, in order. Not qpdf's getFormFields, whose
// order follows object numbers, which change whenever the file is written.
static std::vector<QPDFFormFieldObjectHelper> ListedFields(QPDF &pdf) {
  std::vector<QPDFFormFieldObjectHelper> all, listed;
  QPDFObjectHandle fields =
      pdf.getRoot().getKey("/AcroForm").getKey("/Fields");
  if (!fields.isArray())
    return listed;
  std::set<QPDFObjGen> seen;
  for (QPDFObjectHandle field : fields.aitems())
    Walk(field, 0, seen, all);
  for (QPDFFormFieldObjectHelper &field : all) {
    FormFieldType type;
    if (TypeOf(field, type))
      listed.push_back(field);
  }
  return listed;
}

static std::string WithoutSlash(const std::string &name) {
  return !name.empty() && name[0] == '/' ? name.substr(1) : name;
}

static std::string Utf8(QPDFObjectHandle value) {
  return value.isString() ? value.getUTF8Value() : std::string();
}

static FormField ReadField(QPDFFormFieldObjectHelper &field) {
  FormField out;
  TypeOf(field, out.Type);
  out.Name = field.getFullyQualifiedName();
  int flags = field.getFlags();
  out.ReadOnly = (flags & FlagReadOnly) != 0;

  switch (out.Type) {
  case FormFieldType::CheckBox:
  case FormFieldType::Radio: {
    std::string v = WithoutSlash(field.getInheritableFieldValueAsName("/V"));
    out.Value = v.empty() ? "Off" : v;
    break;
  }
  case FormFieldType::Text: {
    out.Value = field.getValueAsString();
    out.Multiline = (flags & FlagMultiline) != 0;
    out.Password = (flags & FlagPassword) != 0;
    QPDFObjectHandle max = field.getInheritableFieldValue("/MaxLen");
    if (max.isInteger() && max.getIntValue() > 0)
      out.MaxLength = static_cast<uint32_t>(max.getIntValue());
    break;
  }
  case FormFieldType::ComboBox:
  case FormFieldType::ListBox: {
    out.Value = field.getValueAsString();
    // Each option is a string, or [value shown].
    QPDFObjectHandle opt = field.getInheritableFieldValue("/Opt");
    if (opt.isArray())
      for (QPDFObjectHandle item : opt.aitems()) {
        if (item.isString()) {
          out.Options.push_back(Utf8(item));
          out.OptionValues.push_back(Utf8(item));
        } else if (item.isArray() && item.getArrayNItems() >= 2) {
          out.OptionValues.push_back(Utf8(item.getArrayItem(0)));
          out.Options.push_back(Utf8(item.getArrayItem(1)));
        }
      }
    break;
  }
  }
  return out;
}

void Read(QPDF &pdf, std::vector<FormField> &fields,
          std::vector<FormWidget> &widgets) {
  fields.clear();
  widgets.clear();
  QPDFAcroFormDocumentHelper form(pdf);
  std::vector<QPDFFormFieldObjectHelper> listed = ListedFields(pdf);
  if (listed.empty())
    return;

  std::map<QPDFObjGen, uint32_t> index;
  for (QPDFFormFieldObjectHelper &field : listed) {
    index[field.getObjectHandle().getObjGen()] =
        static_cast<uint32_t>(fields.size());
    fields.push_back(ReadField(field));
  }

  std::vector<QPDFPageObjectHelper> pages =
      QPDFPageDocumentHelper(pdf).getAllPages();
  for (uint32_t page = 0; page < pages.size(); ++page) {
    Geometry g = GetGeometry(pages[page]);
    for (QPDFAnnotationObjectHelper &annotation :
         form.getWidgetAnnotationsForPage(pages[page])) {
      if (annotation.getFlags() & (AnnotHidden | AnnotNoView))
        continue;
      QPDFFormFieldObjectHelper field =
          Named(form.getFieldForAnnotation(annotation));
      auto it = index.find(field.getObjectHandle().getObjGen());
      if (it == index.end())
        continue;
      QPDFObjectHandle rect = annotation.getObjectHandle().getKey("/Rect");
      if (!rect.isRectangle())
        continue;

      FormWidget widget;
      widget.Field = it->second;
      widget.Page = page;
      widget.Box = ToView(g, rect.getArrayAsRectangle());
      FormFieldType type = fields[it->second].Type;
      if (type == FormFieldType::CheckBox || type == FormFieldType::Radio) {
        // The on state is the appearance that isn't /Off.
        QPDFObjectHandle normal = annotation.getAppearanceDictionary().getKey("/N");
        if (normal.isDictionary())
          for (const std::string &key : normal.getKeys())
            if (key != "/Off") {
              widget.OnValue = WithoutSlash(key);
              break;
            }
        if (widget.OnValue.empty())
          continue; // Nothing to show it on with
        widget.Checked = annotation.getAppearanceState() == "/" + widget.OnValue;
      }
      widgets.push_back(std::move(widget));
    }
  }
}

static bool IsAscii(const std::string &s) {
  return std::all_of(s.begin(), s.end(), [](char c) {
    return static_cast<unsigned char>(c) < 0x80;
  });
}

void SetValue(QPDF &pdf, uint32_t index, const std::string &value) {
  QPDFAcroFormDocumentHelper form(pdf);
  std::vector<QPDFFormFieldObjectHelper> listed = ListedFields(pdf);
  if (index >= listed.size())
    throw std::runtime_error("That form field no longer exists.");
  QPDFFormFieldObjectHelper &field = listed[index];
  FormField info = ReadField(field);
  if (info.ReadOnly)
    throw std::runtime_error("This field is read only.");

  if (info.Type == FormFieldType::CheckBox ||
      info.Type == FormFieldType::Radio) {
    // qpdf sets each widget's appearance state to match.
    field.setV(QPDFObjectHandle::newName("/" + value));
    return;
  }

  std::string text = value;
  if (info.MaxLength > 0) {
    // Characters, not bytes: cut before the first one past the limit.
    uint32_t count = 0;
    for (size_t i = 0; i < text.size(); ++i)
      if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80 &&
          ++count > info.MaxLength) {
        text.resize(i);
        break;
      }
  }
  // Marks the form as needing appearances, so viewers (Poppler included)
  // draw the new value in the field's own font, any script.
  field.setV(text, true);
  // A drawn appearance too, for viewers that don't: qpdf only manages
  // ASCII, so other text relies on the above.
  if (IsAscii(text))
    for (QPDFAnnotationObjectHelper &annotation :
         form.getAnnotationsForField(field)) {
      try {
        field.generateAppearance(annotation);
      } catch (const std::exception &) {
        // No usable font in the field: left to the viewer.
      }
    }
}

} // namespace PDFEdit::Forms
