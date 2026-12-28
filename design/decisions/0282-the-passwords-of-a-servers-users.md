# 0282: The passwords of a server's users

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-28
- Phase: 12m
- Governs: `libraries/security/passwords/`, `libraries/security/crypto/`

## Context

Decision 0279 brought Argon2id and left out what most people want it for: a server with
users. `argon2id` alone leaves six things to its caller, and each has been got wrong
somewhere: a salt for each user, the cost kept beside the result, a comparison that takes
the same time, a cost that can rise later, an answer for a name that nobody has, and 30 ms
in which a server on one core answers nobody. Decision 0266 item 3 (a server's logins)
needs the same.

It is for somebody who writes a server with a list of users and is no cryptographer. The
design is Claude's; the PC lead chose it over the one with threads.

## Alternatives

- **A format of our own.** The PHC string form is what Argon2's reference program writes,
  so a list of users can move here from another server, and away.
- **An answer of three values** (`right`, `wrong`, `right_but_old`). A `switch` that
  forgets one lets somebody in or keeps them out. A `bool` alone cannot say that the cost
  has risen.
- **`check(typed, kept)`.** Both are text. The wrong way round it is a password compared
  with itself.
- **The answer "no" at once for a name that nobody has,** as a program writes it that
  looks the name up first. The time then tells a stranger who has an account.
- **The work in another thread.** It lets more people in at once on a computer with
  several cores, and does not exist in an image. It brings a queue between threads, and
  what a job refers to must outlive a caller who has gone. Kept in the plan with its
  design.
- **The whole run in one go on the loop.** Nothing to build, and with ten people at the
  door every other task waits 0.3 s.
- **Memory for each run, taken when it begins.** A login then fails when memory is short,
  and each pays for new pages: a run took 45 ms in fresh memory where it took 35 in used
  memory, on a busy machine.
- **Many runs side by side on one core.** Each takes its own 19 MiB, and all end when the
  last one does. In a line the first ends after 0.03 s, and nobody ends later.

## Decision

- **1. What is kept is a line in the PHC form of Argon2id,** version 19, with 16 bytes of
  salt and 32 of result. Reading it is strict: one way to write each line, so that no two
  lines mean one thing. Salts of 8 to 64 bytes and results of 16 to 64 are read, the
  latter in steps of 8, so that a line cut by a short column is nearly always told from a
  wrong password.
- **2. A text that is no such line throws,** and is never compared: a program that kept
  the passwords themselves learns it at its first login. So does one that asks for more
  than `passphrase_box::most_allowed()`, before memory is taken; and a cost above that is
  refused where the program gives it, or its own lines would be.
- **3. The two texts are given by name,** as in `lock` (decision 0279 item 12), in the
  call itself.
- **4. The answer is looked at as a `bool` in a condition, and dropped it draws a
  warning.** `outdated()` says of a right password that its line was kept at less memory
  or less work than today's.
- **5. Every "no" costs the same work.** An empty `kept` is a name that nobody has: false,
  after one run at today's cost. A wrong password for a line of a lower cost is followed
  by a second run over what is missing. The work is the same, the time only nearly. A line
  of a higher cost or with more memory than today's takes longer, and so tells that it is
  there: new memory is slow, and no run that a program could add for a missing name knows
  how large its largest line is. A program that has such lines gives the keeper memory for
  them. A damaged line throws at once, which is worth more to who runs the program than
  the time tells a stranger.
- **6. The work is an object that others drive.** `argon2id_run` fills, gives its result
  and wipes in steps of any size, in `crypto`, with no coroutine and no clock.
  `password_making` and `password_checking` read what they are given when they are made,
  and hold 64 bytes afterwards: the typed password is copied nowhere.
- **7. `passwords::keeper` does it on a loop,** in slices of half a millisecond by the
  loop's clock, wiping included, and gives the loop back after each. It is a library of
  its own, as `crypto` knows no executor.
- **8. One at a time, first come, first served.** There is no limit on how many wait, as
  the owner wants none that nobody configured. `waiting()` tells the number to who wants
  one.
- **9. The memory is taken once, for the keeper,** from the page heap or as the caller's
  span. A machine that has not so much says so at the start. A line that needs more takes
  it for its own run, and gives it back between two slices in one go: this is longer than
  a slice, 18 ms for 256 MiB.
- **10. A stopped check is false and says `stopped()`,** a named exception to
  decision 0261. Its form for a call with a token, `std::optional<T>`, would be true in a
  condition for a wrong password: `if (co_await check(..., stop))` would let everybody in.
  `keep` has the usual form.
- **11. Whoever stops waiting leaves the line at the loop's next turn,** and a run that
  nobody waits for ends after its slice.
- **12. The usual spellings that would take a wrong password for a yes do not compile.**
  The answer has no `has_value()`, and does not go into `exec::when_any` or
  `exec::first_answer`, where whoever has an answer wins. Each of these fails to compile
  with a sentence that names the way that works, a `cancel_token`. `io::within` takes a
  check, whose false it passes on. Nor does an answer become a `std::optional` or a
  `std::expected` by `=` or `return`, as `if (a)` would then ask whether there is an
  answer. Three ways stay open, since the type cannot close them: such a box made by
  parentheses or braces, `emplace` or `std::make_optional`; an assignment to one that is
  there; and a program's own `task<bool>` around the check, whose false can win a race.
  The README names the first two, and the guide's function returns the answer itself.
- **13. That the name still has the line which was checked is the program's to ask.** A
  yes is about a line, and during the await its owner may go or take another password.
  `club_door`'s `opens_for` holds the rule, and `passwords_club_test` tries it at each
  turn. A call that takes "read the line" and "write it" would hold it for everybody, but
  it is not small: with a database both are awaited, and the write has to change the line
  only if it is still the old one, which the store must do and the library cannot see. No
  program in the tree has such a store yet.

### Not now

- Checks on more than one core, and the blocking calls of `secrets` in a server. The plan
  has the design.
- A limit on guesses, sessions, and what a web server does with all this: decision 0266.
- Lines of bcrypt, scrypt or PBKDF2, for a list of users that comes from elsewhere.

## Consequences

A server on one core lets some 30 people a second in at the weakest cost that is allowed,
and its other tasks notice half a millisecond. Whoever sends logins without end holds up
the others who log in, and nobody else.

We revisit item 8 when a program with more than one core has a user who waits, and item 5
when a cost is to be lowered.

## Evidence

Lines from the test of Argon2's reference implementation check as they are. Rough numbers
from one desktop (AMD Ryzen 9 5950X, with other work on it, 2026-12-28): a login takes
20.4 ms in slices and 20.5 ms in one go; while ten wait, another task gets its turn after
0.5 ms (99 of 100) and 0.7 ms at worst, of 1000 turns.
