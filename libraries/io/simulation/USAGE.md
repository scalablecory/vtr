# simulation: find the bug that needs bad luck

Your program works on your desk. Once in sixty evenings, though, an answer gets lost at
the wrong moment, and a customer gets two pizzas. You cannot repeat it, so you cannot fix
it.

Here is a network that lives in your test. It loses, delays, doubles and cuts what you
send, as you ask, and it does the same again when you give it the same number. A second in
it takes no time, so a test can try a thousand evenings. And the program under test is
your own code, the same that runs over real sockets, as long as it is written with vtr's
[`executor`](../executor/USAGE.md) and gets its sockets as template parameters.

It is for tests. It needs an operating system and takes what memory it likes.

## A first program

Somebody orders a pizza over a radio that loses two messages of five:

<!-- example: examples/simulation_pizza.cpp -->
```cpp
// One order, on a radio that loses two messages of five.
#include "evening.hpp"

int main() {
  const int pizzas = evening(/*seed=*/4, /*loss=*/0.4, /*careful=*/false);
  std::printf("pizzas: %d\n", pizzas);
}
```

<!-- output: examples/simulation_pizza.out -->
```text
 0.00 s  customer: a pizza, please, for order 17
 1.00 s  customer: a pizza, please, for order 17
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

inline task<void> customer(exec::executor& ex, sim::datagram_socket& radio, auto& papers,
                           io::ipv4_endpoint shop, io::cancel_source& closing) {
  if (!co_await order_pizza(ex, radio, papers, shop))
    tell(ex, "customer: then I will cook");
  co_await ex.sleep_for(time::seconds(5)); // what is still on its way arrives
  closing.request_cancel();
}

// How many pizzas are baked for one order. `loss` is the share of messages that get lost.
inline int evening(std::uint64_t seed, double loss, bool careful) {
  sim::world world(seed); // the same seed, the same evening
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  sim::datagram_network air(devices, {.latency = time::milliseconds(80), .loss = loss});

  const io::ipv4_endpoint shop{io::ipv4_address::from_octets(10, 0, 0, 1), 7000};
  const io::ipv4_endpoint home{io::ipv4_address::from_octets(10, 0, 0, 2), 7000};
  auto shop_radio = sim::datagram_socket::bind(air, shop);
  auto home_radio = sim::datagram_socket::bind(air, home);

  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  kitchen oven{.careful = careful};
  io::cancel_source closing;
  exec::executor ex{time::clock_ref(clock)};
  if (ex.spawn(run_shop(ex, shop_radio, papers, oven, closing.token()), "shop"))
    exec::run(ex, customer(ex, home_radio, papers, shop, closing), world);
  exec::drain(ex, world);
  return oven.pizzas;
}
```

The `executor` runs the tasks and gets `world` where a real program has its ring or port.
When every task waits, the world jumps to what comes next.

And this is what is tested. It knows a socket when it sees one, and nothing of a
simulation:

<!-- example: examples/pizza.hpp#customer -->
```cpp
// Asks for one pizza, once a second. False when nobody has answered after ten times.
template <io::datagram_socket Socket>
task<bool> order_pizza(exec::executor& ex, Socket& radio, auto& papers, io::ipv4_endpoint shop) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    tell(ex, "customer: a pizza, please, for order 17");
    co_await say(radio, papers.try_acquire(), "pizza, 17", shop);

    const auto next_attempt = ex.now() + time::seconds(1);
    if (lease paper = papers.try_acquire()) {
      io::cancel_source give_up;
      const exec::executor::deadline limit(ex, give_up, next_attempt);
      const auto answer = co_await radio.receive_from(std::move(paper), give_up.token());
      if (answer.status && answer.status->source == shop) {
        tell(ex, "customer: thank you");
        co_return true;
      }
    }
    co_await ex.sleep_until(next_attempt); // whatever went wrong, not at once again
  }
  co_return false;
}
```

<!-- example: examples/pizza.hpp#shop -->
```cpp
struct kitchen {
  bool careful = false; // looks whether it has had this order before
  int pizzas = 0;
  std::string last_order{};

  void take(std::string_view order) {
    if (careful && order == last_order)
      return;
    last_order = order;
    ++pizzas;
  }
};

// Bakes what is ordered and answers, until it is told to close.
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
    const auto text = order.buffer.bytes();
    oven.take({reinterpret_cast<const char*>(text.data()), text.size()});
    tell(ex, "shop:     it is on its way");
    co_await say(radio, std::move(order.buffer), "on its way", order.status->source);
  }
}
```

<!-- example: examples/pizza.hpp#say -->
```cpp
template <io::datagram_socket Socket>
task<void> say(Socket& radio, lease paper, std::string_view text, io::ipv4_endpoint to) {
  if (!paper)
    co_return; // no memory: as good as lost
  paper.clear();
  std::memcpy(paper.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await radio.send_to(std::move(paper), to);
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
// The first of a thousand evenings on which one order does not make one pizza.
std::optional<std::uint64_t> bad_evening(bool careful) {
  for (std::uint64_t seed = 1; seed <= 1000; ++seed)
    if (evening(seed, 0.01, careful) != 1)
      return seed;
  return std::nullopt;
}
```

<!-- example: examples/simulation_search.cpp#main -->
```cpp
aloud = false;
if (const auto seed = bad_evening(false)) {
  std::printf("evening %d goes wrong. Once more, aloud:\n", static_cast<int>(*seed));
  aloud = true;
  std::printf("pizzas: %d\n", evening(*seed, 0.01, false));
  aloud = false;
}
if (!bad_evening(true))
  std::puts("a careful shop: 1000 good evenings");
```

<!-- output: examples/simulation_search.out -->
```text
evening 45 goes wrong. Once more, aloud:
 0.00 s  customer: a pizza, please, for order 17
 0.08 s  shop:     it is on its way
 1.00 s  customer: a pizza, please, for order 17
 1.08 s  shop:     it is on its way
 1.16 s  customer: thank you
pizzas: 2
a careful shop: 1000 good evenings
```

There it is, and evening 45 stays bad until you have fixed it. The cure is the line with
`careful` in `kitchen`: the shop looks whether it has had this order before.

Check what must be true on every evening, here one order and one pizza, and not when each
message comes. Print the number when a check fails, since the number is all you need to
see it again. It stands for the same evening as long as the program sends the same things
in the same order. After you have changed the program, search again.

A thousand good evenings show that such a bug is rare, not that there is none. With one
message of a hundred lost, 16 of these thousand went wrong. A bug that needs three losses
in a row calls for a worse radio or more evenings.

## Take away the memory

A program that never runs out of memory at home does so at a customer's.
`faulty_allocator` refuses when you say so:

<!-- example: examples/simulation_memory.cpp#memory -->
```cpp
sim::faulty_allocator<> memory(/*seed=*/1);
paged_buffer_pool<alloc::allocator_ref<sim::faulty_allocator<>>> papers(100, memory);
memory.fail_after = 0; // from now on it refuses
world.after(time::milliseconds(2500), [&] { memory.recover(); });
```

<!-- output: examples/simulation_memory.out -->
```text
 0.00 s  customer: a pizza, please, for order 17
 1.00 s  customer: a pizza, please, for order 17
 2.00 s  customer: a pizza, please, for order 17
 3.00 s  customer: a pizza, please, for order 17
 3.00 s  shop:     it is on its way
 3.00 s  customer: thank you
pizzas: 1, refused: yes
```

The allocator is in `<vtr/sim/memory.hpp>`, and the functions under test take the pool as
a template parameter, too. `world.after` lets something happen at a time that you choose.
`failure_probability` refuses now and then, in place of always.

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
task<void> hasty_shop(Stream& line, paged_buffer_pool<>& papers, std::string& order) {
  const auto heard = co_await line.read(papers.try_acquire());
  const auto text = heard.buffer.bytes();
  order.assign(reinterpret_cast<const char*>(text.data()), text.size());
}
```

<!-- example: examples/simulation_pieces.cpp#patient -->
```cpp
// Reads on until the line is complete, or the customer has hung up.
template <io::byte_stream Stream>
task<void> patient_shop(Stream& line, paged_buffer_pool<>& papers, std::string& order) {
  while (!order.ends_with('\n') && order.size() < 100) {
    const auto heard = co_await line.read(papers.try_acquire());
    if (!heard.status || *heard.status == 0)
      break;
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

Connections are in `<vtr/sim/stream.hpp>`. The customer writes with `write_all` from
`<vtr/io/stream_util.hpp>`, since `write` may take only a part.

The pieces show only to a reader that is already waiting. What has arrived in the
meantime comes in one read, as in life.

**With machines instead of sockets.** To test a program that runs on vtr's own network
stack, take `net::testing::sim_network`, where each machine has an address and a network
card. The guides of [`dns`](../../net/dns/USAGE.md#testing-your-program) and
[`dhcp`](../../net/dhcp/USAGE.md#testing-your-program) show such tests.

## When it goes wrong

- **The test never ends.** Every task waits for something that cannot happen, and `run`
  of the executor goes on looking. Put a last event into the world, such as
  `world.after(time::seconds(3600), [] { std::puts("stuck"); std::exit(1); });`.
- **It works here and not outside.** The world knows latency and loss, and nothing of how
  long your code computes: a second of work takes no time in it. What the kernel does,
  such as a full send buffer, is not in it either. A `sim::stream` takes all that you
  write, however little the other side reads. When that matters, take
  `vtr::sim::make_exchange_pair`, whose queue is as long as you say.
- **An exception `address in use`** comes from `bind` when two sockets want the same
  address and port. Port 0 finds a free one.
- **The program uses more and more memory.** The ends of a connection stay until their
  `io_backend` goes. Make a new world for each run, as `evening` does.
- **Everything ends in an assertion.** Make things in the order that `evening` does: the
  world first, then the clock, the devices and the network, the sockets, and the executor
  last. What is made last goes first.

## Testing your program

This whole guide is about that. What is left is to make the search part of your build:
return 1 from `main` when `bad_evening` finds one, and print its number.

Is the test itself any good? Take the cure out again and see whether it fails. Here that
is `evening(seed, 0.01, false)`, which it finds at the 45th try.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Every network test of vtr runs on it, from single protocols to a web server that serves a
simulated week. It finds bugs that nobody would have thought of. Setting up a small test
takes too many lines, though, and it does not say what it did with a message.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `sim::io_backend devices(world);` breaks 1: a test needs a world, a clock, a backend, a
  network and an executor, in this order. Wanted: `sim::test_bench bench(seed);`, with all
  of them in it.
- `for (std::uint64_t seed = 1; seed <= 1000; ++seed)` breaks 1: everybody writes this
  loop, and how to print the number. Wanted: `sim::search(1000, evening_is_good)`.
- `tell(ex, "customer: a pizza, please, for order 17");` breaks 4: the program has to tell
  its own story, since the world's trace has numbers and says nothing of a lost message.
  Wanted: a trace that reads like this one, with losses.
- `sim::datagram_network air(devices, {.latency = time::milliseconds(80), .loss = loss});`
  breaks 4: the loss is fixed when the network is made. Wanted: a cable that can be pulled
  and put back.
- `if (!paper) { // no memory now, perhaps in a second` breaks 2: without this line, a
  message is lost and nothing says so. Wanted: a `receive_from` that answers
  `no_buffer_space` when it is given no memory.
- Held by the release check: `vtr/sim/stream.hpp stream_config`.
- Held by the release check: `vtr/sim/devices.hpp datagram_config`.
- Held by the release check: `vtr/sim/devices.hpp link_config`.
- Held by the release check: `tests/contracts_test.cpp`.
- Held by the release check: `tests/lifetime_test.cpp`.
