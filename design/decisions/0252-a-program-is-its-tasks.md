# 0252: A program is its tasks: started, awaited together, limited and stopped in a line

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25)
- Date: 2026-12-25
- Phase: 12m (how a program starts, waits and stops)
- Governs: `libraries/core/coro/`, `libraries/core/sync/`, `libraries/core/time/`,
  `libraries/io/executor/`, `libraries/io/async-io/`

## Context

`coro`, `executor`, `sync` and `time` are what every program meets first. Their tasks read
well. What stands around the tasks does not: the start, the end, a time limit, two answers
of which the first counts, a failure that nobody awaits. Phase 12m's four items list 23
frictions and, with one of these, five defects that a user hits in silence.

The owner, on usage (2026-12-23): "the goal is that the usage has beautiful exciting UX
with a confident flexibility and feature set…". On async code: "when I look at async code
I look at these things: Where is it allocating? How large is its coroutine object? Is
error handling simple?" The target programs and the wishes in the items are Claude's.

Bounds. The web stack, the network stack and hello-web use these four everywhere and
belong to another session: what they call neither changes nor goes, and hello_web does not
grow. No hosted allocator and no thread in an image. No lock across `co_await`.

## Alternatives

**One frame for each child, or none.** A child could be no coroutine at all: two function
pointers laid out as a frame, which the task resumes as its continuation. It saves the
frame of each child (the tables below). It rests on a layout and a calling convention that
no standard promises, on every compiler and target of the tree. Refused; the frames come
from the pool, or from memory that the program names.

**Results through references** (`ask(service, answer)`), as today. Each task that answers
needs a second coroutine that only stores the answer.

**A scope whose destructor destroys its tasks.** The shortest to use, with no function in
between, and Tokio's `JoinSet` does it. But a task can be in the middle of a write whose
bytes the caller keeps alive until its completion (decision 0119): destroyed by a throw
somewhere else, its bytes go while the kernel reads them. A destructor cannot wait. So
leaving a scope waits, and only a program's own `destroy()` abandons.

**`task_scope` changed to do it.** The HTTP server and some 30 other files use it, and its
children have no list, which destroying them needs. It stays for a scope that is a member
of an object and is joined by hand.

**`exec::within`,** as the item asks. `io::within` takes an executor already. Two names
for one thing would be worse than an include that says `io`; its restriction goes instead
(item 4).

**A `start_detached` with more arguments,** as the item asks. The one that exists says
`false` when its own frame is refused, while the call that makes the task throws. An
overload that throws beside one that returns `bool` would hide that. So there is a new
verb, with one rule: `start` throws.

**Operators** (`a && b`, `a || b`, as Asio has). They cannot hand the race's token to the
tasks, and a reader has to know them.

### The words of others

From general knowledge of these libraries, except for the races, which were looked up on
2026-12-25 and are quoted below the table.

| vtr | the same elsewhere | |
|---|---|---|
| `when_all`, results in order | std::execution and cppcoro `when_all`, folly `collectAll`, Tokio `join!` | followed: std's word and cppcoro's tuple |
| `when_any` | folly `collectAny`, JavaScript `Promise.race`, Tokio `select!` | followed: whoever ends first, a failure too |
| `first_answer` | folly `collectAnyWithoutException`, JavaScript `Promise.any`, `select!` with a pattern | followed, and a "no" that is a value counts as theirs that is an exception |
| `io::within` | folly `timeout`, Asio `cancel_after`, Tokio `timeout` | kept (decision 0243). Folly's throws, which decision 0096 item 5 refuses for a stop |
| `with_scope`, `open_scope` | std's proposed `let_async_scope`, folly `co_withAsyncScope`, Trio's nursery, Swift's `withTaskGroup` | the shape followed: a function around the scope. The word is ours: `task_scope` is here, and `let_` says nothing to a newcomer |
| `start` | Asio `co_spawn` with a handler, folly `start`, P2300's `start_detached` | the handler followed; the word is shorter |
| `run` | `sync_wait`, folly `blockingWait`, Tokio `block_on`, asyncio `run` | kept. asyncio's shape: it makes the loop itself |
| `callback` | Asio's `async_initiate`, JavaScript's `new Promise` | JavaScript's shape |
| `cancel_token` | `std::stop_token`, `inplace_stop_token` | kept: the whole tree has it |

Every library that has thought about races has two of them:

- folly (`folly/coro/Collect.h`): with `collectAny`, "The result of the first
  SemiAwaitable is going to be returned, whether it is a value or an exception"; with
  `collectAnyWithoutException`, "The result of the first successful SemiAwaitable, or the
  exception from the last SemiAwaitable is returned if none are successful". Both cancel
  the others and wait for them.
- JavaScript (MDN): `Promise.race()` "returns the first settled value (either fulfillment
  or rejection)"; `Promise.any()` "ignores all rejected promises up until the first
  promise that fulfills", and rejects with all the reasons when all reject.
- Tokio (`tokio::select!`): it returns "when the first branch completes, cancelling the
  remaining branches". A branch whose pattern "does not match" is disabled and the others
  go on, so one macro does both, by what is written in it.

When nobody answers we rethrow the first failure, not the last as folly does, since 0096
item 16 says the first everywhere else. Tokio drops the losers where they stand; ours are
asked to stop and waited for, because an operation of theirs may be in the kernel.

## Decision

### One shape

- **1. A task answers with what it returns.** Every call below gives back the results of
  the tasks it was given, and throws what they throw. No call has an out-parameter.
- **2. What can be stopped is a call, not a task.** Whoever stops tasks owns the switch,
  so it hands out the token: `[&](auto stop) { return open_valve(ex, 2, stop); }`. That is
  `io::within`'s form (decision 0243 rule 3), now also `when_any`'s, `exec::when_all`'s
  and, with a scope in the token's place, `with_scope`'s. No program declares a source,
  and none can pass the wrong one. The program's own token, if any, comes before the
  calls.
- **3. Nothing is left behind.** Each of them returns when all its tasks have ended,
  whatever ended them. The first failure is rethrown then; later ones are dropped (0096
  item 16).
- **4. A "no" is a value,** by one rule for all: `false`, an empty `std::optional`, an
  error in a `std::expected`, `canceled` or `timed_out` in a code that `outcome_of` finds.
  Anything else is an answer. `first_answer` goes on after a "no", and a time limit works
  for every task that can say one. The rule cannot tell why a task says no: `false` from
  `within` means "no answer", be it "the valve is shut" or "the time was up". Whoever has
  to know returns a `std::optional<bool>`.
- **5. A frame of its own comes from where you say.** Each call that makes frames takes
  `std::allocator_arg, frames` in front, as coroutines do. Without it, the default pool.
- **6. Destroying the task that waits destroys what it waits for,** down to the last
  frame, wherever it waits.

**The lambdas are safe.** The rule against capturing lambdas is about lambdas that *are*
coroutines: the captures lie in the lambda, not in the frame. These are plain functions
that make a call. They run inside the `co_await` expression, in the awaiting frame, which
stands still until every task has ended (item 3) and which takes the tasks with it when it
goes (item 6). What they capture by reference therefore outlives the tasks. Even a lambda
that is itself a coroutine is safe there, since the temporary lives until the end of the
expression; the guides show none. The awaiters can be neither copied nor moved, and only a
prvalue or `std::move` can be awaited, so `auto later = when_any(...); co_await later;`
does not compile. With `std::move(later)` it does, and is still sound: the captured names
are in the same frame, and `with_scope`, which calls later than the others, keeps the call
itself.

### The calls

- **7. `vtr::when_all(tasks...)`** gives a `std::tuple` of the results, with
  `vtr::nothing` for a task without one, so that names and tasks stay in step. When no
  task returns anything the type is today's, and so is the code. A caller that passes
  tasks with results and drops them, as it may today, would pay for keeping them: the
  build looks for one first.
- **8. `exec::when_all(calls...)`** gives the same tuple, and the first failure stops the
  others. The form with a source stays.
- **9. Races are two calls, for two uses.** `exec::when_any(calls...)` is for work beside
  services: a server beside the wait for Ctrl-C. Whoever ends first ends it all.
  `exec::first_answer(calls...)` is for one question put to several: a name asked of two
  resolvers, of which one may be down. What each end of a task means:

  | a task | `when_any` | `first_answer` |
  |---|---|---|
  | returns a value, or nothing (`task<void>`) | wins | wins |
  | returns a "no" (item 4) | wins, with that value | the others go on |
  | throws | ends it; rethrown | the others go on |
  | nobody won | only when stopped from outside | rethrows the first failure, if one threw |

  Both give a `winner`: `index`, `value` and `explicit operator bool`. When the program's
  own token stops a race, nobody has won, unless a task finished in spite of it and its
  result can say so (a `task<bool>` with `true`; not a `task<void>`, which cannot tell the
  two apart). Without a winner `value` is the first "no", so an error can still be read.
  With results of different types `value` is a `std::variant`. An answer that came too
  late is destroyed.
- **10. `io::within(time, limit, call)`** takes every call that can say no, and gives what
  the call gave: `open_valve`'s `false`. For a call that returns nothing it gives a
  `bool`, true when it ended by itself (0096 item 12). A `task<int>` does not compile, and
  the message says to return a `std::optional<int>`. A limit asks the call to stop and
  then waits until it has: "five seconds at most" holds for a call that listens to its
  token, and is only as good as the slowest thing in it that does not.
- **11. `exec::with_scope(call)`** opens a scope, calls `call(scope)` and waits for all
  that was started in it. `call` starts the tasks itself, or returns a task that goes on
  starting them; what that task returns is the result. When `call`, its task or any child
  throws, the others are asked to stop, waited for, and then the failure is rethrown.
  `open_scope` has `start(task)`, which throws `out_of_space`, `token()`, `cancel()` and
  `live()`. It needs no executor.
- **12. `exec::run(launch)`** makes the machine and the executor, calls `launch(ex)`, runs
  it to its end and gives back what it returns. It never hides a failure:

  | `launch`, or its task | still running then | `run` |
  |---|---|---|
  | returned | nothing | returns it |
  | returned | tasks that `ex.spawn` or `vtr::start` started | waits for them, then returns it |
  | threw | nothing | rethrows |
  | threw | such tasks | panics at once, with the exception's text, their number, and "start them in `exec::with_scope`" |

  The last row panics because nobody can stop those tasks: to wait could take for ever, to
  destroy them would be the usage error of 0119, and to throw would leave them on an
  executor that is gone. A normal end waits, also for ever if a task is a service; the
  comment says so and names `with_scope`.

  The machine is `exec::this_machine`, the standard library's clock and sleep, on Linux
  and Windows. When every task waits for what cannot come, it panics and says so. A
  program that has sockets or a board names its machine: `exec::run(ring, serve)`, with
  anything that has `poll()` and `wait()`. If it has `now()` too, that is the clock, as in
  the simulation and on a board; otherwise it is the system's monotonic clock, on which a
  ring's and a port's deadlines are (`CLOCK_MONOTONIC`, the performance counter). `launch`
  may take the machine as its second argument, so `task<void> serve(exec::executor&,
  uring::ring&)` needs no lambda. An image cannot link the form without a machine, because
  the portable library cannot know a board. `exec::executor ex(machine)` works without
  `clock_ref`.

  The two `run`s that exist take an executor that the program made and a task. They return
  when that task has ended, whatever still runs, and an exception that leaves it ends the
  program. They stay for a program that does more with its executor than run one task.
- **13. `vtr::start(task, on_failure)`** starts a task that nobody awaits. The handler
  takes `const std::exception&` or `std::exception_ptr`, and lies in the starter's frame.
  Without a handler, or for an exception that it cannot take, the program ends with
  today's panic. `start` throws `out_of_space`, as the call that makes the task does: one
  `catch` for both.
- **14. `vtr::callback<T>(begin)`** calls `begin(done)` and waits until somebody calls
  `done(value)`, or `done.fail(connection_failure(errc::timed_out))`, which the await
  throws; `fail` takes a kind of vtr's or a `std::exception_ptr`. Called within `begin`,
  it does not suspend. The first call counts. When making the T from `value` throws, the
  await throws that, and `done` nothing: the source has nobody to tell.

  *How `done` knows that the coroutine has gone.* It is no pointer but a number of 64
  bits: a place in a table of its thread, and the turn of that place. A wait takes a place
  and raises its turn by one; the answer, a stop or the frame's end gives the place back.
  A call looks its place up and does nothing unless the turn is still its own. So a late
  call finds a free place or another turn, never a frame, also when a new wait sits in the
  place it had. *Its limits.* A place that has used up its 2^32 - 1 turns is not given out
  again, so no number ever comes twice; the 16 bytes stay unused. The table belongs to
  one thread (one core): a `done` is called on the coroutine's own thread, never from
  another or from an interrupt handler, where it would look its number up in the wrong
  table. The first 32 waits of a thread have their places in the table itself, and more
  take memory from the default pool, doubling each time; it does not shrink before the
  thread ends. When it cannot grow, the await throws `out_of_space` and
  `begin` was not called.

  *What it costs.* `done` is 8 bytes and trivially copyable, so `[done, answer]` fits into
  a `std::function` with GCC's, Clang's and Microsoft's library, and a wait allocates
  nothing. There is therefore no second, unprotected form.

  *Taking it back.* `begin` may return a call, `return [&, id]() noexcept {
  loop.cancel(id); };`. It runs once if the wait ends without an answer.
  `exec::callback<T>(ex, stop, begin)` takes a token as well and gives an `io::result<T>`,
  `canceled` on a stop, so a limit, a race and a scope work around a program's own events.
  It goes on at the executor's next turn, since a stop runs where resuming is not allowed.
  Without an undo the source goes on after a stop and still holds what `begin` gave it: a
  copy of `done`, harmless, and any pointer into the awaiting frame, which is not. Such
  memory is lent only to a source that lets go of it in the undo.
- **15. `vtr::fixed_frames<Slots, Bytes>`** is memory for so many frames. One that is
  larger or one too many ends the program (decision 0295), and `largest()` says what was
  asked for, to choose `Bytes` by. It is for a program without a heap (a small chip), not
  a default.
- **16. `sync`.** `semaphore::take(stop)` gives a `turn` that goes back by itself, and is
  false when `stop` came first. `acquire` and `release` stay. `mutex::lock(stop)` is the
  same for a mutex, whose guard gets `operator bool`.
- **17. `sync::mailbox<T, N>`,** an item of its own in the plan and not built with the
  rest, brings to a task what another thread sends: `try_send` and
  `close` on the one side, never waiting, `co_await box.receive()` on the other. It is
  `spsc_ring`, `wake_flag` and a waiter, a source for the loop, in a header of its own.
  The thread rings `this_machine.bell()`. This closes `prepare_sleep()`'s five lines as
  well: the display becomes a task. An executor over `uring` or `iocp` needs their
  doorbells joined to it, and one sender is not many: both stay open as later items.
  Decision 0283 takes this up, with other names and with `sync::workers` beside it.
- **18. `time`.** `12_min`, and `_h _s _ms _us _ns`, for whole numbers, checked by the
  compiler, seen after `using namespace vtr`; `minutes()` and `hours()`.
  `time::text(took)` says `2.500 ms` as `log` does, and from a minute on `26 min 30 s`.
  `time::timer_queue<pot>` is `timer_heap` with the type kept: `first()`, `pop_expired`,
  and `move(pot, when)`. `timer_heap` keeps its name and is no template, since members are
  declared with it. `time::system_clock` is the standard library's monotonic clock.

### The five defects

- **19. `co_await m.lock();` warns** with Clang and GCC. GCC 14 is silent for a class
  returned by value, `[[nodiscard]]` or not, and warns for a reference with
  `[[gnu::warn_unused_result]]`. So the guard lies in the awaiter and the await gives
  `guard&&`. The price: `auto&& mine = co_await m.lock()` binds to what is gone at the
  semicolon; the comment says so. `channel::send` does the same with its result, so there
  a cast to `void` does not silence GCC, and `std::ignore =` does.
- **20. `channel::try_send`** gives `send_outcome::sent`, `full` or `closed`, and takes
  the value by reference: it is moved from only when it was sent. An enumeration does not
  convert to `bool`, so an old `if (c.try_send(x))` is a compile error, not a changed
  meaning.
- **21. `timer_node`** can be neither copied nor moved.
- **22. Durations refuse floating values:** `seconds(0.5)`, `d * 0.5` and `d / 0.5` do not
  compile.
- **23. `destroy()` in a `when_all`** destroys the children. Each leaves the row of its
  join when it ends, so what is still there at the end is what still runs. A child must
  not destroy the coroutine that awaits it, as no coroutine may destroy itself while it
  runs.

### The end of the old forms

Two forms of one thing are a stage, not the goal. Each old form is converted or narrowed
on its own, by whoever owns its callers (phase 12m has the list): `task_scope`,
`start_detached`, `when_all` and `when_any` with a source, `acquire` with `release`. Until
then the old header says in one line which call is the new one.

`ex.spawn(task)` stays, for a task that has no owner to wait for it and ends by itself or
lives as long as the executor: an accept loop's connections, a board's services. Where
somebody is there to wait, it is `with_scope`.

### Where it allocates, and how large

Bytes of a frame as the compiler asks for it, without the word that vtr adds behind it:
GCC 14 `-Og` and Clang 20 `-O2`, from a prototype of each call. "Caller" is the awaiting
coroutine with two tasks (three in `with_scope`) and nothing else; an empty one has 72
with GCC and 40 with Clang, one that sleeps 200 and 152. The frames of the tasks
themselves come on top; where Clang puts them into the caller, the caller's number
contains them.

| | frames of its own | each, GCC / Clang | caller, GCC / Clang | allocations with the tasks |
|---|---|---|---|---|
| `when_all`, today, no results | one a task | 64 / 48 | 144 / 432 | 4 / 2 |
| `when_all`, results | one a task | 72 / 56 | 176 / 464 | 4 / 2 |
| `exec::when_any`, today | 1, and two a task | | 152 / 728 | 7 / 2 |
| `exec::when_any(calls)` | one a task | 72 / 56 | 240 / 160 | 4 / 4 |
| `exec::when_all`, today | 1, and two a task | | 152 / 680 | 7 / 2 |
| `exec::when_all(calls)` | one a task | 80 / 64 | 248 / 160 | 4 / 4 |
| `task_scope`, today | one a started task | 88 / 64 | 200 / 176 | 6 / 6 |
| `exec::with_scope` | one a started task | 80 / 64 | 192 / 152 | 6 / 6 |
| `vtr::start(task, handler)` | 1 | 64 / 40, and the captures | | |
| `start_detached`, today | 1 | 88 / 64 | | |
| `io::within`, a sleep in it | none | | 320 / 272 | 0 |
| `io::within`, a task in it | none | | 240 / 184 | 1, the task |
| `vtr::callback<int>` | none | | 160 / 112 | 0, up to 32 waits a thread |
| `mailbox::receive` | none | | 224 / 168 | 0 |
| `exec::run`, `take`, `lock` | none | | | 0 |

The rows of `exec::when_all`, `when_any(calls)`, the scopes, `within`, `start` and
`callback` were measured on the calls as they landed. `callback` is 32 bytes larger than
its prototype, for the undo and a failure as well as the answer. In instructions the new
calls cost about what the old ones do with Clang (629.7 for 520.7 in `when_all`, 496.7 for
578.7 in `when_any`, 877.7 for 874.7 in a scope of three) and less with GCC; the README of
`executor` has the table.

### When something goes wrong

| | memory refused | stopped from outside | the waiting task destroyed first |
|---|---|---|---|
| `when_all` | throws `out_of_space` before any task runs | its tasks have their own tokens | its tasks are destroyed |
| `when_all(calls)`, `when_any`, `first_answer` | the same | every task sees the token; a race gives a false winner | the same |
| `with_scope` | `start` throws; the others stop, are waited for, then `out_of_space` | the scope's token follows the program's; leaves normally when all have ended | the same |
| `within` | the call throws, and the limit is taken back | the call's own "no" | the call and its timer go |
| `callback` | throws `out_of_space`; `begin` was not called | `exec::callback`: the undo, then `canceled` | the undo; `done` does nothing from then on |
| `start` | throws; the task never ran | the task's own token | nobody waits; the task owns itself |
| `run(launch)` | item 12's table | the program's token | not possible |
| `take`, `lock(stop)` | allocates nothing | a false turn or guard | a turn that was handed over goes to the next |
| `mailbox::receive` | allocates nothing | nothing received | the value stays in the box |

The other way round, when what is awaited goes first: a semaphore, mutex or channel that
is destroyed while a task waits panics, as today, and so does a mailbox. The event loop of
a `callback` may go at any time; if it had not called, the task waits until it is
destroyed.

Destroying a task in the middle of a stream operation is still a usage error (the owner,
2026-12-11: "abandoning an I/O should be a usage error in general"). Item 6 says what
happens to the frames, not that the bytes of a write may go. A program stops its tasks
and waits; every call above does it so.

### Decided without the owner

Claude's readings, reported to the owner with this record:

- `false` means "no answer" (item 4), so `within` around a yes-or-no question does not
  tell "no" from "the time was up". The alternative, that only an empty optional and an
  error are a "no", would refuse the commonest cancelable result of the tree, a `bool`.
- A race of two is 4 allocations with Clang where today's form has 2.
- A limit and a race always wait for what they stopped.

### What is not built, and stays open

- **An executor that names the tasks still running when it goes.** It needs a list, two
  words and its upkeep in every spawned task of every program. The assertion's text
  becomes a sentence that says what to do. With `with_scope` and `run(launch)` a newcomer
  no longer comes there.
- **`when_all` over a range.** `with_scope` with a loop covers it, without results.

## The target programs

They compile and run against the prototype, with GCC 14 and with Clang 20 under
AddressSanitizer and UBSan, and print the same. When built, they are the guides' programs.

### coro_target.cpp

```cpp
struct event_loop { ... }; // yours: call_after(milliseconds, callback) and run(), as today

// A question to a service, which calls back with the answer.
vtr::task<int> ask(event_loop& loop, int milliseconds, int answer) {
  co_return co_await vtr::callback<int>([&](auto done) {
    loop.call_after(milliseconds, [done, answer] { done(answer); });
  });
}

vtr::task<void> show_page(event_loop& loop) {
  const auto [cents, stock] = co_await vtr::when_all(ask(loop, 30, 1299), ask(loop, 20, 4));
  std::printf("%d ms: %d.%02d euros, %d in stock\n", loop.now, cents / 100, cents % 100, stock);

  const int days = co_await ask(loop, 15, stock > 0 ? 2 : 14);
  std::printf("%d ms: with you in %d days\n", loop.now, days);
}

int main() {
  event_loop loop;
  vtr::start(show_page(loop), [](const std::exception& e) { std::printf("no page: %s\n", e.what()); });
  std::printf("%d ms: the page waits, the program goes on\n", loop.now);
  loop.run();
}
```

```text
0 ms: the page waits, the program goes on
30 ms: 12.99 euros, 4 in stock
45 ms: with you in 2 days
```

The guide's second program puts the frames into memory of its own, a `vtr::fixed_frames`,
with a leading `std::allocator_arg_t, auto& memory` in each coroutine and
`std::allocator_arg, memory` in front of its arguments
(`libraries/core/coro/examples/coro_memory.cpp`).

### executor_target.cpp

```cpp
// True when the valve is open, false when `stop` came first.
task<bool> open_valve(exec::executor& ex, int turns, io::cancel_token stop) {
  for (int turn = 0; turn < turns; ++turn)
    if (!co_await ex.sleep_for(100_ms, stop))
      co_return false;
  co_return true;
}

// Stands in for a radio: what was said, or nothing when `stop` came first.
task<std::optional<const char*>> listen(exec::executor& ex, time::duration after, const char* word,
                                        io::cancel_token stop) {
  if (!co_await ex.sleep_for(after, stop))
    co_return std::nullopt;
  co_return word;
}

task<void> beacon(exec::executor& ex, io::cancel_token stop) {
  do
    std::puts("  beacon: here I am");
  while (co_await ex.sleep_for(200_ms, stop));
  std::puts("  beacon: off");
}

task<void> fly(exec::executor& ex, exec::open_scope& flight) {
  flight.start(beacon(ex, flight.token()));
  co_await ex.sleep_for(500_ms);
  std::puts("landed");
  flight.cancel();
}

task<void> launch(exec::executor& ex) {
  const bool open = co_await io::within(
      ex, 250_ms, [&](auto stop) { return open_valve(ex, 2, stop); });
  std::puts(open ? "the valve is open" : "the valve is stuck");

  const auto heard = co_await exec::first_answer(
      [&](auto stop) { return listen(ex, 40_ms, "go", stop); },
      [&](auto stop) { return listen(ex, 900_ms, "hold", stop); });
  if (heard)
    std::printf("%s: %s\n", heard.index == 0 ? "ground" : "crew", *heard.value);

  co_await exec::with_scope([&](exec::open_scope& flight) { return fly(ex, flight); });
  std::puts("everybody is home");
}

int main() { exec::run(launch); }
```

```text
the valve is open
ground: go
  beacon: here I am
  beacon: here I am
  beacon: here I am
landed
  beacon: off
everybody is home
```

The guide's second program does the same over real sockets, on Linux's ring and on
Windows's completion port from one source (`net` is `vtr::uring` or `vtr::iocp`):

```cpp
// What the shop at that address answers; nothing when it was stopped.
task<std::optional<lease>> ask(machine& m, io::ipv4_endpoint at, io::cancel_token stop) {
  auto stream = co_await net::connect(m, at, stop);
  if (!stream)
    co_return std::nullopt;
  auto sent = co_await stream->write(said("a lamp?"), stop);
  if (!sent.status)
    co_return std::nullopt;
  auto got = co_await stream->read(buffers.try_acquire(), stop);
  if (!got.status)
    co_return std::nullopt;
  co_return std::move(got.buffer);
}

task<void> shopping(exec::executor& ex, machine& m, io::ipv4_endpoint near_by,
                    io::ipv4_endpoint far_off) {
  show("in time", co_await io::within(ex, 500_ms, [&](auto stop) { return ask(m, near_by, stop); }));
  show("too late", co_await io::within(ex, 20_ms, [&](auto stop) { return ask(m, far_off, stop); }));

  // Nobody is at the first address: connect throws, and the race goes on.
  const auto first = co_await exec::first_answer([&](auto stop) { return ask(m, nobody, stop); },
                                                 [&](auto stop) { return ask(m, far_off, stop); },
                                                 [&](auto stop) { return ask(m, near_by, stop); });
  show("first of three", first.value);
}

task<void> town(exec::executor& ex, machine& m) {
  auto near_by = net::tcp_listener::listen(m, {here, 0});
  auto far_off = net::tcp_listener::listen(m, {here, 0});
  co_await exec::when_any(
      [&](auto) { return shopping(ex, m, near_by.local_endpoint(), far_off.local_endpoint()); },
      [&](auto stop) { return shop(ex, near_by, 5_ms, "9 euros", stop); },
      [&](auto stop) { return shop(ex, far_off, 200_ms, "7 euros", stop); });
}

int main() {
  machine m; // and m.init() for the ring, which can say no
  exec::run(m, town);
}
```

```text
in time: 9 euros
too late: no answer
first of three: 9 euros
  (the shop that says "7 euros" closes)
  (the shop that says "9 euros" closes)
```

### sync_target.cpp

```cpp
task<void> download(exec::executor& ex, sync::semaphore& site, int page) {
  const auto turn = co_await site.take(); // waits until fewer than two are at it
  co_await ex.sleep_for(100_ms);          // stands in for the network
  std::printf("page %d\n", page);
} // `turn` ends, however the function does, and the next page has it

task<void> download_all(exec::executor& ex) {
  sync::semaphore site(ex, 2);
  co_await exec::with_scope([&](exec::open_scope& pages) {
    for (int page = 1; page <= 6; ++page)
      pages.start(download(ex, site, page));
  });
  std::puts("all here");
}

int main() { exec::run(download_all); }
```

And what another thread sends (this one ran in an earlier form of the prototype, under
ThreadSanitizer, with the machine and the box as below but without these names):

```cpp
task<int> show(sync::mailbox<level, 64>& levels) {
  int shown = 0;
  while (const auto now = co_await levels.receive()) // until the sound thread closes it
    ++shown;
  co_return shown;
}

int main() {
  exec::this_machine machine;
  exec::executor ex(machine);
  sync::mailbox<level, 64> levels(ex, machine.bell());
  std::thread sound(play, std::ref(levels)); // levels.try_send(now), and close() at the end
  std::printf("%d levels shown\n", exec::run(ex, show(levels), machine, levels));
  sound.join();
}
```

### time_target.cpp

```cpp
struct pot : time::timer_node { // the place in the list is part of the pot
  const char* what;
  pot(const char* name, time::instant done) : what(name) { when = done; }
};

int main() {
  const time::system_clock clock;
  const time::instant noon = clock.now();
  pot rice("rice", noon + 12_min);
  pot eggs("eggs", noon + 4_min);
  pot soup("soup", noon + 25_min);

  time::timer_queue<pot> stove;
  stove.insert(rice);
  stove.insert(eggs);
  stove.insert(soup);

  stove.erase(rice);                  // somebody took it off early
  stove.move(soup, soup.when + 90_s); // the soup needs longer
  std::printf("look first after the %s\n", stove.first()->what);

  while (const pot* next = stove.first()) {
    const time::instant now = next->when; // a real kitchen sleeps until then
    while (const pot* done = stove.pop_expired(now))
      std::printf("%s: %s\n", time::text(now - noon).c_str(), done->what);
  }
}
```

```text
look first after the eggs
4 min: eggs
26 min 30 s: soup
```

## Consequences

- A newcomer learns one form, `[&](auto stop) { return task(stop); }`, and the rule that
  nothing is left behind. `cancel_source`, `linked_cancel_source`, `deadline`, `drain`,
  `join` and `detached_hook` move from the first pages of the guides to the reference.
- There are two of some things: `task_scope` and `with_scope`, `start_detached` and
  `start`, two forms of `exec::when_all` and `when_any`. The guides show the new ones
  only, and the old ones go one by one ("The end of the old forms").
- The two forms of `when_any` agree: whoever ends first wins, and a throw ends the race.
- With Clang the tasks of a race are frames of their own, because a call through a
  lambda is not put into the caller: 4 allocations where today's form has 2, and a caller
  of 176 bytes in place of 728. With GCC it is 4 in place of 7.
- `io::within` changes in `async-io`, only by compiling what did not.
- A program that awaits callbacks from other threads cannot use `callback`; until the
  mailbox is built it uses a queue and a doorbell, as today.

The order of building: the five defects; `run(launch)`, `executor(machine)` and the
literals; `when_all` with results; `with_scope`; `within` and the races; `start` and
`callback`; `take`, `lock(stop)` and `send`; `text`, `timer_queue` and `system_clock`;
`fixed_frames` and the allocator forms. The mailbox is an item of its own after them.

## Evidence

2026-12-25, Ryzen 9 5950X under WSL2, GCC 14 and Clang 20, prototypes outside the tree.

- **Sizes:** the tables above, from the `operator new` of each frame.
- **`callback`** (GCC 14 `-Og`, Clang 20 `-O2`, both under AddressSanitizer, and the
  Windows build): 1,000 waits through a `std::function` in a `std::multimap` made 1.00
  calls of `operator new` each, the map's own node; 15,000 at once were all answered. A
  coroutine was destroyed, a second one got its place in the table with another turn, and
  then the first one's `done` was called: the second still waited, and got its own answer.
  A second `done`, one within `begin`, `fail` with a kind and with a `std::exception_ptr`,
  and the undo on `destroy()` and on a stop did what item 14 says.
- **Races:** each cell of item 9's table, with the same results in the same four builds.
  Each of the 6 frames of a race of three refused in turn: `out of space`, no task ran,
  no frame and no timer was left.
- **`run`:** each row of item 12's table. `launch`, or its task, threw while two spawned
  tasks looped: the program ended with `the program threw "no fuel", and 2 spawned task(s)
  still run`.
- **Real sockets:** the second program of the executor's guide printed the same lines over
  io_uring (GCC, Clang, AddressSanitizer) and over a completion port on Windows.
- **Destroyed first:** a coroutine that waited in a `with_scope` holding a `when_all`, a
  `when_any` and a `callback` was destroyed with 14 frames alive (12 with Clang). None was
  left, no timer was armed, and the callback that came later did nothing. AddressSanitizer
  with both compilers, UBSan with Clang.
- **A scope left early:** four tasks, the third task's frame refused: two were stopped,
  and `out_of_space` came out. The second failing after 2 s: one had ended, two were
  stopped, and its failure came out at 2 s. Stopped from outside at 3 s: left normally. No
  frame was left in any.
- **Item 23 in today's `when_all`:** a child gets no new member. The object file of one
  `when_all` of two tasks goes from 14760 to 14771 bytes with Clang `-Os`, 16747 to 16511
  with `-O2`, and 17595 to 17418 with GCC `-O2`. A parent destroyed with one child still
  waiting leaves no frame, where today it panics.
- **What landed first** (`run`, the literals, `when_all`, `with_scope`, `within`, the
  races): hello_web is +0 in every section on kvm-x86_64 and qemu-aarch64. The mutations
  are in the four components' `tests/mutations.json`.
- **What landed second** (`callback`, `start`, `fixed_frames`, `take`, `lock(stop)`, `send`,
  `text`, `timer_queue`): `coro_callback_test` calls a `done` after its place in the table
  was used again, and the second wait still gets its own answer. `sync_dropped_1` to `_3`
  compile a dropped lock, turn and send, and want the warning, with GCC and Clang.
  `io::within` goes around `take` and `lock` as they are, since a turn and a guard have
  `has_value()`.
- **Item 19:** seven forms of an awaiter compiled with both. GCC 14 warned for an `int`
  and for a reference, each with the GNU attribute, and for nothing else; Clang for all
  seven.
- **Item 17:** 100,000 levels from a thread to a task, three runs each with GCC, Clang and
  ThreadSanitizer: every level shown or counted as left out, in order, no report.
- **Callers of the changed calls:** `sync::channel` and `sync::mutex` have none outside
  `sync`. A search found no floating value given to `time::seconds` and its siblings, and
  no copied `timer_node`; only a build of the tree will prove both.
