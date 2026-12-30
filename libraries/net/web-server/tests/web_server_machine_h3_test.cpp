// web::serve with web::h3 on every core of a machine without an operating system: its clients are
// on another machine of the office's cable, each at a port of its own.
#include "quic_crowd.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/net_config/every_core.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/routes.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::addr;

namespace {

// Each handshake is computed twice, at the client and at the server.
#if defined(__clang__) && defined(__OPTIMIZE__)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(undefined_behavior_sanitizer)
constexpr std::size_t a_crowd = 400;
#else
constexpr std::size_t a_crowd = 2'000;
#endif
#else
constexpr std::size_t a_crowd = 400;
#endif

constexpr std::size_t a_burst = 1'500; // the rings hold 256 frames for each of three cores
constexpr std::size_t most_guests = std::max(a_crowd, a_burst);

struct desk {
  explicit desk(auto& net) : number(static_cast<char>('0' + net.core().index())) {}
  char number;
};
std::string_view which(const desk& mine) { return {&mine.number, 1}; }
struct api : web::routes<web::get<"/porch", which>> {}; // for which a quic_guest asks

// What was lost inside the machine.
struct losses {
  std::uint64_t between_cores = 0, at_sockets = 0;
  std::uint64_t on_the_way_out = 0; // of those between cores: answers
};
using shared_losses = sync::guarded<losses>;

io::cancel_source* ends_core_2 = nullptr; // for a program, which captures nothing

task<void> serves(auto& net, shared_losses& lost, desk& mine) {
  const bool alone = ends_core_2 != nullptr && net.core().index() == 2;
  co_await web::serve<api>(net, mine, web::port{443}, web::https{}, web::h3{},
                           alone ? ends_core_2->token() : io::cancel_token{});
  lost.with([&](losses& all) {
    all.at_sockets += net.tcp_ip().stats().udp_queue_drops;
    all.between_cores = net.between_cores().lost;
    all.on_the_way_out = net.between_cores().unsent;
  });
}

using guest_type = lamp_house::quic_guest_over<net::udp6_socket>;

struct world {
  net::testing::office office;
  net::testing::office_cores board;
  net::stack& elsewhere;
  lamp_house::quic_crowd in{{}};
  std::vector<std::unique_ptr<guest_type>> guests;
  io::cancel_source enough;
  shared_losses lost;
  std::string first, second, third; // what `cores` said at some moments

  explicit world(std::uint64_t seed = 1)
      : office(seed), board(office, 4, seed), elsewhere(with_many_sockets(office)) {
    elsewhere.configure({addr(20), 24, {}});
  }
  static net::stack& with_many_sockets(net::testing::office& at) {
    at.network.limits.udp_sockets = most_guests + 10;
    at.network.seg.config().tx_queue =
        2 * most_guests; // the loss that is looked at is the machine's
    return at.add_machine(20);
  }
  // Until `enough`, from now + `later` on.
  task<void> comes(std::size_t number, time::duration later) {
    (void)co_await office.loop.sleep_for(later);
    auto socket = elsewhere.udp6_bind(0);
    co_await guests[number]->run_at(
        socket, office.loop, io::ipv6_endpoint(io::ipv4_endpoint(addr(50), 443)), enough.token());
  }
  // `count` more, `apart` from each other, who ask once.
  void come(std::size_t count, time::duration apart) {
    for (std::size_t i = 0; i < count; ++i) {
      guests.push_back(std::make_unique<guest_type>(in));
      guests.back()->ask();
      REQUIRE(office.loop.spawn(comes(guests.size() - 1, apart * static_cast<std::int64_t>(i))));
    }
  }
  void all_ask() {
    for (const auto& one : guests)
      one->ask();
  }
  // Which core gave each its last answer; '-' for who has fewer than `answers`.
  [[nodiscard]] std::string cores(std::size_t answers) const {
    std::string out;
    for (const auto& one : guests)
      out += one->answered() < answers ? '-' : one->app.requests[answers - 1].response_body[0];
    return out;
  }
  // `visit` begins 15 s after the start; the machine is switched off afterwards.
  template <class Visit>
  void open(Visit visit) {
    office.loop.spawn([](world& at, Visit does) -> task<void> {
      (void)co_await at.office.loop.sleep_for(15_s);
      co_await does(at);
      at.enough.request_cancel();
      (void)co_await at.office.loop.sleep_for(1_s);
      at.board.switch_off();
    }(*this, visit));
    net::run_on_every_core(
        board, {.hostname = "shop"},
        [](auto& net, shared_losses& all, desk& mine) { return serves(net, all, mine); }, lost,
        net::one_each<desk>());
  }
};

std::size_t missing(const std::string& cores) {
  return static_cast<std::size_t>(std::ranges::count(cores, '-'));
}
std::set<char> all_of(const std::string& cores) { return {cores.begin(), cores.end()}; }

} // namespace

TEST_CASE("web server machine h3: every core answers, and each client stays with one, also when "
          "frames are lost") {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    world at(seed);
    at.open([](world& on) -> task<void> {
      on.office.network.seg.config().loss = 0.03;
      on.come(60, 1_ms);
      (void)co_await on.office.loop.sleep_for(20_s);
      on.first = on.cores(1);
      on.all_ask();
      (void)co_await on.office.loop.sleep_for(20_s);
      on.second = on.cores(2);
    });
    CHECK_EQ(missing(at.first), 0u);
    CHECK_EQ(at.first, at.second);
    CHECK(all_of(at.first) == std::set<char>{'0', '1', '2', '3'});
  }
}

TEST_CASE("web server machine h3: a crowd that stays is answered, and again when all ask at once") {
  world at;
  at.open([](world& on) -> task<void> {
    on.come(a_crowd, 500_us);
    (void)co_await on.office.loop.sleep_for(20_s);
    on.first = on.cores(1);
    on.all_ask();
    (void)co_await on.office.loop.sleep_for(20_s);
    on.second = on.cores(2);
  });
  CHECK_EQ(missing(at.first), 0u);
  CHECK_EQ(at.first, at.second);
  CHECK(all_of(at.first) == std::set<char>{'0', '1', '2', '3'});
  CHECK_EQ(at.lost.with([](losses& it) { return it.on_the_way_out; }), 0u);
}

TEST_CASE(
    "web server machine h3: who comes in a burst that the rings between the cores do not hold "
    "is answered, and what was lost is counted") {
  world at;
  at.open([](world& on) -> task<void> {
    on.come(a_burst, 0_us);
    (void)co_await on.office.loop.sleep_for(20_s);
    on.first = on.cores(1);
  });
  const losses gone = at.lost.with([](losses& it) { return it; });
  CHECK(gone.between_cores > 0);
  CHECK_EQ(gone.at_sockets, 0u);     // these hold more than the rings
  CHECK_EQ(gone.on_the_way_out, 0u); // only the questions are lost
  CHECK_EQ(missing(at.first), 0u);
}

TEST_CASE("web server machine h3: when one core's server ends, its clients come back to another "
          "core, and the others' notice nothing") {
  world at;
  io::cancel_source ends;
  ends_core_2 = &ends;
  at.open([](world& on) -> task<void> {
    on.come(60, 1_ms);
    (void)co_await on.office.loop.sleep_for(5_s);
    on.first = on.cores(1);
    ends_core_2->request_cancel();
    (void)co_await on.office.loop.sleep_for(5_s);
    on.all_ask();
    (void)co_await on.office.loop.sleep_for(10_s);
    on.second = on.cores(2);
    on.come(60, 1_ms);
    (void)co_await on.office.loop.sleep_for(10_s);
    on.third = on.cores(1).substr(60);
  });
  ends_core_2 = nullptr;
  CHECK_EQ(missing(at.first), 0u);
  CHECK(all_of(at.first) == std::set<char>{'0', '1', '2', '3'});
  for (std::size_t i = 0; i < at.first.size(); ++i)
    CHECK_EQ(at.second[i], at.first[i] == '2' ? '-' : at.first[i]);
  CHECK(all_of(at.third) == std::set<char>{'0', '1', '3'});
}
