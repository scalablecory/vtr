// run() of one responder again after it has ended: by a stop while it serves, probes or has
// an answer planned, and by an exception from the socket. Built into mdns_test. Over the
// native stack on a simulated segment; the exception over a socket that always fails.
#include <vtr/net/testing/sim_network.hpp>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::sim_network;

namespace {
struct state_log {
  std::vector<mdns::state>* seen;
  void state_changed(mdns::state s, const char*) noexcept { seen->push_back(s); }
};
using logged_responder = mdns::responder<net::legacy::udp_socket, exec::executor, state_log>;

task<void> run_once(logged_responder& r, io::cancel_token stop) { co_await r.run(stop); }

// A host with a responder that is run and stopped by hand.
struct rerun_host {
  rerun_host(sim_network& on, std::uint8_t number) : network(on), stack(on.add_host(number).net) {
    REQUIRE(stack.join_group(mdns::group));
    auto s = net::legacy::udp_bind(stack, mdns::port);
    REQUIRE(s.has_value());
    sock = std::move(*s);
    names.emplace(sock, network.ex, pool, &net::interface_address, &stack,
                  mdns::config{.seed = random::key{0x7e, number}, .hostname = "box"},
                  state_log{&seen});
  }
  void start() {
    stop.emplace();
    network.ex.spawn(run_once(*names, stop->token()));
  }
  void end() {
    stop->request_cancel();
    wait(milliseconds(10));
  }
  void wait(duration d) {
    const instant until = network.w.now() + d;
    network.w.at(until, [] {}); // or the clock would jump on to the next event
    (void)network.run_until([&] { return network.w.now() >= until; }, d + seconds(1));
  }

  sim_network& network;
  net::stack& stack;
  net::legacy::udp_socket sock;
  fixed_buffer_pool<2048, 16> pool;
  std::vector<mdns::state> seen;
  std::optional<logged_responder> names;
  std::optional<io::cancel_source> stop;
};

// A query for box.local with TC set: more known answers follow, so the answer waits 400 ms.
task<void> truncated_query(sim_network& n, net::stack& from, bool* sent) {
  fixed_buffer_pool<2048, 1> pool;
  auto sock = net::legacy::udp_bind(from, mdns::port);
  dns::name box;
  box.assign("box.local");
  vtr::lease query = pool.try_acquire();
  dns::writer w(query.spare());
  w.write_header({0, 0x0200, 1, 0, 0, 0}); // TC (RFC 1035 4.1.1)
  w.write_question(box, dns::type_a, dns::class_in);
  query.commit(static_cast<std::uint32_t>(w.size()));
  (void)co_await sock->send_to(std::move(query), {mdns::group, mdns::port});
  co_await n.ex.sleep_for(milliseconds(5));
  *sent = true;
}

// A failing socket without the set_ttl of failing_datagram_socket, which would end the run before
// the first receive.
struct broken_socket : private io::testing::failing_datagram_socket {
  using failing_datagram_socket::endpoint_type;
  using failing_datagram_socket::local_endpoint;
  using failing_datagram_socket::receive_from;
  using failing_datagram_socket::receives;
  using failing_datagram_socket::send_to;
};
// Frames straight from operator new, so that AddressSanitizer sees a use of one that is gone.
using heap_frames = alloc::from_std<std::allocator<std::byte>>;
using broken_responder =
    mdns::responder<broken_socket, exec::executor, mdns::no_observer, heap_frames, 1>;
// A socket whose set_ttl fails: by an exception, or in the old form by a value. It counts what
// is asked of it after that.
struct no_ttl_socket : io::testing::failing_datagram_socket {
  void set_ttl(std::uint8_t ttl) {
    asked = ttl;
    failing_datagram_socket::set_ttl(ttl);
  }
  unsigned asked = 0;
};
using old_no_ttl_socket = io::legacy_datagram_socket<no_ttl_socket>;

template <class Responder>
task<void> run_broken(Responder& r, io::cancel_token stop, int* thrown) {
  try {
    co_await r.run(stop);
  } catch (const io_failure&) {
    ++*thrown;
  }
}
} // namespace

TEST_CASE("mdns: run() again with the address unchanged probes, announces and says goodbye "
          "as the first run does") {
  sim_network n(1);
  rerun_host h(n, 2);
  for (std::uint64_t round = 1; round <= 3; ++round) {
    h.seen.clear();
    h.start();
    h.wait(seconds(5));
    CHECK(h.names->current() == mdns::state::serving);
    CHECK_EQ(h.names->stats().probes, 3 * round);
    CHECK_EQ(h.names->stats().announcements, 2 * round);
    h.end();
    CHECK_EQ(h.names->stats().goodbyes, round);
  }
  CHECK_EQ(h.names->stats().reprobes, 0u);
  CHECK(h.seen == std::vector{mdns::state::waiting_address, mdns::state::probing,
                              mdns::state::announcing, mdns::state::serving});
}

TEST_CASE("mdns: a name taken between two runs is not claimed by the second") {
  sim_network n(1);
  rerun_host first(n, 2), other(n, 3);
  first.start();
  first.wait(seconds(5));
  first.end();
  other.start();
  other.wait(seconds(5));
  first.start();
  first.wait(seconds(10));
  CHECK_EQ(std::string(other.names->hostname()), std::string("box"));
  CHECK_EQ(std::string(first.names->hostname()), std::string("box-2"));
  CHECK(first.names->current() == mdns::state::serving);
  first.end();
  other.end();
}

TEST_CASE("mdns: a run stopped while it probes leaves no probe to the next") {
  sim_network n(1);
  rerun_host h(n, 2);
  h.start();
  REQUIRE(n.run_until([&] { return h.names->stats().probes == 2; }, seconds(5)));
  h.end();
  h.start();
  h.wait(seconds(5));
  CHECK_EQ(h.names->stats().probes, 2u + 3u);
  CHECK(h.names->current() == mdns::state::serving);
  h.end();
}

TEST_CASE("mdns: a run without an address after one that served waits, and sends nothing the "
          "first had planned") {
  sim_network n(1);
  rerun_host h(n, 2);
  net::stack& querier = n.add_host(3).net;
  h.start();
  h.wait(seconds(5));
  bool sent = false;
  n.ex.spawn(truncated_query(n, querier, &sent));
  REQUIRE(n.run_until([&] { return sent; }, seconds(1)));
  CHECK_EQ(h.names->stats().deferred, 1u);
  h.end();
  h.stack.configure({});
  h.start();
  h.wait(seconds(5));
  CHECK(h.names->current() == mdns::state::waiting_address);
  CHECK_EQ(h.names->stats().probes, 3u);
  CHECK_EQ(h.names->stats().answered_multicast, 0u);
  CHECK_EQ(h.names->stats().send_failures, 0u);
  h.end();
  CHECK_EQ(h.names->stats().goodbyes, 1u);
}

TEST_CASE("mdns: after an exception from the socket the responder can be told of an address, "
          "given services and run again") {
  sim_network n(1);
  net::stack& stack = n.add_host(2).net;
  broken_socket sock;
  fixed_buffer_pool<2048, 4> pool;
  const mdns::service web[] = {{.instance = "Web", .type = "_http._tcp", .port = 80}};
  heap_frames frames;
  broken_responder r(sock, n.ex, pool, &net::interface_address, &stack,
                     {.seed = random::key{1, 2}, .hostname = "box"}, {}, frames);
  io::cancel_source stop;
  int thrown = 0;
  for (int round = 1; round <= 2; ++round) {
    CHECK(r.set_services(web));
    n.ex.spawn(run_broken(r, stop.token(), &thrown));
    REQUIRE(n.run_until([&] { return thrown == round; }, seconds(5)));
    r.address_changed(); // the wait it would end is gone
  }
  CHECK_EQ(sock.receives, 2u);
  CHECK_EQ(pool.available(), 4u);
}

namespace {
// A responder is made over a socket that refuses its TTL, and run() throws, each time.
template <class Socket>
void check_refused_ttl(Socket& sock, const no_ttl_socket& below) {
  sim_network n(1);
  net::stack& stack = n.add_host(2).net;
  fixed_buffer_pool<2048, 4> pool;
  mdns::responder names(sock, n.ex, pool, &net::interface_address, &stack,
                        {.seed = random::key{1, 2}, .hostname = "box"});
  CHECK_EQ(below.asked, 0u);
  io::cancel_source stop;
  int thrown = 0;
  for (int round = 1; round <= 2; ++round) {
    n.ex.spawn(run_broken(names, stop.token(), &thrown));
    REQUIRE(n.run_until([&] { return n.ex.stats().live_tasks == 0; }, seconds(5)));
    CHECK_EQ(thrown, round);
  }
  CHECK_EQ(below.asked, 255u);
  CHECK_EQ(below.receives + below.sends, 0u);
  CHECK_EQ(pool.available(), 4u);
}
} // namespace

TEST_CASE("mdns: a socket that refuses the TTL of 255 ends run() by an exception, not the "
          "program from the constructor") {
  no_ttl_socket sock;
  check_refused_ttl(sock, sock);
  old_no_ttl_socket old{no_ttl_socket{}};
  check_refused_ttl(old, old.converted());
}
