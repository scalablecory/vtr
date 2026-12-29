// web::serve on several cores of this system, with real threads, and clients in threads of their
// own. On 127.0.0.1, at a port that is free. What the server says and counts is in
// web_server_cores_test.cpp.
#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::system_network;

namespace {

struct seen {
  std::set<std::thread::id> threads;
  int asked = 0;
  unsigned keys = 0; // the sum of those that the filter found
};
using all_seen = sync::guarded<seen>;
std::string_view hello(all_seen& all) {
  all.with([](seen& it) {
    it.threads.insert(std::this_thread::get_id());
    ++it.asked;
  });
  return "hello";
}
struct api : web::routes<web::get<"/", hello>> {};

// Behind two filters: one is a member of an object that nobody changes, one changes what all have.
struct guest {
  unsigned key = 0;
};
struct door {
  unsigned first_key = 0;
  web::result<guest, web::forbidden_t> who(web::required_query<"key", unsigned> key) const {
    if (key.value < first_key)
      return web::forbidden();
    return guest{key.value};
  }
};
struct counted_in {
  unsigned key = 0;
};
web::result<counted_in, web::forbidden_t> counts(all_seen& all, const guest& who) {
  all.with([&](seen& it) { it.keys += who.key; });
  return counted_in{who.key};
}
std::string_view enter(all_seen& all, const guest& who, const counted_in& counted) {
  return who.key == counted.key ? hello(all) : "somebody else's";
}
struct door_api
    : web::routes<
          web::group<"", web::filter<&door::who>, web::filter<counts>, web::get<"/", enter>>> {};

// What the server's threads and the clients' have in common.
struct meeting {
  std::string address;    // written before `serves`
  unsigned first_key = 0; // with one, each visit has the next as its ?key=
  std::vector<std::string> told;
  std::atomic<bool> serves = false;
  std::atomic<bool> enough = false;
  using shared_by_threads = void;

  // From one core at a time.
  void hears(std::string_view line) {
    told.emplace_back(line);
    if (!line.starts_with("serving on "))
      return;
    address = line.substr(11, line.find(',') - 11);
    come_in();
  }
  void come_in() {
    serves = true;
    serves.notify_all();
  }
  // Whether the server is there: it may have failed.
  bool waits_for_server() {
    serves.wait(false);
    return !address.empty();
  }
};
// Behind the clients' thread: when the server throws, that thread ends too.
struct lets_go {
  meeting& at;
  explicit lets_go(meeting& where) : at(where) {}
  lets_go(const lets_go&) = delete;
  lets_go& operator=(const lets_go&) = delete;
  ~lets_go() { at.come_in(); }
};

task<void> stop_when_enough(net::core_network& net, meeting& at, io::cancel_source& stop) {
  while (!at.enough)
    (void)co_await net.loop().sleep_for(1_ms);
  stop.request_cancel();
}
template <class... Option>
task<void> serve_until_enough(net::core_network& net, all_seen& all, meeting& at,
                              Option... option) {
  io::cancel_source stop;
  const auto hears = [&at](std::string_view line) noexcept { at.hears(line); };
  co_await when_all(web::serve<api>(net, all, web::port{0}, web::tells{hears}, stop.token(),
                                    web::times{.last_answers = 100_ms}, option...),
                    stop_when_enough(net, at, stop));
}
task<void> serve_behind(net::core_network& net, all_seen& all, const door& in, meeting& at) {
  io::cancel_source stop;
  const auto hears = [&at](std::string_view line) noexcept { at.hears(line); };
  co_await when_all(web::serve<door_api>(net, all, in, web::port{0}, web::tells{hears},
                                         stop.token(), web::times{.last_answers = 100_ms}),
                    stop_when_enough(net, at, stop));
}

task<void> ask(system_network& net, const std::string& address, std::string_view certificate,
               int times) {
  web::client_options how;
  if (!certificate.empty())
    how.exactly = std::as_bytes(std::span(certificate));
  web::client web(net, how);
  for (int i = 0; i < times; ++i) {
    auto answer = co_await web.get(address);
    CHECK_EQ(co_await answer.text(), "hello");
  }
}

// `clients` threads each make `visits` connections with 5 requests on each, then all ends.
void visit(meeting& at, int clients, int visits, auto&& certificate) {
  std::vector<std::jthread> threads;
  if (!at.waits_for_server())
    return;
  const std::string known = certificate();
  for (int i = 0; i < clients; ++i)
    threads.emplace_back([&, i] {
      for (int k = 0; k < visits; ++k) {
        std::string address = at.address;
        if (at.first_key != 0)
          address += "?key=" + std::to_string(at.first_key + static_cast<unsigned>(i * visits + k));
        net::run([&](auto& net) { return ask(net, address, known, 5); });
      }
    });
  threads.clear();
  at.enough = true;
}

// The certificate in the file of a key (vtr/web/kept_identity.hpp).
std::string certificate_in(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  const std::string all((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return all.size() < 116 ? std::string() : all.substr(84, all.size() - 116);
}

constexpr std::size_t cores = 3;

} // namespace

TEST_CASE("web server threads: every core answers, and no request is lost") {
  if (net::usable_cores() < cores)
    SKIP("fewer than three processors here");
  all_seen all;
  meeting at;
  std::jthread clients([&] { visit(at, 3, 20, [] { return std::string(); }); });
  const lets_go at_last(at);
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, auto& seen, auto& where) { return serve_until_enough(net, seen, where); }, all,
      at);
  clients.join();
  all.with([](const seen& it) {
    CHECK_EQ(it.asked, 3 * 20 * 5);
    CHECK_EQ(it.threads.size(), cores);
  });
  REQUIRE(at.told.size() == 1);
  CHECK(at.told[0].ends_with(", on 3 cores"));
}

TEST_CASE("web server threads: filters run on every core, with one object for all or a const one") {
  if (net::usable_cores() < cores)
    SKIP("fewer than three processors here");
  all_seen all;
  meeting at;
  at.first_key = 100;
  const door in{100};
  std::jthread clients([&] { visit(at, 3, 20, [] { return std::string(); }); });
  const lets_go at_last(at);
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, auto& seen, auto& behind, auto& where) {
        return serve_behind(net, seen, behind, where);
      },
      all, in, at);
  clients.join();
  all.with([](const seen& it) {
    CHECK_EQ(it.asked, 3 * 20 * 5);
    CHECK_EQ(it.keys, 5U * (60 * 100 + 59 * 60 / 2)); // 100 to 159, five times each
    CHECK_EQ(it.threads.size(), cores);
  });
}

TEST_CASE("web server threads: over https they make one key, which every core has") {
  if (net::usable_cores() < cores)
    SKIP("fewer than three processors here");
  const auto directory = std::filesystem::temp_directory_path() /
                         ("vtr-web-server-" + std::to_string(std::random_device{}()));
  std::filesystem::create_directory(directory);
  const std::string path = (directory / "house.key").string();
  all_seen all;
  meeting at;
  std::jthread clients([&] { visit(at, 2, 6, [&] { return certificate_in(path); }); });
  const lets_go at_last(at);
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, auto& seen, auto& where, const std::string& key) {
        return serve_until_enough(net, seen, where, web::https{.credentials = web::kept_in(key)});
      },
      all, at, std::as_const(path));
  clients.join();
  std::filesystem::remove_all(directory);
  all.with([](const seen& it) {
    CHECK_EQ(it.asked, 2 * 6 * 5);
    CHECK_EQ(it.threads.size(), cores);
  });
}

namespace {

// Whether two are in it at the same time.
struct listener {
  std::chrono::microseconds takes{200};
  std::atomic<int> inside = 0;
  std::atomic<bool> crowded = false;
  std::atomic<unsigned> lines = 0;
  using shared_by_threads = void;

  void hears() noexcept {
    if (inside.fetch_add(1) != 0)
      crowded = true;
    std::this_thread::sleep_for(takes);
    inside.fetch_sub(1);
    ++lines;
  }
};
// At its own port each time, until core 0's work beside it is done.
task<void> serve_and_end(net::core_network& net, all_seen& all, listener& who, int& rounds) {
  for (; rounds < 50; ++rounds) {
    io::cancel_source stop;
    const auto hears = [&who](std::string_view) noexcept { who.hears(); };
    const auto work = [](net::core_network& on, io::cancel_source& it) -> task<void> {
      if (!on.core().first())
        co_return;
      (void)co_await on.loop().sleep_for(5_ms);
      it.request_cancel();
    };
    co_await when_all(web::serve<api>(net, all, web::port{0}, web::tells{hears}, stop.token()),
                      work(net, stop));
  }
}
task<void> two_servers(net::core_network& net, all_seen& all, listener& who) {
  int one = 0;
  int other = 0;
  co_await when_all(serve_and_end(net, all, who, one), serve_and_end(net, all, who, other));
}

} // namespace

TEST_CASE("web server threads: one core ends the server of all, again and again, at two ports") {
  if (net::usable_cores() < cores)
    SKIP("fewer than three processors here");
  all_seen all;
  listener who;
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, auto& seen, auto& to) { return two_servers(net, seen, to); }, all, who);
  CHECK(who.lines != 0U); // "serving on", of each server to which all cores came in time
}

namespace {

std::uint16_t free_port() {
  system_network net;
  return net.listen({io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), 0})
      .local_endpoint()
      .port();
}
task<void> serve_late(net::core_network& net, all_seen& all, listener& who, std::uint16_t port,
                      time::duration after) {
  (void)co_await net.loop().sleep_for(after);
  const auto hears = [&who](std::string_view) noexcept { who.hears(); };
  co_await web::serve<api>(net, all, web::port{port}, web::tells{hears});
}
// The last core to come to a server tells that it serves: core 1 for the one, core 2 for the other,
// at the same time.
task<void> two_lines(net::core_network& net, all_seen& all, listener& who, std::uint16_t other) {
  const auto end = [](net::core_network& on, listener& until) -> task<void> {
    for (int ms = 0; ms < 5000 && until.lines < 2U; ++ms)
      (void)co_await on.loop().sleep_for(1_ms);
    on.core().end_all();
  };
  const std::size_t me = net.core().index();
  co_await when_all(serve_late(net, all, who, 0, me == 1 ? 50_ms : 0_ms),
                    serve_late(net, all, who, other, me == 2 ? 50_ms : 0_ms), end(net, who));
}

} // namespace

TEST_CASE("web server threads: the lines of two servers come one after the other") {
  if (net::usable_cores() < cores)
    SKIP("fewer than three processors here");
  all_seen all;
  listener who{.takes = std::chrono::milliseconds(100)};
  net::run_on_every_core(
      net::at_most{cores},
      [](auto& net, auto& seen, auto& to, const std::uint16_t& port) {
        return two_lines(net, seen, to, port);
      },
      all, who, free_port());
  CHECK_EQ(who.lines.load(), 2U);
  CHECK(!who.crowded);
}

TEST_CASE("web server threads: it starts and ends many times, with clients that stay") {
  if (net::usable_cores() < cores)
    SKIP("fewer than three processors here");
  for (int round = 0; round < 20; ++round) {
    all_seen all;
    meeting at;
    std::jthread client([&] {
      net::run([&](auto& net) {
        return [](system_network& on, meeting& where) -> task<void> {
          if (!where.waits_for_server())
            co_return;
          web::client web(on);
          auto answer = co_await web.get(where.address);
          CHECK_EQ(co_await answer.text(), "hello");
          where.enough = true; // its connection is still open
          (void)co_await on.loop().sleep_for(5_ms);
        }(net, at);
      });
    });
    const lets_go at_last(at);
    net::run_on_every_core(
        net::at_most{cores},
        [](auto& net, auto& seen, auto& where) { return serve_until_enough(net, seen, where); },
        all, at);
  }
}
