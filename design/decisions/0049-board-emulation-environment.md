# 0049: QEMU from source, the board test harness and the device-tree compiler

- Status: auto-accepted (decided under the owner's delegation for phase 13b, 2026-12-11)
- Date: 2026-12-11
- Phase: 13b
- Governs: `.github/workflows/scheduled.yml`, `platforms/aarch64-kernel/`,
  `tools/ci/setup-github.sh`, `tools/image-builder/dts2dtb.py`, `tools/kernel_vm.py`,
  `tools/mutate/proven.py`, `tools/qemu/build-qemu.sh`, `tools/test-runner/`,
  `tools/test-runner/qemu_run.py`, `tools/tests/test_qemu_binary.py`

## Context
Phase 13b stands up boards on QEMU before hardware (the owner's direction, 2026-12-09).
The development machine's QEMU is Ubuntu's 8.2.2: it has raspi3b and xlnx-zcu102 but no
raspi4b (added in 9.0), and installing a newer QEMU system-wide needs the owner. QEMU makes
a device tree only for virt; raspi3b, raspi4b and xlnx-zcu102 take one with `-dtb`. The
machine has no `dtc` either, and the Linux and Raspberry Pi trees are GPL sources the
project does not copy.

## Alternatives
- **Ubuntu's QEMU 8.2**: no raspi4b; the phase's Pi 4 items could not be emulated.
- **A distribution backport or a PPA**: a system install (the owner's call), and not
  reproducible on CI from a pinned version.
- **QEMU built from the release tarball into `~/.local/opt/qemu-<ver>`** (the rule for
  user-directory toolchains): pinned, verified, no root.
- Trees: Linux's or the Pi's `.dts` with `dtc` (third-party sources and a tool not
  installed); QEMU's `-machine dumpdtb` (only virt makes one); **our own `.dts` written
  from the bindings and QEMU's models, compiled by a small in-tree compiler**.

## Decision
- QEMU 11.1.4 built from `download.qemu.org/qemu-11.1.4.tar.xz` (sha256
  `2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458`, its GPG signature
  checked against Michael Roth's key CEAC C9E1 5534 EBAB B82D 3FA0 3353 C9CE F108 B584),
  configured with `--target-list=aarch64-softmmu,arm-softmmu,x86_64-softmmu,riscv32-softmmu
  --disable-docs --enable-slirp`. Under the shared machine's load (25 to 90) the whole
  build would have taken hours, so only `qemu-system-aarch64` was built and copied to
  `~/.local/opt/qemu-11.1.4/bin`; the other targets and `make install` are open. The
  machine has pixman's library but not its headers, which the machines that need pixman
  (xlnx-zcu102 among them) require. Amended 2026-12-11 (phase 13b): the headers come
  from Ubuntu's `libpixman-1-dev` 0.42.2-1build1, fetched with `apt-get download` (its
  sha256 `e2e8dca7...dc94e8` matches the signed archive index) and unpacked into
  `~/.local/opt/pixman-0.42.2-dev` with a `pixman-1.pc` there; `configure` runs with
  `--enable-pixman` and a `pkg-config` wrapper on PATH that adds that directory. The
  binary links the system's `libpixman-1.so.0` (the same 0.42.2). No root was needed.
  `qemu_run.py` now runs xlnx-zcu102 on QEMU 11.1.4 too. CI installs the same way. `tools/test-runner/qemu_run.py` uses it for the kernel-image profile
  (`--arch aarch64-kernel`) and the system QEMU for the older profiles unless
  `VTR_QEMU_PREFIX` names another (moving them is a separate change, re-baselining their
  timings).
- The board harness: `qemu_run.py --arch aarch64-kernel --machine
  raspi3b|raspi4b|virt|xlnx-zcu102 [--dtb D] [--serial N] [--no-semihosting]` boots a
  kernel image with `-kernel`, the tree with `-dtb`, `-no-reboot`, semihosting for the
  exit status (33 pass, 35 fail), and the serial port named by `--serial` on stdio (1 is
  the Pi's mini UART). `vtr_qemu_test` passes it on the `qemu-aarch64-kernel` preset.
- `platforms/aarch64-kernel/dts/{raspi3b,raspi4b,zcu102}.dts`, written from the
  devicetree bindings and QEMU's models (`hw/arm/raspi*.c`, `bcm2836.c`, `bcm2838.c`,
  `xlnx-zynqmp.c`), compiled at build time by `tools/image-builder/dts2dtb.py` (the dts
  subset they use: labels, phandle references, cells with expressions, strings, bytes,
  `/memreserve/`). Their compiled forms are the devicetree fuzz seeds.

## Consequences
- QEMU 11's raspi4b models the BCM2711 without PCIe, GENET, RNG200 or thermal (QEMU
  removes those nodes from a tree it is given); the Pi 4 items that need them wait for
  hardware or a register model.
- QEMU's raspi watchdog resets at once (no countdown): the watchdog timeout is checked
  against the register model only.
- Our trees describe what QEMU models, not every node of the real boards; the board
  validation image's results on hardware (phase 15) are what would show a difference.
- Revisit when Ubuntu ships QEMU 9 or later, or when CI moves to a container image.

## Evidence
- `qemu-system-aarch64 --version`: 8.2.2; `-machine help` has no raspi4b (2026-12-11).
- QEMU 11.1.4 source: `hw/arm/raspi4b.c` (`raspi4_modify_dtb`), `hw/arm/boot.c` (the
  -kernel load at 0x80000 with the tree address in x0, EL2 entry when EL2 exists).
