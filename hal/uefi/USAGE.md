# uefi: the first moments of a computer without an operating system

When a PC, an Arm server or a virtual machine starts, its firmware is there first. It
knows the date, has a screen open, and has a list of the memory. It can start your program
instead of an operating system, and then it wants to be sent away. This library asks it
those few questions and sends it away in the right order.

**You may not need it.** [`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) and
[`aarch64-uefi`](../../platforms/aarch64-uefi/README.md) are start-up code made with it:
your program begins in `app_main` there, with memory, interrupts and a clock. Take this
library when you write such start-up code yourself, in C++.

- For a tool that lives inside the firmware, with menus, files and drivers, take EDK II,
  the firmware makers' own kit, or the small gnu-efi.
- A boot loader such as Limine sends the firmware away before your program starts, and
  hands over the screen and the list of the memory.

Sending it away is the step that goes wrong by hand. The firmware wants to be shown the
latest list of its memory, and making room for the list changes the list. This library
tries again when that happens, and never asks for anything that is forbidden after the
first try.

### Where it works today

| Your computer | Does it work? |
| --- | --- |
| QEMU with KVM, on a PC (firmware OVMF) | yes |
| QEMU pretending to be a 64-bit Arm machine (firmware AAVMF) | yes |
| Hyper-V, a virtual machine of generation 2 | yes, with Secure Boot off |
| Hyper-V, generation 1 | no: it has an old BIOS, and no UEFI |
| VirtualBox, VMware | not tried |
| a cloud host | not tried |
| a real PC, a real Arm server | not tried |

Firmware that refuses to go, or whose list of the memory is wrong or grows again and
again, has been seen only in tests that play the firmware.

## What you get

Link `vtr::uefi`. It is headers only. It takes memory from the firmware for the memory
map, and for a file as much as the file is long. Both stay yours when the firmware has
gone, so there is nothing to give back.

| You call | You get | When |
| --- | --- | --- |
| `firmware_console(firmware->con_out)` | text on the firmware's screen | before |
| `read_file(*firmware, image, u"greeting.txt")` | a whole file from the stick, or why not | before |
| `locate_framebuffer(*firmware->boot)` | the screen's address, size and color format | before |
| `reserve_framebuffer(*firmware->boot, picture)` | the screen's memory kept out of the map | before |
| `find_rsdp(*firmware)`, `find_dtb(*firmware)` | where [`acpi`](../../libraries/platform/acpi/USAGE.md) or a device tree begins, 0 for none | before |
| `take_computer(*firmware, image)` | the computer, and the memory map, or why the firmware stays | |
| `validate(map)` | how much memory is free, or what is wrong with the map | after |
| `select_conventional<32>(map)` | the 32 largest free pieces, the largest first | after |
| `read_rtc(*firmware->runtime)` | the clock, in seconds since 1970 | always |
| `reset_system(...)` of `firmware->runtime` | the power goes off (`shutdown`), or a restart (`cold`) | always |

"Before" is before `take_computer`, also when it fails: nothing stops you from using the
firmware's console after it, and then the computer hangs or worse. "Always" ends when you
make page tables of your own that leave out the firmware's memory.

- **A file is read whole.** `read_file` believes no size that the stick tells: a file that
  is shorter or longer than its directory says is an error, and so is a stick that fails.
  Folders are written with `/` or `\`. Whoever writes the stick decides what is in the
  file, so look at it before you use it. With an array of yours as a fourth argument it
  takes no memory, and a file that does not fit is refused.
- **The screen stays.** After the firmware has gone you can still draw into the
  framebuffer: `height` lines of `width` pixels from the address `base`, a new line every
  `stride` pixels, and `format.bytes` bytes to a pixel.
  [`text-grid`](../../libraries/media/text-grid/USAGE.md) writes text there.
- **Take only memory that `select_conventional` gives.** Your stack, your program and the
  map itself are in memory too, and are not in its list. Nor is anything below 1 MiB,
  which `validate` does count. Ask `validate` first: a firmware's map can be wrong, and
  may give the same memory twice.
- **There is no clock to wait by.** The firmware's `stall` goes with it, and `read_rtc`
  counts whole seconds. The processor's timers are in
  [`x86_64`](../x86_64/README.md) and [`aarch64`](../aarch64/README.md).
- **The clock has no time zone here.** Virtual machines mostly keep UTC. A PC that also
  runs Windows mostly keeps local time, and then the seconds are off by your zone.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

A stick that greets with the text of a file on it, and tells what computer it is in. The
firmware calls `efi_main`, and there is no `main`:

<!-- example: examples/uefi_first.cpp -->
```cpp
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
```

QEMU, with 256 MiB and the firmware OVMF, shows this and then switches itself off. The
dots stand for digits, which differ; in one run 217 MiB were free, in 9 pieces.

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_uefi_qemu -->
```text
Good morning. This text is a file on the stick.
clock:  .......... seconds since 1970
screen: 1280 x 800
memory: ... MiB are free, in . pieces
the largest has ... MiB
```

The first three lines are on the screen, written by the firmware. The last ones come out
of the serial port, because by then the screen is only pixels.

In this repository `vtr_uefi_image(NAME stick SOURCES uefi_first.cpp DEPS uefi x86_64
c-functions FILES greeting.txt)` makes two files of it: `stick.efi`, and `stick.img`, a
disk that starts it, with the greeting on it. A computer starts what is at
`EFI/BOOT/BOOTX64.EFI` on a stick with a FAT file system. It has to have Secure Boot off,
because nobody has signed your program.

[`c-functions`](../../libraries/core/c-functions/USAGE.md) has `memcpy` and what else the
compiler wants of a C library, which a program like this does not have. The two platforms
above bring their own, faster ones.

- **On a PC you would hardly see it.** The power goes off at once, and few PCs have a
  serial port. Call `firmware->boot->stall(10'000'000)`, which waits ten seconds, before
  you send the firmware away.
- **Nobody runs the constructors of your global objects** in a program without a platform.
  Such an object stays all zeros. Make it in `efi_main`, or `constinit`.
- **For Arm** the calls to `uefi` are the same, and the file is `BOOTAA64.EFI`. The serial
  port and `format` come from `vtr::aarch64`, and its `console_init` wants to know where
  the port is.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto say = [&](std::size_t size) { screen.write(std::string_view(text, size)); };`
  breaks 1: a number for the firmware's screen goes through an array of yours, and for the
  serial port it does not. Wanted:
  `screen.print("clock: %lld seconds since 1970\n", ...)`.
- `extern "C" unsigned vtr_cpu_index() noexcept { return 0; } // this program has one processor`
  breaks 5: a program with one processor says so by a function whose name it has to know.
  Wanted: nothing at all.
- "writing a file, and a list of what is in a directory" breaks 4, and is from the
  [README](README.md#not-supported): a program can read its settings from the stick, and
  not leave a report there. Wanted:
  `uefi::write_file(*firmware, image, u"report.txt", text)`.
- Held by the release check: `tests/exit_boot_test.cpp`, `tests/memory_map_test.cpp`.
