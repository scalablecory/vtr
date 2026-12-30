# test-runner

Boots images under QEMU and checks what they print; checks instruction order in a linked
image. The CMake side (`vtr_qemu_test`, which calls `qemu_run.py`) is in
[cmake/README.md](../../cmake/README.md); a ctest test runs through
`tools/check.py test -p PRESET NAME`, which is how to run one.

## `qemu_run.py`

```sh
tools/test-runner/qemu_run.py --image IMG [--arch A] [--expect RE ...] [--timeout S] [flags]
```

It copies the image (and the firmware's variable store) into a temporary directory,
starts QEMU with the console on its output, prints each line with a timestamp, and
passes when the guest exits with the expected status, every `--expect` matched and no
`--forbid` did.

**Exit protocol.** On x86-64 the guest writes a byte `v` to the `isa-debug-exit` port
`0xf4` and QEMU exits with `(v << 1) | 1`: `0x10` is success (status 33), `0x11` failure
(35). Every other target exits through semihosting with the same statuses. Anything
else, or a timeout, fails the run.

| `--arch` | Machine | Image | Firmware |
|---|---|---|---|
| `x86_64` (default) | `q35` (or `--machine pc`), KVM with `--cpu host` (the default), TCG with `--cpu max` | the ESP `.img` | OVMF |
| `aarch64` | `virt` (GICv2, no ACPI), TCG | the ESP `.img` | AAVMF |
| `aarch64-kernel` | `--machine raspi3b` (default), `raspi4b`, `virt`, `xlnx-zcu102`, and the `-el2` forms of the last two | the arm64 `.img`, loaded with `-kernel` | none; the tree from `--dtb` |
| `cortex-m` | `mps2-an505` | the `.elf` | none |
| `riscv32` | `--machine virt` (default) or `sifive_u` (two harts, of which the second runs), with the RP2350's Hazard3 ISA, `-bios none` | the `.elf` | none |

The kernel-image machines run on the QEMU in `~/.local/opt/qemu-11.1.4` (the system
QEMU has no `raspi4b`; `design/toolchains.md`), or the one under `VTR_QEMU_PREFIX`; the other
architectures use the system QEMU on `PATH`.

| Flag | Meaning |
|---|---|
| `--expect RE` | a regex the output must contain (repeatable) |
| `--forbid RE` | a regex the output must not match; `^` and `$` match at each line (repeatable) |
| `--at-most RE=N` | the number that the one group of `RE` matches is at most `N`; no match fails (repeatable) |
| `--icount` | `cortex-m`, `riscv32`: the guest's clock moves on by 1 ns for each instruction, so the times that it prints are instructions, the same in every run |
| `--expect-status N` | the exit status that passes (33); `35` for an image expected to stop on an error |
| `--timeout S` | seconds before the guest is killed (60); `vtr_qemu_test` passes its own less 5 s |
| `--netdev SPEC` | a QEMU `-netdev` with id `n0`: virtio-net on x86-64 and `aarch64`, the board's NIC on a kernel image, or the backend of a `--device` |
| `--queues N` | virtio-net queue pairs (the `--netdev` needs `queues=N` too) |
| `--smp N` | virtual CPUs (`virt` only on a kernel image: the boards' counts are fixed) |
| `--memory MIB` | x86-64 and `aarch64`: how much memory the machine has (256); `pc` puts up to 3.5 GiB below 4 GiB, `q35` 2 |
| `--far-cores named`, `unnamed` | x86-64 with `--cpu host`: core N of `--smp` has the APIC id 257 * N; an MSI can name those over 255 (KVM's extended destination ids) or cannot |
| `--machine M` | `q35` or `pc` on x86-64; the board for `aarch64-kernel` and `riscv32` |
| `--dtb FILE` | the device tree for a kernel image (`VTR_DTB_<name>` in CMake) |
| `--serial N` | which serial port is the console on a kernel image (raspi: 1 is the mini UART) |
| `--device D`, `--blockdev B` | an extra QEMU `-device` or `-blockdev` (repeatable) |
| `--more-netdev N` | an extra QEMU `-netdev` (repeatable) for a `--device` to name, without the virtio card that `--netdev` brings |
| `--drive D` | an extra QEMU `-drive` (repeatable); `{tmp}` in it, as in `--input`, is the run's own directory |
| `--blank-disk MIB`, `--disk-text OFFSET=TEXT` | a sparse image of zeros at `{tmp}/disk.img` for a `--drive`, with TEXT at byte OFFSET (repeatable) |
| `--disk-holds OFFSET=TEXT`, `--disk-unchanged` | after the run that image must have TEXT at byte OFFSET (repeatable), or be as it was in every byte (it is read whole) |
| `--sd-pattern MIB` | a kernel image's SD card of MIB MiB (a power of two), a pattern per block |
| `--flash-check MIB` | `sifive_u`'s NOR flash, full of old data; after the run its file must hold what `nor_flash.py` says the guest writes |
| `--input TEXT`, `--input-after RE` | text typed into the console (backslash escapes), once the output matches RE |
| `--pause-after RE`, `--pause-seconds S` | stop reading the console for S seconds (3) after each line that matches: its pipe fills, and the serial port takes nothing more |
| `--monitor` | the QEMU monitor multiplexed on the console (`\x01c` switches) |
| `--screendump-after RE`, `--pixel X,Y,RRGGBB` | save the display once RE matches, then check pixels |
| `--screen-text` | with `--screendump-after`: the whole screendump must equal `screen_text.py`'s rendering of the serial log's `screen:` lines (a text_grid screen) |
| `--save-screen PNG` | with `--screendump-after`: keep the screendump as a PNG; `$VTR_SAVE_SCREEN_DIR` keeps every one, named for the image and its devices |
| `--no-vga` | x86-64 with no display device (`-vga none`) |
| `--vhdx` | x86-64: boot from a SCSI disk that is the image converted by `tools/image-builder/mkvhdx.py` (decision 0204), after `qemu-img` has checked it |
| `--no-semihosting` | the guest ends the run by reset or power-off |
| `--halts` | `riscv32` without semihosting: pass when every `--expect` appears and the output then stops |
| `--serve` | serve mode (`tools/run.py`): no timeout, no expected status and no checks; prints the first `--forward`'s URL once GET / answers there with any status, and runs until the guest stops (0 if with status 33) or Ctrl-C (0). QEMU runs in its own process group, so Ctrl-C reaches only `qemu_run.py`, which kills it; it gets SIGTERM if `qemu_run.py` dies first |
| `--forward HOST:GUEST` | QEMU's user-mode network (slirp) as `n0`, host loopback TCP port HOST forwarded to guest port GUEST (repeatable; not with `--netdev`). Slirp's DHCP server leases the guest 10.0.2.15; mDNS does not cross it |

`screen_text.py --console [--status REGEX]` checks a host's event log
(`text_grid::log_sink`) instead of `screen:` lines: the console's SGR-coloured log lines
are the replay, and the status line is read back from the screendump and matched
(`hello_web_qemu` calls its `check` this way). `screen_text.py --zones LANES:WEIGHTS`
reads a zoned display (`canvas::zoned_sink`) back by the distances in
`canvas/zoned_layout.hpp`: the status bar's text and its counts (`read_status`,
`read_counts`: "N in flight   X% busy   M served"), each lane's bars and each zone's rows.

**As a module.** The Python drivers of the network tests (`examples/web-app/tests/m1_test.py`,
`interop_test.py`, the multiqueue and storage tests, `tools/netns/m1_lab.py`) import it:
`Guest(image, netdev, ...)` starts a guest and collects its output (`wait_for(regex,
timeout)`, `wait_exit(timeout)`, `kill()`); `qemu_command(...)` and
`qemu_command_kernel(...)` build the command line; `sd_pattern_image` makes an SD card;
`SUCCESS` is 33; `output_file()` is a temporary file for a child's output that the test
reads (`seek(0)`, `read()`) while the child still writes it: opened `O_APPEND`, since
the child shares its offset and a write after the test's seek would otherwise land at
offset 0, and read by position (`pread`), since a write between the seek and the read
moves that shared offset to the end (tests: `tools/tests/test_output_file.py`;
mutations: `tools/tests/output_file_mutations.json`). A new driver builds its QEMU
command through these, not by hand;
`m1_test.py` and `interop_test.py` still write the x86-64 line themselves.

## `insn_order.py`

```sh
tools/test-runner/insn_order.py IMAGE --function SUBSTR --first RE --then RE
```

Passes when the one function whose demangled name contains SUBSTR has an instruction
matching `--first`, then one matching `--then` after it, and no `--then` before the first
`--first` (`llvm-objdump-20`). For an ordering no emulator run can show: QEMU takes
interrupts only between translation blocks, so a window inside one block is reachable on
hardware and never under QEMU. Used by `platforms/riscv32-virt` for its idle wait.
