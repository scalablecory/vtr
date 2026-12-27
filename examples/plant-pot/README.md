# plant-pot

A plant pot that says in the network whether it is thirsty, and that can be watered from
there, on a PC that has nothing else on it: it boots from UEFI and has an Intel network
card. The program is the one of
[`desk-board`'s guide](../../hal/linux/desk-board/USAGE.md), which runs it on a desk
first. Between the two, the line with the board changes.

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

## Files

- `CMakeLists.txt`: the image, from
  `hal/linux/desk-board/examples/plant_pot_image.cpp` and the board of
  `examples/fridge/pc_board.hpp`.
- `tests/plant_pot_qemu_test.py`: the test.

## Verification

- `plant_pot_qemu` (`kvm-x86_64`, `qemu-aarch64`): what "See it run" shows, in a network
  namespace of its own; nothing leaves the machine.
- Its simulated twin is `plant_pot_hour`, in `hal/linux/desk-board` with the program: the
  same pot in an office whose DHCP server is off for an hour.

## Limits

- The moisture is made up, and the pump is a number.
- Everybody in the network can water it: there is no password.
- The first Intel e1000e card on the PCI bus, and no other kind.
