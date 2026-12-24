# x86_64: your program is the operating system of a PC

A strobe light flashes every 10 ms, and a flash that comes late is a flash you see. On
Linux, other programs and the kernel's own work take turns with yours. With this component
and a platform, your program is the only one on a PC or in a virtual machine: there is no
other program and no kernel to take the processor. What is left can still take it for a
moment: the PC's firmware, or the host of a virtual machine.

**You get it with a platform, and do not link it yourself:**
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md), or
[`hyperv-x86_64`](../../platforms/hyperv-x86_64/README.md) for Hyper-V.

**Where it works today:**

| Your machine | |
|---|---|
| a virtual machine in QEMU, with KVM on Linux | yes, all of it |
| a Generation 2 virtual machine in Hyper-V | yes: the processor, several cores, the clock and the serial port, on one Windows PC |
| a PC with UEFI firmware | not tried. It needs [four things](#what-you-get) that not every PC has |
| a PC that has only a BIOS; a Generation 1 virtual machine | no |
| VirtualBox, VMware, a cloud's machine | not tried |

A virtual machine shows nothing of a PC's own firmware, and nobody has measured whether
this is more punctual than Linux. [The support pages](../../platforms/support/README.md)
have the details. If the machine has to work
next week, take Linux: with `SCHED_FIFO` and a processor kept free by `isolcpus` it is on
time for most purposes. [Zephyr](https://zephyrproject.org), a small real-time system,
runs on some x86 boards.

## What you get

- **Four mistakes are caught when they happen, and named on the serial port:** a null
  pointer, a write to the program's own code, a jump into data, and a stack that
  overflows. The main stack has 256 KiB. Then the platform asks the firmware to turn the
  machine off. Nothing starts the program again: a machine that has to come back needs a
  watchdog, in the PC or beside it, that you start yourself.
- **The processor sleeps when there is nothing to do.** `x86_64::idle_source` stops it
  until the next interrupt or deadline, and `vtr::exec::run` runs your coroutines on it.
- **A clock in nanoseconds, and the serial port:** `x86_64::tsc_clock`, `x86_64::print`.
- **Up to 16 cores,** each with its own stack, timer and interrupts.
- **Random numbers from the processor,** for keys and seeds: `x86_64::cpu_entropy`.

It allocates nothing itself; the memory for your coroutines comes from the platform.

**What it leaves to you:** a network, disks, a screen, a keyboard. Those are libraries of
their own; [the index](../../libraries/USAGE.md#the-guides) has a guide for each.
[`hello-web`](../../examples/hello-web/README.md) is a web server made of them.

**What the machine must have:** an x2APIC, a timer that takes a deadline (the "TSC
deadline"), memory pages of 1 GiB, and pages that cannot be executed. If one is missing,
the program stops at the start and says which, on the serial port COM1: a PC without that
port shows nothing. Linux on the same PC tells you before. This has to print all four
words:
`grep -wo -e x2apic -e tsc_deadline_timer -e pdpe1gb -e nx /proc/cpuinfo | sort -u`.
Hyper-V has no such timer; its platform brings another.

A program for Linux can use two parts of this component without the rest: `cpu_entropy`,
and `crypto_features()` in `<vtr/x86_64/crypto_features.hpp>`, which says whether the
processor has instructions for AES.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

<!-- example: examples/x86_64_strobe.cpp -->
```cpp
// A strobe light that flashes every 10 ms, and measures how late each flash comes.
#include <algorithm>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace x86 = vtr::x86_64;

vtr::task<void> flash(vtr::exec::executor& executor) {
  vtr::time::instant due = executor.now();
  long long latest = 0;
  int early = 0;
  for (int i = 0; i < 100; ++i) {
    due = due + vtr::time::milliseconds(10);
    co_await executor.sleep_until(due);
    // The lamp goes on here.
    const long long late = (executor.now() - due).ns;
    early += late < 0;
    latest = std::max(latest, late);
  }
  x86::print("strobe: 100 flashes, %d too early\n", early);
  x86::print("strobe: the latest was %lld us late\n", latest / 1000);
}

void strobe() {
  x86::tsc_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  x86::idle_source idle; // stops the processor until the next interrupt
  vtr::exec::run(executor, flash(executor), idle);
}
```

A program starts in `int vtr::platform::app_main() noexcept`, which
`<vtr/platform/platform.hpp>` declares. Here it calls `strobe()`. The serial port says,
among other lines:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_qemu -->
```text
strobe: 100 flashes, 0 too early
```

The line after it says how late the latest flash was: 91 microseconds in one run, in a
virtual machine on a PC that was doing other work. That is the virtual machine's number,
and no PC's: nobody has measured one. `due` moves by exactly 10 ms each time, so a late
flash does not make the next ones late.

This runs it:
`tools/check.py test --show strobe -p kvm-x86_64 guides_qemu`.

### A program of your own

1. Write `demo/mine.cpp` in `platforms/x86_64-uefi`: the example above, and below it an
   `app_main` as in [`guides_demo.cpp`](../../platforms/x86_64-uefi/demo/guides_demo.cpp),
   with its `#include`. It returns 0 when all went well; the serial port says it.
2. In `platforms/x86_64-uefi/CMakeLists.txt`, after the lines of `guides_demo`, add
   `vtr_uefi_image(NAME mine SOURCES demo/mine.cpp DEPS x86_64-uefi)`. That brings
   everything the example includes.
3. `tools/check.py build -p kvm-x86_64 mine` makes `mine.img`, a disk, and `mine.efi`, the
   program alone, both in `build/kvm-x86_64/vtr/x86_64-uefi`.
4. `tools/test-runner/qemu_run.py --arch x86_64 --timeout 60 --image
   build/kvm-x86_64/vtr/x86_64-uefi/mine.img` runs it, and ends when the program does.

After `app_main` the platform asks the firmware to turn the machine off. In QEMU the
program stops QEMU itself, so no test there shows that a machine goes off.

A PC starts what it finds as `EFI\BOOT\BOOTX64.EFI` on a USB stick with a FAT file system,
if Secure Boot is off: the program is not signed. That is untried here.

### Several cores

`platform::start_cores(n, function)`, in `<vtr/platform/platform.hpp>`, makes it `n` cores
with the first one, and each new one runs `function` with an executor of its own; a
coroutine stays on the core that started it. Look at the number that it returns: a core
that does not answer is left out, and nothing else says so. A whole program is
[`smp_demo.cpp`](../../platforms/uefi-common/demo/smp_demo.cpp).

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: every image
  begins with a clock, an executor and an idle source, always the same three. Wanted:
  `vtr::platform::run(flash());`.
- `const long long late = (executor.now() - due).ns;` breaks 1: `print` takes the types of
  C, and a duration has to be taken apart for it. Wanted: a `print` that knows a duration.
- "CPU hot-plug, a core stopping" breaks 4: a core that was started runs until the machine
  goes off.
- Held by the release check: `tests/console_test.cpp`, `tests/crypto_features_test.cpp`,
  `tests/entropy_test.cpp`, `tests/tsc_math_test.cpp`.
