// A stick that greets with the text of its file greeting.txt, tells what computer it is in, and
// switches it off.
#include <cstdint>
#include <string_view>
#include <vtr/uefi/console.hpp>
#include <vtr/uefi/gop.hpp>
#include <vtr/uefi/memory_map.hpp>
#include <vtr/uefi/read_file.hpp>
#include <vtr/uefi/rtc.hpp>
#include <vtr/uefi/take_computer.hpp>
#include <vtr/x86_64/x86_64.hpp> // the serial port, and format, a small snprintf

namespace uefi = vtr::uefi;

// Where every failed check of vtr's ends.
extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char*,
                                               unsigned) noexcept {
  vtr::x86_64::print("stopped: %s\n", message);
  for (;;)
    vtr::x86_64::cpu::pause();
}
extern "C" unsigned vtr_cpu_index() noexcept { return 0; } // this program has one processor

// The firmware starts a program here, with everything that it offers in one table.
extern "C" VTR_EFIAPI std::uint64_t efi_main(void* image, uefi::system_table* firmware) {
  uefi::firmware_console screen(firmware->con_out);
  char text[80];
  const auto say = [&](std::size_t size) { screen.write(std::string_view(text, size)); };

  if (const auto greeting = uefi::read_file(*firmware, image, u"greeting.txt"))
    screen.write(greeting->text());
  else // "there is no file of this name on the medium", for one
    say(vtr::x86_64::format(text, sizeof text, "%s\n", describe(greeting.error())));

  if (const auto now = uefi::read_rtc(*firmware->runtime))
    say(vtr::x86_64::format(text, sizeof text, "clock:  %lld seconds since 1970\n",
                            static_cast<long long>(*now)));
  else
    say(vtr::x86_64::format(text, sizeof text, "clock:  %s\n", describe(now.error())));

  if (const auto picture = uefi::locate_framebuffer(*firmware->boot)) {
    say(vtr::x86_64::format(text, sizeof text, "screen: %u x %u\n", picture->width,
                            picture->height));
    uefi::reserve_framebuffer(*firmware->boot, *picture); // so that nobody takes it for free
  } else {
    say(vtr::x86_64::format(text, sizeof text, "screen: %s\n", describe(picture.error())));
  }

  // From here on there is no firmware console, no file and no memory from the firmware.
  const auto taken = uefi::take_computer(*firmware, image);
  vtr::x86_64::console_init();
  if (!taken) {
    vtr::x86_64::print("the firmware keeps the computer: %s\n", describe(taken.error()));
  } else if (const auto memory = uefi::validate(taken->memory)) {
    vtr::x86_64::print("memory: %u MiB are free, in %u pieces\n",
                       static_cast<unsigned>(memory->conventional_bytes >> 20),
                       memory->conventional_regions);
    const auto pieces = uefi::select_conventional<32>(taken->memory);
    if (pieces.count != 0) // a piece begins at `start` and has `pages` of 4 KiB
      vtr::x86_64::print("the largest has %u MiB\n",
                         static_cast<unsigned>(pieces.regions[0].pages >> 8));
  } else {
    vtr::x86_64::print("memory: %s\n", describe(memory.error()));
  }
  firmware->runtime->reset_system(uefi::runtime_services::shutdown); // does not return
}
