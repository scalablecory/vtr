# simulation: a bad network in your test, for the bug that needs bad luck

Your program works on your desk. Once in many evenings, though, an answer gets lost at the
wrong moment, and a customer gets two pizzas. You cannot repeat it, so you cannot fix it.

Here you say what must always be true. A thousand evenings on a bad network look for one
in which it is not, in a few milliseconds, and you read what happened in it, message by
message. The same number brings the same evening back as often as you like. And the
program under test is your own code, the same that runs over real sockets, as long as it
is written with vtr's [`executor`](../executor/USAGE.md) and gets its sockets as template
parameters.

It is for tests. It needs an operating system and takes what memory it likes.

## A first program

Somebody orders a pizza by radio. This shop bakes one for each order that arrives:

<!-- example: examples/simulation_pizza.cpp -->
```cpp
// A thousand evenings of a pizza shop, up to the first that goes wrong.
#include "evening.hpp"

#include <vtr/sim/search.hpp>

struct kitchen {
  int pizzas = 0;
  void take(std::string_view) { ++pizzas; } // each order that arrives
};

int main() { return sim::search(1000, evening<kitchen>) ? 0 : 1; }
```

<!-- output: examples/simulation_pizza.out -->
```text
seed 2 breaks the rule "never two pizzas for one order"
    0.000 s  customer -> shop  "pizza, order 17"  LOST
    1.000 s  customer -> shop  "pizza, order 17"  arrives TWICE, at 1.155 s and 1.632 s
    1.155 s  shop -> customer  "pizza, order 17"  LOST
    1.632 s  shop -> customer  "pizza, order 17"  arrives TWICE, at 2.304 s and 2.309 s
    2.000 s  customer -> shop  "pizza, order 17"  arrives at 2.300 s
    2.300 s  shop -> customer  "pizza, order 17"  arrives at 2.815 s
    2.815 s  closing() is told
    2.815 s  the rule is broken
Again: VTR_SEED=2
```

The second evening goes wrong. An order came twice, the first answer got lost and the
second was late, so the customer asked once more: three pizzas. The customer cannot know
better, so it is the shop that has to know an order when it comes again.

An `evening` puts the shop and a customer on one network, lets them talk, and says what
must be true:

<!-- example: examples/evening.hpp -->
```cpp
// One evening of a pizza shop, on a radio that is as bad as its seed says.
#pragma once

#include "pizza.hpp"

#include <vtr/sim/test_bench.hpp>

template <class Kitchen>
void evening(sim::test_bench& bench) {
  bench.network().config() = bench.any_weather();
  auto shop = bench.socket("shop"), customer = bench.socket("customer");
  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  Kitchen oven;
  bool thanked = false;

  bench.start("shop", run_shop(bench.loop, shop, papers, oven, bench.closing()));
  bench.run(
      order_pizza(bench.loop, customer, papers, shop.local_endpoint(), "pizza, order 17", thanked));

  bench.must(oven.pizzas <= 1, "never two pizzas for one order");
  bench.must(oven.pizzas == 1 || !thanked, "no thanks without a pizza");
}
```

- `search` calls it with the seeds 1 to 1000 and stops at the first that breaks a rule. A
  seed is a number from which all the luck is made.
- `any_weather()` lets the seed choose how bad the network is.
- `start` is for what runs beside the test. `run` runs the test itself, lets everything
  arrive that is still on its way, tells `closing()`, and waits until all has ended.
- `must` is a rule. Each value after the text takes the place of a `{}` in it:
  `bench.must(got == size, "all of it arrives: {} of {}", got, size)`.

And this is what is tested. It knows a socket when it sees one, and nothing of a
simulation:

<!-- example: examples/pizza.hpp -->
```cpp
// A pizza is ordered by radio. Any message may get lost, so the customer asks again until
// there is an answer. Nothing here knows that the radio is simulated.
#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

inline std::string_view text_of(const lease& paper) {
  return {reinterpret_cast<const char*>(paper.bytes().data()), paper.bytes().size()};
}

// Orders once a second until the shop repeats the order, ten times at most. `thanked` says
// whether it did.
template <io::datagram_socket Socket>
task<void> order_pizza(exec::executor& ex, Socket& radio, auto& papers, io::ipv4_endpoint shop,
                       std::string_view order, bool& thanked) {
  for (int attempt = 0; attempt < 10; ++attempt) {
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
        thanked = true;
        co_return;
      }
    }
    co_await ex.sleep_until(next_attempt); // whatever went wrong, not at once again
  }
}

// Bakes what is ordered and repeats the order, until it is told to close.
template <io::datagram_socket Socket>
task<void> run_shop(exec::executor& ex, Socket& radio, auto& papers, auto& oven,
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
    (void)co_await radio.send_to(std::move(order.buffer), order.status->source);
  }
}
```

On Linux you give the same functions a `vtr::uring::udp_socket`, on Windows a
`vtr::iocp::udp_socket`. Link `vtr::simulation`, `vtr::executor` and `vtr::pools`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Repair it, and search again

The shop writes down what it has baked:

<!-- example: examples/simulation_careful.cpp#kitchen -->
```cpp
struct kitchen {
  int pizzas = 0;
  std::set<std::string> baked{}; // the orders that it knows

  void take(std::string_view order) {
    if (baked.emplace(order).second)
      ++pizzas;
  }
};
```

<!-- output: examples/simulation_careful.out -->
```text
1000 runs, no rule broken. 1000 of them differ.
3056 messages: 344 lost, 201 came twice, 85 overtook another, 0 damaged
```

**Look at seed 2 again** before you change anything: `VTR_SEED=2 ./simulation_pizza` runs
that evening alone and tells all of it, also in a debugger. After a change to your
program, seed 2 may be another evening. If it is a good one now, that does not mean that
the bug is gone, so search again.

**Try more seeds once** before you settle on a number:
`VTR_SEEDS=1001-30000 ./simulation_careful` runs those evenings instead of the thousand,
goes on after a bad one, and ends with the list of the bad seeds.

**Read how many differ.** A thousand runs are worth no more than the different ones among
them. On a radio that loses one message of a hundred and does nothing worse, a thousand
evenings of the careful shop are three different ones. Take worse weather, or more
evenings.

**Find rules for any weather.** "One order, one pizza" is none: in a storm all ten orders
may get lost, and the customer cooks. "Never two, and one if the customer was thanked" is.

Four rules hold without your saying so: `run` ends within a day of the evening's time; it
does not wait for what can never come, nor go round while the clock stands; and what
`start` has started ends when `closing()` is told. When one breaks, the story says who
still waits, and since when.

For weather of your own, set it: `bench.network().config().loss = 0.4`. All of it is off
at first but for a latency of 100 microseconds, and it may change in the middle of a run.

| `sim::datagram_config` | |
|---|---|
| `latency` | how long each message takes |
| `jitter` | up to this much more, so that messages overtake each other |
| `loss`, `duplicate` | the share that gets lost, or comes twice; 0.01 is one of a hundred |
| `refuse_unbound` | a message to nobody gives its sender `connection_refused` |

## Take away the memory

A program that never runs out of memory at home does so at a customer's. `sim::buffers`
lends what the functions under test ask for, until you say that it is `out`. Here that
happens at a moment that the seed chooses:

<!-- example: examples/simulation_memory.cpp#memory -->
```cpp
void evening_without_memory(sim::test_bench& bench) {
  bench.network().config().latency = time::milliseconds(80);
  auto shop = bench.socket("shop"), customer = bench.socket("customer");
  sim::buffers papers(100);
  kitchen oven;
  bool first = false, second = false; // answers

  const auto gone = bench.between(time::seconds(0), time::milliseconds(200));
  bench.after(gone, "the memory is gone", [&] { papers.out = true; });
  bench.after(gone + time::seconds(3), "there is some again", [&] { papers.out = false; });

  bench.start("shop", run_shop(bench.loop, shop, papers, oven, bench.closing()));
  const auto order = [&](std::string_view what, bool& thanked) {
    return order_pizza(bench.loop, customer, papers, shop.local_endpoint(), what, thanked);
  };
  bench.run_first(order("pizza, order 17", first));
  bench.run(order("pizza, order 18", second));

  bench.must(first && second, "each order has an answer in the end");
  bench.must(oven.empty == 0, "no order is empty");
  bench.must(papers.in_use() == 0, "every buffer comes back");
}
```

<!-- output: examples/simulation_memory.out -->
```text
1000 runs, no rule broken. 1000 of them differ.
in 1000 of them: the memory is gone
in 804 of them: there is some again
4000 messages: 0 lost, 0 came twice, 0 overtook another, 0 damaged
```

`after` lets something happen at a time, and `when` as soon as something is true:
`bench.when([&] { return oven.pizzas == 1; }, "the plug is pulled", [&] { ... })`. The
text is its line in the story, and the report counts in how many evenings it came. "In 0
of them" means that you have tested nothing with it. `bench.dice()` has more numbers of
the seed's, for a choice among several things.

This program found a mistake in our own shop. It gave `receive_from` a lease without
looking whether there was one. A receive without memory does not fail. It waits, takes the
next message and throws it away, and the shop baked a pizza for an empty order. So look at
each lease before you pass it on, as `run_shop` does.

## Cut what you read into pieces

A connection keeps the order of what you write, and nothing else. This one hands over four
bytes at most and sometimes takes only a part. One run is enough here, so the test makes
its `test_bench` itself:

<!-- example: examples/simulation_pieces.cpp#call -->
```cpp
void call(const char* name, auto shop) {
  sim::test_bench bench;
  auto [here, there] = sim::make_stream_pair(bench.devices, {.max_chunk = 4, .partial_write = 0.5});
  paged_buffer_pool<> papers(100);
  std::string order;
  bench.start("customer", say(here, papers, "one pizza\n"));
  bench.run(shop(there, papers, order));
  std::printf("%s heard \"%s\"\n", name, order.substr(0, order.find('\n')).c_str());
}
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
each machine has an address and a network card. Then the test takes a `sim::trial&`, makes
its network with `trial.seed()`, and says `trial.watch(network.w)` to have its frames in
the story, TCP in words. The guides of
[`dns`](../../net/dns/USAGE.md#testing-your-program) and
[`dhcp`](../../net/dhcp/USAGE.md#testing-your-program) show such networks.

## When it goes wrong

- **`it ends; it waits, and nothing can happen any more`.** Every task waits, and nothing
  is on its way that could wake one. The story's last lines say what waits for a device,
  and since when. Usually that is the message whose loss nobody thought of: the wait needs
  a time limit. What is not listed waits for another task. (A program that turns its own
  loop with `exec::run` panics here, with the same list.)
- **`assertion failed: regs_.empty()`, or a pool says that a buffer is still lent.** The
  test ended before its tasks did. Call `run`, and give each task that goes on for ever
  `bench.closing()`.
- **`Run once more, this seed has another story`.** Something in your test lives longer
  than one evening: a `static`, a global, or what you gave `search` by `std::ref`. Make it
  inside the evening.
- **`none asked for anything`.** No evening came to a `must` or a `run`. That happens to a
  test that returns too early.
- **The test never ends.** A task computes for ever and never waits. Let your test runner
  have a time limit.
- **It works here and not outside.** The world knows latency and loss, and nothing of how
  long your code computes: a second of work takes no time in it. So two readings of its
  clock agree where a real clock has moved on, and a loop that needs them to agree works
  here and spins on a machine.
  `bench.clock.move_at_each_reading(vtr::time::nanoseconds(1))` makes each reading later
  than the one before. Two more things are not in it. A real socket may throw a
  `vtr::failure` when the system reports one, so in a program that must go on, catch it as
  [`executor`'s
  beacon](../executor/USAGE.md#leave-something-running-and-stop-it-in-the-end) does. And a
  `sim::stream` takes all that you write, however little the other side reads, unless you
  give it a `capacity`.
- **`stream 1 was destroyed after 8 bytes written with io::more`.** Your code said that
  [more is coming](../async-io/USAGE.md#say-whether-more-is-coming), and nothing came. A
  real connection may keep such bytes until something does. Write the last piece without
  `io::more`. If the bytes wait while your program runs on, `world.who_waits()` names
  them, and `stream_config::holds_more` keeps them from the other side, so your test sees
  it too.
- **A `vtr::state_conflict` that says `address in use`** comes when two sockets want the
  same address and port. `bench.socket` gives each its own machine.
- **`invalid_argument` from a connection.** Its `read` was given an empty lease. Unlike a
  receive, it throws.

## Testing your program

This whole guide is about that. In a test program of your own, the search is one check:
`CHECK(vtr::sim::search(1000, evening))`. Without a test framework, let `main` return it,
as the pizza shop does. Inside an evening, our own `CHECK` and `REQUIRE` are rules too;
those of another framework are not, so use `must`.

Is the test itself any good? Take the repair out again and see whether it fails. Here it
does, at the second try.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The tests of vtr's protocols run on it, from a single name lookup to a web server that
serves a simulated week. It finds bugs that nobody would have thought of. It tries only
what the network, the memory and your own `after` and `when` do; a program that computes
for ever, or that depends on how long it computes, it cannot judge.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (!paper) { // no memory now, perhaps in a second` breaks 2: without this line, a
  message is lost and nothing says so. Wanted: a `receive_from` that answers
  `no_buffer_space` when it is given no memory.
- Held by the release check: `vtr/sim/stream.hpp stream_config`.
- Held by the release check: `vtr/sim/devices.hpp datagram_config`.
- Held by the release check: `vtr/sim/devices.hpp link_config`.
- Held by the release check: `tests/contracts_test.cpp`.
- Held by the release check: `tests/lifetime_test.cpp`.
