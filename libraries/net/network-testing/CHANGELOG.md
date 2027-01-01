# Changelog: network-testing

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The made-up UDP sockets have `never_fragment()` (`io::whole_datagram_socket`): this
  network cuts nothing into fragments.
Usage guide unchanged: a server's library asks, and a test does not.
- `made_up_network` and `made_up_cores` have `hold_datagrams`, which `web::h3` needs. Their
  sockets hold all that comes, as before.
Usage guide unchanged: a server's library asks, and a test does not.
- `made_up_cores` has UDP ports that all cores share: `udp_hash` says which core hears a
  sender, and `udp_port_changes` is a router that forgets.
- `made_up_network::others_have_secrets`: another program has the locks of the files with
  secrets.
Usage guide unchanged: it is for tests of a server that has such a port.
- `made_up_network` (decision 0261): a network that a test makes up, for a program over
  `net::network`, with names, a clock, a date and an authority of its own.
- `net::testing::server`, which plays a list of steps, and `web::testing::server`, which
  answers by path over http and https and has bad days.
- `expect_failure`: runs a program that has to fail, and says how it did.
- `made_up_network::ctrl_c` and `tell`, as a system's network has them, and for the test
  `press_ctrl_c` and `told`.
- `made_up_network::read_secret`, `write_secret` and `lock_secret`, as a system's
  network has them, and `files`, with which a test reads and changes what they keep.
- `made_up_network` has links, `cable` and `wireless` (`made_up_links.hpp`): `join`,
  `leave`, `give_address`, `bridge`, `keep_mdns_port`, `call_machine` and `has_slept`; and
  `made_up_neighbor`, another machine on one of them with a name under `.local`.
- A `made_up_neighbor` offers services (`made_up_neighbor_config`), has IPv4 addresses,
  IPv6 ones or both, gets another address or text (`describe_as`), and can be unplugged
  without a goodbye, or switched off with one (`switch_off`). `made_up_network::radio`
  loses and doubles what is sent to a link's group.
Usage guide unchanged: it is `net-linux`'s, and gets them with the first program with a name.
- `datagram_server`: a server on another machine that speaks UDP. A datagram to a machine
  without one is lost, as before.
- `ntp::testing::time_server`: a time server on it, for a program that calls `ntp::ask`.
  Its guide is `ntp-keeper`'s.
- `dns::testing::private_server`: a name server that speaks DNS over TLS, for a program over
  `dns::over_tls`. Its guide is `dns-over-tls`'.
- `made_up_file::mend`: what `read_secret` says that helps, as Windows says it.
Usage guide unchanged: it is for the tests of a server, not of a program.
- `made_up_time::unix_ns`: the network's time of day in nanoseconds, beside `unix_ms`.
Usage guide unchanged: `ntp::ask` reads it, and a program calls neither.
- `doorbell_for(made_up_network&)`: a program with a `sync::mailbox` or `sync::workers`
  (decision 0283) runs on it, its jobs one after the other on the loop.
Usage guide unchanged: sync's guide shows such a program and its test.
- Fixed: after `has_slept` the time of day has gone on, as on a machine that slept.
Usage guide unchanged: it shows no machine that sleeps.
- `made_up_network::certificate_for`: the files of a server of the program's own, which
  the network's authority signed, for `web::from_files` and `web::from_pem`.
Usage guide unchanged: `web-server`'s says how a server with such files is tested.
- `made_up_cores`: runs a program that is written for every core (decision 0289) on so many
  made-up ones, in one order and in the network's time.
Usage guide unchanged: it is `net-linux`'s, and gets this with the call that runs a program on
every core.
- `doorbell_for(made_up_core&)`: a core has a `sync::mailbox` of its own, to which the
  others send.
Usage guide unchanged: a program makes the same mailbox on a system's network.
- `made_up_network::crypto_features`, as a system's network has it: none, until the test
  says so with `processor_has`.
Usage guide unchanged: a library that has TLS asks, and a program does not.
- Hazard named: "A program that is stuck ends the whole test program".
