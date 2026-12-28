# passwords

Status: experimental (0.1.0). Decision 0282.

Names: target `vtr::passwords`, include `<vtr/passwords/...>`, namespace
`vtr::passwords`.

The passwords of a server's users: made into lines to keep at a sign-up, and checked at a
login, while the server goes on with its other work on the same core. The line and the
answers are [`crypto`](../crypto/README.md)'s `keep_password` and `check_password`; this
library does their work in slices of half a millisecond, one password at a time.

[USAGE.md](USAGE.md) shows it in use.

- Two calls: `keep` gives the line, `check` gives the answer.
- The others who log in wait in a line, first come, first served. Who gives up leaves it.
- The memory of one run (19 MiB for `small_machine()`) is taken at the start, not at a
  login.
- A name that nobody has costs what a wrong password costs.
- No thread. It runs on Linux, on Windows and in an image.

API: `vtr/passwords/keeper.hpp` (`keeper`, `login_answer`).

Untrusted input: the password that somebody types at a login, which is hashed as it is and read by nothing; the line that was kept is parsed in `crypto`, where `crypto_password_fuzz` is its fuzz target
Footprint gate: `passwords_footprint`

## Files

- `include/vtr/passwords/keeper.hpp`: `keeper`, and `login_answer`.

## Ownership, cancellation, allocation

A `keeper` outlives its tasks (one that goes earlier panics), and the executor and the
source of chance outlive the keeper. It holds the memory of one run, from the page heap or
the caller's, and gives it back when it goes. Between runs that memory is all zeros.

`keep` and `check` read what they are given before they return their task, so nothing of
it need live until the await. The task holds 64 bytes made from the password, from which
words can be tried; they are wiped when it ends, also while somebody still holds the ended
task, or when it is destroyed. The caller's own copy of the password is the caller's to
wipe (`crypto::wipe`).

A `cancel_token` ends a task in the line at the loop's next turn, and one at work after
its slice and the wiping, which is done in slices too. A task that is destroyed at work
wipes its memory at once, 19 MiB in 1 to 3 ms.

### Errors

- `keeper(...)` throws `invalid_argument` for a cost that is not enough
  (`crypto::error::cost_too_low`), is more than a check takes
  (`crypto::error::cost_too_high`) or is not valid, `std::bad_alloc` when the page heap
  has not the memory, and `out_of_space` when the caller's is too small.
- `keep(...)` throws from the call `invalid_argument` for an empty password
  (`crypto::error::empty_passphrase`), and `io_failure` when the source of chance gives
  nothing.
- `check(...)` throws from the call `malformed_data` for a kept text that is no such line
  (`crypto::error::not_a_kept_password`) or asks for too much
  (`crypto::error::kept_too_costly`). The await throws `std::bad_alloc` when the line
  needs more memory than the keeper has and there is none; the next in the line goes on.

A wrong password, a name that nobody has and a stop are values. After a throw the keeper
is as it was. The library catches nothing.

## Limits and frames

- One core checks some 40 passwords a second at `small_machine()` when it does nothing
  else; the guide says 30, for a machine with other work. Whoever comes as the 31st waits
  a second.
- No limit on how many wait: each costs its task's frame, 496 bytes for `check` and up to
  648 for `keep` with Clang, 648 and 832 with GCC (linux-clang, linux-gcc, 2026-12-28).
  `waiting()` says how many there are.
- A run takes 1 KiB for each KiB of the cost, and 4 KiB. The page heap gives powers of
  two: 32 MiB for `small_machine()`, of which Linux backs only what is used. An image that
  has not that much in one piece gives a `std::span` of its own.
- A slice looks at the clock every 8 KiB, so on a slow processor it is longer than half a
  millisecond by up to one such step.

## Known hazards

- **The keeper does not slow down who guesses.** Ten thousand tries for one name are ten
  thousand runs. Count the failures for a name and an address, and refuse early.
- **A stranger can fill the line.** Each login that anybody sends costs 0.03 s of the
  core, and real users wait behind them. Look at `waiting()` before `check`, and say "try
  again" from the number on that you choose.
- **After an await the user may have changed.** While `check` and `keep` are awaited, the
  user may take another password or go, and somebody else may take the name. An answer is
  about the line that was given. Before you let anybody in, and before you write, look
  whether the name still has that line: the guide's `opens_for` does both.
- **A `std::optional` around an answer is true for a wrong password.** An answer does not
  become one by `=` or `return`. `std::optional<login_answer> a(co_await ...)`, `emplace`,
  `std::make_optional` and an assignment to one that is there do compile, and so with
  `std::expected`. Ask `if (*a)`.
- **The dynamic loader may keep 32 bytes.** When a program built with Clang calls a
  function for the first time, glibc's loader puts the processor's registers aside on the
  stack. In them was half of the 64 bytes made from the first password of the run, from
  which words can be tried. Linked with `-Wl,-z,now` (or started with `LD_BIND_NOW=1`) a
  program resolves its functions at the start, and nothing was found.
- **A line with more memory than the keeper has is slower, and gives it back in one go.**
  A check of it takes new pages from the system. With a keeper of 19 MiB three times
  through, a wrong password took 30 ms, and 70 ms for a line of 46 MiB once through, which
  tells who measures it that the name is there. The memory goes back between two slices,
  and for 256 MiB the loop stood still for 19 ms. A keeper that was given memory for the
  largest line took 36 ms, and the loop never waited longer than for a slice (2026-12-28,
  the machine below, 1-minute load average 23).
- **A damaged line is refused at once,** so its name can be told from one that nobody has.
- **A stopped check is false.** `if (!answer)` is right for it, and nobody is let in. A
  message "wrong password" is not: ask `stopped()`.
- **A long password is hashed in one go.** The call reads all of `typed` before the first
  slice, about 1 ms for 1 MB. Bound the size of a request, as a web server does.

## Not supported

More than one core: checks do not run in other threads (the plan has the design). Limits
on guesses, sessions, a second factor, resetting a password. A pepper, a secret of the
server's beside the salt. Other forms than Argon2id's: a line of bcrypt or scrypt is
refused, not checked.

## Verification

- `passwords_keeper_test` (14 cases): the answers against `crypto`'s own; the order of the
  line; what another task waits while ten log in; slices under a clock that stands still;
  a stop and a destruction at each turn, with the memory looked at; the frame of an ended
  task searched for the password's 64 bytes; a time limit; what an older line costs; the
  refusals.
- `passwords_memory_test` (3 cases): a page heap that refuses, at the start and at a login
  whose line needs more, and that is not asked when the keeper was given enough.
- `passwords_club_test` (4 cases): the guide's `opens_for`, with a member who takes
  another password, leaves, or whose name somebody else takes, at each turn of a login.
- `passwords_refused_*`: a check in a race, `has_value()`, and an answer that becomes a
  `std::optional` or `std::expected` by `=` or `return`, do not compile.
- `vtr_freestanding_probe` compiles it for the no-OS targets.
- `club_door_runs`, `club_rush_runs`: the guide's programs. In the first, two people sign
  up under one name at the same time, and one member's line is damaged.
- `tests/mutations.json` has the faults that these tests are known to find.

## Benchmarks

`passwords_bench`, 1000 iterations each at `small_machine()`: a login in slices takes
20.4 ms and the same check in one go 20.5 ms, so the slices cost nothing that can be seen.
While ten logins wait, a task that is ready gets its turn after 501 us (half of 1000
turns), 514 us (99 of 100) and 719 us (the worst). 2026-12-28, AMD Ryzen 9 5950X, clang
20.1.2 optimized (linux-clang), WSL2, one run beside other work (1-minute load average
15.6), not under the measurement lock: an order of size, not a promise.
