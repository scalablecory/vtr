# net-linux: a program's sockets, names and timers in one object

Your program has a protocol of its own, over TCP or UDP. It wants several things to go on
at once, without threads. `net::run` gives it a network: connections, listeners, the names
that the system knows, timers, and a loop on which all of that waits with `co_await`. For
a web page or service take [web-client](../../../libraries/net/web-client/USAGE.md), for a
protocol over TLS [tls-connect](../../../libraries/security/tls-connect/USAGE.md): both
start with the same line. A program that waits for one server and does nothing else
meanwhile needs none of this; `getaddrinfo` and `connect` do.

It needs Linux 5.11 or later with io_uring, which some containers forbid, or Windows.

## A first program

A door bell. Whoever connects rings it:

<!-- example: examples/net_linux_first.cpp -->
```cpp
// A door bell: whoever connects rings it, and hears that somebody comes. Three rings, and it
// goes to sleep. Try it with `nc localhost 7000` or a browser.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

task<void> answer_the_door(net::system_network& net) {
  auto door = net.listen({io::ipv6_address::any(), 7000}); // IPv4 and IPv6
  std::puts("the bell is on port 7000");
  for (int rings = 0; rings < 3; ++rings) {
    auto visitor = co_await door.accept();
    if (!visitor)
      continue; // it has hung up already
    std::printf("ding! %s\n", io::text(visitor->peer_endpoint().address()).c_str());
    std::array<std::byte, 32> room;
    auto words = lease::borrow(room);
    constexpr std::string_view coming = "somebody comes\n";
    std::ranges::copy(std::as_bytes(std::span(coming)), words.append(coming.size()).begin());
    (void)co_await visitor->write(std::move(words));
  }
}

int main() try {
  net::run(answer_the_door);
} catch (const failure& e) { // the port is taken, or this system gives no sockets
  return std::puts(e.what()), 1;
}
```

<!-- output: examples/net_linux_first.out -->
```text
the bell is on port 7000
ding! ::ffff:127.0.0.1
ding! ::1
ding! ::ffff:127.0.0.1
```

`net::run` returns when the program's task has ended, and so has everything that it
started. IPv4 callers come as `::ffff:` addresses, so one listener serves both. Link
`vtr::net-system`: that is this library on Linux, and on Windows
[net-windows](../../windows/net-windows/README.md), over which these programs run as they
stand. A connection that is refused is given up there after two seconds, and Windows'
firewall may ask the person at the screen about the bell.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Ask many at the same time

Which of these computers take connections? Each gets a second, and all of them together
too:

<!-- example: examples/knock.hpp#knock -->
```cpp
// What `host` does when somebody comes to `port`, given a second.
task<void> knock(auto& net, auto& names, std::string_view host, std::uint16_t port,
                 std::string& found) {
  try {
    const auto made = co_await io::within(net.loop(), 1_s, [&](io::cancel_token stop) {
      return net::connect(net, names, host, port, stop);
    });
    found = made ? "is there" : "says nothing";
  } catch (const connection_failure& e) { // no such name, or nobody answers
    found = e.what();
  }
}

task<std::vector<std::string>> knock_everywhere(auto& net, auto& names,
                                                std::span<const std::string_view> hosts,
                                                std::uint16_t port) {
  std::vector<std::string> found(hosts.size());
  co_await exec::with_scope([&](exec::open_scope& all) {
    for (std::size_t i = 0; i < hosts.size(); ++i)
      all.start(knock(net, names, hosts[i], port, found[i]));
  });
  co_return found;
}

task<void> tell(auto& net, std::span<const std::string_view> hosts) {
  auto names = net.resolver(); // as this system finds them
  const auto found = co_await knock_everywhere(net, names, hosts, 80);
  for (std::size_t i = 0; i < hosts.size(); ++i)
    std::printf("%s: %s\n", hosts[i].data(), found[i].c_str());
}
```

<!-- example: examples/whos_there.cpp#tell -->
```cpp
int main(int argc, char** argv) try {
  const std::vector<std::string_view> hosts(argv + 1, argv + argc);
  net::run([&](auto& net) { return tell(net, hosts); });
  return end_of_output();    // 1 when a full disk did not take all of it
} catch (const failure& e) { // this system gives no sockets
  return std::puts(e.what()), 1;
}
```

<!-- output: examples/whos_there.out -->
```text
$ whos_there attic.example cellar.example garage.example moon.example
attic.example: is there
cellar.example: nobody answers there
garage.example: says nothing
moon.example: there is no such name
```

`net::connect` looks the name up and tries its IPv6 and IPv4 addresses side by side. It
has no time limit of its own, and `io::within` gives any such call one. `exec::with_scope`
goes on when all that was started in it has ended.

The functions take `auto& net` and `auto& names`: they run on every network that has the
calls of [network](../../../libraries/net/network/README.md).

## Use every core

`net::run` has one core. When that is not enough, the same program runs on all of them,
once on each. A ticket machine, where nobody may draw the number of somebody else:

<!-- example: examples/ticket_machine.cpp -->
```cpp
// A ticket machine at a busy counter, on every core: whoever connects draws a number, and nobody
// has the same. When the roll of 100 is empty, it goes home. Try it with `nc localhost 7001`.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/sync/guarded.hpp>

using namespace vtr;

struct roll {
  int drawn = 0;
  int left = 100;
};

// The next number, or 0 when there is none. What belongs together is done in one with(): another
// core may have drawn the last one just before.
int draw(sync::guarded<roll>& tickets) {
  return tickets.with([](roll& it) {
    if (it.left == 0)
      return 0;
    --it.left;
    return ++it.drawn;
  });
}

// Runs once on each core, with a network of its own. All of them have the one roll.
task<void> hand_out(auto& net, sync::guarded<roll>& tickets) {
  auto door = net.listen({io::ipv6_address::any(), 7001}); // one door, whose visitors they share
  const io::cancel_token over = net.core().stop();
  while (!over.requested()) {
    auto visitor = co_await door.accept(over);
    if (!visitor)
      continue; // it has hung up already, or the machine goes home
    const int number = draw(tickets);
    const std::string words =
        number != 0 ? "number " + std::to_string(number) + "\n" : "the roll is empty\n";
    std::array<std::byte, 32> room;
    auto text = lease::borrow(room);
    std::ranges::copy(std::as_bytes(std::span(words)), text.append(words.size()).begin());
    (void)co_await visitor->write(std::move(text));
    if (number == 100)
      net.core().end_all(); // the other cores too
  }
}

int main() try {
  sync::guarded<roll> paper;
  net::run_on_every_core([](auto& net, auto& tickets) { return hand_out(net, tickets); }, paper);
  std::printf("%d numbers drawn\n", paper.with([](const roll& it) { return it.drawn; }));
} catch (const failure& e) { // the port is taken, or this system gives no sockets
  return std::puts(e.what()), 1;
}
```

<!-- output: examples/ticket_machine.out -->
```text
100 numbers drawn
```

Each core has a network and a loop of its own, so within one of them nothing changes: no
locks, and what a `co_await` waits for stays there. `net.listen` at the same address is
one door for all. A new visitor goes to the core that has the fewest, and from one that
computes to one that has time.

What the cores have together stands behind the program:

| You give | What the cores have |
| --- | --- |
| a `sync::guarded<roll>`, a `std::atomic` | one, which all of them change |
| a `const` object, or one made in the call | one, which nobody changes |
| `net::one_each<shop>(settings)` | each a `shop` of its own; what one changes there, the others do not see |

Anything else does not compile, and the compiler's message says which of the three to
take. Nor does a `guarded` with something in it that belongs to one core: a stream, a stop
token, a buffer that was read into. `with()` is short and waits for nothing, because
another core stands still meanwhile. A core's own `shop` is there until the program, and
what was spawned on `net.loop()`, has ended. The shop itself starts nothing that goes on:
the program does, with the shop, in `exec::with_scope`.

- `net.core().share_of(90)`: this core's part of a number that is meant for the whole
  program, such as the connections to a database.
- `net.core().first()`: true on one of them, for what is to happen once.
- `net.core().stop()` and `end_all()`: the stop of all cores. `net.ctrl_c()` stops all
  too, and so does a program that throws; the call then throws the same.
- `net::at_most{4}` before the program: four cores, or fewer where there are fewer.

It takes the cores that the system lets the program have: on Linux those of `taskset` or
of its container, on Windows those of `start /affinity` or of its job. Of a Windows
computer with more than 64 processors a program has all from Windows 11 and Server 2022
on, and before that 64 at most.

**What the compiler does not see.** It looks at the types that you give, not at what the
program reaches in another way. These compile, and go wrong now and then under load:

- A global or `static` variable that the program changes. Give it as an argument.
- A pointer in a `const` object: the object is constant, what it points to is not. Put
  the thing itself in, or a `sync::guarded` around it.
- A pointer in a template of your own that also takes a number, `fixed_list<roll*, 8>`.
  Give the rolls themselves.
- A lambda as an argument that captures something by reference, `[&prices]`. Give
  `prices` itself.
- Something of one core in a `guarded`, when a class of yours with a constructor, a base
  class or private members holds it. In a plain struct and in a template it is seen. Copy
  what it has, as a `std::string`.
- A `mutable` member, such as a cache that a `const` function fills. Each core gets its
  own cache with `net::one_each`, or all share one in a `sync::guarded`.

## Know what it costs

<!-- example: examples/net_linux_cost.cpp#cost -->
```cpp
auto door = net.listen({io::ipv6_address::loopback(), 0});
auto names = net.resolver();
const auto before = alloc::default_pool::stats().allocations;
auto caller = co_await net.connect(door.local_endpoint());
auto visitor = co_await door.accept();
std::printf("the network:  %5zu bytes\n", sizeof(net));
std::printf("a listener:   %5zu bytes\n", sizeof(door));
std::printf("a resolver:   %5zu bytes\n", sizeof(names));
std::printf("a connection: %5zu bytes\n", sizeof(*visitor));
```

<!-- output: examples/net_linux_cost.out -->
```text
the network:    624 bytes
a listener:      16 bytes
a resolver:    5384 bytes
a connection:    24 bytes
```

That is on Linux; on Windows each is about the same. The network also has a ring, in the
kernel's memory, and room for 1,024 operations at a
time, which grows. A connection has no buffer: a read fills yours. What waits takes memory
for its frame alone. A resolver is only there while you keep it.

What you write goes out at once and is not collected into larger packets (Nagle's
algorithm is off). Write a message whole, or many small packets go.

## When it goes wrong

- `net::run` throws `vtr::io_failure` before your program starts where there are no
  sockets, and says why: a kernel that is too old, or a rule that forbids io_uring.
- `net.listen` throws `vtr::state_conflict` when the port is taken.
- `net::connect` throws `vtr::connection_failure`, and `what()` says which it was, as
  above. `net.connect`, to an address, throws the same kind with the system's words.
- **A task that never ends** keeps `net::run` from returning. Start it in
  `exec::with_scope`, which stops it with the rest.
- On every core, a program that does not listen to `net.core().stop()` keeps the others
  from returning. After five seconds a line on the console says which core still runs.
- A machine without IPv6 runs the same programs, over IPv4. What needs an IPv6 address
  there fails at once: `this system has no IPv6, and that address needs it`.

Ctrl-C ends the program at once, as it does any other. One that wants to say good-bye
first waits for it with `co_await net.ctrl_c(stop)`, beside its work.

## Testing your program

A test makes up a network and the computers in it. No port of yours is opened, nobody is
asked for a name, and nothing waits. This is the program from above, with its four hosts:

<!-- example: examples/net_app_test.cpp#test -->
```cpp
const std::array<std::string_view, 4> hosts{"attic.example", "cellar.example", "garage.example",
                                            "moon.example"};
net::testing::made_up_network net;
net::testing::server attic(net, "attic.example", 80, {});
net.add_host("cellar.example"); // no server is there, so it refuses
net.add_host("garage.example");
net.silence("garage.example");
net::run(net, [&](auto& on) { return tell(on, hosts); });
```

<!-- output: examples/net_app_test.out -->
```text
attic.example: is there
cellar.example: nobody answers there
garage.example: says nothing
moon.example: there is no such name
```

Link `vtr::network-testing` in the test's program. The second that the garage gets passes
on the network's own clock, at once.

### A server that misbehaves

This program asks a thermometer in the lab, which says a line to whoever connects:

<!-- example: examples/thermometer_test.cpp#app -->
```cpp
// The line that the thermometer says, such as "21.5\n". None when it stops before its end.
task<std::optional<std::string>> read_line(auto& net, io::cancel_token stop) {
  auto names = net.resolver();
  auto lab = co_await net::connect(net, names, "lab.example", 7000, stop);
  if (!lab)
    co_return std::nullopt; // asked to stop
  std::string line;
  while (!line.ends_with('\n')) {
    std::array<char, 16> some;
    const auto got =
        co_await lab->read(lease::borrow(std::as_writable_bytes(std::span(some))), stop);
    if (!got.status || *got.status == 0)
      co_return std::nullopt;
    line.append(some.data(), *got.status);
  }
  co_return line;
}

// The same in words, for whoever looks at the screen.
task<std::string> temperature(auto& net) {
  try {
    const auto line = co_await io::within(
        net.loop(), 5_s, [&](io::cancel_token stop) { return read_line(net, stop); });
    co_return line.value_or("unknown\n");
  } catch (const connection_failure& e) { // no such name, or nobody answers
    co_return std::string(e.what()) + "\n";
  }
}

// Asks every minute, and says when the answer is another one than before.
task<void> watch(auto& net, io::cancel_token stop) {
  const auto start = net.loop().now();
  std::string last;
  while (!stop.requested()) {
    const auto now = co_await temperature(net);
    const auto minute = int((net.loop().now() - start).count_ms() / 60'000);
    if (now != last)
      std::printf("minute %2d: %s", minute, now.c_str());
    last = now;
    (void)co_await net.loop().sleep_for(1_min, stop);
  }
}
task<void> watch_for(auto& net, time::duration how_long) {
  (void)co_await io::within(net.loop(), how_long,
                            [&](io::cancel_token stop) { return watch(net, stop); });
}
```

What a server does is a list of steps, and it may do them badly:

<!-- example: examples/thermometer_test.cpp#steps -->
```cpp
const auto asks = [](auto& on) { return temperature(on); };
net::testing::made_up_network net;
net::testing::server lab(net, "lab.example", 7000, {step::says("21.5\n")});
std::printf("good:   %s", net::run(net, asks).c_str());
lab.plays({step::drips("21.5\n", 500_ms)}); // a byte at a time
std::printf("slow:   %s", net::run(net, asks).c_str());
lab.plays({step::says("21."), step::hangs_up()});
std::printf("half:   %s", net::run(net, asks).c_str());
lab.plays({step::says("21."), step::unplugs(), step::says("5\n")});
std::printf("pulled: %s", net::run(net, asks).c_str());
```

There are also `step::hears`, `waits`, `resets` and `plugs_in`. Then an hour, in the
middle of which somebody pulls out the cable for ten minutes. It passes in a moment:

<!-- example: examples/thermometer_test.cpp#hour -->
```cpp
net.plug_in();
lab.plays({step::says("21.5\n")});
net.after(20_min, [&] { net.unplug(); });
net.after(30_min, [&] { net.plug_in(); });
net::run(net, [](auto& on) { return watch_for(on, 1_h); });
```

<!-- output: examples/thermometer_test.out -->
```text
good:   21.5
slow:   21.5
half:   unknown
pulled: unknown
minute  0: 21.5
minute 20: unknown
minute 30: 21.5
```

### What a test can rely on

- **The same run every time.** Random numbers come from a seed, 1 unless the test gives
  another: `made_up_network net({.seed = 7, .in_pieces = true})`. With `in_pieces` a line
  arrives in parts, as it may on every network, and each seed cuts it elsewhere.
  [`many_seeds.cpp`](../../../libraries/net/network-testing/examples/many_seeds.cpp) finds
  a bug with it.
- `net::testing::expect_failure(net, program, code)` runs a program that should fail. When
  it does not, or fails in another way, it throws what it saw instead. A time in its texts
  is the network's time.
- **A program that waits for something that never comes** does not hang. The test program
  ends with a panic that says what each server is at. The tests after it do not run then.
  It is no exception because the program's tasks cannot be taken away while something
  still waits in them.
- A web server for a test, https included, is in the guide of
  [web-client](../../../libraries/net/web-client/USAGE.md#testing-your-program).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The network itself is ready for a program on Linux. Sending a line of text over it is
still work by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::ranges::copy(std::as_bytes(std::span(coming)), words.append(coming.size()).begin());`
  breaks 1: a text that is sent has to be copied into a lease first. Wanted:
  `co_await io::write_text(*visitor, "somebody comes\n");`.
