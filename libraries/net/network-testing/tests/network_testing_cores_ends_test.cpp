// What ends when, in a program on every core of a made-up machine: what a core has of its own, the
// stop, a stream's place in the count, a listener that another takes over, and a core that is
// deaf for a moment. Who gets a connection: network_testing_cores_test.cpp.
#include "small_programs.hpp"

#include <array>
#include <atomic>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/sync/guarded.hpp>

namespace {

using net::testing::made_up_core_network;
using net::testing::made_up_cores;

const io::ipv6_endpoint door_at{io::ipv6_address::any(), 8080};
const io::ipv6_endpoint reach_at{
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 8080};

// Cannot move, and says when it ends.
struct shop {
  explicit shop(std::atomic<int>& of) : open(of) { ++open; }
  shop(const shop&) = delete;
  shop& operator=(const shop&) = delete;
  ~shop() { --open; }
  std::atomic<int>& open;
};

task<void> look_later(made_up_core_network& net, std::atomic<int>& open, std::atomic<int>& seen) {
  (void)co_await net.loop().sleep_for(50_ms);
  seen += open.load();
}
task<void> until_the_stop(made_up_core_network& net, std::atomic<int>& heard) {
  const io::cancel_token stop = net.core().stop();
  while (!stop.requested())
    (void)co_await net.loop().sleep_for(1_s, stop);
  ++heard;
}

// So many clients at once, that stay for 100 ms.
void come(made_up_network& machine, int clients) {
  for (int i = clients; i != 0; --i)
    REQUIRE(machine.loop().spawn([](made_up_network& net) -> task<void> {
      auto stream = co_await net.connect(reach_at);
      REQUIRE(stream);
      (void)co_await net.loop().sleep_for(100_ms);
    }(machine)));
}

} // namespace

TEST_CASE("cores: what a core has of its own is there until what its program spawned has ended") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  std::atomic<int> open = 0;
  std::atomic<int> seen = 0;
  on.run(
      [](auto& net, shop& mine, auto& all) -> task<void> {
        REQUIRE(net.loop().spawn(look_later(net, mine.open, all)));
        co_return;
      },
      net::one_each<shop>(open), seen);
  CHECK_EQ(seen.load(), 9);
  CHECK_EQ(open.load(), 0);
}

namespace {

// A shop with something that goes on beside its visitors, as net::one_each's comment shows it.
struct tidy_shop : shop {
  using shop::shop;
  ~tidy_shop() { CHECK(!tidying); }
  task<void> tidies(auto& net, io::cancel_token stop) {
    tidying = true;
    while (!stop.requested()) {
      (void)co_await net.loop().sleep_for(10_ms, stop);
      ++rounds;
    }
    tidying = false;
  }
  task<void> serves(auto& net, io::cancel_token stop) {
    if (net.core().first()) {
      (void)co_await net.loop().sleep_for(55_ms, stop);
      net.core().end_all();
    }
    (void)co_await net.loop().sleep_for(10_s, stop);
    CHECK_EQ(rounds, 5);
  }
  bool tidying = false;
  int rounds = 0;
};

task<void> open_shop(auto& net, tidy_shop& mine) {
  co_await exec::with_scope(net.core().stop(), [&](exec::open_scope& scope) {
    scope.start(mine.tidies(net, scope.token())); // until the stop of all cores
    return mine.serves(net, scope.token());
  });
}

} // namespace

TEST_CASE("cores: what the program starts with its shop in a scope ends before the shop") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  std::atomic<int> open = 0;
  on.run([](auto& net, tidy_shop& mine) { return open_shop(net, mine); },
         net::one_each<tidy_shop>(open));
  CHECK_EQ(open.load(), 0);
  CHECK(machine.loop().now().ns < (1_s).ns);
}

TEST_CASE("cores: what the program that throws had spawned hears the stop") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  std::atomic<int> heard = 0;
  std::string thrown;
  try {
    on.run(
        [](auto& net, auto& all) -> task<void> {
          REQUIRE(net.loop().spawn(until_the_stop(net, all)));
          if (net.core().first())
            throw std::runtime_error("no oven");
          co_return;
        },
        heard);
  } catch (const std::runtime_error& e) {
    thrown = e.what();
  }
  CHECK_EQ(thrown, "no oven");
  CHECK_EQ(heard.load(), 2);
}

TEST_CASE("cores: the core that ends all has the stop when the call returns") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  on.run([](auto& net) -> task<void> {
    if (net.core().first()) {
      net.core().end_all();
      CHECK(net.core().stop().requested());
    }
    co_return;
  });
}

TEST_CASE("cores: what was made in the call is lent to the program and does not move") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  on.run(
      [](auto& net, std::atomic<int>& all, const std::string& text) -> task<void> {
        all += static_cast<int>(text.size());
        (void)co_await net.loop().sleep_for(1_ms);
        CHECK_EQ(all.load(), 9);
      },
      std::atomic<int>{0}, std::string("pay"));
}

TEST_CASE("cores: a stream that counts does not become one that does not") {
  using counted = made_up_core_network::stream_type;
  CHECK(!(std::is_constructible_v<made_up_network::stream_type, counted&&>));
  CHECK(!(std::is_convertible_v<counted*, made_up_network::stream_type*>));
}

// The first core takes everybody at once, the second one visitor at a time. All stay for 100 ms.
TEST_CASE(
    "cores: one with a visitor that takes no other gets none, and the next once he has gone") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  sync::guarded<std::string> who; // each core, with the millisecond of its accept
  const std::int64_t began = machine.loop().now().ns;
  machine.after(10_ms, [&] { come(machine, 2); }); // one each
  machine.after(20_ms, [&] { come(machine, 1); }); // the first has two now
  machine.after(30_ms, [&] { come(machine, 1); }); // and three, though the second has fewer
  machine.after(115_ms, [&] { come(machine, 1); });
  machine.after(400_ms, [&] { machine.press_ctrl_c(); });
  on.run(
      [](auto& net, auto& all, const std::int64_t& start) -> task<void> {
        auto listener = net.listen(door_at);
        const io::cancel_token stop = net.core().stop();
        const auto stays = [](auto visitor) -> task<void> { (void)co_await read_all(visitor); };
        (void)net.loop().spawn([](auto& here) -> task<void> { (void)co_await here.ctrl_c(); }(net));
        while (!stop.requested()) {
          auto got = co_await listener.accept(stop);
          if (!got)
            continue;
          const bool first = net.core().first();
          const std::int64_t at_ms = (net.loop().now().ns - start) / 1'000'000;
          all.with([&](std::string& it) { it += (first ? " a" : " b") + std::to_string(at_ms); });
          if (first)
            REQUIRE(net.loop().spawn(stays(std::move(*got))));
          else
            co_await stays(std::move(*got));
        }
      },
      who, began);
  CHECK_EQ(who.with([](const std::string& it) { return it; }), " a10 b10 a20 a30 b115");
}

TEST_CASE("cores: a limit ends with those who listened under it") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  std::atomic<int> had = 0;
  std::atomic<int> one_too_many = 0;
  machine.after(10_ms, [&] { come(machine, 3); });
  on.run(
      [](auto& net, auto& served, auto& refused) -> task<void> {
        if (!net.core().first())
          co_return;
        {
          auto before = net.listen(door_at);
          before.most(1);
        }
        auto listener = net.listen(door_at); // at once: the port is still open
        std::array<std::optional<made_up_core_network::stream_type>, 3> all;
        for (auto& one : all) {
          auto got = co_await listener.accept();
          REQUIRE(got);
          ++(got->one_too_many() ? refused : served);
          one.emplace(std::move(*got));
        }
      },
      had, one_too_many);
  CHECK_EQ(had.load(), 3);
  CHECK_EQ(one_too_many.load(), 0);
}

namespace {

using ends_heard = sync::guarded<std::string>;
// Three rounds at one port, each of which has one end. The first ends as core 0 says so, before
// the others have come to listen; in the second and third each core has one visitor, and all end
// their round at the same time. `pause`: before a core listens anew, so that the port closes.
task<void> three_rounds(made_up_core_network& net, ends_heard& heard, time::duration pause) {
  const std::size_t me = net.core().index();
  {
    (void)co_await net.loop().sleep_for(time::milliseconds(10 * me));
    auto listener = net.listen(door_at);
    if (me == 0)
      listener.end_all();
    const auto got = co_await listener.accept();
    CHECK(!got);
    CHECK(got.error() == io::error::closed);
    heard.with([](std::string& it) { it += 'e'; });
  }
  for (int round = 2; round <= 3; ++round) {
    (void)co_await net.loop().sleep_for(pause);
    auto listener = net.listen(door_at);
    const auto got = co_await listener.accept();
    heard.with([&](std::string& it) { it += got ? 'v' : '?'; });
    (void)co_await net.loop().sleep_for(1_ms);
    listener.end_all();
    if (me == 0)
      listener.end_all(); // of a listener that is closed: nothing
  }
}

} // namespace

TEST_CASE("cores: one ends the listeners of all, and who comes late or anew has each end once") {
  for (const time::duration pause : {0_ms, 5_ms}) {
    made_up_network machine;
    made_up_cores on(machine, 3);
    ends_heard heard;
    machine.after(50_ms, [&] { come(machine, 3); });
    machine.after(100_ms, [&] { come(machine, 3); });
    on.run([](auto& net, auto& all,
              const time::duration& wait) { return three_rounds(net, all, wait); },
           heard, std::as_const(pause));
    CHECK_EQ(heard.with([](const std::string& it) { return it; }), "eeevvvvvv");
  }
}

TEST_CASE("cores: the end of all listeners at one port wakes who waits there, and nobody else") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  std::atomic<int> closed = 0;
  std::atomic<int> served = 0;
  machine.after(50_ms, [&] { come(machine, 3); });
  on.run(
      [](auto& net, auto& ended, auto& visitors) -> task<void> {
        auto other = net.listen({io::ipv6_address::any(), 8081});
        auto listener = net.listen(door_at);
        if (net.core().index() == 1) {
          (void)co_await net.loop().sleep_for(20_ms);
          other.end_all();
        } else {
          const auto none = co_await other.accept();
          ended += !none && none.error() == io::error::closed;
          CHECK_EQ(net.loop().now(), time::instant{} + 20_ms);
        }
        CHECK(!net.core().stop().requested());
        const auto visitor = co_await listener.accept();
        visitors += visitor ? 1 : 0;
      },
      closed, served);
  CHECK_EQ(closed.load(), 2);
  CHECK_EQ(served.load(), 3);
}

TEST_CASE("cores: what waits as a core leaves is kept for one that listens and accepts later") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  std::atomic<int> had = 0;
  machine.after(10_ms, [&] { come(machine, 3); });
  on.run(
      [](auto& net, auto& served) -> task<void> {
        auto listener = net.listen(door_at);
        if (net.core().first()) { // takes one and leaves the others
          REQUIRE(co_await listener.accept());
          co_return;
        }
        (void)co_await net.loop().sleep_for(30_ms);
        for (; served != 2; ++served)
          REQUIRE(co_await listener.accept());
      },
      had);
  CHECK_EQ(had.load(), 2);
  CHECK(machine.told().empty());
}

namespace {

// The made-up system, whose first wait for a bell finds no memory.
struct short_of_memory : net::testing::detail::made_up_system {
  static inline int waits = 0;
  struct bell {
    void ring() noexcept {}
    static task<void> wait(net::testing::detail::made_up_core& net, io::cancel_token stop) {
      if (++waits == 1)
        throw std::bad_alloc();
      return made_up_system::bell::wait(net, stop);
    }
  };
};

} // namespace

TEST_CASE("cores: one that found no memory to wait for its bell waits again a millisecond later") {
  made_up_network machine;
  short_of_memory::machine = &machine;
  short_of_memory::waits = 0;
  net::detail::doors<short_of_memory> all(1);
  net::on_core<short_of_memory> core(&all, 0, machine);
  CHECK_EQ(short_of_memory::waits, 1);
  net::run(machine, [](auto& net) { return rest(net, 2_ms); });
  CHECK_EQ(short_of_memory::waits, 2);
}
