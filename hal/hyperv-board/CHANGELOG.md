# Changelog: hyperv-board

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `network_adapter::has_room(frames)`, its `kept_adapter`'s: a server over QUIC makes no
  datagram for which the adapter has no place.
Usage guide unchanged: the network asks, and a program does not.
- The simulated boards' sleep ends at once when an interrupt has come since the last poll,
  as the real ones' does.
Usage guide unchanged: a program sees no difference.
- The host interrupts each processor for the network's frames only while it sleeps, on
  both boards and on the simulated ones.
Usage guide unchanged: a program sees no difference.
- `platform::multicore<hv::board>` is made of `hv::lanes_board`: each processor sends and
  receives its own connections on a channel of its own (decision 0292), as far as the host
  gives them. It prints which has which, and with `tell_shares()` how many frames each
  had, and how many datagrams to groups came on further channels.
  `hv::testing::lanes_board` is the same on the simulated host. `hv::board` itself has one
  channel, as before. When the adapter has waited 5 s for a processor whose program
  computes, the board says for which.
Usage guide unchanged: its clipboard is a program for one processor.
- `network_adapter` passes on `tx_places()` and `tx_in_flight()` of its `kept_adapter`.
Usage guide unchanged: the network asks, and a program does not.
- `platform::multicore<hv::board>` runs a program on every processor of the machine
  (`net::run_on_every_core`, decision 0289): `other_core.hpp` has what each further one
  sleeps on, and `board::clock()` the clock that all read.
Usage guide unchanged: its clipboard is a program for one processor.
- `network_adapter::crypto_features`: what the processor has for AES-GCM, which
  `net::machine` passes on.
Usage guide unchanged: a library that has TLS asks, and a program does not.
- `board::off()`: "Shut Down" in Hyper-V Manager as a token, so that a device's program
  ends and gives its address back. `wants_restart()` says whether the host wants the
  machine to start again. `hv::testing::board` has both.
- The board prints why there is no network adapter, with the place in Hyper-V Manager that
  cures it, once for each cause, and that there is one again.
- Fixed: a board whose machine could not join the bus again for lack of memory for a
  coroutine hung at its end.
- Known hazard (README): `off()` and `shutdown_requested` at once.
- The guide's clipboard is visited by two neighbors of the office, with `neighbor::ask`
  of `net-config-testing`, in place of a class of the example's own.

- Experimental: `hv::board`, a virtual machine on Hyper-V as `net::machine` takes it, and
  `hv::testing::board`, the same on a simulated host in a simulated office (decision
  0269). The usage guide has a clipboard for a network, which `examples/clipboard` boots.
- A board that ends while a coroutine still waits for the machine panics with a sentence
  that names the way out, `exec::when_any`, in place of a bare assertion.
- Known hazards (README): A `static` board never leaves the bus. A host that falls silent
  is no failure of the program's. Between two networks the machine may be off the bus.
