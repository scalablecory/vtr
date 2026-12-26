# fridge

A fridge that sends its temperature to `http://lab.example/fridges/3` every ten seconds,
and shows what became of it. The work, `report` in `fridge.hpp`, is written once. It runs

- on Linux and Windows, on the system's network: `linux.cpp`, the program `fridge`;
- on a PC with nothing but this program on it, which boots from UEFI and has an Intel
  network card: `image.cpp`, the image `fridge_uefi`, for x86-64 and AArch64, with the
  network `net::machine` of [`net-config`](../../libraries/net/net-config/README.md);
- on networks that a test makes up: `tests/fridge_test.cpp`, where ten seconds take no
  time.

## See it run

```sh
tools/check.py build -p kvm-x86_64 fridge_uefi
python3 examples/fridge/tests/fridge_qemu_test.py build/kvm-x86_64/vtr/fridge/fridge_uefi.img
```

This boots it in QEMU, gives it a name server and a web server, pulls its network cable
out twice and then stops the web server. What the fridge shows meanwhile:

```
sent
sent
this machine has no link: no cable is plugged in, or its other end is off
sent
nobody answers there
```

The cable was out for two seconds after the first `sent`: that is not worth a word.

## Files

- `fridge.hpp`: the fridge and its report.
- `linux.cpp`, `image.cpp`: one `main` for each place.
- `pc_board.hpp`: what a PC has below its network, put together by hand: the clock, the
  executor on the processor's interrupts, random numbers, the PCI bus with the card, and
  the serial line for messages.
- `tests/network_contract.cpp`: an image that checks `net::network`'s contract on
  `net::machine` with this board.
- `tests/cost.hpp`, `tests/cost_machine.cpp`, `tests/cost_by_hand.cpp`: two images that
  print the memory of a report, with `net::machine` and without it.

## Verification

- `fridge_test` (2 cases): the report on a made-up network, with a server that takes it,
  one that answers 503 and none; and on `net::machine` in an office
  ([`net-config-testing`](../../libraries/net/net-config-testing/README.md)), by name and
  without its cable.
- `fridge_qemu`, `fridge_cable_qemu` and `fridge_server_qemu` (`kvm-x86_64`,
  `qemu-aarch64`): what "See it run" shows, a part each, in a network namespace of its
  own; nothing leaves the machine.
- `fridge_cost_qemu` and `fridge_cost_by_hand_qemu` (the same presets): a report takes at
  most 240 pages of 4 KiB with all that the network holds, on `net::machine` and on its
  parts put together by hand.
- `fridge_network_contract_qemu` (the same presets): the ten cases of the contract in an
  image, and that it gives its address back.

## Limits

- The thermometer is made up.
- The first Intel e1000e card on the PCI bus, and no other kind.
- Plain HTTP: `https://` needs a list of authorities in the image and a clock that is
  right.
