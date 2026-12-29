# Changelog: ntp-keeper

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `ntp::ask` (decision 0261, F): how wrong this computer's clock is, by a time server's
  name or address, on any `net::network`; and `answer::at`, which keeps the time from one
  answer for a device without a clock. `ask_error` says why there is none.
- On a network that says why it cannot look names up (`dns::over_tls`), `ntp::ask` throws
  that in the place of `names_silent` and `names_failed`.
Usage guide unchanged: `dns-over-tls`' guide shows it.
- The computer's own clock is read in nanoseconds where the network has them, and the time
  that the look at it took is in `error`.
- `ask_error::only_ipv6`: the server has IPv6 addresses alone, and this machine has no
  IPv6. It is told at once, not after `within`.
- `ask_error::held_back`: this computer refuses to send the question, as its own firewall
  makes it do. It is told after a second. A system without room to send ends in
  `no_memory`.
- A usage guide, `USAGE.md`, and its examples.
- Hazards named: "One server is believed", "Nothing proves who answered", "The clock of a
  computer that sleeps stands still", "Who asks too often is refused", "A server whose
  clock is set in the moment of its answer", "Some servers spread a leap second".
