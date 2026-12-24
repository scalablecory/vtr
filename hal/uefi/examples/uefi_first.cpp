// A stick that tells what computer it is in: date and screen while the firmware is there,
// the memory once the computer is ours, and then the power goes off.
#include <cstdint>
#include <string_view>
#include <vtr/uefi/console.hpp>
#include <vtr/uefi/exit_boot.hpp>
#include <vtr/uefi/gop.hpp>
#include <vtr/uefi/memory_map.hpp>
#include <vtr/uefi/rtc.hpp>
#include <vtr/x86_64/x86_64.hpp> // the serial port, and format, a small snprintf

namespace uefi = vtr::uefi;

// The firmware starts a program here, with everything that it offers in one table.
extern "C" VTR_EFIAPI std::uint64_t efi_main(void* image, uefi::system_table* firmware) {
  uefi::firmware_console screen(firmware->con_out);
  char text[80];
  const auto say = [&](std::size_t size) { screen.write(std::string_view(text, size)); };

  if (const auto now = uefi::read_rtc(*firmware->runtime))
    say(vtr::x86_64::format(text, sizeof text, "clock:  %lld seconds since 1970\n",
                            static_cast<long long>(*now)));
  else
    say(vtr::x86_64::format(text, sizeof text, "clock:  %s\n", describe(now.error()).data()));

  if (const auto picture = uefi::locate_framebuffer(*firmware->boot)) {
    say(vtr::x86_64::format(text, sizeof text, "screen: %u x %u\n", picture->width,
                            picture->height));
    uefi::reserve_framebuffer(*firmware->boot, *picture); // so that nobody takes it for free
  } else {
    say(vtr::x86_64::format(text, sizeof text, "screen: %s\n", describe(picture.error())));
  }

  // From here on there is no firmware console, no file and no memory from the firmware.
  uefi::boot_firmware services{firmware->boot, image};
  const auto taken = uefi::exit_boot_services(services);
  vtr::x86_64::console_init();
  if (taken.failure) {
    vtr::x86_64::print("the firmware keeps the computer: %s\n", taken.failure);
    firmware->runtime->reset_system(uefi::runtime_services::shutdown);
  }

  const uefi::memory_map map{taken.map, taken.size, taken.desc_size};
  if (const auto memory = uefi::validate(map)) {
    vtr::x86_64::print("memory: %u MiB are free, in %u pieces\n",
                       static_cast<unsigned>(memory->conventional_bytes >> 20),
                       memory->conventional_regions);
    const auto pieces = uefi::select_conventional<32>(map);
    if (pieces.count != 0) // a piece begins at `start` and has `pages` of 4 KiB
      vtr::x86_64::print("the largest has %u MiB\n",
                         static_cast<unsigned>(pieces.regions[0].pages >> 8));
  } else {
    vtr::x86_64::print("memory: %s\n", describe(memory.error()));
  }
  firmware->runtime->reset_system(uefi::runtime_services::shutdown); // does not return
}
