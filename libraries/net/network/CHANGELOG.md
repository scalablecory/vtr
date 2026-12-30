# Changelog: network

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `free_port.hpp`: a listener at port 0 whose number UDP has free too, for a server that
  has both. The systems' networks use it.
Usage guide unchanged: a program calls `listen` as before.
- `testing/shared_port_contract.hpp` also takes a network without a loopback address, and
  its report says which failure ended a case.
Usage guide unchanged: it is for tests of a network.
- The contract suite has a case for `hold_datagrams`, which every network with sockets of
  its own has: 300 datagrams that come while the program is busy, more than a new socket
  holds on any system, are all there, in order, or the network has said that it holds
  fewer.
Usage guide unchanged: a server's library asks, and a program does not.
- `on_core::bind_beside`: a UDP socket for each core at the port of a listener that all
  have. `testing/shared_port_contract.hpp` is the suite of such sockets.
Usage guide unchanged: a server uses it, and a program does not.
- `net::together` works in an image, where its object has pages of its own.
Usage guide unchanged: a server uses it, and a program does not.
- Experimental: the concept `net::network`, `net::run`, `net::connect` to a name, the
  contract suite for networks and `net::testing::made_up_names` (decision 0261).
- `net::connect(net, host, port)`, without a resolver: it asks for a name with one of its
  own, which it makes only when `host` is a name. For an address nothing is opened but the
  connection.
Usage guide unchanged: it shows `connect` with a resolver, for many connections.
- `secret_file_error` tells a folder that cannot be looked into (`folder_shut`) and what
  is no file, as a pipe or a folder (`no_file`), from a file that cannot be read.
Usage guide unchanged: it does not show the calls for a secret file.
- A network may say why it cannot look names up (`raise_why_no_names()`), and `connect`
  throws that in the place of `names_silent` and `names_failed`. `dns-over-tls` has it.
- `told_time.hpp`: a clock for certificates, from what a time server said once.
Usage guide unchanged: a program that has a clock and its own names sees neither;
`dns-over-tls`' guide shows both.
- The concept promises that bytes which have arrived win over a cancel, and the contract
  suite has a case for it. `testing/system_network_checks.hpp` has what a system's own
  network must pass: its time of day in nanoseconds, too (`has_fine_time`).
- `secret_file.hpp`: the types of a system network's `read_secret` and `write_secret`. The
  concept asks for neither of them.
Usage guide unchanged: a program names a file for `web::kept_in`, and calls none of them.
- `secret_file_error.hpp`: the errors of those calls, for code that a machine without files
  compiles too.
Usage guide unchanged: a server says these errors in words of its own.
- `secret_file::mend`: what a person does when others can open the file, where it is not
  `chmod 600`.
Usage guide unchanged: a server prints it, and a program does not read it.
- `neighborhood.hpp`: the links of a computer and their mDNS group, an ability that a
  network may have beside the concept; `testing/neighborhood_contract.hpp` is its suite.
  `sleep_watch.hpp` tells it that the computer has slept, and `called()` (`own_name`) what
  its system calls it.
Usage guide unchanged: a program says `net::machine_name`, which calls it.
- `run_on<Network>(launch)`, which each system's `net::run(launch)` calls: a program that
  returns a part of that network no longer compiles (`needs_network`).
- `needs_network` knows `std::span`, the network's loop, a task that is not awaited, and
  every class with the member type `lives_on_network`, which `web::client`, `web::answer`
  and the classes of `executor`, `dns`, `mdns`, `http` and `ntp` have that keep a socket,
  a stream or a loop.
- The panic of a program that threw beside a task without an end says what it threw.
- `run` waits for tasks that `launch` had spawned when it throws before its own task
  begins; the network went from under them.
- `detail::let_go`, for the destructors of the systems' networks: a coroutine that nobody
  counts, whose operation is ending, ends while the loop still works.
- The contract suite has a case for bytes that arrive while their read is being stopped,
  and one for a read whose stop came before it.
- `connect_error::local_name`: a name under `.local`, which this network does not ask
  anybody for, is told apart from one that does not exist.
- `connect_error::no_cable`, `no_address` and `no_name_server`, from a network that knows
  them (`trouble()`, `trouble_of`); and `run` starts and ends what a network does beside
  its program (`start`, `leave`, `has_left`), for 10 s after the program at most. The
  concept `network` is as it was.
- `connect_error::not_running`: the `run` of such a network has ended, or not begun.
- `run` tells such a network, if it has `tell(line)`, that a task which nobody waits for
  still sleeps when it returns.
- `every_core.hpp` and `on_core.hpp` (decision 0289): what a program on every core may be
  given, the network of each core, and one thread that accepts and deals the connections
  out (`detail/doors.hpp`, `detail/dealing.hpp`).
Usage guide unchanged: the call is each system's, and `net-linux`'s guide shows it.
- What belongs to one core, as a request's arena or a stop token, is found in a
  `sync::guarded`, a template and a plain struct too, and does not compile as an argument
  of a program on every core. A type says so itself: `using for_one_core = void;`.
- For a server that is one on all cores: `core().in_turn(...)`, in which one core is at a
  time; `together.hpp`, an object that they have at one
  port; and `core()` says whether an object is an argument of the program, whether another
  core has heard of a failed `listen`, whether a key stopped the program, and which core
  tells of a mistake that each finds. Without a `one_each` the type of a core's network
  says of a type that no argument has it (`is_no_argument`), so that a server can refuse
  such an object when it is compiled.
Usage guide unchanged: `web::serve` asks for these, and a program does not.
- `run_cores.hpp`: the threads of `net::run_on_every_core` and how they begin and end, for
  each system that has threads.
Usage guide unchanged: programs call it by the system's header.
- `core_parts.hpp`: `core()` and the counted stream, out of `on_core.hpp`, so that a
  machine without threads has them. `every_core.hpp` includes `on_core.hpp` no more.
Usage guide unchanged: programs include neither.
- `detail/passing.hpp`: a ring by which cores pass each other the datagrams of connections
  that another one has. HTTP/3 on every core will use it.
Usage guide unchanged: no program sees it.
- Known hazards (README): A service that never ends keeps `run` from returning. A task
  that nobody waits for can outlive what it uses.
