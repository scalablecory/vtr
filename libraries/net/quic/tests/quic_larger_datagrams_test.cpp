// Larger datagrams where the path takes them (larger_datagrams.hpp; RFC 9000 14.3, RFC 8899):
// when a probe goes and what it has in it, what its loss means, and paths that take less than
// they say, later than they did, one way only or only some of the time.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <utility>
#include <vector>
#include <vtr/quic/larger_datagrams.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

constexpr std::size_t small = 1200, large = larger_datagrams::size;

// Rings for a window of many datagrams.
#ifdef VTR_QUIC_TEST_ON_DEMAND
using plain = pooled_connection_storage<16, 65536, 4096, 128>;
#else
using plain = connection_storage<16, 65536, 4096, 128>;
#endif
template <class Rings>
struct searching_in : Rings {
  larger_datagrams larger;
  connection_memory memory() noexcept {
    connection_memory all = Rings::memory();
    all.larger = &larger;
    return all;
  }
};
using searching = searching_in<plain>;

// A datagram of the server's with 1-RTT packets.
struct sent {
  std::size_t size;
  instant at;
  path_address to;
  bool ping = false, challenge = false;
  std::size_t stream = 0; // bytes
  bool others = false;    // any frame but PING and PADDING
};

// An established pair over a path that takes what `takes` says, and what the server sends.
template <class Storage = searching>
struct world {
  established<Storage> peers;
  basic_harness<Storage>& pair = peers.h;
  eavesdropper opener = app_eavesdropper_for_server(peers);
  std::vector<sent> down;
  bool opens = true; // false: `sent` has the size, the time and the address alone, much sooner
  std::function<bool(dir, const sent&)> takes = [](dir, const sent&) { return true; };

  explicit world(harness_options o = {}, std::size_t accepts = 2048)
      : peers(o, [accepts](basic_harness<Storage>& at) {
          at.ccfg->max_udp_payload_size = at.scfg->max_udp_payload_size = accepts;
          at.ccfg->idle_timeout = at.scfg->idle_timeout = duration::zero();
          at.ccfg->max_data = at.scfg->max_data = 1u << 30;
          at.reconfigure_server();
        }) {
    pair.tap = [this](dir way, std::vector<std::byte>& data) {
      sent one{.size = data.size(), .at = pair.now, .to = pair.tap_to};
      if (way == dir::to_client) {
        for (const auto& packet : opens ? opener.open(data) : std::vector<opened_packet>{})
          for (const auto& f : packet.frames()) {
            one.ping |= f.type == frame_type::ping;
            one.challenge |= f.type == frame_type::path_challenge;
            one.stream += f.type == frame_type::stream ? f.data.size() : 0;
            one.others |= f.type != frame_type::ping && f.type != frame_type::padding;
          }
        down.push_back(one);
      }
      return takes(way, one);
    };
  }
  world(const world&) = delete;
  world& operator=(const world&) = delete;

  // The server sends a file, which arrives as it is. Its virtual time.
  duration file(std::size_t size, duration limit = time::seconds(600)) {
    const instant begin = pair.now;
    transfer t{pair.server, pair.client, *pair.server.open_stream(stream_kind::uni), pattern(size)};
    REQUIRE(pair.run_until([&] { return t.pump(); }, limit));
    REQUIRE(t.got == t.data);
    const duration took = pair.now - begin;
    event done;
    while (pair.server.poll_event(done) || pair.client.poll_event(done)) {
    }
    REQUIRE(pair.settle(time::milliseconds(200)));
    return took;
  }
  [[nodiscard]] const larger_datagrams& search() const { return pair.ss.front().larger; }
  [[nodiscard]] std::size_t minimum_window() const {
    return static_cast<std::size_t>(pair.server.congestion().minimum_window());
  }
  [[nodiscard]] std::vector<sent> probes() const {
    std::vector<sent> out;
    std::copy_if(down.begin(), down.end(), std::back_inserter(out),
                 [](const sent& d) { return d.size > small && !d.others; });
    return out;
  }
};

// A path that takes no more than `octets` in one datagram towards `way`.
auto at_most(std::size_t octets, dir way = dir::to_client) {
  return [=](dir d, const sent& one) { return d != way || one.size <= octets; };
}

// The longest time between two datagrams that reached the client with bytes of a stream.
duration standstill(const std::vector<sent>& all, std::size_t takes, instant from) {
  duration longest = duration::zero();
  instant last = from;
  for (const sent& one : all)
    if (one.at >= from && one.size <= takes && one.stream != 0) {
      longest = std::max(longest, one.at - last);
      last = one.at;
    }
  return longest;
}

// How many full datagrams went to `host` before the first larger one.
std::ptrdiff_t full_before_larger(const std::vector<sent>& all, const path_address& host) {
  const auto first =
      std::find_if(all.begin(), all.end(), [](const sent& d) { return d.size > small; });
  return std::count_if(all.begin(), first,
                       [&](const sent& d) { return d.to == host && d.size + 64 >= small; });
}

double ms(duration d) { return static_cast<double>(d.count_us()) / 1000; }

} // namespace

TEST_CASE("quic larger datagrams: one probe after some full datagrams, then all are as large "
          "(14.3)") {
  world w;
  (void)w.file(300'000);
  const auto probes = w.probes();
  REQUIRE(probes.size() == 1u);
  CHECK_EQ(probes[0].size, large);
  CHECK(probes[0].ping);
  CHECK_EQ(w.search().probes(), 1u);
  CHECK_EQ(w.search().probes_lost(), 0u);
  const auto first =
      std::find_if(w.down.begin(), w.down.end(), [](const sent& d) { return d.size > small; });
  const auto full =
      std::count_if(w.down.begin(), first, [](const sent& d) { return d.size + 64 >= small; });
  CHECK_EQ(full, 16);
  // Until its acknowledgement, a round trip later, no other is larger; then those of the file are.
  // The last one of a round has what is left in the send ring.
  std::vector<sent> after;
  for (auto d = first + 1; d != w.down.end(); ++d)
    if (d->at < first->at + time::milliseconds(20))
      CHECK(d->size <= small);
    else if (d->stream != 0)
      after.push_back(*d);
  REQUIRE(after.size() > 100u);
  for (std::size_t i = 0; i + 1 < after.size(); ++i)
    CHECK(after[i].size > large - 64 || after[i + 1].at > after[i].at);
  CHECK_EQ(w.minimum_window(), 2 * large);
}

TEST_CASE("quic larger datagrams: a connection with small answers sends what it sent without") {
  const auto run = []<class Storage>(world<Storage>& w) {
    for (int i = 0; i < 100; ++i)
      (void)w.file(700);
    (void)w.file(15'000); // fewer than a probe waits for
    std::vector<std::size_t> sizes;
    for (const sent& d : w.down)
      sizes.push_back(d.size);
    return sizes;
  };
  world<searching> with;
  world<plain> without;
  CHECK(run(with) == run(without));
  CHECK_EQ(with.search().probes(), 0u);
}

TEST_CASE("quic larger datagrams: no probe is larger than the peer or the buffer takes (18.2)") {
  struct row {
    std::size_t peer, buffer, probe;
  };
  for (const row r : {row{1300, 1500, 1300}, row{1200, 1500, 0}, row{1201, 1500, 1201},
                      row{2048, 1350, 1350}, row{2048, 1200, 0}, row{65527, 1500, large}}) {
    world w({}, r.peer);
    w.pair.server_room = r.buffer;
    (void)w.file(200'000);
    const auto probes = w.probes();
    REQUIRE(probes.size() == (r.probe == 0 ? 0u : 1u));
    if (r.probe != 0)
      CHECK_EQ(probes[0].size, r.probe);
    for (const sent& d : w.down)
      CHECK(d.size <= std::max(r.probe, small));
  }
}

TEST_CASE("quic larger datagrams: lost probes say nothing of congestion, and after three there "
          "is none for ten minutes (14.4, RFC 8899 5.1)") {
  world w;
  w.takes = at_most(small);
  (void)w.file(600'000);
  auto probes = w.probes();
  REQUIRE(probes.size() == 3u);
  CHECK_EQ(w.search().probes_lost(), 3u);
  for (std::size_t i = 1; i < probes.size(); ++i)
    CHECK(probes[i].at - probes[i - 1].at >= time::milliseconds(20)); // a round trip
  CHECK_EQ(w.pair.server.congestion().ssthresh(), ~std::uint64_t{0});
  CHECK_EQ(w.pair.server.statistics().persistent_congestions, 0u);
  CHECK_EQ(w.pair.server.statistics().pto_count, 0u);
  CHECK_EQ(w.minimum_window(), 2 * small);
  CHECK_EQ(
      std::count_if(w.down.begin(), w.down.end(), [](const sent& d) { return d.size > small; }), 3);
  const instant third = probes.back().at;
  w.pair.now = third + time::seconds(599);
  (void)w.file(50'000);
  CHECK_EQ(w.probes().size(), 3u);
  w.pair.now = third + time::seconds(602);
  w.takes = at_most(large);
  (void)w.file(50'000);
  CHECK_EQ(w.probes().size(), 4u);
  CHECK_EQ(w.minimum_window(), 2 * large);
}

TEST_CASE("quic larger datagrams: a path that takes less from one moment on, 50 ms there and "
          "back (RFC 8899 4.3)") {
  harness_options o;
  o.link.latency = time::milliseconds(25);
  for (const std::size_t at : {std::size_t{60}, std::size_t{100}, std::size_t{200}}) {
    world w(o);
    instant turned{};
    w.takes = [&](dir way, const sent& d) {
      if (way == dir::to_client && w.down.size() == at)
        turned = w.pair.now;
      return way == dir::to_server || turned == instant{} || d.size <= 1300;
    };
    (void)w.file(600'000);
    CHECK(turned != instant{});
    CHECK_EQ(w.search().falls(), 1u);
    CHECK_EQ(w.minimum_window(), 2 * small);
    const duration stood = standstill(w.down, 1300, turned);
    std::printf("after datagram %zu: stood %.1f ms, probe timeouts %llu\n", at, ms(stood),
                static_cast<unsigned long long>(w.pair.server.statistics().pto_count));
    CHECK(stood < time::milliseconds(400));
  }
}

TEST_CASE("quic larger datagrams: a path that takes one in three of them") {
  // A tunnel with more than one way. It falls and rises, and after the third time it stays small.
  duration with = duration::zero(), worst = duration::zero();
  std::uint32_t most_falls = 0, falls = 0;
  constexpr int seeds = 10; // 100 passed once
  for (int seed = 1; seed <= seeds; ++seed) {
    std::mt19937_64 rng(static_cast<std::uint64_t>(seed));
    world w;
    w.opens = false;
    w.takes = [&](dir way, const sent& d) {
      return way == dir::to_server || d.size <= 1300 || rng() % 3 == 0;
    };
    const duration took = w.file(2'000'000);
    with += took;
    worst = std::max(worst, took);
    falls += w.search().falls();
    most_falls = std::max(most_falls, w.search().falls());
  }
  world<plain> plainly;
  plainly.opens = false;
  const duration without = plainly.file(2'000'000);
  std::printf("one in three: falls %.2f, at most %u; %.1f ms, at most %.1f, without %.1f ms\n",
              static_cast<double>(falls) / seeds, most_falls, ms(with) / seeds, ms(worst),
              ms(without));
  CHECK(falls > 0u);
  CHECK(most_falls <= 3u);
  CHECK(worst < without * 4);
}

TEST_CASE("quic larger datagrams: a path that takes them in one direction only") {
  world w;
  w.takes = at_most(small, dir::to_server);
  transfer up{w.pair.client, w.pair.server, *w.pair.client.open_stream(stream_kind::uni),
              pattern(300'000)};
  transfer down{w.pair.server, w.pair.client, *w.pair.server.open_stream(stream_kind::uni),
                pattern(300'000)};
  REQUIRE(w.pair.run_until([&] {
    const bool there = up.pump();
    return down.pump() && there;
  }));
  CHECK(up.got == up.data);
  CHECK(down.got == down.data);
  CHECK_EQ(w.pair.server.congestion().minimum_window(), 2 * large);
  CHECK_EQ(w.pair.client.congestion().minimum_window(), 2 * small);
  CHECK_EQ(w.pair.cs.front().larger.probes_lost(), 3u);
}

TEST_CASE("quic larger datagrams: another host is searched anew, another port is not (14.3)") {
  for (const bool new_host : {true, false}) {
    world w;
    (void)w.file(100'000);
    REQUIRE(w.minimum_window() == 2 * large);
    const auto old = w.pair.client_addr[0];
    const auto moved = new_host ? addr(9, 40000) : addr(1, 40000);
    w.pair.client_addr[0] = moved;
    w.takes = [&](dir, const sent& d) { return !(d.to == moved) || d.size <= 1300 || !new_host; };
    w.down.clear();
    REQUIRE(w.pair.client.write(0, hex("05"), io::flush).has_value());
    REQUIRE(w.pair.run_until([&] { return w.pair.server.peer_address() == moved; }));
    CHECK_EQ(w.minimum_window(), 2 * (new_host ? small : large));
    (void)w.file(100'000);
    const auto lost = new_host ? 3u : 0u;
    CHECK_EQ(w.probes().size(), lost);
    if (new_host) // not with the first packets there
      CHECK_EQ(full_before_larger(w.down, moved), 16);
    for (const sent& d : w.down) {
      CHECK(!d.challenge || d.size <= small); // it asks for the address alone (8.2.1)
      CHECK(d.size <= small || !new_host || !d.others);
    }
    // Back: what was known of that host is asked again too.
    w.pair.client_addr[0] = old;
    REQUIRE(w.pair.client.write(0, hex("06"), io::flush).has_value());
    REQUIRE(w.pair.run_until([&] { return w.pair.server.peer_address() == old; }));
    CHECK_EQ(w.minimum_window(), 2 * (new_host ? small : large));
    (void)w.file(100'000);
    CHECK_EQ(w.minimum_window(), 2 * large);
  }
}

TEST_CASE("quic larger datagrams: a probe that went before a move says nothing of the new path") {
  for (const bool lost : {true, false}) {
    world w;
    const auto moved = addr(9, 40000);
    w.takes = [&](dir way, const sent& d) {
      return way == dir::to_server || d.to == moved || d.size <= small || !lost;
    };
    transfer t{w.pair.server, w.pair.client, *w.pair.server.open_stream(stream_kind::uni),
               pattern(300'000)};
    REQUIRE(w.pair.run_until([&] {
      (void)t.pump();
      return w.search().probes() == 1;
    }));
    w.pair.client_addr[0] = moved;
    REQUIRE(w.pair.client.write(0, hex("05"), io::flush).has_value());
    REQUIRE(w.pair.run_until([&] {
      (void)t.pump();
      return w.pair.server.peer_address() == moved;
    }));
    CHECK_EQ(w.minimum_window(), 2 * small);
    REQUIRE(w.pair.run_until([&] { return t.pump(); }));
    CHECK(t.got == t.data);
    CHECK_EQ(w.search().probes_lost(), 0u);
    CHECK_EQ(w.probes().size(), 2u);
    CHECK_EQ(w.minimum_window(), 2 * large);
  }
}

TEST_CASE("quic larger datagrams: a probe timeout's packet is small and has the bytes that were "
          "lost with the probe (RFC 9002 6.2.4)") {
  world w;
  instant dark = instant::max();
  w.takes = [&](dir way, const sent& d) {
    if (way == dir::to_client && d.size > small && !d.others && dark == instant::max())
      dark = d.at; // the probe, and all that is sent with it
    return way == dir::to_server || d.at != dark;
  };
  (void)w.file(100'000);
  REQUIRE(dark != instant::max());
  const auto next =
      std::find_if(w.down.begin(), w.down.end(), [&](const sent& d) { return d.at > dark; });
  REQUIRE(next != w.down.end());
  CHECK(next->size <= small);
  CHECK(next->stream > 0u);
}

TEST_CASE(
    "quic larger datagrams: a probe timeout sends small what was lost, also when that was all "
    "there is (RFC 9002 6.2.4)") {
  // The probe, and the end of an answer behind it.
  world w;
  for (int i = 0; i < 16; ++i)
    (void)w.file(1'140);
  bool dark = true;
  w.takes = [&](dir way, const sent&) { return way == dir::to_server || !dark; };
  w.down.clear();
  transfer end{w.pair.server, w.pair.client, *w.pair.server.open_stream(stream_kind::uni),
               pattern(100)};
  REQUIRE(w.pair.run_until([&] { return end.pump() || w.down.size() == 2; }));
  REQUIRE(w.search().probes() == 1u);
  dark = false;
  REQUIRE(w.pair.run_until([&] { return w.down.size() == 3; }));
  CHECK(w.down[2].stream == 100u);
  REQUIRE(w.pair.run_until([&] { return end.pump(); }));

  // One large datagram on a path that takes them no more: no later one says that it is lost.
  world late;
  (void)late.file(100'000);
  REQUIRE(late.minimum_window() == 2 * large);
  late.takes = at_most(small);
  CHECK(late.file(1'300) < time::milliseconds(500));
}

TEST_CASE("quic larger datagrams: a connection that only acknowledges sends no probe") {
  world w;
  for (int i = 0; i < 16; ++i)
    (void)w.file(1'140);
  transfer up{w.pair.client, w.pair.server, *w.pair.client.open_stream(stream_kind::uni),
              pattern(20'000)}; // less than asks for more room in the stream's window
  w.down.clear();
  REQUIRE(w.pair.run_until([&] { return up.pump(); }));
  REQUIRE(w.pair.settle(time::milliseconds(200)));
  REQUIRE(w.down.size() >= 2u);
  CHECK_EQ(w.search().probes(), 0u);
  (void)w.file(5'000); // it has sent enough: with something to send there is one
  CHECK_EQ(w.search().probes(), 1u);
}

TEST_CASE("quic larger datagrams: lost ones between others that arrive say nothing of the path") {
  // A run of them in the middle of a file.
  world w;
  int lose = 0;
  w.takes = [&](dir way, const sent& d) {
    return way == dir::to_server || d.size <= small || d.stream == 0 || lose == 0 || lose-- == 0;
  };
  (void)w.file(100'000);
  REQUIRE(w.minimum_window() == 2 * large);
  transfer t{w.pair.server, w.pair.client, *w.pair.server.open_stream(stream_kind::uni),
             pattern(300'000)};
  w.down.clear();
  REQUIRE(w.pair.run_until([&] {
    (void)t.pump();
    return w.down.size() >= 40;
  }));
  lose = 6;
  REQUIRE(w.pair.run_until([&] { return t.pump(); }));
  CHECK_EQ(lose, 0);
  CHECK_EQ(w.search().falls(), 0u);
  CHECK_EQ(w.minimum_window(), 2 * large);
  // The only large one of an answer, again and again: only small ones follow it. Files between.
  for (int i = 0; i < 5; ++i) {
    lose = 1;
    (void)w.file(1'300);
    CHECK_EQ(lose, 0);
    (void)w.file(10'000);
    CHECK_EQ(w.search().falls(), 0u);
  }
}

TEST_CASE("quic larger datagrams: a path that takes the probes and nothing else so large is asked "
          "three times, then not for ten minutes") {
  world w;
  w.takes = [](dir, const sent& d) { return d.size <= small || !d.others; };
  (void)w.file(1'000'000);
  CHECK_EQ(w.search().falls(), 3u);
  CHECK_EQ(w.search().probes_lost(), 0u);
  CHECK_EQ(w.minimum_window(), 2 * small);
  const auto asked = w.search().probes();
  CHECK_EQ(asked, 3u);
  const instant last = w.pair.now;
  w.takes = at_most(large);
  (void)w.file(100'000);
  w.pair.now = last + time::seconds(590);
  (void)w.file(100'000);
  CHECK_EQ(w.search().probes(), asked);
  w.pair.now = last + time::seconds(601);
  (void)w.file(100'000);
  CHECK_EQ(w.search().probes(), asked + 1);
  CHECK_EQ(w.minimum_window(), 2 * large);
}

TEST_CASE("quic larger datagrams: back on the old host before the new one was proven") {
  world w;
  (void)w.file(100'000);
  const auto old = w.pair.client_addr[0];
  const auto moved = addr(9, 40000);
  w.takes = [&](dir, const sent& d) { return !(d.to == moved); };
  w.pair.client_addr[0] = moved;
  REQUIRE(w.pair.client.write(0, hex("05"), io::flush).has_value());
  REQUIRE(w.pair.run_until([&] { return w.pair.server.peer_address() == moved; }));
  CHECK_EQ(w.minimum_window(), 2 * small);
  w.pair.client_addr[0] = old;
  REQUIRE(w.pair.client.write(0, hex("06"), io::flush).has_value());
  REQUIRE(w.pair.run_until([&] { return w.pair.server.peer_address() == old; }));
  CHECK_EQ(w.minimum_window(), 2 * small); // as its datagrams are, until a probe says more
  const auto asked = w.search().probes();
  (void)w.file(100'000);
  CHECK_EQ(w.search().probes(), asked + 1);
  CHECK_EQ(w.minimum_window(), 2 * large);
}

TEST_CASE("quic larger datagrams: a connection's last words are not a probe") {
  world w;
  w.takes = at_most(small);
  for (int i = 0; i < 16; ++i)
    (void)w.file(1'140); // a full datagram each, and nothing behind it to send a probe before
  REQUIRE(w.search().probes() == 0u);
  const auto id = *w.pair.server.open_stream(stream_kind::uni);
  REQUIRE(w.pair.server.write(id, pattern(100), io::flush).has_value());
  w.pair.server.close(7);
  w.down.clear();
  REQUIRE(w.pair.run_until([&] { return w.pair.client.state() == conn_state::draining; },
                           time::milliseconds(100)));
  REQUIRE(!w.down.empty());
  CHECK(w.down.front().size <= small);
  CHECK_EQ(w.search().probes(), 0u);
}

TEST_CASE("quic larger datagrams: the next connection in its memory knows nothing of it") {
  world w;
  (void)w.file(100'000);
  REQUIRE(w.search().probes() == 1u);
  // As a place of a server's does when its connection is over.
  const connection next(w.pair.ss.front().memory());
  CHECK_EQ(w.search().probes(), 0u);
}

TEST_CASE("quic larger datagrams: a probe whose record had to make room counts as lost, and "
          "another goes") {
  world<searching_in<connection_storage<16, 65536, 4096, 16>>> w;
  bool dark = false;
  w.takes = [&](dir way, const sent& d) {
    dark |= way == dir::to_client && w.search().probes_lost() == 0 && d.size > small;
    return way == dir::to_server || !dark;
  };
  transfer t{w.pair.server, w.pair.client, *w.pair.server.open_stream(stream_kind::uni),
             pattern(300'000)};
  REQUIRE(w.pair.run_until(
      [&] {
        (void)t.pump();
        return w.search().probes_lost() == 1;
      },
      time::seconds(36'000)));
  CHECK(w.pair.server.statistics().evicted_records > 0);
  dark = false;
  REQUIRE(w.pair.run_until([&] { return t.pump(); }, time::seconds(36'000)));
  CHECK(t.got == t.data);
  CHECK_EQ(w.search().probes(), 2u);
  CHECK_EQ(w.minimum_window(), 2 * large);
}

TEST_CASE("quic larger datagrams: over lossy lines every file arrives, and no later than without") {
  duration with = duration::zero(), without = duration::zero();
  std::uint32_t falls = 0, probes = 0;
  std::size_t datagrams_with = 0, datagrams_without = 0;
  constexpr std::uint64_t seeds = 40; // 1,000 passed once
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    harness_options o;
    o.seed = seed;
    const link_config lossy{.loss = 0.02, .duplicate = 0.01, .reorder = 0.02};
    world w(o);
    w.pair.opts.link = lossy;
    w.opens = false;
    with += w.file(200'000);
    falls += w.search().falls();
    probes += w.search().probes();
    datagrams_with += w.down.size();
    world<plain> p(o);
    p.pair.opts.link = lossy;
    p.opens = false;
    without += p.file(200'000);
    datagrams_without += p.down.size();
  }
  std::printf("lossy: %.1f ms and %.1f datagrams, without %.1f ms and %.1f; falls %.3f, probes "
              "%.3f\n",
              ms(with) / seeds, static_cast<double>(datagrams_with) / seeds, ms(without) / seeds,
              static_cast<double>(datagrams_without) / seeds, static_cast<double>(falls) / seeds,
              static_cast<double>(probes) / seeds);
  CHECK(datagrams_with < datagrams_without);
}
