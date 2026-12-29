# Phase 13j: the detail of its long items

Moved word for word from [the plan](../phase-13j-exceptions.md).

## The drivers' own examples and benchmarks call receive and try_transmit without a catch (a model's failure would panic them; none injects one)

The drivers' own examples and benchmarks call `receive` and
`try_transmit` without a catch (a model's failure would panic
them; none injects one): `hal/cadence` (`gem_bench`), `hal/e1000`
(`e1000_bench`), `hal/lan95xx` (`lan95xx_bench`), `hal/virtio`
(`virtio_first`, `virtio_bench`), `hal/xhci` (`xhci_stick`).
An example shows the catch the README's Errors asks for; the
examples of the guides of `cadence`, `dwc2`, `e1000` and
`lan95xx` do.
- `platforms/aarch64-kernel/demo/gem_demo.cpp`,
  `usb_demo.cpp`, `xhci_demo.cpp`: catch `vtr::failure` around
  each `receive` and `try_transmit`, print the kind and code, and
  end the demo as failed (the QEMU test's expected line missing),
  as a returned code does today.
- `examples/web-app/sim/host.hpp` (`try_transmit` of the simulated
  host's port) and `examples/web-app/sim/peers.cpp` (a peer's
  `try_transmit` and its receive loop): a send's failure is a
  dropped frame, counted; the receive loop ends on
  `state_conflict` (`closed`) and counts and suspends before it
  retries any other failure.
- `examples/multiqueue-http/sim.cpp` (`distribute`: the NIC's
  receive and each guest feed's `try_transmit`): a failed feed
  drops the frame; a failed receive ends the distributor, as a
  code does today.
- `tests/interoperability/tcp_differential.cpp` (`capture`'s
  receive, `native_target::send`'s `try_transmit`): end the
  capture on a thrown failure and record it, so the comparison
  fails with the kind instead of a panic; a refused send is a
  dropped frame.
