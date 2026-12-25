// The line of an exception that nobody caught (uncaught.hpp).
#include <vtr/cxxabi/uncaught.hpp>

namespace vtr::cxxabi {

VTR_CXXABI_SMALL void put(const char* text, put_char out) noexcept {
  for (; text != nullptr && *text != '\0'; ++text)
    out(static_cast<unsigned char>(*text) < ' ' ? '?' : *text);
}

} // namespace vtr::cxxabi
