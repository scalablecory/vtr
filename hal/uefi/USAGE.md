# uefi: the first moments of a computer without an operating system

When a PC, an Arm server or a virtual machine starts, its firmware is there first. It
knows the date, has a screen open, and has a list of the memory. It can start your program
instead of an operating system, and then it wants to be sent away. This library asks it
those few questions and sends it away in the right order.

**You may not need it.** [`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) and
[`aarch64-uefi`](../../platforms/aarch64-uefi/README.md) are start-up code made with it:
your program begins in `app_main` there, with memory, interrupts and a clock. Take this
library when you write such start-up code yourself. For a tool that lives inside the
firmware, with menus, files and drivers, take the firmware makers' own kit, EDK II. This
library knows only what a program needs before it goes its own way.

## What you get

Link `vtr::uefi`. It is headers only, and takes no memory but the one buffer for the
memory map.

| You call | You get | When |
| --- | --- | --- |
| `firmware_console(firmware->con_out)` | text on the firmware's screen | before |
| `locate_framebuffer(*firmware->boot)` | the screen's address, size and color format | before |
| `read_rtc(*firmware->runtime)` | the clock, in seconds since 1970 | before |
| `find_rsdp(*firmware)`, `find_dtb(*firmware)` | where [`acpi`](../../libraries/platform/acpi/USAGE.md) or a device tree begins, 0 for none | before |
| `exit_boot_services(services)` | the computer, and the memory map | |
| `validate(map)` | how much memory is free, or what is wrong with the map | after |
| `select_conventional<32>(map)` | the 32 largest free pieces | after |
| `reset_system(...)` of `firmware->runtime` | power off, or a restart | always |

"Before" is before `exit_boot_services`. Nothing stops you from using the firmware's
console after it, and then the computer hangs or worse.

- **The screen stays.** After the firmware has gone you can still draw into the
  framebuffer, for example with [`text-grid`](../../libraries/media/text-grid/USAGE.md).
  Call `reserve_framebuffer` before you leave, or the map may give out the screen's own
  memory as free.
- **Take only memory that `select_conventional` gives.** Your stack, your program and the
  map itself are in memory too, and are not in its list. Nor is anything below 1 MiB. Ask
  `validate` first: a firmware's map can be wrong, and may give the same memory twice.
- **The clock has no time zone here.** Virtual machines mostly keep UTC. A PC that also
  runs Windows mostly keeps local time, and then the seconds are off by your zone.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

A stick that tells what computer it is in. The firmware calls `efi_main`, and there is no
`main`:

<!-- example: examples/uefi_first.cpp -->
```cpp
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

  if (const auto picture = uefi::locate_framebuffer(*firmware->boot))
    say(vtr::x86_64::format(text, sizeof text, "screen: %u x %u\n", picture->width,
                            picture->height));
  else
    say(vtr::x86_64::format(text, sizeof text, "screen: %s\n", describe(picture.error())));

  // From here on there is no firmware console, no file and no memory from the firmware.
  uefi::boot_firmware services{firmware->boot, image};
  const auto taken = uefi::exit_boot_services(services);
  vtr::x86_64::console_init();
  if (taken.failure) {
    vtr::x86_64::print("the firmware keeps the computer: %s\n", taken.failure);
    firmware->runtime->reset_system(uefi::runtime_services::shutdown);
  }

  const uefi::memory_map map{taken.map, taken.size, taken.desc_size};
  if (const auto memory = uefi::validate(map))
    vtr::x86_64::print("memory: %u MiB are free, in %u pieces\n",
                       static_cast<unsigned>(memory->conventional_bytes >> 20),
                       memory->conventional_regions);
  else
    vtr::x86_64::print("memory: %s\n", describe(memory.error()));
  firmware->runtime->reset_system(uefi::runtime_services::shutdown);
}
```

QEMU, with 256 MiB and the firmware OVMF, shows this and then switches itself off. The dots
stand for digits, which differ; in one run 217 MiB were free, in 9 pieces.

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_uefi_qemu -->
```text
clock:  .......... seconds since 1970
screen: 1280 x 800
memory: ... MiB are free, in . pieces
```

The first two lines are on the screen, written by the firmware. The third comes out of the
serial port, because by then the screen is only pixels.

**A program like this has no C library,** and the compiler wants a few functions of one
all the same. Together with the end of a failed check they are in a second file. The two
platforms above bring their own, faster ones.

<!-- example: examples/uefi_runtime.cpp -->
```cpp
// What compiled code calls in a program that has no C library and no platform of vtr's under it.
// Compile this file with -fno-builtin, or a compiler makes a loop into a call of itself.
#include <cstddef>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/x86_64.hpp>

extern "C" void* memcpy(void* to, const void* from, std::size_t size) {
  for (std::size_t i = 0; i < size; ++i)
    static_cast<char*>(to)[i] = static_cast<const char*>(from)[i];
  return to;
}

extern "C" std::size_t strlen(const char* text) {
  std::size_t size = 0;
  while (text[size] != '\0')
    ++size;
  return size;
}

extern "C" unsigned vtr_cpu_index() noexcept { return 0; } // this program has one processor

// Where every failed check of vtr's ends.
extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char*,
                                               unsigned) noexcept {
  vtr::x86_64::print("stopped: %s\n", message);
  for (;;)
    vtr::x86_64::cpu::pause();
}

namespace std {
void terminate() noexcept { vtr_panic_handler("an exception that nobody caught", "", 0); }
} // namespace std
```

In this repository
`vtr_uefi_image(NAME stick SOURCES uefi_first.cpp uefi_runtime.cpp DEPS uefi x86_64)`
makes two files of it: `stick.efi`, and `stick.img`, a disk that starts it. A computer
starts what is at `EFI/BOOT/BOOTX64.EFI` on a stick with a FAT file system. It has to have
Secure Boot off, because nobody has signed your program.

For Arm the calls are the same, and the serial port and `format` come from `vtr::aarch64`.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Every image of this repository for QEMU, KVM and Hyper-V starts through it, and it has not
yet started on a real computer.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const uefi::memory_map map{taken.map, taken.size, taken.desc_size};` breaks 1: the
  answer to one call is put together by hand. Wanted: `taken.memory`.
- `if (taken.failure) {` breaks 2: whoever forgets this line goes on with a map of
  nothing. Wanted: a `std::expected`, as `validate` returns.
- `describe(now.error()).data()));` breaks 2: this `describe` returns a `string_view`, and
  the two others a `const char*`. Wanted: one kind for all three.
- `extern "C" void* memcpy(void* to, const void* from, std::size_t size) {` breaks 5: a
  program that has no platform under it writes these functions itself. Wanted: a small
  library that has them.
- "Other boot services (events, file access" breaks 4: a program cannot even read a file
  from the stick that it came on. Wanted:
  `uefi::read_file(*firmware, image, u"settings.txt")`.
- Held by the release check: `tests/exit_boot_test.cpp`, `tests/memory_map_test.cpp`.
