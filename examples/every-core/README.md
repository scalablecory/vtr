# every-core

A program on all processor cores of a PC that has nothing else on it, with
`net::run_on_every_core` of
[`net-config`](../../libraries/net/net-config/README.md). To the network the PC is one
machine, with one network card, one address and one port, and each core answers there.

## See it run

```sh
tools/check.py build -p kvm-x86_64 every_core_uefi
python3 examples/every-core/tests/every_core_qemu_test.py build/kvm-x86_64/vtr/every-core/every_core_uefi.img
```

This boots it in QEMU with four processors and asks it 200 times which core it has
reached.

## Files

- `CMakeLists.txt`: the image, with the board of `examples/fridge/pc_board.hpp`.
- `tests/every_core_image.cpp`: the program.
- `tests/every_core_qemu_test.py`: the test.

## Verification

- `every_core_qemu` (`kvm-x86_64`, `qemu-aarch64`), with four processors: `net::network`'s
  contract, ten cases, on each core and on all at the same time; then 200 visitors at one
  port, of whom each core has some; then one who ends the program, and a second program on
  the same cores. All is in a network namespace of its own; nothing leaves the machine.
- `every_core_of_one_qemu`: the same image on a PC with one processor.
- Its simulated twin is `net_every_core_test`, in `libraries/net/net-config`.

## Limits

- The first Intel e1000e card on the PCI bus, and one queue of it: core 0 takes the frames
  from it and hands them to the others.
