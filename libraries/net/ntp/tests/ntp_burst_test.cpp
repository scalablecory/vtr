// The full NTP client's burst when requests are lost: the time to a set clock, and the
// requests a server that is silent, refuses or loses many can draw. The engine in its twin
// (twin.hpp), then the driver (full_client.hpp) on the native stack, whose first request
// cannot leave while Duplicate Address Detection holds the host's address.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <utility>
#include <vector>

#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/testing/testing.hpp>

#include "twin.hpp"

using namespace vtr;

namespace {
constexpr std::uint64_t seeds = 3;
constexpr double hour = 3600;

twin::world<8> world_of(const std::vector<twin::server_model>& servers, std::uint64_t seed = 1,
                        const ntp::engine_config& engine = {.seed = random::key{1, 2}}) {
  twin::config c;
  c.seed = seed;
  c.engine = engine;
  return twin::world<8>(c, servers);
}
// True time at the clock's first step; -1 when none came in `limit` seconds.
double set_after(const std::vector<twin::server_model>& servers, std::uint64_t seed = 1,
                 double limit = 600) {
  auto w = world_of(servers, seed);
  w.run(limit);
  return w.first_step_at();
}
// The requests server `i` drew so far.
std::uint64_t requests(const twin::world<8>& w, std::size_t i = 0) {
  return w.engine().stats(w.id(i)).sent;
}
// The requests a client's only server draws in `seconds`.
std::uint64_t requests_in(double seconds, const twin::server_model& server,
                          std::uint64_t seed = 1) {
  auto w = world_of({server}, seed);
  w.run(seconds);
  return requests(w);
}
} // namespace

// Before losses were made up for, each of these was 70 s: the next poll.
TEST_CASE("ntp burst: with any one request lost the clock is set 2 s later, not a poll later") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    CHECK(set_after({{}}, seed) < 6.1);
    for (unsigned lost = 0; lost < 4; ++lost) {
      const twin::server_model lossy{.lose = {lost}};
      const double one = set_after({lossy}, seed);
      const double four = set_after({lossy, lossy, lossy, lossy}, seed);
      std::printf("seed %llu, request %u lost: set at %.2f s, of four servers %.2f s\n",
                  static_cast<unsigned long long>(seed), lost, one, four);
      CHECK(one > 8.0 && one < 8.1);
      CHECK(four > 8.0 && four < 8.1);
    }
  }
}

TEST_CASE("ntp burst: four lost requests are made up for, a fifth is not") {
  CHECK(set_after({{.lose = {0, 1, 2, 3}}}) < 14.1);
  CHECK(set_after({{.lose = {0, 2, 4, 6}}}) < 14.1);
  CHECK(set_after({{.lose = {0, 1, 2, 3, 4}}}) > 64);
}

// Samples just after the step slow the frequency's settling (ntp_full_test's bounds).
TEST_CASE("ntp burst: once another source has set the clock nothing is made up") {
  for (unsigned lost = 0; lost < 4; ++lost) {
    // The first server is asked 0.1 s before the second, so its made-up request (at 8 s)
    // falls due after the second's burst has set the clock.
    auto w = world_of({{.lose = {lost}}, {}});
    w.run(60);
    CHECK(w.first_step_at() < 6.2);
    CHECK_EQ(requests(w, 0), 4u);
    CHECK_EQ(requests(w, 1), 4u);
    w.run(80); // the next poll is not lost with it
    CHECK_EQ(requests(w, 0), 5u);
    CHECK_EQ(requests(w, 1), 5u);
  }
}

TEST_CASE("ntp burst: a loss after the burst is not made up, with or without a system peer") {
  for (const std::size_t sources : {1u, 2u}) { // 2 needed: no system peer from one server
    const ntp::engine_config c{.seed = random::key{1, 2}, .min_sources = sources};
    auto whole = world_of({{}}, 1, c), lossy = world_of({{.lose = {5}}}, 1, c);
    whole.run(600);
    lossy.run(600);
    CHECK_EQ(whole.engine().has_system_peer(), sources == 1);
    CHECK_EQ(requests(lossy), requests(whole));
  }
}

TEST_CASE("ntp burst: the first poll comes 64 s after the burst's last request, lost or not") {
  auto whole = world_of({{}});
  whole.run(71); // the fourth request at 6 s, its answer the end of the burst
  CHECK_EQ(requests(whole), 5u);
  // The second server's fourth, at 6.1 s, is lost with the clock already set by the first.
  auto lossy = world_of({{}, {.lose = {3}}});
  lossy.run(71);
  CHECK_EQ(requests(lossy, 1), 5u);
}

TEST_CASE("ntp burst: a silent server draws eight requests, then its polls backing off") {
  const twin::server_model silent{.silent_from = 0, .silent_to = 1e9};
  CHECK_EQ(requests_in(60, silent), 8u);
  CHECK_EQ(requests_in(hour, silent), 21u); // 17 with a burst of four and nothing made up
}

TEST_CASE("ntp burst: a RATE kiss ends the burst at once, and DENY every request") {
  CHECK_EQ(requests_in(100, {.kiss = ntp::rate_code}), 1u);
  CHECK_EQ(requests_in(hour, {.kiss = ntp::rate_code}), 6u);
  CHECK_EQ(requests_in(hour, {.kiss = ntp::deny_code}), 1u);
}

TEST_CASE("ntp burst: a server losing half its requests draws a few more than one a poll") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    const auto sent = requests_in(hour, {.p = {.loss = 0.293}}, seed);
    std::printf("half lost, seed %llu: %llu requests in an hour\n",
                static_cast<unsigned long long>(seed), static_cast<unsigned long long>(sent));
    CHECK(sent <= 70u);
  }
}

// The worst server for the burst that follows a silence: each is started by the one answer
// in eight and lost whole.
TEST_CASE("ntp burst: a server answering one request in eight never draws a loop") {
  const auto sent = requests_in(hour, {.answer_every = 8});
  std::printf("one in eight answered: %llu requests in an hour\n",
              static_cast<unsigned long long>(sent));
  CHECK(sent <= 8 * static_cast<std::uint64_t>(hour / 64));
}

TEST_CASE("ntp burst: a server first heard after its burst starts another") {
  const auto up_at = [](double t) {
    return set_after({{.silent_from = 0, .silent_to = t}}, 1, 3 * hour);
  };
  CHECK(up_at(5) < 12.1); // in the burst: four are made up for
  // The next poll (78 s), then those lacking 2 s apart; 262 s with one sample a poll.
  CHECK(up_at(20) < 84.1);
  CHECK(up_at(60) < 84.1);
  // And one that answered, but as unsynchronized.
  CHECK(set_after({{.synchronized_from = 20}}) < 80.1);
}

TEST_CASE("ntp burst: a burst with one to three answers is completed at the next poll") {
  // The burst's eight requests are at 0 to 14 s, all of a poll interval's; the poll at 78 s.
  const struct {
    double up;
    double set;
  } cases[] = {{7, 14}, {9, 78}, {11, 80}, {13, 82}, {15, 84}};
  for (const auto& c : cases) {
    auto w = world_of({{.silent_from = 0, .silent_to = c.up}});
    w.run(600);
    std::printf("network up at %.0f s: set at %.2f s\n", c.up, w.first_step_at());
    CHECK(w.first_step_at() > c.set && w.first_step_at() < c.set + 0.1);
  }
  // Only what is lacking is asked for: 8, the poll and two more.
  auto w = world_of({{.silent_from = 0, .silent_to = 11}});
  w.run(140);
  CHECK_EQ(requests(w), 10u);
  // With three answers the poll's is enough: no burst, and the next poll 64 s later (142 s).
  auto three = world_of({{.silent_from = 0, .silent_to = 9}});
  three.run(143);
  CHECK_EQ(requests(three), 10u);
}

TEST_CASE("ntp burst: no server draws more than eight requests in a poll interval") {
  const twin::server_model servers[] = {
      {.silent_from = 0, .silent_to = 1e9},
      {.silent_from = 0, .silent_to = 10},
      {.silent_from = 0, .silent_to = 13},
      {.silent_from = 0, .silent_to = 60},
      {.p = {.loss = 0.293}},
      {.p = {.loss = 0.6}},
      {.answer_every = 8},
      {.answer_every = 5},
      {.answer_every = 3},
  };
  for (const auto& server : servers) {
    // Two needed, so there is never a system peer: the bursts' worst case.
    auto w = world_of({server}, 1, {.seed = random::key{1, 2}, .min_sources = 2});
    std::vector<std::uint64_t> at{0}; // the requests sent by each second
    for (int t = 1; t <= 3600; ++t) {
      w.run(t - 0.5);
      at.push_back(requests(w));
    }
    std::uint64_t most = 0;
    for (std::size_t t = 64; t < at.size(); ++t)
      most = std::max(most, at[t] - at[t - 64]);
    std::printf("%llu requests in an hour, %llu in 64 s at most\n",
                static_cast<unsigned long long>(at.back()), static_cast<unsigned long long>(most));
    CHECK(most <= 8u);
  }
}

TEST_CASE("ntp burst: another source's reply, not only a system peer's, waits for no burst") {
  // The clock is set by the second server; the first, back at 200 s, starts no burst.
  auto w = world_of({{.silent_from = 0, .silent_to = 200}, {}});
  w.run(200);
  const auto before = requests(w, 0);
  w.run(200 + 4 * 64);
  CHECK_EQ(requests(w, 0) - before, 4u);
}

TEST_CASE("ntp burst: a server that sent RATE is never sent another burst") {
  auto w =
      world_of({{.silent_from = 1, .silent_to = 200, .kiss = ntp::rate_code, .kiss_until = 1}});
  w.run(200);
  const auto before = requests(w);
  w.run(200 + 2 * 128);
  CHECK_EQ(requests(w) - before, 2u);
}

TEST_CASE("ntp burst: with a burst of 0 or 1, or no extra requests, nothing is made up") {
  const auto sent = [](unsigned burst, unsigned extra, std::vector<unsigned> lose) {
    auto w = world_of({{.lose = std::move(lose)}}, 1,
                      {.seed = random::key{1, 2}, .burst = burst, .burst_extra = extra});
    w.run(60);
    return requests(w);
  };
  CHECK_EQ(sent(0, 4, {0}), 1u);
  CHECK_EQ(sent(4, 0, {0}), 4u);
  CHECK_EQ(sent(4, 1, {0, 1}), 5u);
  CHECK_EQ(sent(1, 4, {}), 1u);
  CHECK_EQ(sent(1, 4, {0}), 2u); // its one request, made up for
}

namespace {
constexpr io::ipv6_address on_link(std::uint8_t host) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0x76, 0, 0, 0, 0, host);
}
struct sim_clock {
  const exec::executor* ex;
  ntp::instant base;
  ntp::steered_clock steer{};
  [[nodiscard]] ntp::instant raw() const { return base + ntp::duration::nanoseconds(ex->now().ns); }
  [[nodiscard]] ntp::instant tai_now() const { return steer.at(raw()); }
};

// One client and one server, 1 s ahead, on the native stack. The client's IPv6 address is
// configured when its polling starts, so DAD holds it for the first second.
struct stack_lab {
  using network = net::testing::basic_sim_network<net::testing::with_ipv6>;
  using socket = net::legacy::udp6_socket;
  using client_t = ntp::full_client<socket, exec::executor, sim_clock, 4>;

  explicit stack_lab(std::uint64_t seed) : sim(seed) {
    clock = {&sim.ex, base, ntp::steered_clock(base)};
    auto& server = sim.add_host(1);
    host = &sim.add_host(2);
    VTR_ASSERT(server.net.add_ipv6_address(on_link(1)));
    (void)sim.run_until([] { return false; }, time::seconds(5)); // the server's DAD
    start = sim.ex.now();
    VTR_ASSERT(host->net.add_ipv6_address(on_link(2)));
    sim.ex.spawn(serve(server.net));
  }
  ~stack_lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, time::seconds(60));
  }

  // Polls the server at its IPv6 or IPv4 address; the seconds to the clock's step, -1 when
  // none came in `limit`.
  double run(bool v6, time::duration limit = time::seconds(600)) {
    sim.ex.spawn(poll(v6 ? io::ipv6_endpoint(on_link(1), ntp::port)
                         : io::ipv6_endpoint(io::ipv4_endpoint(net::testing::addr(1), ntp::port))));
    if (!sim.run_until([&] { return stepped.has_value(); }, limit))
      return -1;
    return static_cast<double>((*stepped - start).ns) / 1e9;
  }

  vtr::task<void> poll(io::ipv6_endpoint to) {
    auto s = net::legacy::udp6_bind(host->net, 0);
    VTR_ASSERT(s.has_value());
    client_t c(*s, sim.ex, clock, leaps, pool, {.seed = random::key{3, 4}}, stats);
    VTR_ASSERT(c.add_server(to).has_value());
    (void)co_await c.run(&adjusted, this, stop.token());
  }
  static void adjusted(void* ctx, const ntp::adjustment& a) noexcept {
    auto* lab = static_cast<stack_lab*>(ctx);
    lab->clock.steer.apply(a, lab->clock.raw());
    if (a.what == ntp::adjustment::kind::stepped && !lab->stepped)
      lab->stepped = lab->sim.ex.now();
  }
  vtr::task<void> serve(net::stack& st) {
    auto s = net::legacy::udp6_bind(st, ntp::port);
    VTR_ASSERT(s.has_value());
    while (!stop.token().requested()) {
      auto got = co_await s->receive_from(pool.try_acquire(), stop.token());
      if (!got.status)
        break;
      const auto request = ntp::decode(got.buffer.bytes());
      if (!request)
        continue;
      ++received;
      if (sim.ex.now() < start + silent_for)
        continue;
      const auto now = *ntp::to_timestamp(
          base + ntp::duration::nanoseconds(sim.ex.now().ns) + ntp::from_seconds(1), leaps);
      ntp::packet reply;
      reply.mode = static_cast<std::uint8_t>(ntp::mode::server);
      reply.leap = kiss != 0 ? 3 : 0;
      reply.stratum = kiss != 0 ? 0 : 1;
      reply.precision = -20;
      reply.reference_id = kiss != 0 ? kiss : ntp::code("GPS\0");
      reply.origin = request->transmit;
      reply.receive = reply.transmit = reply.reference = now;
      vtr::lease out = pool.try_acquire();
      VTR_ASSERT(!out.empty());
      out.commit(static_cast<std::uint32_t>(ntp::encode(reply, out.spare())));
      (void)co_await s->send_to(std::move(out), got.status->source, stop.token());
    }
  }

  network sim;
  ntp::leap_table leaps = ntp::leap_table::builtin();
  ntp::instant base = *leaps.to_tai({timebase::days_from_civil(2026, 12, 11) * 86400, 0, false});
  sim_clock clock{};
  fixed_buffer_pool<128, 16> pool;
  net::testing::basic_sim_host<net::testing::with_ipv6>* host = nullptr;
  io::cancel_source stop;
  ntp::full_client_stats stats{};
  time::instant start{};
  time::duration silent_for{}; // the server answers nothing for so long
  std::uint32_t kiss = 0;      // it answers with this kiss
  unsigned received = 0;       // requests that reached it
  std::optional<time::instant> stepped;
};
} // namespace

TEST_CASE("ntp burst: a request DAD kept from leaving is made up for; IPv4 lost none") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    stack_lab v6(seed), v4(seed);
    const double t6 = v6.run(true), t4 = v4.run(false);
    std::printf("seed %llu: set at %.2f s over IPv6 with DAD running, %.2f s over IPv4\n",
                static_cast<unsigned long long>(seed), t6, t4);
    CHECK_EQ(v6.stats.socket_errors, 1u);
    CHECK_EQ(v6.received, 4u);
    CHECK(t6 > 0 && t6 < 8.1);
    CHECK_EQ(v4.stats.socket_errors, 0u);
    CHECK(t4 > 0 && t4 < 6.1);
  }
}

TEST_CASE("ntp burst: the driver sends a late server's burst when its reply starts it") {
  stack_lab lab(1);
  lab.silent_for = time::seconds(20);
  const double t = lab.run(false);
  CHECK(t > 0 && t < 84.1);
}

TEST_CASE("ntp burst: the driver sends no request after a RATE kiss until the longer poll") {
  stack_lab lab(1);
  lab.kiss = ntp::rate_code;
  CHECK(lab.run(false, time::seconds(100)) < 0);
  CHECK_EQ(lab.received, 1u);
}
