# plant-pot

A plant pot that says in the network whether it is thirsty, and that can be watered from
there, on a PC that has nothing else on it: it boots from UEFI and has an Intel network
card. The program is the one of
[`desk-board`'s guide](../../hal/linux/desk-board/USAGE.md), which runs it on a desk
first. Between the two, the line with the board changes. A second image is the same pot as
a virtual machine of Hyper-V.

## See it run

```sh
tools/check.py build -p kvm-x86_64 plant_pot_uefi
python3 examples/plant-pot/tests/plant_pot_qemu_test.py build/kvm-x86_64/vtr/plant-pot/plant_pot_uefi.img
```

This boots it in QEMU, asks it, waters it and asks it again. Among what it prints then:

```
pot.local waits for a network
serving on http://10.0.2.15:80/
serving on http://pot.local/
```

For Hyper-V, build `plant_pot_hyperv_uefi`, and go on as in
[`examples/clipboard`](../clipboard/README.md) with its disk and its virtual machine.

## Files

- `CMakeLists.txt`: the images, from
  `hal/linux/desk-board/examples/plant_pot_image.cpp` with the board of
  `examples/fridge/pc_board.hpp`, and from `plant_pot_hyperv.cpp` beside it.
- `tests/plant_pot_qemu_test.py`: the test.

## Verification

- `plant_pot_qemu` (`kvm-x86_64`, `qemu-aarch64`): what "See it run" shows, in a network
  namespace of its own; nothing leaves the machine.
- `plant_pot_other_card_qemu` (`kvm-x86_64`): on a PC with another network card it prints
  which one it needs and which one is there, and ends with 1.
- `plant_pot_hyperv_qemu` (`kvm-x86_64`): the image for Hyper-V on QEMU's Hyper-V bus,
  which has no network adapter: it says so, with the cure, and waits.
- Its simulated twin is `plant_pot_hour`, in `hal/linux/desk-board` with the program: the
  same pot in an office whose DHCP server is off for an hour.

## Limits

- The moisture is made up, and the pump is a number.
- Everybody in the network can water it: there is no password.
- On a PC, the first Intel e1000e card on the PCI bus, and no other kind.
- The image for Hyper-V ran on a real one on 2026-12-27 and was watered from Windows.
  "Shut Down" was not tried there.
