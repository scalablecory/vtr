// Many who are ready at once: poll() resumes them in turns, so that the device is read in between.
// Each of them computes for a while here, which moves the host's clock.
#include <vtr/net/testing/sim_network.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {

// Computes for that long.
void compute(sim_network& on, duration time) {
  on.clock.move_at_each_reading(time);
  (void)on.clock.now();
  on.clock.move_at_each_reading({});
}

// Waits for the next poll(), once, and then computes. It ends with its object.
class customer {
public:
  customer(sim_network& on, net::stack& at, duration computes, std::vector<int>& served, int number)
      : work_(come(on, at, computes, served, number)) {
    work_.handle().resume(); // to its wait
  }

private:
  static task<void> come(sim_network& on, net::stack& at, duration computes,
                         std::vector<int>& served, int number) {
    co_await at.next_poll();
    compute(on, computes);
    served.push_back(number);
  }
  task<void> work_;
};

// One host, and those who wait at its stack.
struct counter_hall {
  sim_network network;
  net::stack& stack = network.add_host(1).net;
  std::vector<int> served; // their numbers, in this order
  std::vector<std::optional<customer>> line;

  counter_hall(int count, duration computes) {
    while (stack.poll()) { // what the start of a stack has to do
    }
    line.reserve(4096); // they stay where they are
    for (int i = 0; i < count; ++i)
      comes(computes);
  }
  void comes(duration computes) {
    const int number = static_cast<int>(line.size());
    line.emplace_back(std::in_place, network, stack, computes, served, number);
  }
  [[nodiscard]] instant now() const { return network.clock.now(); }
  [[nodiscard]] bool in_order() const { return std::ranges::is_sorted(served); }
};

// A card at whose wire a frame comes every `between`, and that has room for `room` of them.
class small_card {
public:
  small_card(instant from, duration between, std::size_t room)
      : next_(from), between_(between), room_(room) {}
  // Takes all that is there.
  void read(instant now) {
    std::size_t here = 0;
    for (; next_ <= now; next_ = next_ + between_)
      ++here;
    came += here;
    dropped += here > room_ ? here - room_ : 0;
  }
  std::size_t came = 0, dropped = 0;

private:
  instant next_;
  duration between_;
  std::size_t room_;
};

} // namespace

TEST_CASE("netstack-turns: a small card drops nothing while two thousand are ready at once") {
  counter_hall hall(2000, microseconds(100));
  // 50,000 frames a second, and room for 1.28 ms of them. All customers together take 200 ms.
  small_card card(hall.now(), microseconds(20), 64);
  duration longest{};
  int polls = 0;
  for (; hall.served.size() < 2000 && polls < 10'000; ++polls) {
    card.read(hall.now());
    const instant from = hall.now();
    hall.stack.poll();
    longest = std::max(longest, hall.now() - from);
  }
  CHECK_EQ(hall.served.size(), 2000U);
  CHECK(hall.in_order());
  CHECK(card.came >= 9000U); // it was busy all the time
  CHECK_EQ(card.dropped, 0U);
  CHECK_EQ(longest.ns, milliseconds(1).ns);
  CHECK_EQ(polls, 200); // and no turn was given up early
}

TEST_CASE("netstack-turns: one who computes for longer than a turn is alone in it") {
  counter_hall hall(3, milliseconds(4));
  for (std::size_t polls = 1; polls <= 3; ++polls) {
    CHECK(hall.stack.poll());
    CHECK_EQ(hall.served.size(), polls);
  }
  CHECK(hall.in_order());
  CHECK(!hall.stack.poll());
}

TEST_CASE("netstack-turns: who is left keeps the place before those who came meanwhile") {
  counter_hall hall(15, microseconds(100));
  hall.stack.poll();
  CHECK_EQ(hall.served.size(), 10U);
  CHECK(hall.stack.next_deadline() == instant{}); // the loop is not to sleep now
  hall.comes(microseconds(100));
  hall.stack.poll();
  CHECK_EQ(hall.served.size(), 16U);
  CHECK(hall.in_order());
  CHECK(hall.stack.next_deadline() > hall.now());
}

TEST_CASE("netstack-turns: who ends while left in line leaves it, and the others are served") {
  counter_hall hall(14, microseconds(100));
  hall.stack.poll();
  CHECK_EQ(hall.served.size(), 10U);
  hall.line[10].reset(); // the first, one in the middle and the last of those that are left
  hall.line[12].reset();
  hall.line[13].reset();
  hall.stack.poll();
  REQUIRE(hall.served.size() == 11);
  CHECK_EQ(hall.served.back(), 11);
  CHECK(!hall.stack.poll());
}

TEST_CASE("netstack-turns: of those who compute nothing 64 are resumed in one turn") {
  counter_hall hall(100, {});
  hall.stack.poll();
  CHECK_EQ(hall.served.size(), 64U);
  hall.stack.poll();
  CHECK_EQ(hall.served.size(), 100U);
  CHECK(hall.in_order());
}

namespace {

constexpr int clients = 40;

task<void> call(net::stack& from, net::tcp_stream* out, std::uint16_t port = 80) {
  auto made = co_await from.tcp_connect({addr(1), port});
  if (made)
    *out = std::move(*made);
}
// Takes them all; each costs a while.
task<void> take_all(sim_network& on, net::tcp_listener& at, std::vector<net::tcp_stream>& taken) {
  while (taken.size() < clients) {
    auto next = co_await at.accept();
    if (!next)
      co_return;
    compute(on, microseconds(250));
    taken.push_back(std::move(*next));
  }
}

} // namespace

TEST_CASE("netstack-turns: an accept loop lets others in after a millisecond of its clients") {
  sim_network network(5, {}, {.connections = clients + 1});
  net::stack& server = network.add_host(1).net;
  net::stack& caller = network.add_host(2).net;
  net::tcp_listener door = server.tcp_listen(80), other_door = server.tcp_listen(81);
  net::tcp_stream first; // by which the hosts learn each other's address: then none waits for it
  REQUIRE(network.run(call(caller, &first, 81), seconds(5)));
  std::vector<net::tcp_stream> made(clients), taken;
  for (net::tcp_stream& each : made)
    network.ex.spawn(call(caller, &each));
  // They all stand in line before the program looks.
  REQUIRE(network.run_until(
      [&] {
        return std::ranges::all_of(made, [](const net::tcp_stream& one) { return one.valid(); });
      },
      seconds(5)));
  (void)network.run_until([] { return false; }, milliseconds(5)); // the last handshake's end
  while (server.poll()) {
  }

  std::vector<int> served;
  const task<void> loop = take_all(network, door, taken);
  compute(network, milliseconds(1)); // the last turn is over
  loop.handle().resume();
  CHECK_EQ(taken.size(), 0U); // it stands in line
  const customer other(network, server, {}, served, 1);
  server.poll();
  CHECK_EQ(taken.size(), 4U);
  CHECK_EQ(served.size(), 0U); // the turn was over
  server.poll();
  CHECK_EQ(served.size(), 1U); // before the loop goes on, which came behind
  for (int polls = 0; polls < 20 && taken.size() < clients; ++polls)
    server.poll();
  REQUIRE(taken.size() == clients);
  for (std::size_t i = 1; i < clients; ++i) // in the order in which they came
    CHECK_EQ(taken[i].peer_endpoint().port(), made[i].local_endpoint().port());
}

TEST_CASE("netstack-turns: an accept that stands in line hears that its listener was closed") {
  sim_network network(6, {}, {.connections = clients});
  net::stack& server = network.add_host(1).net;
  net::stack& caller = network.add_host(2).net;
  net::tcp_listener door = server.tcp_listen(80);
  net::tcp_stream made;
  network.ex.spawn(call(caller, &made));
  REQUIRE(network.run_until([&] { return made.valid(); }, seconds(5)));
  (void)network.run_until([] { return false; }, milliseconds(5));
  std::vector<net::tcp_stream> taken;
  const task<void> loop = take_all(network, door, taken);
  compute(network, milliseconds(1));
  loop.handle().resume();
  CHECK(!loop.done());
  door.close();
  server.poll();
  CHECK(loop.done());
  CHECK_EQ(taken.size(), 0U);
}
