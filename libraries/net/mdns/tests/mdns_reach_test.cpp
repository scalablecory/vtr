// Whom a responder sends to and from which address: askers that are not on its network, and an
// interface whose address went before the goodbye. Over the native stack on a simulated segment.
#include <vtr/net/testing/sim_network.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/dns/message.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
using titled_responder = mdns::responder<net::legacy::udp_socket, exec::executor, mdns::no_observer,
                                         alloc::default_pool, 4>;

constexpr io::ipv4_address elsewhere = io::ipv4_address::from_octets(192, 168, 7, 7);
constexpr mdns::service web[] = {{"Web", "_http._tcp", 80, {}}};

dns::name named(const char* text) {
  dns::name out;
  REQUIRE(out.assign(text));
  return out;
}

// A message as the group or an asker heard it.
struct heard {
  io::ipv4_address from;
  dns::header header{};
  std::size_t size = 0;
  bool withdraws = false; // it holds a record with TTL 0
};
struct ear {
  net::legacy::udp_socket socket;
  fixed_buffer_pool<2048, 8> pool;
  std::vector<heard> answers; // responses only
};
task<void> listen(ear& e, io::cancel_token stop) {
  while (!stop.requested()) {
    auto got = co_await e.socket.receive_from(e.pool.try_acquire(), stop);
    if (!got.status)
      continue;
    dns::reader r(got.buffer.bytes());
    const auto h = r.read_header();
    if (!h || !h->is_response())
      continue;
    heard one{.from = got.status->source.address(), .header = *h, .size = got.buffer.size()};
    dns::reader::question q;
    for (unsigned i = 0; i < h->qdcount; ++i)
      REQUIRE(r.read_question(q));
    dns::reader::record rr;
    for (unsigned i = 0; i < unsigned{h->ancount} + h->nscount + h->arcount; ++i) {
      REQUIRE(r.read_record(rr)); // whole: none of what it promises is cut off
      one.withdraws = one.withdraws || rr.ttl == 0;
    }
    e.answers.push_back(one);
  }
}

task<void> send(net::legacy::udp_socket& from, std::vector<dns::reader::question> questions) {
  fixed_buffer_pool<2048, 1> pool;
  vtr::lease message = pool.try_acquire();
  dns::writer w(message.spare());
  w.write_header({.id = 9, .qdcount = static_cast<std::uint16_t>(questions.size())});
  for (const auto& q : questions)
    w.write_question(q.qname, q.type, q.qclass);
  message.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await from.send_to(std::move(message), {mdns::group, mdns::port});
}

task<void> run(titled_responder& r, io::cancel_token stop) { co_await r.run(stop); }

// box.local with its services on 10.0.0.1, and a neighbour that hears the group.
struct street {
  explicit street(std::span<const mdns::service> offers = web, const char* hostname = "box") {
    REQUIRE(machine.join_group(mdns::group));
    REQUIRE(neighbour.join_group(mdns::group));
    socket = std::move(*net::legacy::udp_bind(machine, mdns::port));
    group.socket = std::move(*net::legacy::udp_bind(neighbour, mdns::port));
    names.emplace(socket, network.ex, pool, &net::interface_address, &machine,
                  mdns::config{.seed = random::key{0x7e, 5},
                               .hostname = hostname,
                               .on_link = &net::interface_on_link});
    fits = names->set_services(offers);
    network.ex.spawn(listen(group, end.token()));
    if (fits)
      network.ex.spawn(run(*names, stop.token()));
  }
  ~street() {
    stop.request_cancel();
    end.request_cancel();
    wait(milliseconds(100));
  }
  void wait(duration d) {
    const instant until = network.w.now() + d;
    network.w.at(until, [] {}); // or the clock would jump on to the next event
    (void)network.run_until([&] { return network.w.now() >= until; }, d + seconds(1));
  }
  void serve() {
    REQUIRE(
        network.run_until([&] { return names->current() == mdns::state::serving; }, seconds(20)));
    wait(seconds(2)); // past the announcements' own rate limit
    group.answers.clear();
  }

  sim_network network{1};
  net::stack& machine = network.add_host(1).net;
  net::stack& neighbour = network.add_host(2).net;
  net::legacy::udp_socket socket;
  fixed_buffer_pool<2048, 16> pool;
  ear group;
  std::optional<titled_responder> names;
  io::cancel_source stop, end;
  bool fits = false;
};
} // namespace

TEST_CASE("mdns: an asker on another port that is not on our network is answered to the group, "
          "once a second (RFC 6762 11)") {
  street s;
  s.serve();
  net::stack& stranger = s.network.add_host(7, {elsewhere, 24, {}}).net;
  auto asker = std::move(*net::legacy::udp_bind(stranger, 0));
  for (int i = 0; i < 8; ++i) {
    s.network.ex.spawn(send(asker, {{named("box.local"), dns::type_a, dns::class_in}}));
    s.wait(milliseconds(100));
  }
  CHECK_EQ(s.names->stats().queries, 8u);
  CHECK_EQ(s.names->stats().legacy_unicast, 0u);
  CHECK_EQ(s.names->stats().rate_limited, 7u);
  REQUIRE(s.group.answers.size() == 1u);
  CHECK_EQ(s.group.answers[0].header.id, 0u); // as to everybody, not as to the asker
  CHECK_EQ(s.group.answers[0].header.qdcount, 0u);
}

TEST_CASE("mdns: a QU question from a source not on our network is answered to the group "
          "(RFC 6762 11)") {
  street s;
  s.serve();
  net::stack& stranger = s.network.add_host(7, {elsewhere, 24, {}}).net;
  auto far = std::move(*net::legacy::udp_bind(stranger, mdns::port));
  auto close = std::move(*net::legacy::udp_bind(s.network.add_host(8).net, mdns::port));
  const dns::reader::question ask{named("box.local"), dns::type_a,
                                  dns::class_in | mdns::unicast_response};
  // On our network it gets its unicast answer, for the group has heard the record lately.
  s.network.ex.spawn(send(close, {ask}));
  s.wait(milliseconds(500));
  CHECK_EQ(s.names->stats().answered_unicast, 1u);
  CHECK(s.group.answers.empty());
  s.network.ex.spawn(send(far, {ask}));
  s.wait(milliseconds(500));
  CHECK_EQ(s.names->stats().answered_unicast, 1u);
  CHECK_EQ(s.group.answers.size(), 1u);
}

TEST_CASE("mdns: with the address gone before the stop, no goodbye goes from 0.0.0.0") {
  street s;
  s.serve();
  s.machine.configure({});
  s.stop.request_cancel(); // before the responder has read that the address is gone
  s.wait(milliseconds(100));
  CHECK(s.group.answers.empty());
  CHECK_EQ(s.names->stats().goodbyes, 0u);
  CHECK_EQ(s.names->stats().send_failures, 0u);
}

TEST_CASE("mdns: an address that goes is no reason for a goodbye from 0.0.0.0, and the name is "
          "probed for and announced from the next one") {
  street s;
  s.serve();
  const auto probes = s.names->stats().probes;
  s.machine.configure({});
  s.names->address_changed();
  s.wait(seconds(2));
  CHECK(s.names->current() == mdns::state::waiting_address);
  CHECK(s.group.answers.empty());
  CHECK_EQ(s.names->stats().goodbyes, 0u);
  s.machine.configure({addr(4), 24, {}});
  s.names->address_changed();
  s.wait(seconds(5));
  CHECK(s.names->current() == mdns::state::serving);
  CHECK_EQ(s.names->stats().probes, probes + 3);
  REQUIRE(s.group.answers.size() == 2u); // the announcements
  CHECK(s.group.answers[0].from == addr(4));
  // With an address to say it from, the stop says goodbye.
  s.stop.request_cancel();
  s.wait(milliseconds(100));
  REQUIRE(s.group.answers.size() == 3u);
  CHECK(s.group.answers[2].withdraws);
  CHECK(s.group.answers[2].from == addr(4));
}
