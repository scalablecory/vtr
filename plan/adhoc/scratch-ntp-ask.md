# Scratch: `ntp::ask`, the first half of slice 6 (decision 0261, F)

Removed before the report. The brief is in `build/brief.md` of the worktree.

- Component ntp-keeper: `ask.hpp` (the call and its answer), `ask_error.hpp`, a core
  without I/O (`detail/asking.hpp`, `src/asking.cpp`), the join (`detail/ask_over.hpp`), and
  `testing/time_server.hpp`.
- network-testing gets `datagram_server`: UDP on another machine, a function called for each
  datagram. The time server of the tests stands on it.
- `ntp::client` is not used: its `sample` leaves out the root delay and dispersion, without
  which nobody can say how far off the answer may be. `judge_reply`, `encode`, `decode` are.

## Decided before the code

- One exchange by default. A second one costs 2 s (RFC 5905's spacing in a burst) and the
  answer says itself how good it is; `.exchanges` up to 8 takes the shortest round trip.
- Each address of the name in turn, 1 s apart, until one answers; the same one again after
  2, 4, 8 s. `within` is 10 s.
- The stopwatch: NTP times are read about 2040, so the computer's own clock plays no part in
  telling the era: 1972 to 2108.

| Stranger | May cause | Answer |
|---|---|---|
| name server | none, silent, up to 8 addresses | an error with its text; all are asked in turn |
| time server | lies, kiss, unsynchronized, wide, jumps, silence, late, twice | refused with a reason, or believed: one server is believed |
| anybody on the way | a forged answer | not told apart: no authentication; the guide says so |
| anybody off the way | a datagram to our port | needs the address, the port and 63 random bits |

| Wait | Who ends it |
|---|---|
| lookups, receive, the pause between questions | the answer, `within`, the caller's token |

| Shared | With whom |
|---|---|
| the wall clock | whoever sets it meanwhile: read once, at the end |
| the loop's clock | stands still while a Linux computer sleeps |

| Refers to | Lives |
|---|---|
| network, resolver, the text of the name | until the task has ended |

Events against states: an answer before the first question (no nonce fits), after the end
(socket closed), twice (the nonce is spent), a kiss after a good answer (what there is
counts), the cable out (silence), both lookups late.
