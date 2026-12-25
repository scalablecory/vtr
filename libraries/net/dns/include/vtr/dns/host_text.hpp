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
  constexpr explicit host_text(std::string_view name) noexcept
      : fits_(!name.empty() && name.size() < sizeof text_ && !name.contains('\0')) {
    if (fits_)
      name.copy(text_, name.size());
  }
  // Null for what no host's name can be: empty (the root domain, to a server), longer than any
  // (RFC 1035 3.1), or with a zero byte in it, behind which a C string would hide the rest. A
  // resolver calls each of them `bad_name`.
  [[nodiscard]] constexpr const char* c_str() const noexcept { return fits_ ? text_ : nullptr; }

private:
  char text_[max_name] = {};
  bool fits_;
};

} // namespace vtr::dns
