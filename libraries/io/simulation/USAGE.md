# simulation: a bad network in your test, for the bug that needs bad luck

Your program works on your desk. Once in sixty evenings, though, an answer gets lost at
the wrong moment, and a customer gets two pizzas. You cannot repeat it, so you cannot fix
it.

Here is a network that lives in your test. It loses, delays, doubles and cuts what you
send, as you ask, and it does the same again when you give it the same number. A second in
it takes no time, since the clock jumps to whatever comes next, so a test can try a
thousand evenings. And the program under test is your own code, the same that runs over
real sockets, as long as it is written with vtr's [`executor`](../executor/USAGE.md) and
gets its sockets as template parameters.

It is for tests. It needs an operating system and takes what memory it likes.

## A first program

Somebody orders a pizza over a radio that loses two messages of five:

<!-- example: examples/simulation_pizza.cpp -->
```cpp
// One order, on a radio that loses two messages of five.
#include "evening.hpp"

int main() {
  const sim::datagram_config storm{.latency = time::milliseconds(80), .loss = 0.4};
  std::printf("pizzas: %d\n", evening(/*seed=*/4, storm, /*careful=*/false).pizzas);
}
```

<!-- output: examples/simulation_pizza.out -->
```text
 0.00 s  customer: a pizza, please
 1.00 s  customer: a pizza, please
 1.08 s  shop:     it is on its way
 1.16 s  customer: thank you
pizzas: 1
```

The first order got lost. The customer asked again after a second and had an answer.
Nobody waited for that second, the program is done at once.

An `evening` is a world made of a number, with a clock and a network in it, and two
sockets on that network:

<!-- example: examples/evening.hpp -->
```cpp
// One evening of a pizza shop, on a simulated radio.
#pragma once

#include "pizza.hpp"

#include <cstdint>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

struct outcome {
  int pizzas = 0;
  bool thanked = false; // the customer has had an answer
};

inline task<void> customer(exec::executor& ex, sim::datagram_socket& radio, auto& papers,
                           io::ipv4_endpoint shop, bool& thanked, io::cancel_source& closing) {
  thanked = co_await order_pizza(ex, radio, papers, shop, "pizza, order 17");
  if (!thanked)
    tell(ex, "customer: then I will cook");
  co_await ex.sleep_for(time::seconds(5)); // what is still on its way arrives
  closing.request_cancel();
}

inline outcome evening(std::uint64_t seed, sim::datagram_config weather, bool careful) {
  sim::world world(seed); // the same seed, the same evening
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  sim::datagram_network air(devices, weather);

  const io::ipv4_endpoint shop{io::ipv4_address::from_octets(10, 0, 0, 1), 7000};
  const io::ipv4_endpoint home{io::ipv4_address::from_octets(10, 0, 0, 2), 7000};
  auto shop_radio = sim::datagram_socket::bind(air, shop);
  auto home_radio = sim::datagram_socket::bind(air, home);

  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  kitchen oven{.careful = careful};
  bool thanked = false;
  io::cancel_source closing;
  exec::executor ex{time::clock_ref(clock)};
  if (ex.spawn(run_shop(ex, shop_radio, papers, oven, closing.token()), "shop"))
    exec::run(ex, customer(ex, home_radio, papers, shop, thanked, closing), world);
  exec::drain(ex, world);
  return {oven.pizzas, thanked};
}
```

The `executor` runs the tasks and gets `world` where a real program has its ring or port.

And this is what is tested. It knows a socket when it sees one, and nothing of a
simulation:

<!-- example: examples/pizza.hpp -->
```cpp
// A pizza is ordered by radio. Any message may get lost, so the customer asks again until
// there is an answer. Nothing here knows that the radio is simulated.
#pragma once

#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

inline bool aloud = true;

inline void tell(exec::executor& ex, const char* what) {
  if (aloud)
    std::printf("%5.2f s  %s\n", static_cast<double>(ex.now().ns) / 1e9, what);
}

inline std::string_view text_of(const lease& paper) {
  return {reinterpret_cast<const char*>(paper.bytes().data()), paper.bytes().size()};
}

// Orders once a second until the shop repeats the order. False after ten times.
template <io::datagram_socket Socket>
task<bool> order_pizza(exec::executor& ex, Socket& radio, auto& papers, io::ipv4_endpoint shop,
                       std::string_view order) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    tell(ex, "customer: a pizza, please");
    if (lease paper = papers.try_acquire()) { // no memory is as good as lost
      std::memcpy(paper.append(static_cast<std::uint32_t>(order.size())).data(), order.data(),
                  order.size());
      (void)co_await radio.send_to(std::move(paper), shop);
    }

    const auto next_attempt = ex.now() + time::seconds(1);
    if (lease paper = papers.try_acquire()) {
      io::cancel_source give_up;
      const exec::executor::deadline limit(ex, give_up, next_attempt);
      const auto answer = co_await radio.receive_from(std::move(paper), give_up.token());
      if (answer.status && answer.status->source == shop && text_of(answer.buffer) == order) {
        tell(ex, "customer: thank you");
        co_return true;
      }
    }
    co_await ex.sleep_until(next_attempt); // whatever went wrong, not at once again
  }
  co_return false;
}

struct kitchen {
  bool careful = false; // looks whether it has had an order before
  int pizzas = 0;
  std::set<std::string> orders{};

  void take(std::string_view order) {
    const bool is_new = orders.emplace(order).second;
    if (is_new || !careful)
      ++pizzas;
  }
};

// Bakes what is ordered and repeats the order, until it is told to close.
template <io::datagram_socket Socket>
task<void> run_shop(exec::executor& ex, Socket& radio, auto& papers, kitchen& oven,
                    io::cancel_token closing) {
  while (!closing.requested()) {
    lease paper = papers.try_acquire();
    if (!paper) { // no memory now, perhaps in a second
      co_await ex.sleep_for(time::seconds(1), closing);
      continue;
    }
    auto order = co_await radio.receive_from(std::move(paper), closing);
    if (!order.status) { // closing, or something went wrong: then not at once again
      co_await ex.sleep_for(time::seconds(1), closing);
      continue;
    }
    oven.take(text_of(order.buffer));
    tell(ex, "shop:     it is on its way");
    (void)co_await radio.send_to(std::move(order.buffer), order.status->source);
  }
}
```

On Linux you give the same functions a `vtr::uring::udp_socket`, on Windows a
`vtr::iocp::udp_socket`. Link `vtr::simulation`, `vtr::executor` and `vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Search for the evening that goes wrong

What if the order arrives and the answer gets lost? Do not work out when that happens. Try
a thousand evenings on a radio that is nearly good:

<!-- example: examples/simulation_search.cpp#search -->
```cpp
// The first of a thousand evenings with two pizzas for one order, or thanks for none.
std::optional<std::uint64_t> bad_evening(sim::datagram_config weather, bool careful) {
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    const outcome seen = evening(seed, weather, careful);
    if (seen.pizzas > 1 || (seen.thanked && seen.pizzas == 0))
      return seed;
  }
  return std::nullopt;
}
```

<!-- example: examples/simulation_search.cpp#main -->
```cpp
const sim::datagram_config mild{.latency = time::milliseconds(80), .loss = 0.01};
aloud = false;
if (const auto seed = bad_evening(mild, false)) {
  std::printf("evening %d goes wrong. Once more, aloud:\n", static_cast<int>(*seed));
  aloud = true;
  std::printf("pizzas: %d\n", evening(*seed, mild, false).pizzas);
}
```

There it is. The cure is in `kitchen`, where a `careful` shop looks whether it has had an
order before. Now that nothing should go wrong, make the weather worse:

<!-- example: examples/simulation_search.cpp#cured -->
```cpp
const sim::datagram_config foul{.latency = time::milliseconds(80),
                                .jitter = time::seconds(2), // messages overtake each other
                                .loss = 0.3,
                                .duplicate = 0.3};
aloud = false;
for (const auto& weather : {mild, foul})
  if (const auto seed = bad_evening(weather, true)) {
    std::printf("evening %d still goes wrong\n", static_cast<int>(*seed));
    return 1;
  }
std::puts("a careful shop: 2000 good evenings");
```

<!-- output: examples/simulation_search.out -->
```text
evening 45 goes wrong. Once more, aloud:
 0.00 s  customer: a pizza, please
 0.08 s  shop:     it is on its way
 1.00 s  customer: a pizza, please
 1.08 s  shop:     it is on its way
 1.16 s  customer: thank you
pizzas: 2
a careful shop: 2000 good evenings
```

These are the things that you can ask of the network, all of them off at first but for a
latency of 100 microseconds:

| `sim::datagram_config` | |
|---|---|
| `latency` | how long each message takes |
| `jitter` | up to this much more, so that messages overtake each other |
| `loss`, `duplicate` | the share that gets lost, or comes twice; 0.01 is one of a hundred |
| `refuse_unbound` | a message to nobody gives its sender `connection_refused` |

**Check what must be true in any weather.** "One order, one pizza" is not: in a storm all
ten orders may get lost, and the customer cooks. "Never two, and one if the customer said
thank you" is.

**Print the number when a check fails.** It is all you need to see the evening again, as
long as the program sends the same things in the same order. After you have changed the
program, evening 45 is another evening. If it is a good one now, that does not mean that
the bug is gone, so search again.

A thousand good evenings show that a bug is rare, not that there is none. With one message
of a hundred lost, 16 of the first thousand went wrong. Rarer bugs need worse weather, or
more evenings.

## Take away the memory

A program that never runs out of memory at home does so at a customer's.
`faulty_allocator`, in `<vtr/sim/memory.hpp>`, refuses when you say so. The functions
under test take the pool as a template parameter, too:

<!-- example: examples/simulation_memory.cpp#memory -->
```cpp
sim::faulty_allocator<> memory(/*seed=*/1);
paged_buffer_pool<alloc::allocator_ref<sim::faulty_allocator<>>> papers(100, memory);
memory.fail_after = 0; // the pool finds none for its first message
world.after(time::milliseconds(2500), [&] { memory.recover(); });
```

<!-- output: examples/simulation_memory.out -->
```text
 0.00 s  customer: a pizza, please
 1.00 s  customer: a pizza, please
 2.00 s  customer: a pizza, please
 3.00 s  customer: a pizza, please
 3.00 s  shop:     it is on its way
 3.00 s  customer: thank you
pizzas: 1, refused: yes
```

`world.after` lets something happen at a time that you choose. `failure_probability`
refuses now and then, in place of always; give the allocator the number of the evening,
and each evening has refusals of its own.

This refuses new pages, not messages. A pool that has lent out one message has a page full
of them and goes on lending, so an allocator that refuses in the middle of the evening
changes nothing. For that, give the functions a small pool of your own, whose
`try_acquire()` returns `{}` while there should be no memory.

This program found a mistake in our own shop. It gave `receive_from` a lease without
looking whether there was one. A receive without memory does not fail. It waits, takes the
next message and throws it away, and the shop baked a pizza for an empty order. So look at
each lease before you pass it on, as `run_shop` does.

## Cut what you read into pieces

A connection keeps the order of what you write, and nothing else. This one hands over four
bytes at most and sometimes takes only a part:

<!-- example: examples/simulation_pieces.cpp#call -->
```cpp
void call(const char* name, auto shop) {
  sim::world world;
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  auto [here, there] = sim::make_stream_pair(devices, {.max_chunk = 4, .partial_write = 0.5});
```

A shop that takes the first read for the whole order works for years and then does not.
The other one reads on until the line is complete:

<!-- example: examples/simulation_pieces.cpp#hasty -->
```cpp
// Takes what the first read gives for the whole order.
template <io::byte_stream Stream>
task<void> hasty_shop(Stream& line, auto& papers, std::string& order) {
  lease paper = papers.try_acquire();
  if (!paper)
    co_return;
  const auto heard = co_await line.read(std::move(paper));
  const auto text = heard.buffer.bytes();
  order.assign(reinterpret_cast<const char*>(text.data()), text.size());
}
```

<!-- example: examples/simulation_pieces.cpp#patient -->
```cpp
// Reads on until the line is complete. Without its end, the order is none.
template <io::byte_stream Stream>
task<void> patient_shop(Stream& line, auto& papers, std::string& order) {
  while (!order.ends_with('\n') && order.size() < 100) {
    lease paper = papers.try_acquire();
    if (!paper)
      break; // no memory
    const auto heard = co_await line.read(std::move(paper));
    if (!heard.status || *heard.status == 0)
      break; // the customer has hung up
    const auto text = heard.buffer.bytes();
    order.append(reinterpret_cast<const char*>(text.data()), text.size());
  }
}
```

<!-- output: examples/simulation_pieces.out -->
```text
the hasty shop heard "one"
the patient shop heard "one pizza"
```

Connections are in `<vtr/sim/stream.hpp>`. The customer writes with `io::write_all` from
`<vtr/io/stream_util.hpp>`, since `write` may take only a part.

The pieces show only to a reader that is already waiting. What has arrived in the
meantime comes in one read, as in life.

**With machines instead of sockets.** To test a program that runs on vtr's own network
stack, take `net::testing::sim_network` from `<vtr/net/testing/sim_network.hpp>`, where
each machine has an address and a network card. The guides of
[`dns`](../../net/dns/USAGE.md#testing-your-program) and
[`dhcp`](../../net/dhcp/USAGE.md#testing-your-program) show such tests.

## When it goes wrong

- **`nothing can happen any more in the simulated world of seed 45`**, and the program is
  over. Every task waits, and nothing is on its way that could wake one. The message goes
  on with what waits for a device and since when, such as `receive_from on the socket at
  10.0.0.1:7000, since 0.080000 s`. Usually that is the message whose loss nobody thought
  of: the wait needs a time limit. What is not listed waits for another task. To have the
  list at any other moment, print `world.who_waits()`.
- **The test never ends.** A task yields for ever or waits again and again, and the clock
  has always somewhere to go. Let your test runner have a time limit.
- **It works here and not outside.** The world knows latency and loss, and nothing of how
  long your code computes: a second of work takes no time in it. So two readings of its
  clock agree where a real clock has moved on, and a loop that needs them to agree works
  here and spins on a machine. `clock.move_at_each_reading(vtr::time::nanoseconds(1))`
  makes each reading later than the one before. Two more things are not in it. A real
  socket may throw a `vtr::failure` when the system reports one, so in a program that must
  go on, catch it as [`executor`'s
  beacon](../executor/USAGE.md#leave-something-running-and-stop-it-in-the-end) does. And a
  `sim::stream` takes all that you write, however little the other side reads. Code that
  is written for `io::stream`, which is another interface, can have
  `sim::make_exchange_pair` from `<vtr/sim/exchange_stream.hpp>`, whose queue is as long
  as its `receive_buffers` say.
- **An assertion or a crash at the end of an evening.** Have all tasks ended? Throw the
  switch and `drain`, or you see `assertion failed: regs_.empty()`. Then look at the
  order: the world comes first, then the clock, the devices and the network, the sockets,
  the pool, and the executor last. What is made last goes first.
- **A `vtr::state_conflict` that says `address in use`** comes from `bind` when two
  sockets want the same address and port. Port 0 finds a free one, and `local_endpoint()`
  says which.
- **`invalid_argument` from a connection.** Its `read` was given an empty lease. Unlike a
  receive, it throws.
- **The program uses more and more memory.** The ends of a connection stay until their
  `io_backend` goes. Make a new world for each run, as `evening` does.

## Testing your program

This whole guide is about that. To make the search part of your build, let `main` return 1
when an evening goes wrong, as the program with the cure does.

Is the test itself any good? Take the cure out again and see whether it fails. Here it
does, at the 45th try.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The tests of vtr's protocols run on it, from a single name lookup to a web server that
serves a simulated week. It finds bugs that nobody would have thought of. Setting up a
small test takes too many lines, though, and it does not say what it did with a message.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `sim::io_backend devices(world);` breaks 1: a test needs a world, a clock, a backend, a
  network and an executor, in this order. Wanted: `sim::test_bench bench(seed);`, with all
  of them in it.
- `for (std::uint64_t seed = 1; seed <= 1000; ++seed) {` breaks 1: everybody writes this
  loop, and how to print the number. Wanted: `sim::search(1000, evening_is_good)`.
- `tell(ex, "customer: a pizza, please");` breaks 4: the program has to tell its own
  story, since the world's trace has numbers and says nothing of a lost message. Wanted: a
  trace that reads like this one, with losses.
- `sim::datagram_network air(devices, weather);` breaks 4: the weather is fixed when the
  network is made. Wanted: a cable that can be pulled and put back.
- `if (!paper) { // no memory now, perhaps in a second` breaks 2: without this line, a
  message is lost and nothing says so. Wanted: a `receive_from` that answers
  `no_buffer_space` when it is given no memory.
- `memory.fail_after = 0; // the pool finds none for its first message` breaks 2: in the
  middle of a run it changes nothing, since the pool has pages left. Wanted: a pool for
  tests that has no message to lend from now on.
- Held by the release check: `vtr/sim/stream.hpp stream_config`.
- Held by the release check: `vtr/sim/devices.hpp datagram_config`.
- Held by the release check: `vtr/sim/devices.hpp link_config`.
- Held by the release check: `tests/contracts_test.cpp`.
- Held by the release check: `tests/lifetime_test.cpp`.
