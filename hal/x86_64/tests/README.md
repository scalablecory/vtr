# x86_64 tests

The evidence behind the Verification summary in `../README.md`, which lists the tests.
The mutations are in `mutations.json`
(`tools/mutate.py --spec hal/x86_64/tests/mutations.json`); the one there runs
`smp_qemu` on the `kvm-x86_64` preset through `cmd`.

## Mutations not in mutations.json

- "Every pair's MSI-X entry aimed at one core", killed by `mq_echo_uefi`: the prose does
  not say which line was changed. Each core sets its pair's entry from its own
  `msi_for_line` (`hal/x86_64/src/machine.cpp`, the core block's `msi_address`) in
  `examples/multiqueue-echo/uefi.cpp`; the mutation that aims them all at the boot core
  needs a reference to the boot core's block, which is not reconstructed here.
