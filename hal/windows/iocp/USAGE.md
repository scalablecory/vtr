# iocp: serve many connections from one Windows thread

A server on Windows that waits for a hundred clients has a hundred conversations half
done. With a blocking socket and a thread for each, the code is easy to read, and closing
it down is not: a thread that sits in `recv` hears nobody but its client. With an I/O
completion port, one thread serves them all, and each conversation becomes a set of
`OVERLAPPED` structures and a `switch` over what has just completed. With this library, a
conversation is a function again. It says `co_await` where it waits, and any wait can have
a time limit.

**Look at the others first.**

- **For a few connections, take blocking sockets.** They need no library, and they are as
  quick: on a Ryzen 9 5950X, sending and receiving a small UDP packet took 5.4 µs with
  them and 5.5 µs here, both ends in one program.
- **[Asio](https://think-async.com/Asio/)** uses a completion port on Windows too, has
  coroutines, and has been in use for many years. It looks up host names, talks to pipes,
  handles Ctrl+C, and lets several threads run one loop. This library does none of that.
  If you need several threads for one loop, take Asio.
- **The completion port itself** also lets several threads serve it, and gives you all of
  Winsock, `TransmitFile` for one.

What speaks for this one: a port has one thread, so what your connections share needs no
lock. That is enough while your program mostly waits, and too little when it computes. A
read or a write makes no coroutine frame. And [vtr's HTTP
server](../../../libraries/net/http/README.md), its TLS and its DNS resolver run over
these sockets. We have not measured it against Asio.

## A first program

A restaurant's order desk. Tills connect, send an order and get a receipt.

<!-- example: examples/iocp_first.cpp -->
```cpp
// The order desk of a restaurant. A till connects, sends an order and gets a receipt. The
// desk serves all tills at once, on one thread. Two tills are in this program too, so that it
// runs alone.
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

constexpr io::ipv4_address this_machine = io::ipv4_address::from_octets(127, 0, 0, 1);

std::string_view text_of(const vtr::lease& buffer) {
  return {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
}

// Sends the text, and that nothing comes after it.
vtr::task<void> say(iocp::tcp_stream& to, vtr::lease buffer, std::string_view text) {
  buffer.clear();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await to.write(std::move(buffer), {}, io::write_option::flush_and_shutdown_write);
}

// What the other end says until it has said all, or until the buffer is full.
vtr::task<vtr::lease> hear(iocp::tcp_stream& from, vtr::lease buffer) {
  while (!buffer.spare().empty()) {
    auto got = co_await from.read(std::move(buffer));
    buffer = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      break;
  }
  co_return buffer;
}

struct desk {
  vtr::exec::executor& loop;
  iocp::tcp_listener door;
  vtr::paged_buffer_pool<> buffers{2048};
  int orders = 0;

  vtr::task<void> serve(iocp::tcp_stream till) {
    try {
      vtr::lease buffer = buffers.try_acquire();
      if (!buffer)
        co_return; // out of memory: this till has to come again
      vtr::lease order = co_await hear(till, std::move(buffer));
      char receipt[64];
      const int length = std::snprintf(receipt, sizeof receipt, "number %d, %u letters", ++orders,
                                       static_cast<unsigned>(order.size()));
      co_await say(till, std::move(order), {receipt, static_cast<std::size_t>(length)});
    } catch (const vtr::failure& e) { // this till is gone, and the others stay
      std::printf("a till: %s\n", e.what());
    }
  }

  // Until the door is closed.
  vtr::task<void> open() {
    for (;;) {
      auto till = co_await door.accept();
      if (till)
        loop.spawn(serve(std::move(*till)));
      else if (till.error() == io::error::closed)
        co_return;
      else // Windows has no socket for it now: do not ask again at once
        (void)co_await loop.sleep_for(vtr::time::milliseconds(10));
    }
  }
};

vtr::task<void> order(iocp::port& port, io::ipv4_endpoint at, vtr::buffer_pool& buffers,
                      const char* dish) {
  auto stream = co_await iocp::connect(port, at);
  if (!stream)
    co_return;
  co_await say(*stream, buffers.try_acquire(), dish);
  const vtr::lease receipt = co_await hear(*stream, buffers.try_acquire());
  const std::string_view text = text_of(receipt);
  std::printf("%s: %.*s\n", dish, static_cast<int>(text.size()), text.data());
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};

  desk d{loop, iocp::tcp_listener::listen(port, {this_machine, 0})}; // 0: any free port
  loop.spawn(d.open());
  vtr::exec::run(loop, order(port, d.door.local_endpoint(), d.buffers, "soup"), port);
  vtr::exec::run(loop, order(port, d.door.local_endpoint(), d.buffers, "dumplings"), port);

  d.door.close();
  vtr::exec::drain(loop, port); // until every spawned task has ended
  std::printf("orders: %d\n", d.orders);
}
```

<!-- output: examples/iocp_first.out -->
```text
soup: number 1, 4 letters
dumplings: number 2, 9 letters
orders: 2
```

- **`port` is the completion port,** and `loop` runs your coroutines on it. `exec::run`
  turns the loop until its coroutine has ended, and `drain` until every spawned one has.
  Whatever was spawned moves only while one of the two runs. There is one thread, and it
  sleeps while nobody has anything to say.
- **`loop.spawn(serve(...))` starts a conversation** and does not wait for it, so the desk
  is back at its door at once.
- **A read lends its buffer to Windows** and gives it back in `got.buffer`, with what came
  behind what was there already. TCP may cut a text anywhere, so `hear` reads until the
  other end has said all, which is a read of 0 bytes. A read keeps the bytes behind the
  end of a line, too: they are the start of the next one.
- **A write sends the whole buffer** or fails, so nothing loops around it.
- **A connection that breaks throws** a `vtr::connection_failure`, and a stream that was
  closed or shut down a `vtr::state_conflict`. Both are a `vtr::failure`, whose `catch` in
  `serve` keeps it to that one till. Without it the program ends. What a program expects
  comes as a value: `got.status` holds none when the read was canceled or no memory was
  left, and `got.status.error()` says which.
- **`drain` before the end.** The spawned functions hold sockets of this port, and must
  be gone before it is.

Link `vtr::iocp`, `vtr::executor` and `vtr::pools`. The memory for coroutines and buffers
needs one more, which [`coro`'s guide](../../../libraries/core/coro/USAGE.md) names. For
IPv6, take `tcp6_listener` and `tcp6_stream`: they serve IPv4 tills as well.

To listen for other machines, write `io::ipv4_address{}`, which is any address of this
machine, instead of `this_machine`. Windows' firewall may then ask the person at the
screen.

Windows may hold a small write back until the one before has arrived. For short questions
and answers on a connection that stays open, turn that off with
`listen(port, at, 128, {.nodelay = true})`, and `connect(port, at, {}, {.nodelay = true})`
at the other end.

## Send home who does not talk

A till that connects and says nothing would keep its place for good, and a thousand of
them would keep a thousand. So each gets a fifth of a second, one buffer, and there is a
limit to how many are in at once:

<!-- example: examples/iocp_limits.cpp#limit -->
```cpp
// Serves one till, and says how it ended.
vtr::task<const char*> talk(iocp::tcp_stream& till) {
  io::linked_cancel_source stop(closing.token()); // when the desk closes, or
  vtr::exec::executor::deadline patience(loop, stop.source(),
                                         loop.now() + vtr::time::milliseconds(200));
  vtr::lease order = buffers.try_acquire();
  if (!order)
    co_return "out of memory";
  for (;;) {
    if (order.spare().empty())
      co_return "its order is too long";
    auto got = co_await till.read(std::move(order), stop.token());
    order = std::move(got.buffer);
    if (!got.status) {
      if (patience.expired())
        co_return "too slow";
      co_return closing.requested() ? "sent home, the desk closes" : "out of memory";
    }
    if (*got.status == 0) // it has said all
      break;
  }
  if (order.size() == 0)
    co_return "it hung up";
  const bool sent = co_await say(till, std::move(order), "coming", stop.token());
  co_return sent ? "served" : "it does not take its receipt";
}

vtr::task<void> serve(iocp::tcp_stream till) {
  const char* how = nullptr;
  try {
    how = co_await talk(till);
  } catch (const vtr::failure&) { // a reset, or a write after one
    how = "it broke off";
  }
  std::printf("%s\n", how);
  --tills;
  ++ended;
}

vtr::task<void> open() {
  for (;;) {
    auto till = co_await door.accept();
    if (till && tills == most_tills)
      std::puts("one too many"); // and the end of this pass closes its connection
    else if (till) {
      ++tills;
      if (!loop.spawn(serve(std::move(*till))))
        --tills; // out of memory: the connection is closed
    } else if (till.error() == io::error::closed)
      co_return;
    else
      (void)co_await loop.sleep_for(vtr::time::milliseconds(10));
  }
}

// Lets nobody in any more, and sends home who is there.
void close() {
  door.close();
  closing.request_cancel();
}
```

A friendly till comes first. Then one that is silent, one that hangs up, one that breaks
the connection, one that talks without end, and three at a time where two may be in. At
last the desk closes, with two still there:

<!-- output: examples/iocp_limits.out -->
```text
served
too slow
it hung up
it broke off
its order is too long
one too many
sent home, the desk closes
sent home, the desk closes
```

- **The time limit is an object.** `patience` cancels `stop` when its time has come, and
  forgets about it when `talk` ends. It covers the whole visit. On a connection that stays
  open, make a new pair for each message, and not for each read: a client that sends one
  letter at a time would never be too slow.
- **A canceled read is no exception.** `patience.expired()` tells whether the time was up.
- **A stream closes when it goes**, and what was written still goes out, unless there are
  bytes that you have not read ("When it goes wrong" has that). For the till that is one
  too many, that is all it takes: `till` goes at the end of the pass.
- **To stop the server**, close the door and cancel `closing`, from any coroutine of this
  loop. Each conversation ends at the read or write where it waits, for both were given
  the token. `drain` in `main` waits for them.

`say` here is the one of the first program, with a token, and tells whether all was sent.
`closing` is an `io::cancel_source`, a member of the desk like `most_tills` and `tills`.

## Let another thread in

All of this runs on one thread. A function that takes 100 ms to compute, or that waits for
a database driver, stops every connection for as long. Give it a thread of its own:

<!-- example: examples/iocp_threads.cpp#elsewhere -->
```cpp
// Runs `work` on a thread of its own, while the port's thread goes on.
template <class Work>
vtr::task<void> elsewhere(iocp::port& port, Work work) {
  std::exception_ptr failed;
  iocp::doorbell done = iocp::doorbell::open(port);
  {
    const std::jthread other([&] {
      try {
        work();
      } catch (...) {
        failed = std::current_exception();
      }
      done.ring();
    });
    co_await done.wait();
  } // joins the thread, so that nobody rings when the doorbell goes
  if (failed)
    std::rethrow_exception(failed);
}
```

`co_await elsewhere(port, cook)` then waits like any other wait. The `doorbell` is the one
thing here that other threads may touch. `ring()` can be called from any of them, at any
time, and it cannot fail. An exception in the work comes out of the `co_await`.

A thread for each call is fine for a few calls in a second. For many, keep the threads,
and give each result back through a queue with one doorbell; `<vtr/iocp/doorbell.hpp>`
says how to ring it only when somebody sleeps.

Ctrl+C is another thread too: Windows makes one for it.

<!-- example: examples/iocp_threads.cpp#ctrl_c -->
```cpp
// Ends the wait of `pressed()` at Ctrl+C. One at a time in a program.
class ctrl_c {
public:
  explicit ctrl_c(iocp::port& port) : bell_(iocp::doorbell::open(port)) {
    const std::lock_guard hold(lock);
    current = &bell_;
    std::signal(SIGINT, &on_signal);
  }
  ctrl_c(const ctrl_c&) = delete;
  ctrl_c& operator=(const ctrl_c&) = delete;
  ~ctrl_c() {
    std::signal(SIGINT, SIG_DFL);
    const std::lock_guard hold(lock);
    current = nullptr;
  }
  auto pressed(io::cancel_token stop = {}) { return bell_.wait(stop); }

private:
  // On Windows a thread like any other, so it may lock.
  static void on_signal(int) {
    const std::lock_guard hold(lock);
    if (current != nullptr)
      current->ring();
  }
  static inline std::mutex lock;
  static inline iocp::doorbell* current = nullptr;
  iocp::doorbell bell_;
};
```

A coroutine that says `co_await keys.pressed()` goes on when somebody pressed it, and can
then close the desk as above. A second Ctrl+C ends the program at once, because `signal`
on Windows forgets the handler after the first. In the example a soup cooks elsewhere, a
second one burns, and then somebody presses the keys:

<!-- output: examples/iocp_threads.out -->
```text
the soup is ready, and the port's thread went on meanwhile
the soup is burnt
Ctrl+C: goodbye
```

## Know what it costs

A connection that sends back what it gets, for a thousand rounds:

<!-- example: examples/iocp_cost.cpp#echo -->
```cpp
// Sends back what it gets. Both waits are the port's, so this one frame is all it takes.
vtr::task<void> echo(std::allocator_arg_t, frames&, iocp::tcp_stream stream,
                     vtr::buffer_pool& buffers) {
  for (;;) {
    vtr::lease buffer = buffers.try_acquire();
    if (!buffer)
      co_return; // out of memory
    auto got = co_await stream.read(std::move(buffer));
    if (!got.status || *got.status == 0)
      co_return;
    auto sent = co_await stream.write(std::move(got.buffer));
    if (!sent.status)
      co_return;
  }
}
```

<!-- output: examples/iocp_cost.out -->
```text
a stream:                 32 bytes
the echo's frame:        368 bytes
frames for 1000 rounds:    1
an operation under way:  408 bytes
```

`frames` counts the coroutine's memory. Without the first two parameters, the memory comes
from vtr's own pool and nobody counts.

- **Where does it allocate?** One frame for the coroutine when the connection starts. The
  thousand reads and writes made no more: they live in that frame while they wait. What
  Windows works with is a record of 408 bytes that belongs to the port. The port takes
  them 16 KiB at a time, when more operations are under way than ever before.
- **How large is the coroutine?** 368 bytes here, with Clang 20 and optimization. What you
  declare in it comes on top, such as a `char line[4096]`. `spawn` adds a small frame of
  its own.
- **What does an idle connection hold?** Its buffer, which is the largest part. A read
  that waits has lent it to Windows, so 1,000 silent clients hold 1,000 buffers. Start
  them with small ones.
- **How long does it take?** A question and an answer of 64 bytes over TCP took 15.6 µs on
  a Ryzen 9 5950X, both ends in one program, with `nodelay`. The
  [README](README.md#benchmarks) has the rest.

## When it goes wrong

[`iocp_errors.cpp`](examples/iocp_errors.cpp) provokes the common ones:

<!-- output: examples/iocp_errors.out -->
```text
a port in use: address in use
not our address: address unavailable
a read into a full buffer: invalid argument
to nobody, for 0.3 s: none after ... s
to nobody, without a limit: connection refused after ... s
```

- **Nobody listens there.** `connect` throws a `vtr::connection_failure`, after two
  seconds, because Windows tries three times. A machine that does not answer at all can
  take longer. Give each connection a limit, and it is a value without a stream when the
  time is up:

<!-- example: examples/iocp_errors.cpp#connect -->
```cpp
// The connection, or none when nobody has answered within `limit`.
vtr::task<io::outcome<iocp::tcp_stream>> connect_within(vtr::exec::executor& loop, iocp::port& port,
                                                        io::ipv4_endpoint to,
                                                        vtr::time::duration limit) {
  io::cancel_source stop;
  const vtr::exec::executor::deadline late(loop, stop, loop.now() + limit);
  co_return co_await iocp::connect(port, to, stop.token());
}
```

- **A port in use** is a `vtr::state_conflict`, an address that is not this machine's a
  `vtr::invalid_argument`. The text does not say which port or address, so print it
  beside. A listener here never shares its port with another program.
- **A full buffer** cannot be read into. That is what `order.spare().empty()` is for.
- **`vtr panic: exception escaped the detached task a caller (class
  vtr::connection_failure)`**: a coroutine that you spawned let an exception out, and there
  is nobody to give it to. Catch `vtr::failure` in it. The name is the second argument of
  `spawn`, if you give one.
- **`vtr panic: assertion failed: s.payload.owner == nullptr`**: the port was destroyed
  while a coroutine still waited on one of its sockets. Close, cancel, then `drain`.
- **`vtr panic: assertion failed: n <= tailroom()`**: more was appended than the buffer
  has room for. An empty lease has none, and that is what `try_acquire` gives when memory
  has run out.
- **The program does not end.** A coroutine that you spawned still waits, at a listener
  that is open, a doorbell, or a read without a limit, and `drain` waits for it.
- **The client gets a reset instead of the answer.** You closed the stream with bytes
  unread: Windows then breaks the connection off, and the answer may be lost with it. Read
  until there are 0 bytes before you let the stream go, with a limit, as always.
- **After a write was canceled under way**, later writes throw a `vtr::state_conflict`.
  Windows does not say how much of it went out, so nothing sensible can follow. Close the
  stream.

## Testing your program

Listen on `127.0.0.1` with port 0, as every program on this page does, and ask the
listener for its `local_endpoint()`. Two tests then never want the same port, and Windows'
firewall asks nobody. The clients can be coroutines beside the server, as here.

Time is real in such a test. For one without a network, where an hour takes no time, write
your protocol as a template over `io::byte_stream`; the streams of
[`vtr::simulation`](../../../libraries/io/simulation/README.md) are such streams, and can
delay what you send and cut it into pieces.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to try: a server with TCP and UDP, time limits and a clean end. Its tests ran
on one Windows 11 machine, over loopback only. What a finished one would have first is a
way to look up a name, and less to write by hand.

The list below is what we want to improve, each with the one of the five points that it
breaks. What is in quotation marks is from the README. What comes after "Wanted" does not
exist yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),`
  breaks 1: to send a text, it is copied by hand into a buffer, with a cast. Wanted:
  `co_await to.write("coming", stop);`.
- `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: three objects, where
  the program wants one. Wanted: `iocp::loop loop;`.
- `else if (till.error() == io::error::closed)` breaks 1: every server writes the same
  loop around `accept`, and one that forgets the pause spins. Wanted:
  `co_await io::accept_each(door, loop, serve);`.
- `io::linked_cancel_source stop(closing.token()); // when the desk closes, or` breaks 1:
  a time limit takes two objects. Wanted:
  `io::time_limit stop(loop, vtr::time::milliseconds(200), closing.token());`.
- `const std::jthread other([&] {` breaks 4: a program with a slow function writes
  `elsewhere` itself. Wanted: `co_await iocp::run_elsewhere(port, cook);`.
- `std::signal(SIGINT, &on_signal);` breaks 4: so does one that ends at Ctrl+C. Wanted:
  `co_await iocp::ctrl_c(port);`.
- "It does no name resolution" breaks 4: `connect` takes an address, not a name, and
  Windows' own lookup blocks the thread. Wanted:
  `co_await iocp::connect(port, "example.com", 443);`.
- "A port belongs to one thread" breaks 3: a server that needs more than one core runs a
  port on each, and shares out the connections itself. Wanted: a listener that does.
