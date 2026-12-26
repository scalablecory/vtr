// Why the stored settings of an effect cannot be read or changed (settings.hpp).
#pragma once
#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::audio_effect {
// `no_right`: this program may not write them; `store`: Windows does not open, read or write
// the store of this output; `elsewhere`: it has none for the effect, as that is on another one.
enum class settings_error : std::uint8_t { no_right, store, elsewhere };

[[nodiscard]] constexpr const char* describe(settings_error why) noexcept {
  switch (why) {
  case settings_error::no_right:
    return "this program may not change the settings of this output";
  case settings_error::store:
    return "Windows gives no access to the settings of this output";
  case settings_error::elsewhere:
    return "this effect is not on this output";
  }
  return "unknown error";
}

inline constexpr error_domain settings_error_domain{
    "audio effect settings",
    [](std::uint16_t detail) noexcept { return describe(static_cast<settings_error>(detail)); }};
constexpr const error_domain& domain_of(settings_error) noexcept { return settings_error_domain; }
constexpr errc to_errc(settings_error why) noexcept {
  return why == settings_error::no_right    ? errc::read_only
         : why == settings_error::elsewhere ? errc::not_found
                                            : errc::io_failure;
}
} // namespace vtr::audio_effect
