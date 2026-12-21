#include "DocumentCore/Document.h"
#include "DocumentCore/Module.h"

namespace DocumentCore {

void PageBitmap::Allocate(uint32_t width, uint32_t height) {
  Width = width;
  Height = height;
  Pixels.assign(static_cast<size_t>(width) * height * 4, 0xFF);
}

const char *OpenErrorToString(OpenError error) {
  switch (error) {
  case OpenError::None:
    return "No error";
  case OpenError::FileNotFound:
    return "File not found";
  case OpenError::InvalidFormat:
    return "Not a valid document, or the file is damaged";
  case OpenError::PasswordRequired:
    return "The document is protected by a password";
  case OpenError::Unsupported:
    return "The document uses a feature that isn't supported yet";
  case OpenError::Unknown:
    break;
  }
  return "Unknown error";
}

} // namespace DocumentCore
