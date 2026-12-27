# ntp-keeper

Status: experimental (0.1.0). Decision 0261.

Names: target `vtr::ntp-keeper`, include `<vtr/ntp/...>`, namespace `vtr::ntp`.

`ntp::ask(net, "time.lab.example")` asks a time server by its name, over any `network`:
how wrong is this computer's clock, or, on a device that has none, what time is it? It is
for a question now and then. A program that steers a clock all day takes
[`ntp`](../ntp/README.md)'s full client. [USAGE.md](USAGE.md) shows it in use.

- One line on Linux, on Windows, on a machine without an operating system and in a test.
- Every address of the name in turn, IPv6 and IPv4, until one answers; again after a loss.
- An answer says how good it is: the way there, and the server's own word on its clock.
- A clock for a device without one: `answer::at` gives the time later, without a packet.
- Right from 1972 to 2108, over the turn of NTP's seconds in 2036, however wrong this
  computer's clock is.
- An error of its own for each reason, with a text that reads well behind the server's
  name.
- A question says nothing about this computer: a random number, and that it is a question.

API: `vtr/ntp/ask.hpp` (`ask`), `vtr/ntp/answer.hpp` (`ask_options`, `answer`,
`compared_answer`, `reading`), `vtr/ntp/ask_error.hpp` (`ask_error`).

Example: `examples/clock_check.cpp` (how wrong this computer's clock is),
`examples/door_diary.cpp` (a device without a clock).

Untrusted input: a time server's datagrams (`ntp_asking_fuzz`; `ntp` and `dns` parse).
Footprint gate: `ntp-keeper_footprint`
Compliance matrices (`research/protocols/compliance/`): `rfc4330.md`, `rfc5905.md`.

## Files
- `include/vtr/ntp/ask.hpp`: `ask`, its four forms.
- `include/vtr/ntp/answer.hpp`: the options, the answer, and the time at a later moment.
- `include/vtr/ntp/ask_error.hpp`: why there is no answer.
- `include/vtr/ntp/detail/asking.hpp`, `src/asking.cpp`: whom to ask, when, and what to
  believe, without I/O.
- `include/vtr/ntp/detail/ask_over.hpp`, `src/ask.cpp`: the same over a network's sockets
  and names.

The time server for a program's own tests is `network-testing`'s
`vtr/ntp/testing/time_server.hpp`.

## Ownership, cancellation, allocation
The network, a resolver that is passed, and the text of the name outlive the task. All
else is in its coroutine frames, which it takes from the frames' default resource; there
is no buffer pool. The call has one UDP socket (another one for each family's loopback
address, when the name has one), besides the resolver's, and closes it before it ends.
With a token, `ask` gives an empty `std::optional` at once when it is stopped. The answer
refers to nothing.

### Errors
`ask` throws a kind of `vtr/core/failure.hpp` with an `ask_error`:

| Kind | Codes |
|---|---|
| `connection_failure` | the name: `no_such_name`, `local_name`, `names_silent`, `names_failed`; the way: `nobody_answers`, `no_way`, `held_back`, `only_ipv6`, and where the network knows more `no_cable`, `no_address`, `no_name_server`, `not_running`; the server: `asked_too_often`, `refuses`, `not_synchronized`, `too_uncertain`, `clock_jumped` |
| `protocol_failure` | `broken_answer` |
| `invalid_argument` | `bad_options`, before anything is sent |
| `io_failure` | `no_random_numbers` |
| `out_of_space` | `no_memory` |

What the network's resolver throws passes through, and so does what its `bind` and its
sockets throw, `out_of_space` for one; but a `connection_failure`, an `invalid_argument`
or an `io_failure` of theirs costs only the address its turn, as another may be reached.
When no question left this machine, the reason is told: `held_back` when a socket threw
`io_failure`, as Linux does for a firewall's rule or a route that prohibits, and Windows
for an access that is denied; `no_memory` when the system had no room to send;
`only_ipv6`; and `no_way` when there is no route. Of several the first in this order is
told. A route may come back, so it is tried for as long as `within`; what the system
refused twice, a second apart, is not asked a third time. Nothing is left behind by a call
that failed. When several addresses failed, the last refusal is told, before silence. A
datagram that answers no question of the call is dropped without a word: anybody can send
one.

## Limits and frames
- `within`: 10 s, unless told, for all of it.
- Eight addresses of a name, a second apart, and at once after one that refused or could
  not be asked (two seconds after one that wants to be asked less often); a silent one
  again after 2, 4 and 8 s.
- `exchanges`: 1, up to 8, two seconds apart; the shortest round trip counts. All are with
  the address that answered first, which gets no ninth question. Eight need a `within` of
  15 s: what does not fit is left out.
- A server that may be off by more than a second, by its own word, is refused.
- The error grows by 15 parts in a million, 1.3 s in a day, and by a second at the end of
  a day for which the server announced a leap second.
- Frames: under 4 KiB together on a made-up network; on Linux the first is 7 KiB, as it
  holds the system's resolver, and a lookup takes up to 5 KiB while it runs.
  `ntp_keeper_frames` holds them to `tests/frames.json`.

## Known hazards
- **One server is believed.** One that lies moves the time as it likes, and `error` does
  not show it. A program that must not be misled asks several with `ntp`'s full client.
- **Nothing proves who answered.** NTP is not authenticated here, so somebody on the way
  can answer in the server's place. Do not decide by this time alone whether a certificate
  or a ticket is still good.
- **The clock of a computer that sleeps stands still.** `answer::at` counts on the loop's
  clock, which on Linux does not go on during a suspend. Ask again after one.
- **Who asks too often is refused.** Every call is a new question. A program that needs
  the time all the time asks once and uses `at`, and asks again after hours, not seconds.
- **A server whose clock is set in the moment of its answer**, between its two stamps,
  looks like one that took its time or had a shorter way. When it went forward by more
  than the way took, `error` covers it, and over a second it is refused; by less, nothing
  shows it, and the time is wrong by up to half of the way.
- **Some servers spread a leap second** over a day, and are up to half a second from UTC
  then. They do not say so.

## Not supported
- NTS (RFC 8915): an answer that proves who gave it.
- A clock that is kept right while the program runs, from several servers: `ntp`'s full
  client does it, with sockets, buffers and names that the program puts together.
- Setting the computer's clock. That is an administrator's decision, and needs their
  rights.
- A default server: each one belongs to somebody.

## Verification
- `ntp_keeper_asking_test` (36 cases): the plan without I/O: who is asked when, each field
  that a server can send at its last good value and its first bad one, answers late, twice
  and from elsewhere, clocks that jump, years from 1973 to 2107, leap seconds.
- `ntp_keeper_trouble_test` (11 cases): sockets that fail every time or throw for one
  address, no random numbers, no memory, each way in which a lookup ends, the machine's
  own trouble, no IPv6, and how sure its own clock is.
- `ntp_keeper_test` (14 cases): the call on `network-testing`'s made-up network: servers
  that are right, wrong, slow, silent, lossy or broken, each error, the time limit, a
  stop, and ten calls at once.
- `ntp_keeper_system_test` (3 cases): Linux's and Windows' own sockets, against a server
  on this computer's loopback.
- `ntp_keeper_play_test` (2 cases): that the fuzz target reaches what it checks.
- `clock_check_runs`: by name, to port 123, in a network namespace of its own.
  `door_diary_runs`: a machine on the native stack, against `ntp`'s own server.
- Mutations: `tests/mutations.json`.

## Benchmarks
`tools/check.py build -p linux-clang ntp_keeper_bench`, then
`tools/perf/lock.py run -- build/linux-clang/vtr/ntp-keeper/ntp_keeper_bench`. On an AMD
Ryzen 9 5950X with Clang 20 (2026-12-27, load 0.96, median of 5): a question and its
answer without the network 242 ns, `answer::at` 69 ns.
