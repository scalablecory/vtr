# Changelog: net-config-testing

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `pluggable_card::has_room(frames)`, its port's; with the cable out there is always room.
Usage guide unchanged: the network asks, and a test does not.
- `with_cores` asks a `core_part` that has a `before_sleep()` before each sleep of its
  core, and goes on when that says no.
Usage guide unchanged: a board says it, and a test does not.
- `with_cores<Board>`: a `Board` with a type `core_part` gives each further core what it
  has of the devices, as a queue of the network card. `with_cores::compute`: a core whose
  loop does not turn for a time, while the others go on.
Usage guide unchanged: a board says it, and a test does not.
- The neighbor writes with an `io::write_mode`.
  Usage guide unchanged: a test sees no difference.
- `pluggable_card` says how many places it has and how many are taken, which a machine
  with several cores asks of its card.
Usage guide unchanged: the network asks, and a test does not.
- `office_cores`: an `office_board` with several processor cores, for a program on
  `net::run_on_every_core`; `with_cores<Board>` gives them to any simulated board, and
  `core_contract` holds each core's network to the contract of `net::network`.
Usage guide unchanged: the board's guide program is for one core.
- `office::add_name_server`: more name servers, each with a script and a delay of its own,
  so that they can disagree.
- `office_board::off()` and `switch_off()`: a device's program that runs until it is
  switched off ends in a test as on its board, and its goodbye to the network is seen.
Usage guide unchanged: `desk-board`'s guide has such a test, a plant pot's.
- `neighbor::ask(host, port, words, limit)`: somebody in the office asks a server by its
  `.local` name and gives all that it says (decision 0269).

- `laptop_finds` over `machine_name::find`'s new answer; the guide's programs take a
  `net::service` from their browser.
- `dhcp_server::client`: the hardware address of who asked last.
Usage guide unchanged: only a test of a card that is replaced needs it.
- `dhcp6_server::clients`: the DUIDs of all who asked.
Usage guide unchanged: only a test of who a machine is to DHCPv6 needs them.
- `testing/office.hpp` (decision 0248): a network in the program, with a DHCP server, a
  DHCPv6 server, an IPv6 router and a name server of good or bad manners, and neighbors with
  names that can be switched off or lose their power.
- `USAGE.md`, with a ticket machine on an evening of the office (`office_evening`) and an
  address on five of its days (`office_bad_days`).
- `office::finish(stop)` ends a test: it requests the stop, waits for the tasks, and
  panics with the reason when one stays. No test needs `std::abort` for it.
- `office::unplug()` and `plug_in()`: the machine's own cable, out and in again, with the
  example `office_unplugged`. `office::card` is a `pluggable_card` for it, no longer the
  simulator's port; `stats()` and `fail()` are as before.
- `office::add_machine(100)`: a bare machine, whose number is refused when somebody has
  it.
- `testing/office_board.hpp` (decision 0261): `office_board`, a machine of the office on which
  `net::machine` runs, so that a program for a computer of its own is tested as it is.
  `pluggable_card` says whether its cable is in, as a driver does (`link_up`, `link_changed`).
- Fixed: after `add_neighbor` had thrown, its machine stayed on the cable and the next
  neighbor got the same address. A neighbor's address was one that `add_host` had given
  away already, and the 31st neighbor was not refused. `laptop_finds` panicked for a name
  without `.local`, and throws `invalid_argument` now. `run_for` and `run_to_the_end` hung
  when a task went round without waiting, and panic now with a text that says so.
- Hazards named: "A task that never suspends hangs the test" and "Nobody tells the machine
  of its cable". Gone: "A task that never waits stops the clock" and "A refused neighbor
  stays on the cable without a name".
