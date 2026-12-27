// Sending the firmware away, in one call (decision 0265):
//
//   const auto taken = uefi::take_computer(*firmware, image);
//   if (!taken)
//     print(describe(taken.error()));
//   else if (const auto free = uefi::validate(taken->memory)) ...
//
// exit_boot.hpp has its parts, for a platform, and for a test that plays the firmware.
#pragma once

#include <expected>
#include <vtr/uefi/exit_boot.hpp>
#include <vtr/uefi/memory_map.hpp>
#include <vtr/uefi/uefi.hpp>

namespace vtr::uefi {

// The computer without its firmware.
struct computer {
  memory_map memory; // in memory of the program's own, loader_data, which stays
};

// The firmware did not go. Nothing but reset_system() may be called of it any more.
struct firmware_stays {
  const char* why;
};
inline const char* describe(firmware_stays error) noexcept { return error.why; }

// Leaves the boot services: the computer is the program's from here on. `image` is what the
// firmware gave the program's entry function. Afterwards, also after an error, there is no
// firmware console, no file and no memory from the firmware: only its runtime services.
[[nodiscard]] inline std::expected<computer, firmware_stays> take_computer(system_table& firmware,
                                                                           void* image) noexcept {
  boot_firmware services{firmware.boot, image};
  const exit_boot_result left = exit_boot_services(services);
  if (left.failure != nullptr)
    return std::unexpected(firmware_stays{left.failure});
  return computer{memory_map{left.map, left.size, left.desc_size}};
}

} // namespace vtr::uefi
