# every-core

A ferry's ticket shop on all processor cores of a PC that has nothing else on it: it sells
each of the 40 seats once, whichever core is asked, over HTTP and HTTPS. It is
`web::serve` of [`web-server`](../../libraries/net/web-server/README.md) in
`net::run_on_every_core` of [`net-config`](../../libraries/net/net-config/README.md). To
the network the PC is one machine, `ferry.local`, with one network card, one address and
one certificate.

## See it run

```sh
tools/check.py build -p kvm-x86_64 ferry_uefi
python3 examples/every-core/tests/ferry_qemu_test.py build/kvm-x86_64/vtr/every-core/ferry_uefi.img
```

This boots it in QEMU with four processors, asks it which core has answered, and buys all
seats.

`ferry_hyperv_uefi` is the same shop for a virtual machine of generation 2 on Hyper-V,
x86-64 only, until "Shut Down" in Hyper-V Manager. Its last line on the serial port says
how many frames each processor's channel had.

## Files

- `CMakeLists.txt`: the images, with the board of `examples/fridge/pc_board.hpp`.
- `ferry.hpp`: the shop, for any computer. `ferry_image.cpp`: its main on a PC;
  `ferry_hyperv_image.cpp`: on Hyper-V.
- `tests/ferry_qemu_test.py`: the shop's test.
- `tests/every_core_image.cpp`, `tests/every_core_qemu_test.py`: a program that checks the
  network of each core from within, and its test.
- `tests/hyperv_cores_image.cpp`: how the processors sleep, and wake one another, on
  Hyper-V.

## Verification

All on `kvm-x86_64` and `qemu-aarch64`, in a network namespace of each test's own; nothing
leaves the machine.

- `ferry_qemu`, with four processors: over HTTP and over HTTPS 100 visitors, of whom each
  core has some; a connection stays on its core; one certificate; 80 buyers for 40 seats;
  each line on the console once.
- `every_core_qemu`, with four processors: `net::network`'s contract, 11 cases, on each
  core and on all at the same time; then 200 visitors at one port, of whom each core has
  some; then one who ends the program, and a second program on the same cores.
- `every_core_of_one_qemu`: the same image on a PC with one processor.
- `every_core_hyperv_qemu` and `every_core_hyperv_old_apic_qemu`, `kvm-x86_64` only: 80
  sleeps on each processor's own timer of the host, none too short or too long, and an end
  from another processor, for two programs one after the other. QEMU has no network
  adapter of Hyper-V's, so there the network is tested on the simulated host
  (`hyperv_board_cores_test` in `hal/hyperv-board`).
- `ferry_hyperv_uefi` on a real Hyper-V, by hand, 2026-12-29, asked by Windows' curl with
  a new connection for each visitor. With 4 processors 200 visitors over HTTP came to the
  cores as 46, 46, 57 and 51, and over HTTPS as 60, 44, 51 and 45; 50 requests of one
  connection stayed on one core; 60 buyers got 40 different seats and 20 times "409". With
  8 processors each core had 18 to 34 of 200 over HTTP and 14 to 32 over HTTPS. Not tried
  there: "Shut Down", a flood, thousands of connections.
- Their simulated twins are `web_server_machine_cores_test` in `libraries/net/web-server`
  and `net_every_core_test` in `libraries/net/net-config`.

## Limits

- The first Intel e1000e card on the PCI bus, and one queue of it: core 0 takes the frames
  from it and hands them to the others.
- That card's board does not say what the processor has for encryption, so HTTPS is slow,
  and a line on the console says so.
