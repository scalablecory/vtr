// What a server on every core needs of its network beside connections, on a made-up machine: an
// object that the cores of one port have together, which objects are arguments of the program, and
// who tells a person of a failure or of Ctrl-C.
#include "small_programs.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/net/testing/shared_port_contract.hpp>
#include <vtr/net/together.hpp>
#include <vtr/sync/guarded.hpp>

namespace {

using net::testing::made_up_core_network;
using net::testing::made_up_cores;

const io::ipv6_endpoint door_at{io::ipv6_address::any(), 8080};
const io::ipv6_endpoint other_door{io::ipv6_address::any(), 8081};

std::atomic<int> made = 0;
std::atomic<int> ended = 0;
struct counted {
  explicit counted(std::size_t of) : cores(of) { ++made; }
  counted(const counted&) = delete;
  counted& operator=(const counted&) = delete;
  ~counted() { ++ended; }
  std::size_t cores;
  std::atomic<int> visits = 0;
};
struct another {
  explicit another(std::size_t) {}
};

} // namespace

TEST_CASE(
    "cores together: the cores of one port have one object, and those of another have theirs") {
  made_up_network machine;
  made = ended = 0;
  made_up_cores(machine, 3).run([](auto& net) -> task<void> {
    auto here = net.listen(door_at);
    auto there = net.listen(other_door);
    {
      net::together<counted> all(here);
      net::together<counted> others(there);
      CHECK_EQ(all->cores, 3U);
      ++all->visits;
      (void)co_await net.loop().sleep_for(10_ms); // all have come
      here.close();                               // the object stays for those who have it
      (void)co_await net.loop().sleep_for(10_ms);
      CHECK_EQ(all->visits.load(), 3);
      CHECK_EQ(others->visits.load(), 0);
      CHECK_EQ(made.load(), 2);
      CHECK_EQ(ended.load(), 0);
    }
    (void)co_await net.loop().sleep_for(10_ms);
    CHECK_EQ(ended.load(), 2);
  });
}

TEST_CASE("cores together: who listens after all had left has an object of its own") {
  made_up_network machine;
  made = ended = 0;
  made_up_cores(machine, 2).run([](auto& net) -> task<void> {
    if (!net.core().first()) { // comes later, and has what the first has then
      (void)co_await net.loop().sleep_for(10_ms);
      auto here = net.listen(door_at);
      net::together<counted> all(here);
      CHECK_EQ(++all->visits, 2);
      co_return;
    }
    auto before = net.listen(door_at);
    std::optional<net::together<counted>> old;
    old.emplace(before);
    before.close();
    auto after = net.listen(door_at); // at once: the port is still open
    net::together<counted> fresh(after);
    CHECK(&**old != &*fresh);
    ++fresh->visits;
    CHECK_EQ((*old)->visits.load(), 0);
    old.reset(); // takes nothing from the port, which has the other
    (void)co_await net.loop().sleep_for(20_ms);
  });
  CHECK_EQ(made.load(), 2);
  CHECK_EQ(ended.load(), 2);
}

TEST_CASE("cores together: another type at the same port is refused, and one core has its own") {
  made_up_network machine;
  std::atomic<int> refused = 0;
  made_up_cores(machine, 2)
      .run(
          [](auto& net, auto& count) -> task<void> {
            auto here = net.listen(door_at);
            std::optional<net::together<counted>> one;
            std::optional<net::together<another>> other;
            try {
              if (net.core().first())
                one.emplace(here);
              else
                other.emplace(here);
            } catch (const invalid_argument&) {
              ++count;
            }
            (void)co_await net.loop().sleep_for(10_ms);
          },
          refused);
  CHECK_EQ(refused.load(), 1);
  made = ended = 0;
  made_up_cores(machine, 1).run([](auto& net) -> task<void> {
    auto here = net.listen(door_at);
    net::together<counted> all(here);
    CHECK_EQ(all->cores, 1U);
    co_return;
  });
  CHECK_EQ(ended.load(), 1);
}

TEST_CASE("cores together: one that all let go is made anew at the same listener") {
  made_up_network machine;
  made = ended = 0;
  made_up_cores(machine, 2).run([](auto& net) -> task<void> {
    auto here = net.listen(door_at);
    for (int i = 0; i < 2; ++i) {
      {
        const net::together<counted> all(here);
        if (net.core().first())
          CHECK_EQ(++all->visits, 1);
        (void)co_await net.loop().sleep_for(10_ms);
        CHECK_EQ(all->visits.load(), 1);
      }
      (void)co_await net.loop().sleep_for(10_ms); // now nobody has it
      CHECK_EQ(ended.load(), i + 1);
    }
  });
  CHECK_EQ(made.load(), 2);
}

namespace {
struct house {
  int porch = 0;
  int garden = 0;
};
struct shop {
  house till;
  house* behind = &till;
};
} // namespace

TEST_CASE("cores: the network knows which objects are arguments of the program") {
  made_up_network machine;
  for (const std::size_t cores : {1U, 2U}) {
    sync::guarded<house> home;
    const house prices;
    std::atomic<int> looked = 0;
    made_up_cores(machine, cores)
        .run(
            [](auto& net, auto& all, auto& list, auto& mine, auto& count) -> task<void> {
              const auto core = net.core();
              house own;
              CHECK(core.is_argument(&all));
              CHECK(core.is_argument(&list));
              CHECK(core.is_argument(&list.garden)); // a part of one
              CHECK(core.is_argument(&mine));
              CHECK(core.is_argument(&mine.till.garden));
              CHECK(!core.is_argument(&own));
              CHECK(!core.is_argument(&mine + 1));
              ++count;
              co_return;
            },
            home, prices, net::one_each<shop>(), looked);
    CHECK_EQ(looked.load(), static_cast<int>(cores));
  }
}

namespace {
template <class Network, class T>
constexpr bool refuses = [] {
  if constexpr (requires { Network::template is_no_argument<T>; })
    return Network::template is_no_argument<T>;
  return false;
}();
} // namespace

TEST_CASE("cores: without an object of its own a core's type says what is no argument") {
  made_up_network machine;
  sync::guarded<house> home;
  std::atomic<int> looked = 0;
  // They do not depend on the machine.
  for (const std::size_t cores : {1U, 2U}) {
    made_up_cores(machine, cores)
        .run(
            [](auto& net, auto&, auto& count) -> task<void> {
              using network = std::remove_reference_t<decltype(net)>;
              CHECK((refuses<network, house>));
              CHECK((!refuses<network, const house>));
              CHECK((!refuses<network, sync::guarded<house>>));
              CHECK((!refuses<network, std::atomic<int>>));
              ++count;
              co_return;
            },
            home, looked);
    made_up_cores(machine, cores)
        .run(
            [](auto& net, auto&, auto& count) -> task<void> {
              using network = std::remove_reference_t<decltype(net)>;
              CHECK((!refuses<network, house>)); // it may lie in the shop
              ++count;
              co_return;
            },
            net::one_each<shop>(), looked);
  }
  CHECK_EQ(looked.load(), 6);
}

TEST_CASE("cores: a mistake that each core finds is for the first of them to tell") {
  for (const std::size_t cores : {1U, 3U}) {
    made_up_network machine;
    std::atomic<int> tellers = 0;
    made_up_cores(machine, cores)
        .run(
            [](auto& net, auto& count) -> task<void> {
              if (net.core().tells_mistake())
                ++count;
              co_return;
            },
            tellers);
    CHECK_EQ(tellers.load(), 1);
  }
}

TEST_CASE("cores: a port that is taken fails on each core, and one of them is the first") {
  made_up_network machine;
  auto other_program = machine.listen(door_at);
  std::atomic<int> told = 0;
  std::atomic<int> failed = 0;
  made_up_cores(machine, 3)
      .run(
          [](auto& net, auto& firsts, auto& failures) -> task<void> {
            try {
              auto here = net.listen(door_at);
            } catch (const state_conflict&) {
              ++failures;
              firsts += net.core().failed_elsewhere() ? 0 : 1;
            }
            try {
              auto free = net.listen(other_door);
              (void)co_await net.loop().sleep_for(10_ms);
            } catch (const state_conflict&) {
              CHECK(false);
            }
          },
          told, failed);
  CHECK_EQ(failed.load(), 3);
  CHECK_EQ(told.load(), 1);
  // Who heard of another's failure, and then is the first to try anew.
  told = 0;
  made_up_cores(machine, 2)
      .run(
          [](auto& net, auto& firsts) -> task<void> {
            std::array<bool, 2> elsewhere{};
            for (bool& it : elsewhere) {
              try {
                auto here = net.listen(door_at);
              } catch (const state_conflict&) {
                it = net.core().failed_elsewhere();
              }
              if (net.core().first())
                (void)co_await net.loop().sleep_for(10_ms);
            }
            CHECK_EQ(elsewhere[0], !net.core().first());
            CHECK_EQ(elsewhere[1], net.core().first());
            ++firsts;
          },
          told);
  CHECK_EQ(told.load(), 2);
}

TEST_CASE("cores: who is told of a failed accept can say how many were open on all of them") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  const auto come = [&] {
    REQUIRE(machine.loop().spawn([](made_up_network& net) -> task<void> {
      auto stream = co_await net.connect({io::ipv6_address::loopback(), 8080});
      REQUIRE(stream);
      (void)co_await net.loop().sleep_for(500_ms);
    }(machine)));
  };
  for (int i = 0; i < 3; ++i)
    machine.after(10_ms, come);
  machine.after(20_ms, [&] {
    on.next_accept_fails(io::error::no_descriptors);
    come();
  });
  std::atomic<int> failures = 0;
  on.run(
      [](auto& net, auto& count) -> task<void> {
        auto listener = net.listen(door_at);
        std::vector<made_up_core_network::stream_type> open;
        while (true) {
          auto got = co_await listener.accept(net.core().stop());
          if (got) {
            open.push_back(std::move(*got));
          } else if (got.error() == io::error::no_descriptors) {
            CHECK_EQ(listener.open_at_failure().value_or(0), 3U);
            ++count;
            net.core().end_all();
          } else {
            co_return;
          }
        }
      },
      failures);
  CHECK_EQ(failures.load(), 1);
}

TEST_CASE("cores: a UDP port of all cores passes the contract suite") {
  for (const std::size_t cores : {2U, 4U, 16U}) {
    const auto run = [cores](auto program, auto& shared) {
      made_up_network machine;
      made_up_cores(machine, cores).run(program, shared);
    };
    for (const char* const name : net::testing::shared_port_case_names) {
      const auto report = net::testing::run_shared_port_case(run, name);
      if (!report.ok())
        std::printf("%s on %zu cores: %s\n", name, cores, report.expr);
      CHECK(report.ok());
    }
  }
}

TEST_CASE("cores: that a datagram reached nobody is told to the core that sent it") {
  made_up_network machine;
  std::atomic<int> told = 0;
  made_up_cores(machine, 3)
      .run(
          [](auto& net, auto& count) -> task<void> {
            auto listener = net.listen(door_at);
            auto socket = net.bind_beside(listener);
            (void)co_await net.loop().sleep_for(10_ms); // all have theirs
            std::array<std::byte, 1500> room{};
            const bool sends = net.core().index() == 1;
            if (sends)
              (void)co_await socket.send_to(lease::borrow(std::span(room).first(1)),
                                            {io::ipv6_address::loopback(), 4999});
            const auto got = co_await io::within(net.loop(), 100_ms, [&](io::cancel_token stop) {
              return socket.receive_from(lease::borrow(room), stop);
            });
            REQUIRE(!got.status);
            const bool hears = got.status.error() == io::error::connection_refused;
            CHECK_EQ(hears, sends);
            count += hears ? 1 : 0;
          },
          told);
  CHECK_EQ(told.load(), 1);
}

TEST_CASE("cores: a stop by Ctrl-C is told from one by the program") {
  for (const std::size_t cores : {1U, 2U})
    for (const bool by_key : {false, true}) {
      made_up_network machine;
      std::atomic<int> keys = 0;
      if (by_key)
        machine.after(10_ms, [&] { machine.press_ctrl_c(); });
      const std::atomic<bool> by_program = !by_key;
      made_up_cores(machine, cores)
          .run(
              [](auto& net, auto& count, auto& ends) -> task<void> {
                if (ends && net.core().first())
                  net.core().end_all();
                CHECK(co_await net.ctrl_c());
                count += net.core().stopped_by_key() ? 1 : 0;
              },
              keys, by_program);
      CHECK_EQ(keys.load(), by_key ? static_cast<int>(cores) : 0);
    }
}
