# 0283: Work from another thread: its values and its answers are awaited

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-28
- Phase: 12m (`sync`'s item)
- Governs: `libraries/core/sync/`, `libraries/io/executor/`, `libraries/io/simulation/`,
  `libraries/net/network-testing/`, `hal/linux/uring/`, `hal/linux/net-linux/`,
  `hal/windows/iocp/`, `hal/windows/net-windows/`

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
task<void> show(exec::program& here) {
  sync::mailbox<reading> readings(here);
  readings.start([](auto& out) {        // on a thread of its own
    thermometer probe("/dev/ttyUSB0");  // blocks, and may throw
    while (out.send(probe.next()))      // false: nobody listens any more
      ;
  });
  while (const auto now = co_await readings.receive()) // until the thread is done
    draw(*now);
} // the thread is told, and joined: a probe that never answers holds the program here

int main() { exec::run(show); }
```

A chat bot, whose library sometimes takes far too long:

```cpp
std::string ask(std::string question); // blocks

task<void> answer(net::system_network& net, sync::workers& crew, chat& room, std::string q) {
  const auto said = co_await io::within(net.loop(), 5_s, [&](auto stop) {
    return crew.run_with_copies(stop, ask, q); // after five seconds, whatever `ask` does
  });
  co_await room.say(said ? *said : "I do not know.");
}
```

A thread that is not the program's own, such as a sound driver's:

```cpp
sync::mailbox<level> levels(here);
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

**A `run` that returns at the limit, the job still running.** The job's work is a lambda,
and what it refers to lies in the frame that would then go. That is a use after free in
the first program that anybody writes with it. `asyncio` and `tokio` return at the limit
since their jobs own what they use; item 3 is that form, under a name of its own.

**A stopped `receive` that still gives what is in the box**, as a `channel` does. A
channel's senders are tasks that the same stop reaches. A thread goes on, and one that is
faster than the reader keeps the box from ever being empty: a trial read 6,189 values
after the stop and would have gone on. Refused: the stop counts first, and the values stay
in the box for the next `receive`.

## Decision

- **1. `sync::workers crew(here, threads = 1)`** owns that many threads; for a number
  below one it has one, since `hardware_concurrency() - 1` can say 0. With one, jobs run
  one at a time and in order, which is what a library that is not safe for threads needs.
  `co_await crew.run(work)` gives what `work()` returned, or throws what it threw. The
  answer is a value that can be moved. Jobs over the number wait in line, without a limit:
  each lies in the frame of the task that waits for it.
- **2. `co_await crew.run(stop, work)`** gives an `io::result<T>`, and the same one when
  `work` gives an `io::result` itself. A stop takes a job out of the line, and it says
  `canceled`. A job that has begun cannot be taken back, since it uses the task's
  variables: the task waits for it, and its answer counts. A job written as
  `[&](sync::stop_asked stop)` can look at `stop` between two steps and return early.
- **3. `co_await crew.run_with_copies(stop, function, arguments...)`** is the form for a
  time limit. The job owns all that it uses: a function, or a lambda without captures, and
  copies of the arguments. So a stop ends the wait at once, with `canceled`, also when the
  job has begun. The thread finishes it alone, and what it gives or throws is dropped. A
  call that hangs keeps its thread, so the number of threads is how many may hang. The job
  is allocated, once.
- **4. `sync::mailbox<T, N = 64> box(here)`** holds N values. `co_await box.receive(stop)`
  gives the next one in an `optional`. It is empty when `stop` came, also when there are
  values, which stay; or when every sender has gone and nothing is left. One task receives
  at a time; a second one that would wait panics.
- **5. `box.start(work)`** runs `work(out)` on a thread that the box owns. What it throws
  comes out of `receive()` in its place, after the values that it had sent; the other
  threads go on, and `receive` can be called again. Each failure comes out once. One that
  nobody received is a line on the standard error when the box goes: a panic would end a
  program that had finished well, and silence would hide why a sensor said nothing. The
  box first says that nobody listens, then joins.
- **6. `box.make_sender()`** is for a thread that is not the box's. It is called where the
  box is, before that thread begins, and the thread is given the `sender`; on any other
  thread it panics. A `sender` moves and is not copied: a copy left behind in the program
  would keep the box open for good. Any number of them may send, and each one's values
  stay in order.
- **7. `out.try_send(value)`** never waits: `sent`, `full` or `closed`, and it moves from
  `value` only when it was sent. **`out.send(value)`** waits for room and is false when
  nobody listens any more. In a job of a crew, or on a thread of another box, it is also
  false when the box is full and that work is to stop: the thread that would wait for ever
  is woken by whoever stops it. **`out.closed()`** asks whether nobody listens, for work
  that sends rarely. `send` on the loop's own thread, which would wait for itself, panics
  when the box is full.
- **8. Whoever stands still says so.** When the end of a box or a crew, or the end of a
  task whose job runs, has waited three seconds for a thread, one line on the standard
  error names the file and line where the box or crew was made. So does a job without a
  stop that has waited as long in `send`, once for each box. The text is in the source
  file that only programs with threads link.
- **9. A program that takes neither** gets no byte: two headers of their own, and the code
  that starts threads in a source file that an image does not build. In an image the
  headers are an `#error` that names the rings.
- **10. `here` is a program or a network**: something with `loop()`, its executor, and a
  `doorbell_for(here)`, which gives a doorbell with `ring()`, for any thread, and an
  awaitable `wait()`. A network of `net::run` is one. `crew(ex, machine)` takes the two
  apart, for a program with its own ring or port: `iocp::port` and `uring::ring` have a
  `doorbell_for` beside their doorbells.
- **11. `exec::program`** is that for a program with neither sockets nor a ring: the
  system's clock, a semaphore in place of the sleep, and the loop. `exec::run(show)` makes
  it when `show` takes one. `this_machine` stays as it is.
- **12. In a simulation** (`sim::world`) there are no threads. `workers` runs each job on
  the loop, in order, in no virtual time, so a composition's twin is the same program. A
  task takes the thread's part of a mailbox with `make_sender` and `try_send`; `start`
  panics with a sentence that says so.

### How it works

What the threads and the loop share is one block of memory: the ring, the wake flag, and
counts of who still holds it. It goes with the last holder. A coroutine waits on the
doorbell while somebody could ring it, and wakes the task that receives. A stopped or
destroyed `receive` is then a matter of the loop alone, and needs nothing from the kernel.
A box that never had a sender, or a crew without a job, has nobody who could ring: when
all tasks of an `exec::program` wait then, it panics as `this_machine` does. A ring, a
port or a network cannot know that, and sleeps.

A failure carries its place, the number of values pushed before it, and lies in memory
that was made with the thread. `receive` looks for one with one load.

Each thread that we start knows the work that it does. A `send` that has to wait puts
itself there first, so whoever asks that work to stop also wakes it.

A sender rings only when the receiver sleeps. A box that goes first bars the doorbell,
waits for the threads that are ringing at that moment (one system call), and then closes
it.

A `send` that finds the box full says so in the shared block, looks once more, rings, and
sleeps. The loop hears the bell and wakes it when there is room. When there is none yet,
it notes that on its own side, and the next `receive` rings. So a `receive` pays for
waiting senders with one test of a plain `bool`.

### Where it allocates, and how large

Bytes on 64-bit Linux, of the library with GCC 14.

| | allocates | in the frame that has it |
|---|---|---|
| `box.receive()` of an `int` | nothing | 72 |
| `crew.run(work)`, a reference in, an `int` out | nothing | 144 |
| `crew.run(stop, work)` | nothing | 144 |
| `crew.run_with_copies(stop, f, ...)` | the job, once | 72 |
| `sender::try_send`, `send` | nothing | |
| `mailbox<int, 64>` | when made: the shared block (1216) and one frame | 176 |
| `workers` | when made: one frame, its state, the threads' stacks | 88 |
| `box.start` | the thread | |

### When something goes wrong

| | `mailbox` | `workers` |
|---|---|---|
| Too much at once | `try_send`: `full`, the value stays with the thread; `send` waits | jobs wait in line |
| The thread throws | `start`: out of `receive()`, after what it had sent; the others go on. A thread of the program's own: as without a box, the program ends | out of `run`; dropped when `run_with_copies` was stopped |
| Two threads throw | each comes out, in turn | each out of its own `run` |
| Nobody receives a failure any more | a line on the standard error when the box goes | cannot happen |
| The thread ends | its sender goes with it; after the last, `receive` gives what is left, then empty | cannot happen |
| The receiver stops (`stop`) | empty at once; the values stay in the box | in line: `canceled`. Begun: `stop_asked`, a waiting `send` wakes, then its answer. `run_with_copies`: `canceled` at once |
| The receiving task is destroyed | the values stay in the box | in line: the job is dropped. Begun: the loop stands still until it ends, because the job uses the frame. `run_with_copies`: at once |
| The object goes while a thread is at it | `send` and `try_send` say no from then on, a waiting `send` wakes; threads of `start` are joined | jobs that were left behind are asked to stop, and joined |
| The values that are left in the box | destroyed on the loop's thread. One that is sent while the box goes may be destroyed on a sender's thread, so a value that belongs to one thread is not sent from another | |
| The object goes while a task waits for it | panic | panic |
| No memory, or no thread, when made | those that began are joined, then `out_of_space` | the same |
| The doorbell's wait is refused for want of memory | it looks again a millisecond later | the same |
| A signal comes (Linux) | our threads block what their maker blocks, as `std::thread` has it. Blocking more would be inherited by a program that a job starts, which neither Ctrl-C nor `kill` could then end. So a handler may run on one of them, and a library's `poll` there may say `EINTR` | the same |
| `fork()` | the child has none of the threads: `exec` or `_exit` there, as after every `fork` with threads | the same |
| A job or thread calls `exit()` | the program ends there and then: static objects are destroyed on that thread, the loop's tasks are not | the same |

### Written wrongly

| What is written | What happens |
|---|---|
| `crew.run(shrink(large))` | does not compile: "run takes something to call" |
| `crew.run(work);` without `co_await` | a warning; the job never runs |
| a job that is a coroutine, `[&] { return fetch(page); }` | does not compile: its task belongs to the loop |
| a job that gives a reference, or what cannot be moved | does not compile: "a job gives its answer by value" |
| `crew.run(stop, work)` with a time limit | the limit ends with the job, not before. The guide's program with a limit has `run_with_copies` |
| `crew.run_with_copies(stop, [&] { ... })` | does not compile: "the function captures nothing; pass what it uses as arguments" |
| `crew.run_with_copies(stop, ask, &text)`, a pointer, or a `string_view` | the view does not compile. A pointer does, for a library's handle: what it points to has to outlive the crew. A pointer to text, as `c_str()` gives, does not |
| `crew.run_with_copies(stop, sum, samples)`, an array of the task | does not compile: only its address would be copied. A string literal is an array too and nothing tells it from a variable, so it is refused as well. `std::array`, `std::vector` or `std::string` |
| a job with a stop that gives `std::expected<T, own_error>` | does not compile: within the `io::result`, `if (answer)` would be true for a job that failed. It throws, or gives an `io::result` |
| in a scope, a job that waits in `send`, started with `run(work)` | nobody can ask it to stop, so a scope whose other task throws waits until somebody empties the box. After three seconds a line on the standard error names the box and `run(scope.token(), work)`, the form for a job that sends |
| `auto out = box.make_sender();` in the task, and a thread that uses `out` by reference | the box stays open when the thread is done, and `receive` waits for ever. Nothing notices: a sender does not know on which thread it lies. `[out = box.make_sender()]` moves it |
| `exec::run([](auto& here) ...)` with a box | does not compile: `here` is an executor then. The message says to write `exec::program&` |
| `workers(here, 0)` | one thread |
| `make_sender()` on the new thread | panics, and says where to call it |
| `receive` from a box that never got a sender | an `exec::program` panics when nothing else can happen; with a ring, a port or a network the task waits |
| `out.send(value);`, the answer dropped | a warning |
| `if (out.try_send(value))` | does not compile, as with `channel` |
| `std::jthread t(play, out)`, a copy | does not compile; `make_sender()` for each thread |
| `out.send` from a task of the loop | panics when full, and says to use a `channel` |
| `out.send` from a task of another thread's loop | when the box is full, that whole loop stands still until there is room, as at any call that blocks. Nothing can tell a loop's thread from another one. The form there is `try_send`, which says `full` |
| `co_await crew.run(...)` of a job that sends to a box which the same task empties | waits for ever once the box is full. `box.start` is the form for it, and the guide says so |
| a job that touches what the loop's tasks use meanwhile | a data race, as with any thread. Nothing finds it but ThreadSanitizer |
| a thread of `start` that blocks for good in somebody's library | the end of the box waits for ever. Nothing can end such a call |
| a box or a crew that outlives its ring or port | use after free, as with a socket |

## Consequences

- Threads come into `sync`, whose README said "freestanding". The headers of today stay
  so; the two new ones need a system with threads. An image with several cores keeps the
  rings.
- The end of a box or a crew can hold up the loop, for as long as the job that runs. The
  alternatives were memory that a thread still uses, or a thread that outlives `main`. The
  guide says so beside the sensor's program, where somebody meets it.
- 12m's "wanted a `channel` between two executors" is met on one side. The receiving loop
  awaits, and a box in each direction carries requests and answers. The sending loop has
  `try_send` and no `send` that it can await: room is made on the other core, so the
  sender would need its own machine's doorbell for it. That half stays open in the plan.
- A `sender` cannot go into a `std::function`, which wants to copy;
  `std::move_only_function` takes it.
- Decision 0252 item 17's names change: no `close()`, since the end of the last sender is
  one, and no box in the arguments of `run`.
- `uring`, `iocp`, the two networks and the network that a test makes up get one function
  each, `doorbell_for`; `executor` and `simulation` get a header.

## Evidence

The library's tests are listed in `libraries/core/sync/README.md`, "Verification", and its
speed is under "Benchmarks" there. A second reader of the built library ran stops, ends
and destructions at random moments, 60,000 rounds under ThreadSanitizer, and found no
fault in the hand-over. Of what the reader found, an array whose address was copied, a
blocked signal that a child program inherited, and a job that waited in `send` without a
word changed the design.

Before that, 2026-12-28, Ryzen 9 5950X under WSL2, a first prototype outside the tree,
GCC 14 and Clang 20. These numbers are its, not the library's:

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
- A fresh reader ran the shared block in every schedule of two senders and the loop with
  up to two preemptions, sequentially consistent and under TSO: nothing lost, nothing
  written after it was freed. What the reader found lay at the ends, and changed the
  design: a `send` in a job that was stopped waited for ever, two threads that threw lost
  both failures, a limit did not limit, `make_sender` on the new thread lost a value, and
  the sleep of the machine could lose a ring under TSO.
