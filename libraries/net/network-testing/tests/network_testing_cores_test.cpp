// A program on every core of a made-up machine (vtr/net/testing/made_up_cores.hpp): who gets a
// connection, and what becomes of it when a core computes, comes late, leaves, throws or is told
// to stop; what the cores share and what each has; and one core.
#include "small_programs.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/sync/mailbox.hpp>

namespace {

using net::testing::made_up_cores;

constexpr std::size_t most_cores = 16;
const io::ipv6_endpoint door_at{io::ipv6_address::any(), 8080};
const io::ipv6_endpoint reach_at{
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 8080};

// What the cores say of themselves.
struct notes {
  std::array<int, most_cores> had{}; // connections of each core
  std::array<bool, most_cores> ended{};
  int one_too_many = 0;
  int failures = 0; // of accepts
};
using book = sync::guarded<notes>;

// Has a connection until its client goes.
task<void> have(auto stream) { (void)co_await read_all(stream); }

// Accepts until the stop, on one core; `most` connections on all together.
task<void> accept_all(auto& net, book& of, std::uint64_t most = 1'000'000) {
  auto listener = net.listen(door_at);
  (void)listener.most(most);
  const io::cancel_token stop = net.core().stop();
  while (!stop.requested()) {
    auto got = co_await listener.accept(stop);
    of.with([&](notes& it) {
      it.failures += !got && got.error() != io::error::canceled ? 1 : 0;
      it.had[net.core().index()] += got && !got->one_too_many() ? 1 : 0;
      it.one_too_many += got && got->one_too_many() ? 1 : 0;
    });
    if (got && !got->one_too_many())
      REQUIRE(net.loop().spawn(have(std::move(*got))));
  }
  of.with([&](notes& it) { it.ended[net.core().index()] = true; });
}

// Clients of the machine's own, which all connect at once and stay for a second.
struct crowd {
  made_up_network* machine;
  int left; // that are still there
  int served = 0;
  time::duration longest{}; // that one waited until it was connected

  static task<void> client(crowd& of) {
    const time::instant began = of.machine->loop().now();
    try {
      auto stream = co_await of.machine->connect(reach_at);
      if (stream) {
        of.longest = std::max(of.longest, of.machine->loop().now() - began);
        ++of.served;
        (void)co_await of.machine->loop().sleep_for(1_s);
        stream->close();
      }
    } catch (const connection_failure&) {
    }
    if (--of.left == 0)
      of.end();
  }
  std::function<void()> end;
  void come() {
    for (int i = left; i != 0; --i)
      REQUIRE(machine->loop().spawn(client(*this)));
  }
};

int sum(const std::array<int, most_cores>& of) { return std::accumulate(of.begin(), of.end(), 0); }

// The connections of each core when so many clients come at once.
notes after_a_crowd(std::size_t cores, int clients, auto prepare) {
  made_up_network machine;
  made_up_cores on(machine, cores);
  book of;
  crowd all{.machine = &machine, .left = clients, .end = [&] { machine.press_ctrl_c(); }};
  machine.after(10_ms, [&] { all.come(); }); // when they listen
  prepare(on);
  on.run(
      [](auto& net, book& shared) -> task<void> {
        return [](auto& here, book& notes) -> task<void> {
          REQUIRE(here.loop().spawn(accept_all(here, notes)));
          CHECK(co_await here.ctrl_c());
        }(net, shared);
      },
      of);
  CHECK_EQ(all.served, clients);
  return of.with([](const notes& it) { return it; });
}

} // namespace

TEST_CASE("cores: 64 connections at once are four for each of 16 cores") {
  const notes had = after_a_crowd(16, 64, [](made_up_cores&) {});
  CHECK(std::ranges::all_of(had.had, [](int n) { return n == 4; }));
  CHECK(std::ranges::all_of(had.ended, [](bool it) { return it; }));
}

TEST_CASE("cores: 10,000 connections at once are divided to within one") {
  const notes had = after_a_crowd(16, 10'000, [](made_up_cores&) {});
  const auto [least, most] = std::ranges::minmax(had.had);
  CHECK_EQ(sum(had.had), 10'000);
  CHECK(most - least <= 1);
}

TEST_CASE("cores: what waits behind a core that computes goes to the others") {
  const notes had = after_a_crowd(4, 40, [](made_up_cores& on) { on.stands_still(1, 500_ms); });
  CHECK_EQ(sum(had.had), 40);
  CHECK_EQ(had.had[1], 0);
  for (const std::size_t core : {0U, 2U, 3U})
    CHECK(had.had[core] == 13 || had.had[core] == 14);
}

TEST_CASE("cores: a core that comes late takes part from then on") {
  const notes had = after_a_crowd(3, 12, [](made_up_cores& on) { on.starts_late(2, 100_ms); });
  CHECK_EQ(had.had[0], 6);
  CHECK_EQ(had.had[1], 6);
  CHECK_EQ(had.had[2], 0);
  CHECK(had.ended[2]);
}

TEST_CASE("cores: one core takes everything on its own network") {
  const notes had = after_a_crowd(1, 50, [](made_up_cores&) {});
  CHECK_EQ(had.had[0], 50);
}

TEST_CASE("cores: an accept that fails is told by one core, and the client is served") {
  const notes had = after_a_crowd(
      4, 8, [](made_up_cores& on) { on.next_accept_fails(io::error::no_buffer_space); });
  CHECK_EQ(had.failures, 1);
  CHECK_EQ(sum(had.had), 8);
}

TEST_CASE("cores: a limit is that of all cores together, and exact") {
  made_up_network machine;
  made_up_cores on(machine, 4);
  book of;
  crowd all{.machine = &machine, .left = 30, .end = [&] { machine.press_ctrl_c(); }};
  machine.after(10_ms, [&] { all.come(); });
  on.run(
      [](auto& net, book& shared) -> task<void> {
        return [](auto& here, book& notes) -> task<void> {
          REQUIRE(here.loop().spawn(accept_all(here, notes, 10)));
          CHECK(co_await here.ctrl_c());
        }(net, shared);
      },
      of);
  const notes had = of.with([](const notes& it) { return it; });
  CHECK_EQ(sum(had.had), 10);
  CHECK_EQ(had.one_too_many, 20);
}

TEST_CASE("cores: when one throws the others are stopped, and the call throws the same") {
  made_up_network machine;
  made_up_cores on(machine, 4);
  book of;
  std::string thrown;
  try {
    on.run(
        [](auto& net, book& shared) -> task<void> {
          return [](auto& here, book& notes) -> task<void> {
            if (here.core().index() == 2) {
              (void)co_await here.loop().sleep_for(1_s);
              throw std::runtime_error("the oven is too hot");
            }
            co_await accept_all(here, notes);
          }(net, shared);
        },
        of);
  } catch (const std::runtime_error& e) {
    thrown = e.what();
  }
  CHECK_EQ(thrown, "the oven is too hot");
  const notes had = of.with([](const notes& it) { return it; });
  CHECK(had.ended[0] && had.ended[1] && had.ended[3]);
}

TEST_CASE("cores: one that does not hear the stop is named after five seconds") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  on.run([](auto& net) -> task<void> {
    return [](auto& here) -> task<void> {
      if (here.core().first())
        here.core().end_all();
      if (here.core().index() == 1)
        (void)co_await here.loop().sleep_for(8_s);
    }(net);
  });
  CHECK(machine.told() == std::vector<std::string>({"still runs: core 1"}));
}

TEST_CASE("cores: a core that asks for Ctrl-C after another has heard of it learns it at once") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  on.starts_late(1, 1_s);
  machine.after(100_ms, [&] { machine.press_ctrl_c(); });
  sync::guarded<time::duration> later;
  const time::instant began = machine.loop().now();
  on.run(
      [](auto& net, auto& shared) -> task<void> {
        return [](auto& here, auto& at) -> task<void> {
          CHECK(co_await here.ctrl_c());
          at.with([&](time::duration& it) { it = here.loop().now().since_epoch(); });
        }(net, shared);
      },
      later);
  CHECK_EQ(later.with([](const time::duration& it) { return it; }),
           began.since_epoch() + time::duration(1_s));
}

TEST_CASE("cores: what is on its way when all leave is closed, and its client learns it") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  std::string client = "nothing yet";
  machine.after(10_ms, [&] {
    REQUIRE(machine.loop().spawn([](made_up_network& net, std::string& how) -> task<void> {
      auto stream = co_await net.connect(reach_at);
      REQUIRE(stream);
      try {
        how = "read " + std::to_string((co_await read_all(*stream)).size());
      } catch (const connection_failure&) {
        how = "reset";
      }
    }(machine, client)));
  });
  // Both listen and have accepted once, and are gone when somebody comes.
  on.run([](auto& net) -> task<void> {
    return [](auto& here) -> task<void> {
      auto listener = here.listen(door_at);
      io::cancel_source late;
      const exec::executor::deadline limit(here.loop(), late, here.loop().now() + 5_ms);
      CHECK(!co_await listener.accept(late.token()));
      (void)co_await here.loop().sleep_for(100_ms); // it computes, for all that the port knows
    }(net);
  });
  CHECK_EQ(client, "reset");
  CHECK(machine.told() == std::vector<std::string>({"closed unanswered: 1 at port 8080"}));
}

TEST_CASE("cores: a connection that a core was woken for as its listener closed is counted") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  machine.after(10_ms, [&] {
    for (const std::uint16_t port : {std::uint16_t{8080}, std::uint16_t{8081}})
      REQUIRE(machine.loop().spawn([](made_up_network& net, std::uint16_t to) -> task<void> {
        CHECK(co_await net.connect({reach_at.address(), to}));
      }(machine, port)));
  });
  sync::guarded<std::vector<io::error>> ends;
  on.run(
      [](auto& net, auto& all) -> task<void> {
        return [](auto& here, auto& into) -> task<void> {
          if (!here.core().first())
            co_return;
          // Its accept is woken in the same turn as the other's, and runs before it.
          auto signal = here.listen({io::ipv6_address::any(), 8081});
          auto listener = here.listen(door_at);
          REQUIRE(here.loop().spawn([](auto& from, auto& to) -> task<void> {
            const auto one = co_await from.accept();
            to.with([&](auto& it) { it.push_back(one ? io::error{} : one.error()); });
          }(listener, into)));
          CHECK(co_await signal.accept());
          listener.close();
          (void)co_await here.loop().sleep_for(1_ms);
        }(net, all);
      },
      ends);
  CHECK(ends.with([](const std::vector<io::error>& it) { return it; }) ==
        std::vector<io::error>({io::error::closed}));
  CHECK(machine.told() == std::vector<std::string>({"closed unanswered: 1 at port 8080"}));
}

TEST_CASE("cores: the first of two that throw is what the call throws") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  std::string thrown;
  try {
    on.run([](auto& net) -> task<void> {
      return [](auto& here) -> task<void> {
        const auto index = here.core().index();
        (void)co_await here.loop().sleep_for(time::milliseconds(index == 1 ? 1 : 5));
        throw std::runtime_error("core " + std::to_string(index));
      }(net);
    });
  } catch (const std::runtime_error& e) {
    thrown = e.what();
  }
  CHECK_EQ(thrown, "core 1");
}

TEST_CASE("cores: after an accept that failed the next one waits a tenth of a second") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  for (int i = 0; i < 3; ++i)
    on.next_accept_fails(io::error::no_buffer_space);
  crowd one{.machine = &machine, .left = 1, .end = [] {}};
  machine.after(10_ms, [&] { one.come(); });
  sync::guarded<std::vector<time::instant>> times;
  on.run(
      [](auto& net, auto& all) -> task<void> {
        return [](auto& here, auto& into) -> task<void> {
          auto listener = here.listen(door_at);
          while (!here.core().stop().requested()) {
            const auto got = co_await listener.accept(here.core().stop());
            if (got || got.error() != io::error::canceled)
              into.with([&](auto& it) { it.push_back(here.loop().now()); });
            if (got)
              here.core().end_all();
          }
        }(net, all);
      },
      times);
  const auto at = times.with([](const std::vector<time::instant>& it) { return it; });
  REQUIRE(at.size() == 4);
  for (std::size_t i = 1; i < 4; ++i)
    CHECK_EQ((at[i] - at[i - 1]).ns, time::duration(100_ms).ns);
}

TEST_CASE("cores: a stream that is closed and then ends makes room for one, not two") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  sync::guarded<std::string> went;
  // One comes and is closed; then three at once, of which one has room.
  machine.after(10_ms, [&] {
    REQUIRE(machine.loop().spawn([](made_up_network& net) -> task<void> {
      auto first = co_await net.connect(reach_at);
      (void)co_await net.loop().sleep_for(10_ms);
      auto second = co_await net.connect(reach_at);
      auto third = co_await net.connect(reach_at);
      auto fourth = co_await net.connect(reach_at);
      (void)co_await net.loop().sleep_for(10_ms);
      net.press_ctrl_c();
    }(machine)));
  });
  on.run(
      [](auto& net, auto& all) -> task<void> {
        return [](auto& here, auto& into) -> task<void> {
          REQUIRE(here.loop().spawn([](auto& core, auto& to) -> task<void> {
            auto listener = core.listen(door_at);
            CHECK(listener.most(1));
            const io::cancel_token stop = core.core().stop();
            std::vector<net::testing::made_up_core_network::stream_type> stay;
            while (!stop.requested()) {
              auto next = co_await listener.accept(stop);
              if (!next)
                continue;
              const bool first = to.with([&](std::string& it) {
                it += it.empty() ? '1' : next->one_too_many() ? 'x' : 'o';
                return it == "1";
              });
              if (first)
                next->close(); // and it ends here
              else if (!next->one_too_many())
                stay.push_back(std::move(*next));
            }
          }(here, into)));
          CHECK(co_await here.ctrl_c());
        }(net, all);
      },
      went);
  CHECK_EQ(went.with([](const std::string& it) { return it; }), "1oxx");
}

TEST_CASE("cores: who listens again at once gets who comes then") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  book of;
  crowd all{.machine = &machine, .left = 6, .end = [&] { machine.press_ctrl_c(); }};
  machine.after(10_ms, [&] { all.come(); });
  on.run(
      [](auto& net, book& shared) -> task<void> {
        return [](auto& here, book& notes) -> task<void> {
          if (here.core().first()) { // the other never listens, or the port would be its too
            here.listen(door_at).close();
            REQUIRE(here.loop().spawn(accept_all(here, notes)));
          }
          CHECK(co_await here.ctrl_c());
        }(net, shared);
      },
      of);
  CHECK_EQ(all.served, 6);
  CHECK_EQ(sum(of.with([](const notes& it) { return it; }).had), 6);
}

TEST_CASE("cores: a core hears what the others send to its mailbox") {
  using box = sync::mailbox<std::size_t>;
  made_up_network machine;
  made_up_cores on(machine, 4);
  sync::guarded<std::optional<box::sender>> door;
  std::size_t heard = 0;
  sync::guarded<std::size_t*> result(&heard);
  on.run(
      [](auto& net, auto& to_first, auto& sum) -> task<void> {
        return [](auto& here, auto& slot, auto& out) -> task<void> {
          if (here.core().first()) {
            box letters(here);
            slot.with([&](auto& it) { it.emplace(letters.make_sender()); });
            for (int i = 0; i < 3; ++i) {
              const auto one = co_await letters.receive();
              out.with([&](std::size_t* it) { *it += one.value_or(100); });
            }
          } else {
            (void)co_await here.loop().sleep_for(10_ms);
            slot.with([&](auto& it) { (void)it->try_send(here.core().index()); });
          }
        }(net, to_first, sum);
      },
      door, result);
  CHECK_EQ(heard, 1u + 2u + 3u);
}

TEST_CASE("cores: each has an object of its own, made from its network, and shares the rest") {
  struct till {
    till(net::testing::made_up_core_network& net, const int& start)
        : of(net.core().index()), coins(start) {}
    std::size_t of;
    int coins;
  };
  made_up_network machine;
  made_up_cores on(machine, 4);
  sync::guarded<std::vector<int>> seen;
  on.run(
      [](auto& net, auto& mine, const std::string& motto, auto& all) -> task<void> {
        return [](auto& here, auto& drawer, const std::string& text, auto& sums) -> task<void> {
          drawer.coins += static_cast<int>(here.core().index());
          CHECK_EQ(drawer.of, here.core().index());
          CHECK_EQ(text, "pay here");
          sums.with([&](std::vector<int>& it) { it.push_back(drawer.coins); });
          co_return;
        }(net, mine, motto, all);
      },
      net::one_each<till>(10), std::string("pay here"), seen);
  CHECK(seen.with([](const std::vector<int>& it) { return it; }) ==
        std::vector<int>({10, 11, 12, 13}));
}

TEST_CASE("cores: the parts of a number make the whole, and each core has one at least") {
  made_up_network machine;
  sync::guarded<std::vector<std::size_t>> parts;
  const auto part = [](auto& net, auto& all) -> task<void> {
    return [](auto& here, auto& into) -> task<void> {
      into.with([&](std::vector<std::size_t>& it) {
        it.push_back(here.core().share_of(10));
        it.push_back(here.core().share_of(2));
      });
      co_return;
    }(net, all);
  };
  made_up_cores(machine, 4).run(part, parts);
  CHECK(parts.with([](const std::vector<std::size_t>& it) { return it; }) ==
        std::vector<std::size_t>({3, 1, 3, 1, 2, 1, 2, 1}));
}

TEST_CASE("cores: two listeners of one core at one address are one too many") {
  made_up_network machine;
  made_up_cores on(machine, 2);
  on.run([](auto& net) -> task<void> {
    return [](auto& here) -> task<void> {
      auto first = here.listen(door_at);
      bool refused = false;
      try {
        auto second = here.listen(door_at);
      } catch (const state_conflict& e) {
        refused = e.is(errc::address_in_use);
      }
      CHECK(refused);
      first.close();
      auto again = here.listen(door_at); // at once
      CHECK_EQ(again.local_endpoint().port(), 8080);
      co_return;
    }(net);
  });
}

TEST_CASE("cores: with port 0 the first listener of each core is one port, the second another") {
  made_up_network machine;
  made_up_cores on(machine, 3);
  sync::guarded<std::vector<std::uint16_t>> ports;
  on.run(
      [](auto& net, auto& all) -> task<void> {
        return [](auto& here, auto& into) -> task<void> {
          auto one = here.listen({io::ipv6_address::any(), 0});
          auto other = here.listen({io::ipv6_address::any(), 0});
          into.with([&](std::vector<std::uint16_t>& it) {
            it.push_back(one.local_endpoint().port());
            it.push_back(other.local_endpoint().port());
          });
          (void)co_await here.loop().sleep_for(1_s);
        }(net, all);
      },
      ports);
  const auto had = ports.with([](const std::vector<std::uint16_t>& it) { return it; });
  REQUIRE(had.size() == 6);
  CHECK(had[0] != had[1]);
  for (std::size_t i = 2; i < 6; ++i)
    CHECK_EQ(had[i], had[i % 2]);
}
