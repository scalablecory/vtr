# Changelog: net-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: `cores_socket::never_fragment()` (`io::whole_datagram_socket`), of the socket
  that sends. No test calls it: such a socket is bound to every address.
Usage guide unchanged: a protocol that looks for larger datagrams asks for it.
- A listener at port 0 has a number that UDP has free too. Windows chose one that TCP has
  free, and keeps blocks of a hundred numbers back for UDP: there `bind_beside` failed, on
  one start after another.
Usage guide unchanged: the call is the same.
- On every core, a UDP socket for each at the port of a listener that all have
  (`bind_beside`, `cores_socket`). New hazard: "At a UDP port of all cores the network
  card divides the senders".
Usage guide unchanged: a server uses it, and a program does not.
- Experimental: `net::system_network`, a Windows system's network as one object, and
  `net::run`, which starts a program on it (decision 0261), with `net-linux`'s names.
- `system_network::ctrl_c`, which waits for Ctrl-C or Ctrl-Break, and `tell`, which prints a
  line for the person at the console.
- `system_network::read_secret` and `write_secret`, as `net-linux` has them: a small file
  for its user, the system and administrators, replaced whole. `lock_secret` lets one
  writer at a time look at it and replace it. A file in a directory that is missing is no
  file. Reading and writing are `secrets`' calls now: a file that a killed program left
  goes with a later write, and where the name is a link, the file that it leads to is
  written and the link stays.
- `read_secret` says whether others can read or change the file, or own it, and what
  helps: two `icacls` lines with the file's whole path and the user's name. `lock_secret`
  is `secrets::lock` now, one lock for a folder and for programs with either library; its
  file, `.vtr-secrets-lock`, stays there, and no `.lock` file comes and goes beside a key.
Usage guide unchanged: it is `net-linux`'s, and names a file for `web::kept_in` alone.
- `system_network::neighborhood`: the links on which neighbors are, and sockets for
  multicast DNS there, so that `net::machine_name` gives a program a name under `.local`
  beside Windows' responder. Tried on the computer's own link alone. `called()` is the
  computer's DNS host name.
Usage guide unchanged: how a program gets a name is shown by `neighbors`' example.
- A `sync::mailbox` and `sync::workers` take the network (`doorbell_for`, decision 0283), so
  that another thread's values and answers reach a task of its loop.
Usage guide unchanged: sync's guide shows both, on this network too.
- `system_time::unix_ns`: the time of day in nanoseconds, which Windows tells in steps of
  100.
Usage guide unchanged: `ntp::ask` reads it, and a program does not.
- A listener's queue is as long as Windows allows, 65,535 (it was 128). `system_network::why_full`
  says for a person why an accept found no room.
Usage guide unchanged: a program calls `listen` as before.
- `system_network::crypto_features`: the processor's instructions for AES-GCM, as
  `net-linux` has it.
Usage guide unchanged: a library that has TLS asks, and a program does not.
- `system_network::hold_datagrams`, as `net-linux` has it: a new socket of Windows holds
  64 KiB.
Usage guide unchanged: a server of QUIC asks, and its programs have few datagrams.
- `net::run_on_every_core` (`system_cores.hpp`, decision 0289): a program once on each
  core, whose listeners share one port, as `net-linux` has it, whose guide shows it.
- Known hazards (README): What the cores share without saying so. A program that listens
  anew for ever grows.
- Known hazard (README): A VPN can count as a link.
- Known hazard (README): A neighbor's direct answer can miss the program.
- Known hazard (README): Two networks in one program are two loops.
- Known hazard (README): A refusal takes two seconds.
- Known hazard (README): A good https server can be refused.
- Known hazard (README): Windows' firewall asks about a listener that others can reach.
