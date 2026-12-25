// Why an effect cannot be installed on an output, or removed (installation.hpp).
#pragma once
#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::audio_effect {
// What was wrong. All but the last three are found before anything is changed.
enum class install_error : std::uint8_t {
  no_right,       // the program does not run as an administrator
  old_windows,    // before Windows 11, or not on an x64 processor
  app_control,    // Smart App Control is on: whether it lets the effect run was not tried
  other_card,     // no sound card of the kinds that were tried: Bluetooth, a virtual output
  makers_effects, // the maker's effects would fall silent beside ours, or ours beside them
  installed,      // it is on an output already
  folder_taken,   // another product has the effect's folder in Program Files
  busy,           // another program installs or removes it at this moment
  windows,        // Windows refused one of the steps, and all of them were taken back
  not_heard,      // Windows took it all and then played without it, and it was taken back
  left_over,      // something could not be taken back
};

[[nodiscard]] constexpr const char* describe(install_error why) noexcept {
  switch (why) {
  case install_error::no_right:
    return "only an administrator may do this";
  case install_error::old_windows:
    return "this needs Windows 11 on an x64 processor";
  case install_error::app_control:
    return "Smart App Control is on, and with it this was not tried";
  case install_error::other_card:
    return "this output is not one of a sound card or a USB device";
  case install_error::makers_effects:
    return "the sound card's own effects and this one cannot be heard together";
  case install_error::installed:
    return "it is installed on an output already";
  case install_error::folder_taken:
    return "another program has the folder in Program Files that this one would be in";
  case install_error::busy:
    return "it is being installed or removed at this moment";
  case install_error::windows:
    return "Windows refused a step of the installation";
  case install_error::not_heard:
    return "Windows plays this output without it";
  case install_error::left_over:
    return "something of it could not be removed";
  }
  return "unknown error";
}

inline constexpr error_domain install_error_domain{
    "audio effect installation",
    [](std::uint16_t detail) noexcept { return describe(static_cast<install_error>(detail)); }};
constexpr const error_domain& domain_of(install_error) noexcept { return install_error_domain; }
constexpr errc to_errc(install_error why) noexcept {
  switch (why) {
  case install_error::no_right:
    return errc::read_only;
  case install_error::installed:
  case install_error::folder_taken:
    return errc::exists;
  case install_error::windows:
  case install_error::not_heard:
  case install_error::left_over:
    return errc::io_failure;
  default:
    return errc::unsupported;
  }
}
} // namespace vtr::audio_effect
