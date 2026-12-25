// A host name that was given as a std::string_view, copied so that a lookup can go on after
// the text is gone. For who wraps a resolver; resolver::resolve does it itself.
#pragma once

#include <cstddef>
#include <cstring>
#include <string_view>
#include <vtr/dns/message.hpp>

namespace vtr::dns {

// The text and its end, in place: 256 bytes.
class host_text {
public:
  host_text() noexcept = default; // no name
  constexpr explicit host_text(std::string_view name) noexcept
      : fits_(!name.empty() && name.size() < sizeof text_ && !name.contains('\0')) {
    if (fits_)
      name.copy(text_, name.size());
  }
  // `name.suffix`; null when that is too long, or one of them is no name.
  constexpr host_text(std::string_view name, std::string_view suffix) noexcept : host_text(name) {
    fits_ = fits_ && host_text(suffix).fits_ && name.size() + 1 + suffix.size() < sizeof text_;
    if (fits_) {
      text_[name.size()] = '.';
      suffix.copy(text_ + name.size() + 1, suffix.size());
    }
  }
  // Null for what no host's name can be: empty (the root domain, to a server), longer than any
  // (RFC 1035 3.1), or with a zero byte in it, behind which a C string would hide the rest. A
  // resolver calls each of them `bad_name`.
  [[nodiscard]] constexpr const char* c_str() const noexcept { return fits_ ? text_ : nullptr; }
  // The same, empty where c_str is null. It lives as long as the object.
  [[nodiscard]] constexpr std::string_view view() const noexcept {
    return fits_ ? std::string_view(text_) : std::string_view();
  }

private:
  char text_[max_name] = {};
  bool fits_ = false;
};

} // namespace vtr::dns
