# 0283: Work from another thread: its values and its answers are awaited

- Status: proposed
- Date: 2026-12-28
- Phase: 12m (`sync`'s item)
- Governs: `libraries/core/sync/`, `hal/windows/iocp/`

## Context

A program runs on one event loop: a web page, a chat bot, a display. One thing in it does
not fit there. A photo takes half a second to shrink, a library blocks until its sensor
answers, a sound driver calls from a thread of its own. Today such a program needs an
`spsc_ring`, a `wake_flag`, the doorbell of its ring or port, and five lines around
`prepare_sleep()` in the right order; `iocp`'s guide writes its own `elsewhere()` for it.
Its author is no expert in threads.

Decision 0252 item 17 sketched `sync::mailbox<T, N>` and left open: more than one sender,
an executor over `uring` or `iocp`, a full box, and every end but the ordinary one. This
record answers those, and asks first what the user wants to write.

The owner's questions to any async code: "Where is it allocating? How large is its
coroutine object? Is error handling simple?" A program that takes none of this gets no
atomic, no field and no byte more.

### The programs

A page whose thumbnails are made on other threads:

```cpp
struct album {
  photos& shelf;
  sync::workers& painters;
};
task<web::jpeg> thumbnail(album& here, int number) {
  const photo& large = here.shelf.at(number);
  co_return co_await here.painters.run([&] { return shrink(large, 200); }); // half a second
}
struct album_api : web::routes<web::get<"/thumbnail/{number}", thumbnail>> {};

int main() {
  photos shelf("holiday");
  net::run([&](auto& net) -> task<void> {
    sync::workers painters(net, 4); // four threads, ended and joined at the brace
    album here{shelf, painters};
    co_await web::serve<album_api>(net, here);
  });
}
```

A sensor whose library blocks, and a display:

```cpp
task<void> show(exec::executor& ex, exec::wakeable_machine& machine) {
  sync::mailbox<reading> readings(ex, machine);
  readings.start([](auto& out) {        // on a thread of its own
    thermometer probe("/dev/ttyUSB0");  // blocks, and may throw
    while (out.send(probe.next()))      // false: nobody listens any more
      ;
  });
  while (const auto now = co_await readings.receive()) // until the thread is done
    draw(*now);
} // the thread is told, and joined

int main() { exec::run(show); }
```

A thread that is not the program's own, such as a sound driver's:

```cpp
sync::mailbox<level> levels(ex, machine);
driver.on_block([out = levels.make_sender()](const block& b) {
  if (out.try_send(loudness(b)) == sync::send_outcome::full) // never waits
    ++left_out;
});
```

## Alternatives

**A mailbox alone.** The first program then needs a queue of jobs, a thread that takes
from it, a box back, a number on each job to find who asked, and a way for an exception to
travel. That is forty lines, and each has a race in it. A mailbox is enough for a stream
and not for "compute this over there and give me the answer here": both are built.

**`co_await vtr::elsewhere(work)`, a new thread for each call.** The shortest of all, and
no object to own. A hundred requests are then a hundred threads, and nothing says so.
Refused: the number of threads is the one thing that the program has to choose, so it is
written where they are made.

**One hidden pool for the process** (as `std::async` and others have). Somebody owns it
after `main`, a library cannot know its size, and a test cannot take it away. Refused.

**The mailbox as an event source** (item 17's sketch,
`exec::run(ex, show(levels), machine, levels)`). The program names each box a second time,
`exec::run(launch)` has no place for it, and a box that is forgotten there makes the
program wait for ever. Refused.

**The executor woken by any thread** (`ex.post_from_thread(node)`). It is one doorbell for
all, but it puts an atomic, and a branch in each turn, into every program's executor.
Refused by pay-for-use.

**A box that the threads hold by reference**, as in the sketch. It is destroyed while a
thread sends, when the receiver returns early or throws, and nothing notices. Refused: the
threads hold a `sender`, which keeps what they touch alive.

**`receive` waits on the doorbell itself.** No coroutine and no allocation for the box.
But a stopped or destroyed `receive` then ends an operation of the kernel each time, and
the type of the box names its machine. Refused.

**`spsc_ring` for one sender, `mpsc_ring` for several.** A type that is right for one
thread and corrupts memory with a second is what this library must not give a novice. One
uncontended compare-and-swap a value is the price; the rings stay for who counts it.

## Decision

- **1. `sync::workers crew(ex, machine, threads = 1)`** owns that many threads. With one,
  jobs run one at a time and in order, which is what a library that is not safe for
  threads needs. `co_await crew.run(work)` gives what `work()` returned, or throws what it
  threw. Jobs over the number wait in line, without a limit: each lies in the frame of the
  task that waits for it.
- **2. `co_await crew.run(stop, work)`** gives an `io::result<T>`. A stop takes a job out
  of the line, and it says `canceled`. A job that has begun cannot be taken back: the task
  waits for it, and its answer counts. A job written as `[&](sync::stop_asked stop)` can
  look at `stop` between two steps and return early. So `io::within` and
  `exec::with_scope` work around a job, and a limit that comes while it runs ends with the
  job, not at once.
- **3. `sync::mailbox<T, N = 64> box(ex, machine)`** holds N values. `co_await
  box.receive(stop)` gives the next one in an `optional`, as `channel` does. It is empty
  when `stop` came, or when every sender has gone and nothing is left. Before there was a
  first sender it waits. One task receives at a time; a second one that would wait panics.
- **4. `box.start(work)`** runs `work(out)` on a thread that the box owns. What it throws
  comes out of `receive()`, once, after the values that were sent before. The box ends in
  the right order by itself: it first says that nobody listens, then joins.
- **5. `box.make_sender()`** is for a thread that is not the box's. A `sender` moves and
  is not copied: a copy left behind in the program would keep the box open for good. Each
  thread gets its own. Any number of them may send, and each one's values stay in order.
- **6. `out.try_send(value)`** never waits: `sent`, `full` or `closed`, and it moves from
  `value` only when it was sent. **`out.send(value)`** waits for room and is false when
  nobody listens any more. **`out.closed()`** asks that alone, for work that sends rarely.
  `send` on the loop's own thread, which would wait for itself, panics when the box is
  full.
- **7. A program that takes neither** gets no byte: two headers of their own, and the code
  that starts threads in a source file that an image does not build.
- **8. A machine is `wakeable`** when `doorbell_for(machine)` gives something with
  `ring()`, for any thread, and an awaitable `wait()`. `iocp::port` and `uring::ring` get
  that function beside their doorbells; a program's own loop can have one. A network of
  `net::run` has it too, so `sync::workers crew(net)` works there.
- **9. `exec::wakeable_machine`** is `exec::this_machine` with a semaphore in place of the
  sleep, for a program with neither sockets nor a ring. `exec::run(show)` makes it when
  `show` takes one. `this_machine` stays as it is.
- **10. In a simulation** (`sim::world`) there are no threads. `workers` runs each job on
  the loop, in order, in no virtual time, so a composition's twin is the same program. A
  task takes the thread's part of a mailbox with `make_sender` and `try_send`; `start`
  panics with a sentence that says so.

### How it works

What the threads and the loop share is one block of memory: the ring, the wake flag, and
counts of who still holds it. It goes with the last holder. A coroutine waits on the
doorbell for as long as the box lives, and wakes the task that receives. A stopped or
destroyed `receive` is then a matter of the loop alone, and needs nothing from the kernel.

A sender rings only when the receiver sleeps. A box that goes first bars the doorbell,
waits for the threads that are ringing at that moment (one system call), and then closes
it.

A `send` that finds the box full says so in the shared block, looks once more, rings, and
sleeps. The loop hears the bell and wakes it when there is room. When there is none yet,
it notes that on its own side, and the next `receive` rings. So a `receive` pays for
waiting senders with one test of a plain `bool`.

### Where it allocates, and how large

Bytes on 64-bit Linux, from the prototype with GCC 14 `-O2`; an empty `task<int>` there
has a frame of 120.

| | allocates | in the frame that awaits | the whole frame |
|---|---|---|---|
| `box.receive()` of 8 bytes | nothing | 72 | 240 |
| `crew.run(work)`, a reference in, an `int` out | nothing | 104 | 264 |
| `crew.run(stop, work)` | nothing | 104 | 288 |
| `sender::try_send`, `send` | nothing | | |
| `mailbox<level, 64>` | when made: the shared block (1216) and one frame | 72 | |
| `workers` | when made: one frame, its state, the threads' stacks | | |
| `box.start` | the thread | | |

### When something goes wrong

| | `mailbox` | `workers` |
|---|---|---|
| Too much at once | `try_send`: `full`, the value stays with the thread; `send` waits | jobs wait in line |
| The thread throws | `start`: out of `receive()`, after what was sent. A thread of the program's own: as without a box, the program ends | out of `run` |
| The thread ends | its sender goes with it; after the last, `receive` gives what is left, then empty | cannot happen |
| The receiver stops (`stop`) | empty; the values stay in the box | in line: `canceled`. Begun: `stop_asked`, then its answer |
| The receiving task is destroyed | the values stay in the box | in line: the job is dropped. Begun: the loop stands still until it ends, because the job uses the frame |
| The object goes while a thread is at it | `send` and `try_send` say no from then on, a waiting `send` wakes; threads of `start` are joined | idle threads are joined |
| The object goes while a task waits for it | panic | panic |
| No memory, or no thread, when made | `out_of_space` | the same |
| The doorbell's wait is refused for want of memory | it looks again a millisecond later | the same |

### Written wrongly

| What is written | What happens |
|---|---|
| `crew.run(shrink(large))` | does not compile: "run takes something to call" |
| `crew.run(work);` without `co_await` | a warning; the job never runs |
| a job that is a coroutine, `[&] { return fetch(page); }` | does not compile: its task belongs to the loop |
| `out.send(value);`, the answer dropped | a warning |
| `if (out.try_send(value))` | does not compile, as with `channel` |
| `std::jthread t(play, out)`, a copy | does not compile; `make_sender()` for each thread |
| `out.send` from a task of the loop | panics when full, and says to use a `channel` |
| `co_await crew.run(...)` of a job that sends to a box which the same task empties | waits for ever once the box is full. `box.start` is the form for it, and the guide says so |
| a job that touches what the loop's tasks use meanwhile | a data race, as with any thread. Nothing finds it but ThreadSanitizer |
| a thread of `start` that blocks for good in somebody's library | the end of the box waits for ever. Nothing can end such a call |
| a box or a crew that outlives its ring or port | use after free, as with a socket |

## Consequences

- Threads come into `sync`, whose README said "freestanding". The headers of today stay
  so; the two new ones need a system with threads. An image with several cores keeps the
  rings.
- The end of a box or a crew can hold up the loop, for as long as the job that runs. The
  alternatives were memory that a thread still uses, or a thread that outlives `main`.
- A `sender` cannot go into a `std::function`, which wants to copy;
  `std::move_only_function` takes it.
- Decision 0252 item 17's names change: no `close()`, since the end of the last sender is
  one, and no box in the arguments of `run`.
- `uring` gets one function, `doorbell_for(ring&)`, and nothing else.

## Evidence

2026-12-28, Ryzen 9 5950X under WSL2, a prototype outside the tree of `mailbox`, `workers`
and `wakeable_machine`, GCC 14 and Clang 20, not yet tested beyond this:

- 200,000 values through a box of 64 with `send` arrived all and in order, also under
  ThreadSanitizer; a receiver that left early ended a thread that was waiting for room; an
  exception came out of `receive` and of `run`; a stopped `run` said `canceled`.
- The same mailbox and workers ran over `uring::ring` with its doorbell as it is.
- First times at a load of 6 to 10, so only their size counts, GCC and Clang: `try_send`
  and `receive` on one thread 13 and 25 ns, a value between two threads 36 and 110 to 160,
  a `run` of nothing there and back 22 to 28 µs, a box made and gone 60 to 75 ns.
- Looked for and not found: a `uring::doorbell` that is destroyed while its read is in the
  kernel lends it memory that is gone. By reading, a kernel without deferred task work
  could still write there. With those set-up flags refused, 0 of 1000 tries did.
