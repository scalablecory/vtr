# Changelog: neighbors

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `find_services` looks for 3.5 s when nothing else is said, not 2 s: long enough for the
  answer to a third question, which RFC 6762 5.2 does not allow sooner. Where one packet
  in ten is lost, 16 looks of 1,000 miss a printer that is there, not 64. And
  `service_list::left_some_out` says whether `most` or the memory kept somebody out.
- `net::machine_name` for a program on a system's network, or on the one that a test makes
  up (decision 0261): a name under `.local` on each link of the computer that has
  neighbors, with the program's services, whichever links come and go; and `find` for a
  neighbor's address. After a sleep of the computer it asks for the name again before it
  says anything (RFC 6762 8).
- `net::find_services` and `net::service_browser`: who offers a service in this computer's
  network, asked once or followed, over IPv4 and IPv6 and on all links as one, with the
  name, the address and the texts of each. `net-config`'s `service_browser` is this one.
- An image that follows a service has 66,384 bytes of code for it on x86-64 and 66,296 on
  AArch64 (82,093 and 79,148 at first): `fridge_home_footprint` holds it there.
  Usage guide unchanged: what a program writes and is told is the same.
- A usage guide, with four new examples: `printers` and its test, `coffee_status` and
  `printer_evening`.
- `name_state`, `judge_name` and the waits (`run_waits.hpp`) come from `net-config`, whose
  `machine_name` is this class template on the native stack.
- Known hazards: "What is found was said by a stranger", "A stranger can announce a million
  printers", "Two seconds miss who answers late", "Two programs with one name are one
  computer", "What the system gives names is the system's", "Two machines that say the same
  are one", "The computer's own name comes seven seconds later", "The moment in which that
  name is taken", "What the computer is called is looked at once, as `run` begins", "Avahi
  with a `host-name` of its own".
- A program that wants the computer's own name says no address for seven seconds, in which
  it asks who has the name, and takes it when nobody answers (`trouble::own_name`
  meanwhile). It had the system's own responder rename the computer when both started
  within a second.
- Fixed: a `run` that begins right after another has ended has its name again at once,
  not after ten seconds.
- `machine_name::name`, `service_name` and `wait_for_name` give a text that lies in the
  name itself, and can be read when the link that had it has gone. It was the link's.
