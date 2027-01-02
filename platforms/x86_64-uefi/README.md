# x86_64-uefi

Status: preview (0.4.0). Decision 0018. How far each function of the board has come:
[its support page](../support/x86_64-uefi.md).

The no-OS platform for the M1 target: x86-64 under UEFI (QEMU/KVM q35 with OVMF). Since
decision 0025 it is the composition root only: the CPU is `hal/x86_64` (GDT, IDT, identity
page tables, x2APIC, TSC-deadline timer, COM1, RDSEED/RDRAND, MMIO), the firmware
`hal/uefi` (ExitBootServices, the memory map, the RSDP, reset). It takes the firmware
handoff, calibrates the TSC (through `x86_64::calibrate_tsc`, with firmware `Stall()` as
the fallback), exits boot services, sets up the CPU and memory, then calls
`vtr::platform::app_main()`. The boot line gives each stage: on QEMU/KVM the platform
takes about 11 ms.

## Files

- `include/vtr/platform/multicore_board.hpp`: `multicore`, a board with all of the
  machine's cores for `net::run_on_every_core` (decision 0289), and `mmio_again`.
- `include/vtr/platform/pci_devices.hpp`: `pci_devices()`, the machine's PCI as one object
  for the drivers that start in one call (decision 0246).
- `include/vtr/platform/platform.hpp`: the machine services under their platform names
  (clock, idle source, interrupt sink and MSI messages, MMIO mapping, identity DMA, PCI
  config access, serial console, from `hal/x86_64`), the memory provider and heap
  size, boot information and timing, `finish()`. The arch-neutral names a portable
  composition uses (`clock`, `entropy`, `interrupt_lines`, `mmio`, `config_access` and
  `pci_config()`, `disable_interrupts()`; decision 0036) are aliases of the x86 ones.
  `pci_config()` finds the ACPI MCFG's segment-0 window on its first call, maps it
  uncached (call it before `start_cores`) and goes through ECAM for its buses and the
  ports for others; without an MCFG (i440FX), or a window it cannot map (it warns), ports
  alone (`pci_config_qemu` on q35 with a root port, `pci_config_nomcfg_qemu` on `pc`).
- `src/entry.cpp`: `efi_main`, the boot order, the memory provider and heap, `finish()`,
  `rtc_seconds()` (GetTime through the runtime services the platform keeps mapped; linked
  only into an image that calls it: `rtc_footprint_absent`; `hello_web_qemu` reads it).
- `src/smp.cpp`: `start_cores`, linked only into an image that calls it.
- `../uefi-common/src/runtime.cpp` (shared with `aarch64-uefi`): `memcpy` and the other C
  functions, coroutine frame pools, `vtr_panic_handler`, `std::terminate`.
- `../uefi-common/src/trace.cpp` (shared with every no-OS platform): `print_trace()`, the
  calls that lead to it, also through an interrupt; and on this one the crash's trace that
  names the function that failed and its callers. `vtr_uefi_image` links it, unless the
  image says `SHORT_CRASH_TRACE` (decision 0257 items 12 and 15).
- `../uefi-common/src/frame_names.cpp` (shared with the 64-bit platforms):
  `vtr_frame_name`, which names each frame of a panic and of `print_trace()` from the
  image's function-name table (decision 0107 item 10), so the serial log needs no tool.
  `vtr_uefi_image` links it, and with it the table, unless the image says `NO_TRACE_NAMES`
  (`fault_demo`, whose `fault_demo_footprint_no_names` holds the table's absence). The
  table's bytes, read from the `.efi` (`.vtrn`): `hello_minimal` 17,281, `web_app_uefi`
  21,369, `hello_web` 61,938 (its source lines included).
- `../uefi-common/src/display.cpp` (shared with `aarch64-uefi`): `display()`, the
  firmware's framebuffer (decision 0108 item 28), and `vtr_display_efi_main`, the entry
  that finds it before ExitBootServices and then runs `efi_main`. An image opts in by
  linking `vtr::platform-display` (the linker's `-e` makes that entry the image's);
  without it `display()` is `not_linked`, and `--gc-sections` drops the rest
  (`display_footprint_absent`). The range is mapped write-combining (PAT entry 4,
  `hal/x86_64`'s `map_write_combining`) on the first call: make it on the boot core,
  before `start_cores`.
- `../uefi-common/demo/display_demo.cpp`: a text grid drawn on the display, echoed on the
  serial console for the harness's comparison (`display_*_qemu`).
- `../uefi-common/demo/memory_demo.cpp`: the system pages' growth and give-back, and the
  memory provider's regions (`memory_qemu`, `a64_memory_qemu`).
- `../uefi-common/demo/paging_demo.cpp`: the memory providers against the shared
  contracts, and `mapped_page_sizes` against the page tables (`paging_qemu`,
  `a64_paging_qemu`, `kernel_paging_*_qemu`).
- `../uefi-common/tests/out_of_memory_demo.cpp`: an image that takes all pages, or all
  buffers of a pool, and ends with what had none (`out_of_pages_qemu`,
  `out_of_buffers_qemu`).
- `../uefi-common/demo/gheap_demo.cpp`: the general heap under churn, and the page tables
  after it (`gheap_qemu`, `a64_gheap_qemu`, `kernel_gheap_*_qemu`).
- `../uefi-common/demo/page_tables.hpp`: the page-table walk both share.
- `demo/tick_demo.cpp`: timer ticks plus a self-IPI interrupt handoff (`tick_demo_qemu`).
- `demo/guides_demo.cpp`: the image examples of the usage guides of `acpi`, `cxxabi`,
  `x86_64` and `xhci` (what is plugged into the USB ports), booted (`guides_qemu`).
- `demo/guides_e1000_demo.cpp`: the PC example of `e1000`'s usage guide, booted with
  three emulated network cards (`guides_e1000_qemu`).
- `demo/guides_nvme_demo.cpp`: the PC example of `nvme`'s usage guide, booted on two
  emulated drives (`guides_nvme_qemu`).
- `demo/setup_demo.cpp`: the local APIC set up a second time, in the other mode
  (`setup_x2apic_qemu`) and refused (`setup_xapic_qemu`).
- `demo/guides_panic_demo.cpp`: the program of `unwind`'s usage guide, a trace and a crash
  named by function (`guides_panic_qemu`).
- `demo/hyperv_demo.cpp`, `demo/hyperv_smp_demo.cpp`: `hal/hyperv` in a guest under
  QEMU/KVM's `hv-*` properties; `hyperv.cmake` has their images and tests.
- `demo/cached_ram_demo.cpp`: every page of RAM in the firmware's map is write-back in the
  page tables, on every core, and from 3 to 4 GiB nothing else is; it prints how long a
  load takes in each 256 MiB (`cached_ram_qemu`, `cached_ram_edges_qemu`, and with
  `hal/hyperv`'s timer `hyperv_cached_ram_qemu`).
- `demo/hyperv_timer_demo.cpp`: when `hal/hyperv`'s idle source writes its timer, and what
  a write costs (`hyperv_timer_*_qemu`, and a real Hyper-V); `demo/timer_cases.hpp`, the
  cases it shares with `tick_demo`.
- `demo/hyperv_devices_demo.cpp`: the disks and the network adapter of a real Hyper-V
  host. No test runs it: QEMU has neither device.
- `demo/hyperv_display_demo.cpp`: the firmware's framebuffer drawn on and read back beside
  the VMBus (`hyperv_display_qemu`, and a real Hyper-V).
- `demo/msi_cores_demo.cpp`: a device's interrupt on each core, also with APIC ids over
  255 (`msi_cores_qemu`, `msi_far_cores_*qemu`).
- `demo/reset_demo.cpp`: `platform::reset()` (`reset_qemu`, `hyperv_reset_qemu`).
- `../uefi-common/demo/console_stall_demo.cpp`: a console that nobody reads
  (`console_stall_qemu`, and three other boards' tests).
- `demo/fault_demo.cpp`: exception reporting (`fault_demo_qemu`).
- `smoke/boot_smoke.cpp`: the phase 0 do-nothing image.

Images are built with `vtr_uefi_image()` and run with `vtr_qemu_test()`
(`cmake/vtr-native.cmake`, `tools/test-runner/qemu_run.py`). Only the `kvm-x86_64` preset
builds this directory; the host tests of its parts are in `hal/x86_64` and `hal/uefi`.

Example: `demo/tick_demo.cpp` (timers and an interrupt handoff on the executor, booted by
`tick_demo_qemu`); the M1 web app (`examples/web-app/uefi.cpp`) is the full composition.

### On Hyper-V

A Generation 2 virtual machine boots an image from a VHDX (decision 0204).
`tools/hyperv/hv_run.py` does it from WSL and prints the console; `hyperv_vhdx_qemu` boots
such a file on QEMU. By hand:

1. Make the disk from the ESP that the build leaves beside each image:
   `python3 tools/image-builder/mkvhdx.py IMAGE.img IMAGE.vhdx`. Copy it to a folder that
   Windows neither compresses nor encrypts. Give a VM only one disk made from one ESP.
2. Make the VM, turn Secure Boot off, and send COM1, the image's console, to a named pipe.
   In an elevated PowerShell:

   ```powershell
   New-VM -Name vtr -Generation 2 -MemoryStartupBytes 512MB -VHDPath C:\vtr\IMAGE.vhdx
   Set-VMFirmware -VMName vtr -EnableSecureBoot Off
   Set-VMComPort -VMName vtr -Number 1 -Path \\.\pipe\vtr
   ```

3. Open the pipe in a terminal that can (PuTTY: Serial, `\\.\pipe\vtr`), then
   `Start-VM vtr`.

With Secure Boot on, which is the default, the firmware refuses the image: it is not
signed.

Untrusted input: none (the firmware handoff is trusted; the tables and configuration space it leads to are parsed by `acpi` and `pci`, which are fuzzed)
Footprint gate: `m1_footprint_uefi`

## Ownership, interrupts, allocation

The platform owns the machine after `ExitBootServices`, through `hal/x86_64` (the CPU
tables, the x2APIC and its timer, the serial port, `map_mmio`; its README has the details)
and `hal/uefi` (the memory map, read into a pool buffer with 32 descriptors of room and
never replaced after a failed ExitBootServices; a failure or a malformed map is a panic).
Every conventional region above 1 MiB, up to `memory_regions_max` (32, the largest kept),
goes to `platform::memory()`, a `region_provider` whose allocations are whole 2 MiB chunks
(`VTR_ALLOC_PAGE_CHUNK_BYTES`), largest region first; nothing spans two regions. The
system pages (decision 0113) take chunks from it as they grow and give wholly free ones
back with one spare (`uefi-common/src/runtime.cpp` defines their source): there is no
boot-time carve to size. Anything smaller than a chunk that must be identity mapped and
contiguous (a DMA ring, a display's cells) comes from `alloc::pages_provider`. `memory()`
is not synchronized: once other cores run, only the system page heap calls it. Coroutine
frames given no allocator come from the default pool (decision 0040) over the system
pages; `default_frames()` reports that pool's counters on the running core (every
default-pool block, "fallbacks" being those too large for a bucket; the web app's `/stats`
reports the same pool as `frames.*`). Exhaustion panics. DMA is identity mapped and
assumed cache-coherent (true for x86-64 with virtio under QEMU; recorded for the hardware
phases). Exceptions print the vector and registers, then panic: the runtime's
`vtr_panic_handler` prints the message and `finish(1)` exits QEMU with status 35.

Once the CPU tables are loaded the image leaves the firmware's stack for its own
(`main_stack_bytes`, 256 KiB, with a guard page; `hal/x86_64`). The page permissions come
from the image's sections (`tools/image-builder/uefi.ld`: `__text_start`, `__rodata_start`, `__data_start`,
passed to `x86_64::setup_cpu`), and the firmware's runtime-services code stays executable
for ResetSystem, which `finish()` powers off with and `reset()` boots the image again with.
A panic before that code may execute prints its cause and halts.

## Not supported

More than 16 cores (`max_cores`, the toolchain's `VTR_MAX_CORES`; several cores are
decision 0037's `start_cores`, which starts the MADT's enabled processors; the
`kvm-x86_64-1core` preset builds with 1, a single-core profile with no allocator atomics
and no SMP tests), real hardware (phases 14 and 15; QEMU/KVM q35 with OVMF only), legacy
BIOS boot, Secure Boot, an IOMMU, a CPU without the x2APIC or the TSC-deadline timer (but
for an image that uses `hal/hyperv`'s timers), a TSC that is not invariant (a warning is
printed and time may drift), power management; of the display, mode setting (the
firmware's mode is kept) and a framebuffer the page tables cannot reach or whose tables
would not fit their pool (`unmappable`).

## Verification

- QEMU tests (`kvm-x86_64` preset): `boot_smoke_qemu`, `tick_demo_qemu` (timers, the idle
  source's timer left armed, the interrupt handoff, boot timing), `entropy_contract_qemu`
  (RDSEED/RDRAND through the entropy contract), `fault_demo_qemu` (exception reporting and
  exit status), `stack_overflow_qemu` (unbounded recursion ends in a diagnosed #DF and a
  failure exit, not a triple fault), `null_deref_qemu`, `write_text_qemu` and
  `exec_data_qemu` (each forbidden access ends in a diagnosed #PF), `memory_qemu` (the
  system pages grow by chunks and give wholly free ones back with one spare, a run above
  half a chunk comes from `memory()`, every region is used, the map came through a pool
  buffer; also `a64_memory_qemu` on aarch64-uefi), `paging_qemu` (`memory()` and the
  system pages pass the provider and paging contracts, and every chunk left is mapped by
  an entry of at least the largest of `mapped_page_sizes`), `gheap_qemu` (50,000 blocks of
  the general heap come and go undamaged, the memory maps stay as large, and all goes
  back), `gheap_single_core_footprint` (on kvm-x86_64-1core that heap has no atomic
  instruction), `mmio_qemu` (an MMIO range in a write-back GiB gets uncached pages, its
  neighbours stay cached; RAM among the devices below 4 GiB the other way round),
  `cached_ram_qemu` (`pc` with 3500 MiB and four cores: no page of RAM is uncached) and
  `cached_ram_edges_qemu` (3300 MiB, 16 cores, nine network cards: nor with many ranges),
  `display_1024x768_qemu` and `display_1280x800_qemu` (q35 VGA at two sizes: OVMF's GOP
  takes `xres`/`yres`; the framebuffer is write-combining and the screendump equals
  `tools/test-runner/screen_text.py`'s rendering pixel for pixel), `display_none_qemu` (no
  display device: no GOP, no error), `no_x2apic_qemu` and `no_tsc_deadline_qemu` (a CPU
  without either is refused by name), `no_x2apic_halts_qemu` (without the debug-exit port
  that refusal halts, printed once), `reset_qemu`, and `hal/hyperv`'s (`hyperv.cmake`),
  with `hyperv_vhdx_qemu` (an image converted by `mkvhdx.py` boots from a SCSI disk).
- Host tests of its parts: `exit_boot_test`, `memory_map_test` and `memory_map_fuzz`
  (`hal/uefi`), `tsc_math_test` and `x86_64_entropy_test` (`hal/x86_64`).
- The M1 acceptance test (`m1_uefi`) and the 24-hour soak run the web app on it.
- Mutations: `tests/mutations.json` (the page sizes the platform promises, when the
  firmware's code is called).

## Benchmarks

The clock arithmetic's numbers are in `hal/x86_64`'s README. The runtime's memory
functions, timed in the guest (`runtime_bench` image, run by `runtime_bench_qemu`; the
same machine under KVM, 2026-12-08, fastest of 5 rounds), against the versions they
replaced: rep movsb at every size, `std; rep movsb` backward, and a bytewise memcmp. ns
per call:

| Size | memcpy | was | memmove backward | was | memcmp (equal) | was |
|---|---|---|---|---|---|---|
| 8 B | 3.5 | 12.8 | 4.6 | 63.2 | 3.2 | 7.8 |
| 64 B | 5.3 | 12.8 | 6.4 | 83.3 | 7.5 | 47.7 |
| 256 B | 9.6 | 16.8 | 11.8 | 150.8 | 32.2 | 144.5 |
| 1500 B | 32.8 | 33.3 | 54.4 | 598.8 | 131.4 | 779.8 |
| 64 KiB | 2937 | 2940 | 2555 | 24008 | 5435 | 33974 |

The memcmp column was re-measured on 2026-12-09 (load average 2.3): the first run compared
buffers the copies before it had changed, so past the first size both versions stopped
at the first difference (64 KiB in 338 ns). The benchmark now refills them before each
size.

Small sizes, and `memset`, on the Ryzen 9 5950X under KVM in WSL2 (2026-12-28, load 1.0,
fastest of 5 rounds). ns per call with the buffers on a cache line; in brackets one byte
past it, where that differs by over 5%:

| Size | memcpy | memcmp (equal) | memset |
|---|---|---|---|
| 0 B | 1.9 | 1.4 | 4.7 |
| 1 B | 2.1 | 1.4 | 4.9 |
| 4 B | 2.3 | 2.1 | 5.3 |
| 8 B | 1.7 | 1.2 | 6.3 |
| 16 B | 1.9 | 1.4 | 8.0 |
| 32 B | 2.3 | 1.9 | 11.6 |
| 64 B | 2.5 | 2.7 | 18.2 |
| 128 B | 3.1 (4.2) | 4.7 | 13.8 (23.4) |
| 256 B | 4.4 (7.0) | 9.7 (9.2) | 14.6 (24.4) |
| 512 B | 11.0 (12.6) | 19.7 | 16.3 (26.2) |
| 1 KiB | 14.4 (16.3) | 44.6 | 19.8 (29.6) |
| 4 KiB | 34.8 (37.1) | 164.7 | 40.0 (49.8) |

`memset` is `rep stosb` at every size, which costs 5 ns before its first byte. A request
to hello_web makes one to six small ones, so it has no path of its own for them.

rep movsb has a fixed start-up cost (about 13 ns), so copies under 512 bytes go a word at a
time; backward rep movsb is microcoded and an order of magnitude slower than a word loop.
