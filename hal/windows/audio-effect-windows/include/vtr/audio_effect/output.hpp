// The outputs of this computer, for a program that turns the knobs of an effect on one:
//
//   audio_effect::settings<night> settings(audio_effect::default_output());
//
// All of this only reads: which outputs there are, and whether an effect is installed.
//
// **No effect of this library has been installed yet.** Where an installed one is looked for is
// where Windows' own effect pack is, and what Windows answers for one of ours was not seen.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/audio_effect/host.hpp>
#include <vtr/audio_effect/wave_format.hpp>
#include <vtr/core/failure.hpp>

namespace vtr::audio_effect {
// `none`: nothing is connected that could play; `gone`: this output is no longer there;
// `not_installed`: the effect is not on this computer; `untold`: Windows does not answer.
enum class output_error : std::uint8_t { none, gone, not_installed, untold };
[[nodiscard]] constexpr const char* describe(output_error why) noexcept {
  switch (why) {
  case output_error::none:
    return "this computer has no output that could play now";
  case output_error::gone:
    return "this output is no longer there";
  case output_error::not_installed:
    return "this effect is not installed on this computer";
  case output_error::untold:
    return "Windows does not say which outputs or effects there are";
  }
  return "unknown error";
}
inline constexpr error_domain output_error_domain{
    "audio outputs",
    [](std::uint16_t detail) noexcept { return describe(static_cast<output_error>(detail)); }};
constexpr const error_domain& domain_of(output_error) noexcept { return output_error_domain; }
constexpr errc to_errc(output_error why) noexcept {
  return why == output_error::untold ? errc::io_failure : errc::not_found;
}

// One output that can play now.
struct output {
  std::string id;   // Windows' own, the same after a restart
  std::string name; // as Windows' settings show it, in UTF-8; two outputs may share one
  bool is_default = false;
  wave_format format{}; // that the device plays in; a rate of 0 if Windows does not tell
};

// Every output that can play now, the default one first. Throws: `io_failure` (`untold`),
// `std::bad_alloc`.
[[nodiscard]] std::vector<output> outputs();
// The one that a program plays on if it does not choose. Throws: `state_conflict` (`none`), and
// what `outputs` throws.
[[nodiscard]] output default_output();

namespace detail {
bool installed(const std::array<std::uint8_t, 16>& id);
} // namespace detail
// Whether the effect is installed on this computer, on whatever output. Throws: `io_failure`
// (`untold`), `std::bad_alloc`.
template <class Effect>
[[nodiscard]] bool installed() {
  return detail::installed(host::id_of<Effect>());
}
} // namespace vtr::audio_effect
