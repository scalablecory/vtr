// web::serve with web::h3 on every core of a made-up machine: one UDP port, whose clients are
// divided between the cores by their addresses. With this system's sockets and threads:
// web_server_h3_system_test.cpp.
#include "quic_crowd.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/serve_error.hpp>

using namespace lamp_house;
using net::testing::made_up_cores;

namespace {

struct lamps {
  int asked = 0;
};
using all_lamps = sync::guarded<lamps>;
struct desk {
  explicit desk(net::testing::made_up_core_network& net)
      : loop(&net.loop()), number(static_cast<char>('0' + net.core().index())) {}
  exec::executor* loop;
  char number;
};
std::string_view which(const desk& mine) { return {&mine.number, 1}; }
web::handler_task<std::string_view> takes_its_time(web::arena&, desk& mine) {
  (void)co_await mine.loop->sleep_for(500_ms);
  co_return std::string_view(&mine.number, 1);
}
std::string count_one(all_lamps& of) {
  return std::to_string(of.with([](lamps& it) { return ++it.asked; }));
}
struct api : web::routes<web::get<"/which", which>, web::get<"/slow", takes_its_time>,
                         web::post<"/count", count_one>> {};

struct world {
  made_up_network net;
  all_lamps home;
  std::vector<std::string> got;
  std::vector<std::uint16_t> senders; // the ports of the clients, in the order in which they came
  time::instant stopped{}, ended{};

  auto sleep(time::duration time) { return net.loop().sleep_for(time); }
  void stop() {
    stopped = net.loop().now();
    net.press_ctrl_c();
  }
  [[nodiscard]] std::ptrdiff_t lines(std::string_view with) const {
    return std::ranges::count_if(net.told(),
                                 [&](const std::string& line) { return has(line, with); });
  }
};

// Clients go to the cores in turn, by the order in which they come.
void in_turn(world& at) {
  made_up_cores::udp_hash([&at](const io::ipv6_endpoint& from) {
    auto it = std::ranges::find(at.senders, from.port());
    if (it == at.senders.end())
      it = at.senders.insert(it, from.port());
    return static_cast<std::size_t>(it - at.senders.begin());
  });
}
const auto serves = [](auto& net, auto& home, auto& mine, const auto&... how) {
  return web::serve<api>(net, home, mine, how...);
};
const auto as_it_is = [](made_up_cores&) {};
// Serves until `client`, which begins after 10 ms, presses Ctrl-C.
template <class Prepare, class... Option>
void play_on(std::size_t cores, world& at, task<void> (*client)(world&), Prepare prepare,
             const Option&... option) {
  made_up_cores on(at.net, cores);
  in_turn(at);
  prepare(on);
  at.net.after(10_ms, [&] { REQUIRE(at.net.loop().spawn(client(at))); });
  on.run(serves, at.home, net::one_each<desk>(), option...);
  at.ended = at.net.loop().now();
}

// One request on a connection of its own; the body, or nothing without a 200 in time.
task<std::string> asks(world& on, std::string path, time::duration patience = 10_s) {
  // GCC 14 ends with an internal error when this list stands in the call.
  std::vector<wanted> one(1);
  one[0].path = std::move(path);
  const auto all = co_await ask_over_quic(on.net, std::move(one), patience);
  co_return all[0].status == 200 ? all[0].response_body : "";
}
task<void> asks_into(world& on, std::string path, std::string& to, time::duration patience) {
  to = co_await asks(on, std::move(path), patience);
}
// So many at the same time, whose answers are in `got`.
task<void> ask_at_once(world& on, std::size_t clients, std::string path,
                       time::duration patience = 10_s) {
  std::vector<std::string> answers(clients);
  std::vector<task<void>> all;
  for (std::string& to : answers)
    all.push_back(asks_into(on, path, to, patience));
  co_await when_all(std::move(all));
  on.got.insert(on.got.end(), answers.begin(), answers.end());
}
std::ptrdiff_t answered(const world& at) {
  return std::ranges::count_if(at.got, [](const std::string& one) { return !one.empty(); });
}

} // namespace

TEST_CASE("web server h3 cores: each core answers its part of the clients at one port") {
  world at;
  play_on(
      4, at,
      [](world& on) -> task<void> {
        co_await ask_at_once(on, 12, "/which");
        on.stop();
      },
      as_it_is, kept, web::h3{});
  for (const std::string_view core : {"0", "1", "2", "3"})
    CHECK_EQ(std::ranges::count(at.got, core), 3);
  CHECK_EQ(at.lines("serving on https://"), 1);
}

TEST_CASE("web server h3 cores: when all cores take the last places at once, the limit holds") {
  for (const unsigned most : {1U, 3U, 5U}) {
    world at;
    play_on(
        4, at,
        [](world& on) -> task<void> {
          co_await ask_at_once(on, 8, "/slow");
          (void)co_await on.sleep(5_s); // they have closed, and each gives its place back
          co_await ask_at_once(on, 8, "/slow");
          on.stop();
        },
        as_it_is, kept, web::h3{}, web::limits{.connections = most});
    REQUIRE(at.got.size() == 16U);
    CHECK_EQ(answered(at), 2 * static_cast<std::ptrdiff_t>(most));
  }
}

TEST_CASE("web server h3 cores: who is refused at the limit had nothing done, also when its "
          "request came with the end of its handshake") {
  // The client repeats what was refused, and it would be done twice.
  for (const std::size_t cores : {1U, 4U})
    for (const unsigned most : {1U, 3U, 5U}) {
      world at;
      const time::instant from = at.net.loop().now();
      play_on(
          cores, at,
          [](world& on) -> task<void> {
            std::vector<std::vector<http3::testing::exchange>> came(8);
            std::vector<task<void>> all;
            for (auto& to : came)
              all.push_back(
                  [](world& of, std::vector<http3::testing::exchange>& its) -> task<void> {
                    std::vector<wanted> one(1);
                    one[0].path = "/count";
                    one[0].method = "POST";
                    its = co_await ask_over_quic(of.net, std::move(one), 5_s);
                  }(on, to));
            co_await when_all(std::move(all));
            for (const auto& its : came)
              if (with_status(its, 200) != 0)
                on.got.push_back(its[0].response_body);
            on.stop();
          },
          as_it_is, kept, web::h3{}, web::limits{.connections = most});
      CHECK_EQ(at.got.size(), std::size_t{most});
      CHECK_EQ(at.home.with([](lamps& it) { return it.asked; }), static_cast<int>(most));
      // Each was told, and none waited until its patience was over. A client that is refused before
      // it has measured a round trip drains its connection for three seconds.
      CHECK(at.stopped - from < 4_s);
    }
}

TEST_CASE("web server h3 cores: forged datagrams at one core keep no client out while there is "
          "room under the limit") {
  // 40 places: at core 1 forged ones have taken what they can, then 20 clients come to core 0.
  for (const forged what : {forged::opens, forged::closes}) {
    world at;
    static forged how;
    static std::size_t asked_first, to;
    static std::map<std::uint16_t, std::size_t> goes;
    how = what;
    asked_first = 0;
    to = 1;
    goes.clear();
    play_on(
        2, at,
        [](world& on) -> task<void> {
          made_up_cores::udp_hash([](const io::ipv6_endpoint& from) {
            return goes.try_emplace(from.port(), to).first->second;
          });
          (void)co_await on.sleep(5_ms);
          quic_crowd in(certificate_in(file_of(on.net)));
          asked_first = co_await send_forged(on.net, in, 45, how);
          to = 0;
          io::cancel_source enough;
          std::vector<std::unique_ptr<quic_guest>> guests;
          std::vector<task<void>> all;
          for (int i = 0; i < 20; ++i) {
            guests.push_back(std::make_unique<quic_guest>(in));
            guests.back()->ask();
            all.push_back(guests.back()->run(on.net, 8080, enough.token()));
          }
          all.push_back([](world& of, const std::vector<std::unique_ptr<quic_guest>>& there,
                           io::cancel_source& over) -> task<void> {
            (void)co_await of.sleep(1_s);
            CHECK(std::ranges::all_of(there, [](const auto& one) {
              return one->connection().state() == quic::conn_state::established;
            }));
            to = 1;
            for (int i = 0; i < 22; ++i) // two more than there are places
              of.got.push_back(co_await asks(of, "/slow", 1_s));
            co_await ask_at_once(of, 22, "/slow", 3_s);
            over.request_cancel();
          }(on, guests, enough));
          co_await when_all(std::move(all));
          on.stop();
        },
        as_it_is, kept, web::h3{}, web::limits{.connections = 40});
    CHECK(asked_first >= 5); // the others are more than half of the places
    REQUIRE(at.got.size() == 44U);
    CHECK_EQ(std::ranges::count(std::span(at.got).first(22), "1"), 22);
    CHECK_EQ(std::ranges::count(std::span(at.got).last(22), "1"), 20);
  }
}

TEST_CASE("web server h3 cores: the limit is one for the clients over TCP and QUIC on all cores") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        std::array<std::unique_ptr<secure_caller>, 3> old;
        std::string came;
        for (auto& one : old) {
          one = std::make_unique<secure_caller>(on.net);
          co_await one->connect();
          co_await one->say(get("/which"));
          const std::string heard = co_await one->hear();
          came += has(heard, "200 OK") ? "+" : "-";
        }
        on.got.push_back(came);
        on.got.push_back(co_await asks(on, "/which", 2_s)); // there are three
        old[1].reset();
        (void)co_await on.sleep(1_s);
        on.got.push_back(co_await asks(on, "/slow"));
        on.got.push_back(co_await asks(on, "/slow"));
        // While one is over QUIC, no third comes in over TCP; after it one does.
        auto one_more = [](world& of) -> task<void> {
          (void)co_await of.sleep(250_ms);
          caller late(of.net);
          (void)co_await late.connect();
          const time::instant from = of.net.loop().now();
          const std::string heard = co_await late.hear();
          // One that is in is closed too, when it has said nothing for long.
          const bool at_once = of.net.loop().now() - from < 100_ms;
          of.got.push_back(heard.empty() && at_once ? "closed" : "in");
        };
        std::string slow;
        co_await when_both(asks_into(on, "/slow", slow, 10_s), one_more(on));
        on.got.push_back(slow.empty() ? "none" : "slow");
        (void)co_await on.sleep(1_s);
        secure_caller last(on.net);
        co_await last.connect();
        co_await last.say(get("/which"));
        const std::string heard = co_await last.hear();
        on.got.push_back(has(heard, "200 OK") ? "in" : "out");
        on.stop();
      },
      as_it_is, kept, web::h3{}, web::limits{.connections = 3});
  REQUIRE(at.got.size() == 7U);
  CHECK_EQ(at.got[0], "+++");
  CHECK_EQ(at.got[1], "");
  CHECK_EQ(at.got[2].size(), 1U);
  CHECK_EQ(at.got[3].size(), 1U);
  CHECK_EQ(at.got[4], "closed");
  CHECK_EQ(at.got[5], "slow");
  CHECK_EQ(at.got[6], "in");
}

TEST_CASE("web server h3 cores: who comes from another port in the middle connects again, and "
          "nobody else notices") {
  // To another core, and to the one that it was with: the outcome is the same.
  for (const bool elsewhere : {true, false}) {
    world at;
    const auto moves = [&](made_up_cores&) {
      made_up_cores::udp_hash([elsewhere](const io::ipv6_endpoint& from) {
        return from.port() == 9 ? (elsewhere ? 1U : 0U) : 0U;
      });
    };
    static std::vector<http3::testing::exchange> its, others;
    play_on(
        2, at,
        [](world& on) -> task<void> {
          http3_caller one(on.net), other(on.net);
          one.app.close_when_done = other.app.close_when_done = false;
          io::cancel_source enough;
          auto say = [](world& of, http3_caller& a, http3_caller& b,
                        io::cancel_source& over) -> task<void> {
            const auto both = [&] {
              a.add({"/which"});
              b.add({"/which"});
              a.wake();
              b.wake();
            };
            (void)co_await of.sleep(1_s);
            both();
            (void)co_await of.sleep(1_s);
            made_up_cores::udp_port_changes(of.senders.at(0), 9);
            both();
            (void)co_await of.sleep(10_s);
            of.got.push_back(co_await asks(of, "/which"));
            // Its connection ends by itself a minute after its last answer, and no other does.
            const time::instant most = of.net.loop().now() + 50_s;
            while (!a.app.closed() && of.net.loop().now() < most) {
              (void)co_await of.sleep(5_s);
              b.add({"/which"});
              b.wake();
            }
            (void)co_await of.sleep(1_s);
            CHECK(a.app.closed());
            CHECK(!b.app.closed());
            over.request_cancel();
          };
          // The hash sees who comes: `one` is the first.
          made_up_cores::udp_hash([&on, was = net::testing::detail::made_up_udp_ports::hash](
                                      const io::ipv6_endpoint& from) {
            if (std::ranges::find(on.senders, from.port()) == on.senders.end())
              on.senders.push_back(from.port());
            return was(from);
          });
          std::vector<task<void>> all;
          all.push_back(one.run(8080, enough.token()));
          all.push_back(other.run(8080, enough.token()));
          all.push_back(say(on, one, other, enough));
          co_await when_all(std::move(all));
          its.assign(one.app.requests.begin(), one.app.requests.end());
          others.assign(other.app.requests.begin(), other.app.requests.end());
          on.stop();
        },
        moves, kept, web::h3{});
    REQUIRE(its.size() == 2U);
    CHECK_EQ(with_status(its, 200), 1U);
    CHECK_EQ(its[0].status, 200);
    CHECK(others.size() > 2);
    CHECK_EQ(with_status(others, 200), others.size());
    CHECK(at.got == std::vector<std::string>{"0"});
  }
}

TEST_CASE("web server h3 cores: nobody is answered before all cores have their sockets") {
  // The third one would take a client from the first in the middle of its handshake.
  world at;
  static std::string took;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        const time::instant from = on.net.loop().now();
        co_await ask_at_once(on, 6, "/which");
        took = on.net.loop().now() - from < 300_ms ? "at once" : "after the last";
        on.stop();
      },
      [](made_up_cores& on) { on.starts_late(2, 310_ms); }, kept, web::h3{});
  CHECK_EQ(answered(at), 6);
  CHECK_EQ(took, "after the last");
}

TEST_CASE(
    "web server h3 cores: what came before the last socket was there is dropped by each core, "
    "in whatever order they are ready") {
  // The client's first datagram comes to core 1, and from the third socket on it is core 2's.
  // Core 0 makes the password and waits for the lock of its file. The others look for it each
  // millisecond: core 2, the last that opened its socket, does so before core 1, which is then the
  // last that is ready.
  world at;
  const auto stops = [](world& on) -> task<void> {
    on.stop();
    co_return;
  };
  play_on(1, at, stops, as_it_is, kept, web::h3{}); // whose key the client knows
  static std::uint16_t status;
  static time::instant from;
  from = at.net.loop().now();
  made_up_network::others_have_secrets(true);
  at.net.after(25_ms, [] { made_up_network::others_have_secrets(false); });
  play_on(
      3, at,
      [](world& on) -> task<void> {
        CHECK(on.net.loop().now() - from < 25_ms);
        std::vector<wanted> one(1);
        one[0].path = "/which";
        status = (co_await ask_over_quic(on.net, std::move(one), 5_s))[0].status;
        on.stop();
      },
      [](made_up_cores& on) {
        made_up_cores::udp_hash([](const io::ipv6_endpoint&) { return 5U; });
        on.starts_late(1, 5'700_us);
        on.starts_late(2, 25'500_us);
      },
      kept, web::h3{}, web::password{.kept = web::kept_in("house.password")});
  CHECK_EQ(status, 403U); // it has shown no password
}

TEST_CASE("web server h3 cores: a core that never comes holds the others up for a second") {
  world at;
  play_on(
      2, at,
      [](world& on) -> task<void> {
        co_await ask_at_once(on, 1, "/which", 900_ms);
        co_await ask_at_once(on, 3, "/which", 200_ms);
        on.stop();
      },
      [](made_up_cores& on) { on.starts_late(1, 1_min); }, kept, web::h3{});
  CHECK(at.got == std::vector<std::string>{"", "0", "0", "0"});
}

TEST_CASE(
    "web server h3 cores: at the end the last answer comes, though the other cores are done") {
  // Without their sockets the client's acknowledgements would go to another core.
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        auto stops = [](world& of) -> task<void> {
          (void)co_await of.sleep(200_ms);
          of.stop();
        };
        on.senders.push_back(1); // so they are at cores 1 and 2, and without core 0's socket the
                                 // system would exchange them
        co_await when_both(ask_at_once(on, 2, "/slow"), stops(on));
      },
      as_it_is, kept, web::h3{});
  CHECK_EQ(answered(at), 2);
  CHECK(at.ended - at.stopped < 2_s);
}

TEST_CASE("web server h3 cores: with nobody there the end is at once") {
  world at;
  play_on(
      3, at,
      [](world& on) -> task<void> {
        (void)co_await on.sleep(1_s);
        on.stop();
      },
      as_it_is, kept, web::h3{});
  CHECK(at.ended - at.stopped < 50_ms);
}

TEST_CASE("web server h3 cores: a UDP port that another program has is told once") {
  world at;
  auto taken = at.net.bind({here, 8080});
  const auto refused = [&] {
    try {
      play_on(3, at, [](world&) -> task<void> { co_return; }, as_it_is, kept, web::h3{});
    } catch (const vtr::state_conflict& e) {
      return e.is(web::serve_error::port_taken);
    }
    return false;
  };
  CHECK(refused());
  CHECK_EQ(at.lines("HTTP/3 takes UDP port 8080 beside the one of TCP, and it is in use"), 1);
}

TEST_CASE("web server h3 cores: a server that ends on one core alone leaves the others' going on") {
  world at;
  static io::cancel_source its_end; // the program captures nothing
  made_up_cores on(at.net, 2);
  made_up_cores::udp_hash([](const io::ipv6_endpoint&) { return 0U; }); // to the first one there
  at.net.after(10_ms, [&] {
    REQUIRE(at.net.loop().spawn([](world& of) -> task<void> {
      of.got.push_back(co_await asks(of, "/which"));
      its_end.request_cancel();
      (void)co_await of.sleep(1_s);
      of.got.push_back(co_await asks(of, "/which", 1_s));
      of.stop();
    }(at)));
  });
  on.run(
      [](auto& net, auto& home, auto& mine) {
        return web::serve<api>(net, home, mine, kept, web::h3{},
                               net.core().index() == 0 ? its_end.token() : io::cancel_token{});
      },
      at.home, net::one_each<desk>());
  CHECK(at.got == std::vector<std::string>{"0", "1"});
}
