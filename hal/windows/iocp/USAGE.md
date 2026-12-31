# iocp: serve many connections from one Windows thread

A server on Windows that waits for a hundred clients has a hundred conversations half
done. With a blocking socket and a thread for each, the code is easy to read, but there are
a hundred threads, and each lock between them is yours to get right. With an I/O
completion port, one thread serves them all, and each conversation becomes a set of
`OVERLAPPED` structures and a `switch` over what has just completed. With this library, a
conversation is a function again. It says `co_await` where it waits, and any wait can have
a time limit.

What speaks for it: a port has one thread, so what your connections share needs no lock.
That is enough while your program mostly waits, and too little when it computes. You see
what a connection takes from memory, and a client that finds none left is turned away
while the others go on. And [vtr's HTTP server](../../../libraries/net/http/README.md),
its TLS and its DNS resolver run over these sockets.

**You need Clang 20 on Linux.** Your program is built there, in WSL for example, against
Microsoft's C++ library and the Windows SDK, and runs on Windows. Nobody has built it with
Visual Studio's compiler or on Windows itself.

**The others may suit you better.** For many UDP packets at once, look at
[`rio`](../rio/USAGE.md), which shares this port and its loop.

- **For a few connections, take blocking sockets,** with a thread for each. They need no
  library. A thread is stuck in `recv` until something comes, but a receive timeout ends
  that, and so does closing the socket from another thread.
- **[Asio](https://think-async.com/Asio/)** uses a completion port on Windows too, has
  coroutines, and has been in use for many years, with Visual Studio as well. It looks up
  host names, reads files, talks to pipes, handles Ctrl+C, and lets several threads run
  one loop. This library does none of that, but for files: [`ioring`](../ioring/USAGE.md)
  reads and writes them on the same port. We have not measured one against the other.
- **The completion port itself** also lets several threads serve it, and gives you all of
  Winsock, `TransmitFile` for one.

## A first program

A restaurant's order desk. Guests order with a browser, or with the `curl.exe` that is
part of Windows:

<!-- example: examples/iocp_first.cpp -->
```cpp
// The order desk of a restaurant. A guest orders with a browser, or with curl, and gets a
// number. The desk serves all guests at once, on one thread.
#include <cstdio>
#include <cstring>
#include <exception>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

std::string_view text_of(const vtr::lease& buffer) {
  return {reinterpret_cast<const char*>(buffer.bytes().data()), buffer.size()};
}

// What the guest says up to an empty line, or until they stop or the buffer is full.
vtr::task<vtr::lease> hear(iocp::tcp_stream& from, vtr::lease buffer) {
  while (!text_of(buffer).contains("\r\n\r\n") && !buffer.spare().empty()) {
    auto got = co_await from.read(std::move(buffer));
    buffer = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      break;
  }
  co_return buffer;
}

// Sends the text, and that nothing comes after it.
vtr::task<void> say(iocp::tcp_stream& to, vtr::lease buffer, std::string_view text) {
  buffer.clear();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await to.write(std::move(buffer), {}, io::flush | io::end);
}

// The soup in "GET /soup HTTP/1.1", or nothing. Half an order is none.
std::string_view dish_in(std::string_view order) {
  if (!order.starts_with("GET /") || !order.contains("\r\n\r\n"))
    return {};
  const auto dish = order.substr(5, order.find(' ', 5) - 5);
  const bool word = dish.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == dish.npos;
  return word && dish.size() <= 30 ? dish : std::string_view{};
}

struct desk {
  vtr::exec::executor& loop;
  vtr::paged_buffer_pool<> buffers{16384}; // for one order each
  int orders = 0;
  io::accept_gate gate{}; // the accept loop's
  std::uint64_t accept_errors = 0;

  vtr::task<void> serve(iocp::tcp_stream guest) {
    try {
      vtr::lease buffer = buffers.try_acquire();
      if (!buffer)
        co_return; // out of memory: this guest has to come again
      buffer = co_await hear(guest, std::move(buffer));

      char answer[128] = "HTTP/1.0 404 Not Found\r\n\r\nOrder like this: /soup\n";
      if (const auto dish = dish_in(text_of(buffer)); !dish.empty())
        std::snprintf(answer, sizeof answer, "HTTP/1.0 200 OK\r\n\r\nYour %.*s is number %d.\n",
                      static_cast<int>(dish.size()), dish.data(), ++orders);
      co_await say(guest, std::move(buffer), answer);
    } catch (const std::exception& e) { // this guest is gone, and the others stay
      std::printf("a guest: %s\n", e.what());
    }
  }
};

// What io::accept_loop asks the desk.
struct doorman {
  desk& at;
  // Takes the guest in, or says no, and then the loop closes its connection.
  bool admit(iocp::tcp_stream& guest, io::cancel_token) noexcept {
    try {
      return at.loop.spawn(at.serve(std::move(guest)));
    } catch (const vtr::out_of_space&) { // no memory for serve's coroutine
      return false;
    }
  }
  // For the times when Windows has no socket for the next guest: how long to wait.
  vtr::time::duration backoff() const noexcept { return vtr::time::milliseconds(100); }
  std::uint64_t active() const noexcept { return 0; } // 0: we do not count, so always wait
  std::uint64_t& accept_errors() noexcept { return at.accept_errors; }
  io::accept_gate& gate() noexcept { return at.gate; }
};

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};

  const auto this_machine = io::ipv4_address::from_octets(127, 0, 0, 1);
  auto door = iocp::tcp_listener::listen(port, {this_machine, 0}); // 0: any free port
  std::printf("order at http://127.0.0.1:%u/soup\n", unsigned{door.local_endpoint().port()});
  std::fflush(stdout);

  desk d{loop};
  vtr::exec::run(loop, io::accept_loop(door, loop, doorman{d}, {}), port); // until Ctrl+C
}
```

<!-- output: examples/iocp_first.out -->
```text
order at http://127.0.0.1:50123/soup
> curl.exe http://127.0.0.1:50123/soup
Your soup is number 1.
> curl.exe http://127.0.0.1:50123/dumplings
Your dumplings is number 2.
```

Start it, and order from another window with the address that it prints: the number of the
port is another one each time. What it speaks is just enough HTTP to be ordered from.
**For a web server, take [`web`](../../../libraries/net/web/USAGE.md)**; this library is
for protocols of your own.

- **`port` is the completion port,** and `loop` runs your coroutines on it. `exec::run`
  turns the loop until its coroutine has ended, and whatever was spawned moves only while
  it runs. There is one thread, and it sleeps while nobody has anything to say.
- **`io::accept_loop` stands at the door,** and asks the `doorman` about each guest that
  comes. A guest who left before their turn costs nobody any time. When Windows has no
  socket for the next one, the loop waits for `backoff()` and tries again.
- **`loop.spawn(serve(...))` starts a conversation** and does not wait for it, so the loop
  is back at the door at once. The call can throw: `serve`'s own memory is taken before
  its `try` begins, which is why `admit` has one too.
- **A read lends its buffer to Windows** and gives it back in `got.buffer`, with what came
  behind what was there already. TCP may cut a text anywhere, so `hear` reads until the
  empty line that ends a request. It also stops when the buffer is full, or at a read of 0
  bytes: the other end will send nothing more, or its program has died. So `dish_in` asks
  for the empty line again, and half an order is none. What came behind the empty line is
  in the buffer too; a protocol that goes on after its first answer has to keep it.
- **A write sends the whole buffer** or fails, so nothing loops around it.
- **A connection that breaks throws** a `vtr::connection_failure`, and a stream that was
  closed or shut down a `vtr::state_conflict`. Both are a `vtr::failure`, and that is a
  `std::exception`. The `catch` in `serve` keeps it to that one guest. Without it, the
  first client that breaks off ends the program. What a program expects comes as a value:
  `got.status` holds none when the read was canceled or no memory was left, and
  `got.status.error()` says which.
- **A guest who says nothing keeps a place for good here,** and Ctrl+C ends the program in
  the middle of whatever it does. The next section sets a limit, and
  [a later one](#let-another-thread-in) ends it in order.

Link `vtr::iocp`, `vtr::executor` and `vtr::pools`.

To listen for other machines, write `io::ipv4_address{}`, which is any address of this
machine, instead of `this_machine`. Windows' firewall may then ask the person at the
screen. With `tcp6_listener` and `tcp6_stream`, the any address `io::ipv6_address{}` is
open to IPv6 and to IPv4 guests, and a single IPv6 address to IPv6 only. On a machine with
several network cards, an address that starts with `fe80::` cannot be reached: it needs
the number of the card, which an endpoint has no place for.

One coroutine may read a stream while another writes to it. More than one of each at a
time is not for a stream of bytes: nothing says whose come first. When the stream is
destroyed, the operations on it end, and no coroutine may touch it after that, so let the
one that owns it be the last.

What a write says of its bytes ([more, write or
flush](../../../libraries/io/async-io/USAGE.md#say-whether-more-is-coming)) makes no
difference here: Windows has them all before the call returns. It may hold a small write
back, a flush too, until the one before has arrived. For short questions
and answers on a connection that stays open, turn that off with
`listen(port, at, 128, {.nodelay = true})`, and `connect(port, at, {}, {.nodelay = true})`
at the other end.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Send home who does not talk

A guest who connects and says nothing would keep a place for good, and a thousand of them
would keep a thousand. The guests of this desk are the restaurant's own tills. They send
an order, and end it by closing their side. Each gets a fifth of a second, one buffer, and
there is a limit to how many are in at once:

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
  } catch (const vtr::connection_failure&) { // a reset, or a write after one
    how = "it broke off";
  } catch (const std::exception&) {
    how = "something went wrong here";
  }
  std::printf("%s\n", how);
  --tills;
  ++ended;
}

// The doorman's admit.
bool let_in(iocp::tcp_stream& till) noexcept {
  if (tills == most_tills) {
    std::puts("one too many");
    return false;
  }
  ++tills;
  try {
    if (loop.spawn(serve(std::move(till))))
      return true;
  } catch (const vtr::out_of_space&) { // no memory for serve's coroutine
  }
  --tills;
  return false;
}

// Lets nobody in any more, and sends home who is there.
void close() {
  door.close();
  closing.request_cancel();
}
```

The `doorman` is the one of the first program, but `admit` returns `at.let_in(till)`, and
`active()` returns `at.tills`. When Windows is out of sockets, the loop now waits for one
that this desk closes, and not for a time.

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
  too many, the accept loop does it, when `admit` says no.
- **To stop the server**, close the door and cancel `closing`, from any coroutine of this
  loop. Each conversation ends at the read or write where it waits, for both were given
  the token. One that waits for something else goes on until that is done. `drain` in
  `main` waits for them all.

`say` here is the one of the first program, with a token, and tells whether all was sent.
`closing` is an `io::cancel_source`, a member of the desk like `most_tills` and `tills`.

## Receive packets over UDP

`iocp::udp_socket` sends and receives packets on the same port and loop. **Let one
coroutine receive,** however many senders there are:

<!-- example: examples/iocp_datagrams.cpp#collect -->
```cpp
struct collector {
  vtr::exec::executor& loop;
  iocp::udp_socket socket;
  vtr::paged_buffer_pool<> packets{2'048};
  int arrived = 0;

  // One coroutine receives, however many packets come. The next ones wait in the socket's
  // buffer, not here.
  vtr::task<void> listen(io::cancel_token stop) {
    while (!stop.requested()) {
      bool failed = true;
      try {
        if (vtr::lease packet = packets.try_acquire()) {
          const auto got = co_await socket.receive_from(std::move(packet), stop);
          failed = false;
          if (got.status)
            ++arrived; // got.buffer.bytes() came from got.status->source
        }
      } catch (const vtr::failure& e) {
        std::printf("a packet: %s\n", e.what());
      }
      if (failed) // never ask again at once
        (void)co_await loop.sleep_for(vtr::time::milliseconds(10), stop);
    }
  }

  // Room for the packets that come while the thread does something else.
  bool make_room(int bytes) {
    return ::setsockopt(static_cast<SOCKET>(socket.socket()), SOL_SOCKET, SO_RCVBUF,
                        reinterpret_cast<const char*>(&bytes), sizeof bytes) == 0;
  }
};
```

A packet that a waiting receive takes costs more than one that already lies in the
socket's buffer. With one coroutine, a burst has one receive that waits, and the rest find
their packets there. That took 2,900 processor cycles for each packet in bursts of 32,
nearly as few as `recvfrom` with 2,700. With 32 coroutines waiting it was 6,800
([README](../rio/README.md#benchmarks)). TCP has no such choice, for each connection needs
a read that waits; what that costs we have not measured.

The price is that packets which come while your thread is busy need room in the buffer.
500 packets of 1,000 bytes, sent while the loop did not turn:

<!-- output: examples/iocp_datagrams.out -->
```text
Windows' own buffer: some are lost
room for 4 MiB: all arrived
```

What finds no room is gone, and neither side is told. So call `make_room` before you
start, and if every packet counts, number them. For very many packets there is
[`rio`](../rio/USAGE.md).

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
time, and it cannot fail. An exception in the work comes out of the `co_await`, whatever
its type, and that is why `serve` catches `std::exception`.

`elsewhere` takes no token, for a function that computes cannot be called back: when the
desk closes, it waits until the work is done. Each call makes a thread and a doorbell,
with the objects that Windows keeps for both. That is fine for a few calls in a second.
For many, keep the threads, and give each result back through a queue with one doorbell;
`<vtr/iocp/doorbell.hpp>` says how to ring it only when somebody sleeps.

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
on Windows forgets the handler after the first. Ctrl+Break is not handled here and ends
the program at once, and so do closing the window, logging off and shutting Windows down,
as Microsoft describes them; Windows' `SetConsoleCtrlHandler` hears of those. In the
example a soup cooks elsewhere, a second one burns, and then somebody presses the keys:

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
  try {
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
  } catch (const vtr::failure&) { // the other end broke off
  }
}
```

<!-- output: examples/iocp_cost.out -->
```text
a stream:                  32 bytes
an operation under way:   408 bytes
the echo, 1000 rounds:   1 frame(s), the largest 328 bytes
the same in two parts:   1 frame(s), the largest 408 bytes
```

`frames` counts the coroutine's memory. Without the first two parameters, the memory comes
from vtr's own pool and nobody counts.

- **Where does it allocate?** One frame for the coroutine when the connection starts. The
  thousand reads and writes made no more: they live in that frame while they wait. What
  Windows works with is a record of 408 bytes that belongs to the port. The port takes
  them 16 KiB at a time, when more operations are under way than ever before. `connect`
  is a coroutine, and takes a frame.
- **How large is the coroutine?** 328 bytes here. What you declare in it comes on top, such
  as a `char line[4096]`. `spawn` adds a small frame of its own.
- **And one that calls others?** In the last line, a coroutine of its own does each round,
  as `hear` and `say` do in the desk. Clang puts it inside the one that calls it when it
  optimizes, so there is one frame still, and a larger one. Do not count on that: without
  optimization, each call takes a frame from vtr's pool and gives it back.
- **Is error handling simple?** One `catch` for each connection, in the coroutine that you
  spawn. It costs nothing in the frame.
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
  seconds, because Windows goes on trying. A machine that does not answer at all can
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
  beside. A listener here never shares its address and port with another program. One on
  a single address does not stop another program from listening on the same port of any
  address.
- **A full buffer** cannot be read into. That is what `order.spare().empty()` is for.
- **`vtr panic: exception escaped the detached task a caller (class
  vtr::connection_failure)`**: a coroutine that you spawned let an exception out, and there
  is nobody to give it to. Catch `std::exception` in it. The name is the second argument of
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
firewall asks nobody.

The clients can be coroutines beside the server, in the same program. So each can
misbehave at the moment you choose, as the tills of `iocp_limits` do. This is how one
comes:

<!-- example: examples/iocp_limits.cpp#come -->
```cpp
vtr::task<iocp::tcp_stream> come() {
  auto stream = co_await iocp::connect(port, at.door.local_endpoint());
  if (!stream)
    io::raise_failure(stream.error());
  co_return std::move(*stream);
}
```

Whatever was spawned holds sockets of the port and must be gone before it is:
`vtr::exec::drain(loop, port)` at the end of `main` waits for that, once the door is
closed.

Time is real in such a test. For one without a network, where an hour takes no time, write
your protocol as a template over `io::byte_stream`; the streams of
[`vtr::simulation`](../../../libraries/io/simulation/README.md) are such streams, and can
delay what you send and cut it into pieces.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to try: a server with TCP and UDP, time limits and a clean end. Its tests ran
on one Windows 11 machine, over loopback only. What a finished one would have first is a
way to look up a name, and less to write by hand.

"Breaks 1" means the first of the five points, and what is in quotation marks is from the
README.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),`
  breaks 1: to send a text, it is copied by hand into a buffer, with a cast. Wanted:
  `co_await to.write("coming", stop);`.
- `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: three objects, where
  the program wants one. Wanted: `iocp::loop loop;`.
- `loop.spawn(io::accept_loop(d.door, loop, doorman{d}, {}));` breaks 1: the loop is there,
  but it wants a class with five functions, two members of the desk, and a `try` around
  `spawn`. Wanted: `loop.spawn(io::accept_each(door, loop, serve));`.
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
- "A link-local IPv6 address (`fe80::`) is out of reach" breaks 4. Wanted:
  `co_await iocp::connect(port, io::ipv6_endpoint{address, 443, card});`.
- "A port belongs to one thread" breaks 3: a server that needs more than one core runs a
  port on each, and shares out the connections itself. Wanted: a listener that does.
