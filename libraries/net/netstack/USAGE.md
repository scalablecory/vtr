# netstack: sockets for a machine with no operating system

A board with a network port, or a virtual machine that boots without an operating system,
has no kernel to ask for a socket, and still wants to serve a page, answer a ping and send
its readings home. netstack is the part of a kernel that does that, for one interface:
ARP and IPv4, IPv6 when you size it in, ICMP, and UDP and TCP sockets that a coroutine
awaits, over any network card that gives and takes frames (virtio-net, a TAP device, the
simulator). The sockets satisfy the same concepts as vtr's io_uring sockets, so `http`,
`dns` or `dhcp` above them cannot tell which they have. You choose what it links and how
large its tables are, and it takes their memory as connections come.

If your program runs on an operating system, use its sockets. On Linux the kernel's stack
served 186,130 requests a second at 24 connections where netstack over a TAP device served
190,003, but an upload ran at 3471.3 MB/s against 482.7 (the web app's measurements of
2026-12-08, `examples/web-app/README.md`). On a board, the usual choice is lwIP, a C
stack of callbacks or a socket layer over threads, with its pools sized when it is built.
netstack is C++ coroutines on one core, with no threads; its tables are sized when the
program starts and its buffers taken as connections come; and the same program runs, as
here, on a simulated network in a test. It has not been measured against lwIP.

## A first program

A board serves a page on port 80, and a laptop on the same cable asks for it twice. The
cable and both machines exist only in this program, and its clock is a number, so the run
takes no time.

<!-- example: examples/netstack_first.cpp -->
```cpp
// A board with no operating system serves a page on port 80, and a laptop on the same cable
// asks for it twice. The cable and both machines exist only in this program, and its clock is a
// number, so the run takes no time.
#include <cstdio>
#include <string_view>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace exec = vtr::exec;
namespace io = vtr::io;
namespace net = vtr::net;

namespace {

constexpr std::string_view hello = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n"
                                   "Hello from a board with no operating system.\n";

bool has_blank_line(std::span<const std::byte> head) {
  const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());
  return text.find("\r\n\r\n") != std::string_view::npos;
}

// One visitor: its request up to the blank line, then the page. Five seconds at most.
vtr::task<void> answer(net::tcp_stream guest, vtr::buffer_pool& buffers, exec::executor& loop) {
  io::cancel_source late;
  const exec::executor::deadline limit(loop, late, loop.now() + vtr::time::seconds(5));
  vtr::lease request = buffers.try_acquire();
  if (request.empty())
    co_return; // out of memory: the visitor is turned away at once
  while (!has_blank_line(request.bytes())) {
    if (request.tailroom() == 0)
      co_return; // a request longer than the lease's 2 KiB gets no page
    auto got = co_await guest.read(std::move(request), late.token());
    if (!got.status || *got.status == 0)
      co_return; // too slow (canceled), or the visitor stopped sending (0 bytes)
    request = std::move(got.buffer);
  }
  vtr::lease reply = buffers.try_acquire();
  if (reply.tailroom() < hello.size())
    co_return; // out of memory (an empty lease has no room either)
  reply.append(hello);
  (void)co_await io::write_all(guest, std::move(reply), late.token(), io::flush | io::end);
} // the stream closes here; the board finishes the connection in the background

vtr::task<void> visitor(net::tcp_stream guest, vtr::buffer_pool& buffers, exec::executor& loop) {
  try {
    co_await answer(std::move(guest), buffers, loop);
  } catch (const vtr::failure&) {
    // The visitor reset the connection, or vanished: nobody to tell.
  }
}

// Takes visitors until the scope stops, each in a task of its own.
vtr::task<void> take_visitors(net::tcp_listener& door, vtr::buffer_pool& buffers,
                              exec::executor& loop, exec::open_scope& visitors) {
  while (true) {
    auto guest = co_await door.accept(visitors.token());
    if (!guest && guest.error() == io::error::connection_aborted)
      continue; // a visitor who reset while waiting in the queue
    if (!guest)
      co_return; // stopped (canceled), or the listener was closed
    try {
      visitors.start(visitor(std::move(*guest), buffers, loop));
    } catch (const vtr::out_of_space&) {
      // No memory for one more: this visitor's connection is closed, the others go on.
    }
  }
}

// Serves until `stop`, and returns when the last visitor is done.
vtr::task<void> serve(net::stack& board, exec::executor& loop, io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048}; // takes pages as visitors come, gives them back after
  net::tcp_listener door = board.tcp_listen(80);
  co_await exec::with_scope(stop, [&](exec::open_scope& visitors) {
    return take_visitors(door, buffers, loop, visitors);
  });
}

// The laptop's side. Sends the request, then reads into `page` until the board has said all.
// Gives nothing, or why there is no whole page.
vtr::task<std::string_view> fetch(net::tcp_stream& link, vtr::lease request, vtr::lease& page,
                                  io::cancel_token stop) {
  const auto sent = co_await io::write_all(link, std::move(request), stop);
  if (!sent.status)
    co_return io::to_string(sent.status.error()); // canceled: too slow
  while (true) {
    if (page.tailroom() == 0)
      co_return "a page longer than 2 KiB";
    auto got = co_await link.read(std::move(page), stop);
    page = std::move(got.buffer);
    if (!got.status)
      co_return io::to_string(got.status.error()); // canceled: too slow
    if (*got.status == 0)
      co_return std::string_view{}; // the board has said all
  }
}

// Asks for the page and says what came of it. Ten seconds at most.
vtr::task<void> ask(net::stack& laptop, exec::executor& loop, io::ipv4_endpoint board) {
  constexpr std::string_view question = "GET / HTTP/1.0\r\n\r\n";
  const auto asked = loop.now();
  io::cancel_source late;
  const exec::executor::deadline limit(loop, late, asked + vtr::time::seconds(10));
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::lease request = buffers.try_acquire();
  vtr::lease page = buffers.try_acquire();
  std::string_view trouble = "no memory";
  try {
    if (request.tailroom() >= question.size() && !page.empty()) {
      request.append(question);
      auto connected = co_await laptop.tcp_connect(board, late.token());
      if (!connected)
        trouble = io::to_string(connected.error()); // too slow, or the laptop's table is full
      else
        trouble = co_await fetch(*connected, std::move(request), page, late.token());
    }
  } catch (const vtr::connection_failure& failed) {
    trouble = failed.what(); // refused, no answer, or reset
  }
  const std::string_view text(reinterpret_cast<const char*>(page.bytes().data()), page.size());
  const std::string_view status = text.substr(0, text.find("\r\n"));
  if (trouble.empty())
    std::printf("the laptop got \"%.*s\", %zu bytes, in %.2f ms\n", static_cast<int>(status.size()),
                status.data(), text.size(), static_cast<double>((loop.now() - asked).ns) / 1e6);
  else
    std::printf("the laptop got no page: %.*s\n", static_cast<int>(trouble.size()), trouble.data());
}

vtr::task<void> visit_twice(net::stack& laptop, exec::executor& loop, io::ipv4_endpoint board,
                            io::cancel_source& stop) {
  co_await ask(laptop, loop, board);
  co_await ask(laptop, loop, board);
  stop.request_cancel();
}

vtr::task<void> both(net::stack& board, net::stack& laptop, exec::executor& loop) {
  io::cancel_source stop;
  co_await exec::when_all(stop, serve(board, loop, stop.token()),
                          visit_twice(laptop, loop, {board.interface().address, 80}, stop));
}

} // namespace

int main() {
  net::testing::sim_network office;            // one cable, 20 microseconds long
  net::stack& board = office.add_host(2).net;  // 10.0.0.2
  net::stack& laptop = office.add_host(9).net; // 10.0.0.9
  return office.run(both(board, laptop, office.ex)) ? 0 : 1;
}
```

<!-- output: examples/netstack_first.out -->
```text
the laptop got "HTTP/1.0 200 OK", 90 bytes, in 0.12 ms
the laptop got "HTTP/1.0 200 OK", 90 bytes, in 0.08 ms
```

The second visit is faster by one exchange each way over the cable: the laptop no longer
asks for the board's hardware address (ARP). What to notice:

- `serve` takes a `net::stack&`: the same function runs on a real board. Only `main`
  knows that the machines are simulated: `office` is a `net::testing::sim_network` (from
  the `simulation` component), `office.ex` its executor, and `office.run` runs a task on
  it, with every host's stack and receive loop, until the task ends; it is false when
  nothing is left to happen first, or after ten minutes of its time unless you give
  another limit.
- Each wait has an end: the visitor's five seconds, the laptop's ten, and the program's
  `stop`, which ends the accept loop through the scope's token; `with_scope` then waits
  for each visitor, which ends at its own five seconds at the latest. To stop visitors at
  once, give them `visitors.token()` as well.
- Failures of the connection (a reset, a refusal, a timeout) are thrown as a
  `vtr::connection_failure`, caught at the top of each visitor and in `ask`. What comes
  back as a value is what a running program meets and answers at once: `canceled` at a
  deadline, 0 bytes at the end of the stream, `no_buffer_space` when the laptop's table is
  full. A mistake of the program's own, such as a second listener on a port, throws.
  The texts (`io::to_string`, `what()`) are static strings.
- The board writes HTTP by hand to show the sockets. A real web server takes vtr's `http`
  or `web` on top of them: they parse the request, limit it, and answer what is wrong.
- What a write says of its bytes ([more, write or
  flush](../../io/async-io/USAGE.md#say-whether-more-is-coming)) decides when a short one
  leaves. Several `io::write`s in a row leave together, as soon as your program next waits
  for something. If it is going to compute for a while instead, write with `io::flush`:
  that leaves before the write returns. What you gave with `io::more` waits until you
  write again without it, or end the stream.

What it allocates: nothing for a socket operation (each `co_await` on a socket is an
awaiter in the caller's frame), and the coroutine frames from the default frame pool: 928
bytes a visitor with Clang (`visitor`, with `answer` and `write_all` inside it, 856, and
the scope's frame around it, 72), 1568 with GCC (88, 128 and 632 for the scope's,
`visitor`'s and `answer`'s, and 720 more while `write_all` runs)
(`tools/frames/frames.py list` on the example). Each connection leases buffers of 16 KiB
for what came and the program has not read, and one while something that it wrote is
unacknowledged (`stack_config::tcp_tx_buffer`; `sim_network` gives its hosts half that),
from pools that take pages as they are asked. A connection that waits holds neither. The
request and the page are 2 KiB leases from a pool that does the same.

A request longer than the lease, or a visitor too slow, gets no page: the board closes
the stream, with a reset when bytes came that it did not read (the laptop's next read
throws `connection_failure`, `connection_reset`), otherwise in order (the laptop reads the
end of the stream).

Link `vtr::netstack`; the simulator is `vtr::simulation`, the executor `vtr::executor`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Put a stack on your own machine

A real program builds its stack itself: a card, the frames it sends and receives, the
protocols it links and the sizes of its tables. Here a sensor with no TCP at all, and a
collector like it:

<!-- example: examples/netstack_sensor.cpp#machine -->
```cpp
// UDP and ARP only: no TCP, no pieces put together again, no multicast groups. What the stack
// does not have, the program does not link.
constexpr net::stack_limits limits{
    .connections = 0, .listeners = 0, .udp_sockets = 2, .reassembly = 0, .groups = 0};
using small_stack = net::protocol_stack<net::protocols_of(limits)>;

// One machine: the frames it sends and receives, its card, and its stack. `secret` keys the
// stack's sequence numbers and ports: from the machine's entropy at start-up.
struct machine {
  machine(sim::ethernet_segment& cable, io::mac_address mac, io::ipv4_address address,
          vtr::time::clock_ref clock, vtr::random::key secret)
      : card(cable, mac),
        stack({.secret = secret, .mac = mac, .ip = {address, 24, {}}}, limits, clock, frames, {}) {
    net::attach_device(stack, card); // what the stack sends goes to the card
  }
  vtr::paged_buffer_pool<> frames{2048}; // one frame each, taken as they are needed
  sim::packet_port card;                 // on a board: its network card's driver
  small_stack stack; // the last member, so it goes first, then the card, then the frames
};
```

- `stack_limits` sizes every table at run time; `protocols_of(limits)` turns the zeros of
  a constant one into protocols the program does not link: this one has no TCP, no
  reassembly and no IGMP code in it (the `netstack_udp_only` footprint test checks that of
  a program like it).
- `secret` has no default: leaving it out of `stack_config` does not compile. It keys the
  stack's sequence numbers, ports and hashes, so it comes from the machine's entropy.
- `{}` is the TCP buffer pools, which a stack without TCP does not take. One with TCP
  takes `net::tcp_buffer_pools`, two pools over the system's pages.
- `attach_device` sends what the stack sends to the card; a `receive_loop` task, one for
  each machine, brings it what the card receives (`both` below starts them beside the
  work). On a board, the card's driver takes the place of `sim::packet_port`
  (`virtio::net_device` in a virtual machine).

The work, both machines' receive loops, and the loop that runs it all:

<!-- example: examples/netstack_sensor.cpp#work -->
```cpp
// The sensor: ten readings, a second apart. UDP sends each once; what the cable loses is lost.
vtr::task<void> report(machine& sensor, exec::executor& loop, io::cancel_source& stop) {
  net::udp_socket out = sensor.stack.udp_bind(0);
  for (int n = 1; n <= 10; ++n) {
    vtr::lease reading = sensor.frames.try_acquire();
    if (reading.empty()) {
      std::printf("reading %d: no memory to send it\n", n);
    } else {
      char text[32];
      const int size = std::snprintf(text, sizeof text, "reading %d: %.1f C", n, 20.0 + n * 0.1);
      reading.append(std::string_view(text, static_cast<std::size_t>(size)));
      const auto sent = co_await out.send_to(std::move(reading), {collector_address, 9000});
      if (!sent.status) {
        const std::string_view why = io::to_string(sent.status.error());
        std::printf("reading %d: not sent, %.*s\n", n, static_cast<int>(why.size()), why.data());
      }
    }
    co_await loop.sleep_for(vtr::time::seconds(1));
  }
  stop.request_cancel();
}

// The collector: prints what arrives, until `stop`.
vtr::task<void> collect(machine& collector, io::cancel_token stop) {
  net::udp_socket in = collector.stack.udp_bind(9000);
  while (true) {
    // Out of memory, the lease is empty: the next datagram is then taken, and lost, at once.
    auto got = co_await in.receive_from(collector.frames.try_acquire(), stop);
    if (!got.status)
      co_return; // stopped: an unconnected socket's only value is canceled
    if (got.status->truncated) {
      std::printf("a reading lost: no memory for it\n");
      continue;
    }
    const auto text = got.buffer.bytes();
    std::printf("heard %.*s\n", static_cast<int>(text.size()),
                reinterpret_cast<const char*>(text.data()));
  }
}

// Both programs, and each machine's receive loop, until the sensor is done.
vtr::task<void> both(machine& sensor, machine& collector, exec::executor& loop) {
  io::cancel_source stop;
  co_await exec::when_all(
      stop, report(sensor, loop, stop), collect(collector, stop.token()),
      net::receive_loop(sensor.stack, sensor.card, sensor.frames, stop.token()),
      net::receive_loop(collector.stack, collector.card, collector.frames, stop.token()));
}
```

<!-- example: examples/netstack_sensor.cpp#run -->
```cpp
int main() {
  sim::world world(7); // the seed: which frames the cable loses
  sim::io_backend backend(world);
  sim::virtual_clock clock(world);
  sim::ethernet_segment cable(backend, {.loss = 0.2});
  exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source entropy; // the operating system's; a board reads its own
  vtr::random::key sensor_secret{0, 0}, collector_secret{0, 0};
  if (!vtr::random::make_key(entropy, sensor_secret) ||
      !vtr::random::make_key(entropy, collector_secret)) {
    std::printf("no entropy: no stack\n");
    return 1;
  }
  machine sensor(cable, {{2, 0, 0, 0, 0, 2}}, io::ipv4_address::from_octets(10, 0, 0, 2),
                 vtr::time::clock_ref(clock), sensor_secret);
  machine collector(cable, {{2, 0, 0, 0, 0, 1}}, collector_address, vtr::time::clock_ref(clock),
                    collector_secret);
  std::printf("each stack's tables: %zu bytes\n",
              small_stack::table_bytes<small_stack::protocols>(limits));
  exec::run(loop, both(sensor, collector, loop), world, sensor.stack, collector.stack);
}
```

<!-- output: examples/netstack_sensor.out -->
```text
each stack's tables: 1984 bytes
heard reading 1: 20.1 C
heard reading 2: 20.2 C
heard reading 3: 20.3 C
heard reading 4: 20.4 C
heard reading 7: 20.7 C
heard reading 9: 20.9 C
heard reading 10: 21.0 C
```

The cable loses one frame in five, and UDP sends each datagram once: three readings are
lost. `exec::run` runs the tasks and polls both stacks, and sleeps on the world until the
next thing happens; on a board the same call takes the machine's idle and interrupt
sources and the card (`hal/virtio/examples/virtio_network.cpp`). A failure thrown out of
a task there ends the program with a panic, so a task that can meet one catches it, as
`visitor` does above.

What it costs: 1984 bytes of tables for each stack, from the system's pages, given back
when the stack goes. The receive loop is one frame for the card's life: 344 bytes with
Clang, 592 with GCC; the sockets' waits take none. A stack with TCP's defaults (32
connections) has a run of a few kilobytes and takes its connections in chunks of up to 32
as they open; `stack::table_bytes<P>(limits)` and `stack::bytes_at_limit<P>(limits)` say
how much (README, Limits and frames).

## When it goes wrong

The laptop tries what fails, against a board that holds every connection it accepts:

<!-- output: examples/netstack_trouble.out -->
```text
nobody listens on the port         connection refused         after 0 s
nobody has the address             host unreachable           after 183 s
an address beyond the cable        network unreachable        after 0 s
a second listener on port 80       address in use             after 0 s
a third connection, two open       no buffer space            after 0 s
a UDP question to a closed port    connection refused         after 0 s
a ping to an address nobody has    host unreachable           after 4 s
cut, the laptop waiting to read    canceled                   after 3600 s
cut, the laptop sending            host unreachable           after 342 s
```

<!-- example: examples/netstack_trouble.cpp#connect -->
```cpp
// Opening a connection: a refusal or a timeout is thrown as a connection_failure (so is
// a stack with no address of its own); a full table or no free port is a value, at once.
vtr::task<void> try_connect(office& o, std::string_view what, io::ipv4_endpoint to) {
  const auto began = o.loop.now();
  std::string_view seen;
  try {
    auto connected = co_await o.laptop.tcp_connect(to);
    seen = connected ? "connected" : io::to_string(connected.error());
  } catch (const vtr::connection_failure& failed) {
    seen = failed.what();
  }
  show(o, began, what, seen);
}
```

| What you see | Kind or value | Where it comes from | What to do |
|---|---|---|---|
| connection refused | thrown `connection_failure` | the peer's reset to the SYN (`tcp/src/tcp_input.cpp:69`) | nobody listens there: tell the user, try later |
| timed out | thrown `connection_failure` | the SYN retried 7 times (`tcp/src/tcp_timers.cpp:98`) | nobody answers |
| host unreachable | thrown `connection_failure` | the same timeout, with the soft error heard meanwhile: the address resolution failed (`src/stack_frames.cpp:218`) | nobody has the address, or the cable is cut: the long lines are below |
| network unreachable | thrown `connection_failure`, at once | `connect_awaiter::await_ready` (`src/stack_streams.cpp:454`): no gateway or route for the address | the stack's configuration has no way there |
| address in use | thrown `state_conflict` | `tcp_listen` (`src/stack_streams.cpp:79`), `udp_bind` likewise | another socket has the port |
| no buffer space | a value, at once | `connect_awaiter::await_ready` (`src/stack_streams.cpp:462`) | the table or the buffers are full, or no local port is free: refuse, do not wait |
| connection refused (UDP) | a value, once | the ICMP answer (`src/stack_protocols.cpp:144`), reported at the socket's next receive or send (`src/stack_udp.cpp:154`, `:83`) | only a socket made with `udp_connect` hears it |
| canceled | a value | your token: a deadline, or the program's stop | nothing more happened (bytes already written stay sent); the lease came back |

<!-- example: examples/netstack_trouble.cpp#full -->
```cpp
// The laptop's table holds two connections; the third is refused at once, not waited for.
vtr::task<void> third_connection(office& o) {
  auto first = co_await o.laptop.tcp_connect({o.board_address, 80});
  auto second = co_await o.laptop.tcp_connect({o.board_address, 80});
  co_await try_connect(o, "a third connection, two open", {o.board_address, 80});
}
```

<!-- example: examples/netstack_trouble.cpp#udp -->
```cpp
// A question over UDP to a port where nobody answers: the board says so (ICMP), and a
// connected socket hears it on its next receive.
vtr::task<void> udp_to_nobody(office& o) {
  const auto began = o.loop.now();
  net::udp_socket asker = o.laptop.udp_connect({o.board_address, 53});
  vtr::lease question = o.buffers.try_acquire();
  if (question.empty())
    co_return; // out of memory
  question.append("who?");
  const auto sent = co_await asker.send_to(std::move(question), {o.board_address, 53});
  if (!sent.status) { // no buffer space, or a refusal heard before
    show(o, began, "a UDP question to a closed port", io::to_string(sent.status.error()));
    co_return;
  }
  io::cancel_source late;
  const exec::executor::deadline limit(o.loop, late, o.loop.now() + vtr::time::seconds(2));
  const auto answer = co_await asker.receive_from(o.buffers.try_acquire(), late.token());
  show(o, began, "a UDP question to a closed port",
       answer.status ? "an answer" : io::to_string(answer.status.error()));
}

// A ping to an address nobody has ends when the stack stops asking who has it; one that a
// host gets but does not answer ends only with its token: here a deadline of ten seconds.
vtr::task<void> ping_nobody(office& o) {
  const auto began = o.loop.now();
  io::cancel_source late;
  const exec::executor::deadline limit(o.loop, late, o.loop.now() + vtr::time::seconds(10));
  const auto reply = co_await o.laptop.ping(o.nobody, 1, 1, o.buffers.try_acquire(), late.token());
  show(o, began, "a ping to an address nobody has",
       reply.status ? "a reply" : io::to_string(reply.status.error()));
}
```

<!-- example: examples/netstack_trouble.cpp#silent -->
```cpp
// The cable is cut while the laptop waits. With nothing of its own to send, TCP notices
// nothing: a read needs a deadline of the program's. With data under way, TCP gives up.
vtr::task<void> cut_while(office& o, std::string_view what, bool writing) {
  auto connected = co_await o.laptop.tcp_connect({o.board_address, 80});
  if (!connected)
    co_return;
  net::tcp_stream link = std::move(*connected);
  o.network.seg.config().loss = 1.0; // every frame lost from now on
  const auto began = o.loop.now();
  io::cancel_source late;
  const exec::executor::deadline limit(o.loop, late, o.loop.now() + vtr::time::seconds(3600));
  std::string_view seen;
  try {
    if (writing) {
      vtr::lease data = o.buffers.try_acquire();
      if (data.empty())
        co_return; // out of memory
      data.append("this never arrives");
      (void)co_await io::write_all(link, std::move(data), late.token(), io::flush);
    }
    vtr::lease room = o.buffers.try_acquire();
    if (room.empty())
      co_return; // out of memory
    const auto got = co_await link.read(std::move(room), late.token());
    seen = got.status ? "data" : io::to_string(got.status.error());
  } catch (const vtr::connection_failure& failed) {
    seen = failed.what();
  }
  show(o, began, what, seen);
  o.network.seg.config().loss = 0.0;
  link.abort(); // the board never hears of it: the cable was cut
}
```

An address beyond the cable, with no gateway or route for it, is refused at once, as a UDP
send to it is. Three lines take long, and you should know why:

- **Nobody has the address** (183 s). Nobody answers the stack's four ARP requests, a
  second apart, so the SYN cannot leave; the stack tells TCP so, but as a soft error,
  which a connection must not give up on (RFC 9293 MUST-56): the SYN is retried until TCP
  gives up, and the connect throws `host_unreachable`, the soft error it heard. That wait
  is the RFC's rule, not a fault: Linux says "no route to host" after about three seconds,
  which RFC 5461 4.1 records as breaking it. Give a connect a deadline of your own, as
  `ask` does. IPv6 is the same: neighbor discovery's failure is a soft error too (RFC 4861
  7.2.2), and a `tcp6_connect` waits as long.
- **A cut cable while you wait to read** (for ever). A connection with nothing of ours
  unacknowledged sends nothing, so nobody notices. Give each read a deadline, or turn on
  keep-alive (`tcp_stream::set_keepalive(true)`, which asks after two hours of silence by
  default, `tcp::config::keepalive_idle`).
- **A cut cable while you send** (342 s): TCP sends again twelve times, further and
  further apart, asking again who has the board's address on the way; nobody answers, so
  it throws `host_unreachable`.

A ping to an address nobody has ends when the stack stops asking for it (4 s), with
`host_unreachable`; one to a host that does not answer waits for its token, never fails
by itself. Everything thrown and returned, operation by operation, is in the [README's
Errors](README.md#errors).

## Testing your program

`<vtr/net/testing/sim_network.hpp>` is the network the examples run on, and the tests of
this library and of those above it. `add_host(n)` adds a machine at 10.0.0.n with its own
stack; `run(task)` runs until the task ends, on virtual time, and is false when it stalls
(nothing left to happen) or is not over by its limit, ten minutes unless given
(`run(task, vtr::time::seconds(86'400))` for a day). The cable is `network.seg.config()`:
`loss`, `duplicate`, `corrupt` and `jitter` are probabilities and delays you may change at
any moment, as `netstack_trouble` cuts the cable; the seed, `sim_network(seed)`, says
which frames suffer, so a failure comes again. Limits, buffer sizes and the page source's
`page_limit` set before an `add_host` apply to the hosts added after it, so a host whose
memory runs out is one line. The library's own tests are `netstack_test`,
`netstack_ipv4_test` and `netstack_ipv6_test` (`tools/check.py list netstack`).

To meet real machines, the web app runs this stack as a Linux process over a TAP device,
and as an image under QEMU (`examples/web-app/README.md`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It serves this repository's web app in every image, with TCP that holds 32 connections and
more, IPv6, multicast and per-core stacks. A board program of your own can be written as
above today. It takes more lines than it should for a deadline, for text, and for a
machine put together by hand, and a connect to a machine that is off costs its whole
timeout unless the program gives it a deadline.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const exec::executor::deadline limit(loop, late, loop.now() + vtr::time::seconds(5));`
  breaks 1: a time limit on a read takes a cancel source, a timer object and an instant,
  three lines before every wait. Wanted: `co_await guest.read(std::move(request),
  loop.within(5s))`.
- `const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());`
  breaks 1: received bytes are `std::byte`, so reading them as text needs a cast. Wanted:
  `request.text()`.
- `if (reply.tailroom() < hello.size())` breaks 2: `append` asserts that the bytes fit, so
  an empty lease from an empty pool, or a page longer than the lease, is a panic unless
  the program checks first. Wanted: `if (!reply.try_append(hello))`.
- `stack({.secret = secret, .mac = mac, .ip = {address, 24, {}}}, limits, clock, frames, {})`
  breaks 2: five positional arguments, the last `{}` for pools that a stack without TCP
  does not take. Wanted: `net::machine<card_type> m({.secret = secret, ...}, limits)`,
  holding the card, its frames and the pools.
- `small_stack::table_bytes<small_stack::protocols>(limits)` breaks 1: the stack's own
  protocols are named again. Wanted: `small_stack::table_bytes(limits)`.
- `network.limits.connections = 2; // the laptop's own table: two connections at once`
  breaks 3: one simulated host's limits are set by changing the network's for the hosts
  added after it. Wanted: `network.add_host(9, {.connections = 2})`.
- "`host_unreachable`, after 183 s with the default `tcp::config`" breaks 4: a
  connect to a machine that is off waits its whole timeout, which RFC 9293 MUST-56
  requires (README, Known hazards), so a program that wants its answer sooner gives it a
  deadline, in three more lines.
  Wanted: `co_await laptop.tcp_connect(to, loop.within(5s))`.
- Held by the release check: `vtr/net/stack_config.hpp ipv6_config`,
  `vtr/net/stack_config.hpp stack_config`.
- Held by the release check: `tests/ipv4_test_config.cpp`, `tests/ipv4_test_icmp.cpp`,
  `tests/ipv4_test_pmtu.cpp`, `tests/ipv4_test_tcp.cpp`, `tests/ipv4_test_udp.cpp`,
  `tests/ipv6_test_groups.cpp`, `tests/ipv6_test_icmp.cpp`, `tests/ipv6_test_mld.cpp`,
  `tests/ipv6_test_nd.cpp`, `tests/ipv6_test_slaac.cpp`, `tests/ipv6_test_tcp.cpp`,
  `tests/ipv6_test_udp.cpp`, `tests/steering_test.cpp`, `tests/tso_test.cpp`.
