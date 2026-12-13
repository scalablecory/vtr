# aarch64 tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/aarch64/tests/mutations.json`).

## aarch64_crypto_features_test

The ID register field mapping on any host; on `linux-aarch64` (qemu-user) the register
read against `getauxval(AT_HWCAP)`, selecting the ARMv8 AES path.

## aarch64_drivers_test

Page-table mapping, block splitting, permissions and lookup, and the window map:
`map_window` with its guards, a refused overlap and a window onto a target that is not
block aligned. The GIC's per-CPU interface and routing, and the PL011, are tested in
`hal/arm`'s `arm_test`.

## Boots through platforms/aarch64-kernel

`qemu-aarch64-kernel` preset: all four cores on raspi3b and raspi4b (spin table, entered
at EL2), virt (PSCI by HVC) and xlnx-zcu102 (PSCI by SMC): `kernel_smp_*_qemu`,
`kernel_doorbell_*_qemu` (SGI 0 on the GIC machines, the BCM2836 mailbox on raspi3b) and
`kernel_coherence_*_qemu` (an atomic counter, a spinlock-protected counter and 300
barrier rounds over shared and per-core lines on all four cores, no mismatch). With EL2
(`virtualization=on`), PSCI starting the cores at EL2: `kernel_smp_virt_el2_qemu`,
`kernel_smp_zcu102_el2_qemu`.

## Boots through platforms/aarch64-uefi

`qemu-aarch64` preset (TCG): `a64_boot_smoke_qemu`, `a64_tick_demo_qemu` (timer
interrupts, GIC-raised lines handed to a task, entropy), the five fault images
(`a64_null_deref_qemu`, `a64_write_text_qemu`, `a64_exec_data_qemu`,
`a64_stack_overflow_qemu`, `a64_undefined_qemu`), and the M1 tests `m1_uefi`,
`m1_uefi_shipped`, `m1_uefi_idle`, `interop_uefi` (virtio-net MSI-X through v2m).

Several cores (TCG, one host thread per vCPU): `a64_smp_qemu`, `a64_smp_overflow_qemu`
(core 1's guard page in the window), `mq_echo_uefi`.

Known flakes, under TCG on a loaded host (not the image): `a64_dma_qemu` timed out once
at 175 s (passed in 25 reruns), and `a64_stack_overflow_qemu` hung once in the firmware
before the image printed anything (passed alone). A rerun that passes is the expected
outcome. If a hang shows image output first, it is a bug.

## Mutations not in mutations.json

- "No guard page in the window": the prose does not say which line was changed. The
  guards are the unmapped pages `smp.cpp` leaves around each core's stacks
  (`main_offset`, `exception_offset`) and `map_window`'s refusal of mapped pages; the
  host check is `CHECK(!m.lookup(window).has_value())` in "a window maps elsewhere".
  Not reconstructed, to avoid recording a mutation nobody ran.
