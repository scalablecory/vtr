// mdns_test: a responder with a service, stopped or given another address at every 50 ms of
// its life, alone and beside a host with its name. After a stop a neighbor's cache holds
// nothing of it, and it runs again. Then what others can make it do: a query flood, a rival
// for every name.
#include <vtr/net/testing/sim_network.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sweep_plan;

namespace {

using frame_count = vtr::testing::counting_frames;
using web_responder =
    mdns::responder<net::legacy::udp_socket, exec::executor, mdns::no_observer, frame_count, 1>;

// What a neighbor that hears the group believes (RFC 6762 10): each record of a response,
// until its TTL ends, a goodbye takes it back or a cache-flush replaces it. NSEC is left out:
// it says what a name has not.
struct neighbor_cache {
  struct entry {
    std::string name, data;
    std::uint16_t type;
    io::ipv4_address from;
    instant until;
  };
  std::vector<entry> entries;

  void hear(std::span<const std::byte> message, io::ipv4_address from, instant now) {
    dns::reader r(message);
    const auto h = r.read_header();
    if (!h || !h->is_response())
      return;
    dns::reader::record rr;
    for (unsigned left = h->ancount; left > 0 && r.read_record(rr); --left) {
      if (rr.type == dns::type_nsec)
        continue;
      entry e{.name{reinterpret_cast<const char*>(rr.rname.bytes), rr.rname.size},
              .data{reinterpret_cast<const char*>(rr.rdata.data()), rr.rdata.size()},
              .type = rr.type,
              .from = from,
              .until = now + seconds(rr.ttl)};
      const bool flush = (rr.rclass & 0x8000) != 0;
      std::erase_if(entries, [&](const entry& old) {
        return old.name == e.name && old.type == e.type && (flush || old.data == e.data);
      });
      if (rr.ttl != 0)
        entries.push_back(std::move(e));
    }
  }
  // How many records a host with one of `from` has there at `now`.
  [[nodiscard]] std::size_t of(std::initializer_list<io::ipv4_address> from, instant now) const {
    return static_cast<std::size_t>(std::ranges::count_if(entries, [&](const entry& e) {
      return e.until > now && std::ranges::find(from, e.from) != from.end();
    }));
  }
  [[nodiscard]] bool has_address(io::ipv4_address a, instant now) const {
    std::byte octets[4];
    store_be32(octets, a.value);
    const std::string data(reinterpret_cast<const char*>(octets), sizeof octets);
    return std::ranges::any_of(entries, [&](const entry& e) {
      return e.type == dns::type_a && e.data == data && e.until > now;
    });
  }
};

net::legacy::udp_socket group_socket(net::stack& on) {
  REQUIRE(on.join_group(mdns::group));
  auto s = net::legacy::udp_bind(on, mdns::port);
  REQUIRE(s.has_value());
  return std::move(*s);
}

task<void> listen(net::stack& on, neighbor_cache& cache, io::cancel_token stop) {
  auto socket = group_socket(on);
  fixed_buffer_pool<2048, 4> pool;
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      co_return;
    cache.hear(got.buffer.bytes(), got.status->source.address(), on.now());
  }
}

constexpr mdns::service web[] = {{.instance = "Web", .type = "_http._tcp", .port = 80}};

struct named_host {
  named_host(net::testing::sim_network& n, std::uint8_t number)
      : network(n), stack(n.add_host(number).net), seed(number) {
    REQUIRE(names.set_services(web));
  }
  net::testing::sim_network& network;
  net::stack& stack;
  std::uint64_t seed;
  net::legacy::udp_socket socket = group_socket(stack);
  fixed_buffer_pool<2048, 8> pool;
  frame_count frames;
  web_responder names{socket, network.ex,
                      pool,   &net::interface_address,
                      &stack, {.seed = random::key{0x7e, seed}, .hostname = "box"},
                      {},     frames};
};

// The responder at .2, a neighbor at .4 and, with `rivalry`, a host at .3 with the same
// names, which starts 300 ms later.
struct named_world {
  explicit named_world(bool rivalry) {
    net.seg.config().latency = milliseconds(60); // longer than the sweeps' step
    net.ex.spawn(listen(net.add_host(4).net, cache, stop_others.token()));
    if (rivalry) {
      rival = std::make_unique<named_host>(net, 3);
      net.w.at(net.w.now() + milliseconds(300),
               [this] { net.ex.spawn(rival->names.run(stop_others.token())); });
    }
  }
  named_world(const named_world&) = delete;
  named_world& operator=(const named_world&) = delete;
  ~named_world() {
    stop_others.request_cancel();
    (void)net.run_until([this] { return net.ex.stats().live_tasks == 0; }, seconds(1));
  }
  net::testing::sim_network& network() { return net; }
  task<void> run(io::cancel_token stop) { return host.names.run(stop); }
  void wait(duration span) { net::testing::detail::run_for(net, span); }
  std::size_t peer_timers() const { return rival ? 1 : 0; }
  std::string left() const {
    if (cache.of({addr(2), addr(9)}, net.w.now()) != 0)
      return "a neighbor holds a record";
    if (host.frames.in_use() != 0)
      return "a frame is left";
    return host.pool.available() == 8 ? "" : "a buffer is left";
  }
  std::string works() const {
    if (host.names.current() != mdns::state::serving)
      return "it does not serve";
    const instant now = net.w.now();
    if (!cache.has_address(host.stack.interface().address, now))
      return "a neighbor does not know its address";
    if (rival && std::string(rival->names.hostname()) == host.names.hostname())
      return "two hosts have one name";
    return cache.has_address(addr(2), now) && host.stack.interface().address != addr(2)
               ? "a neighbor holds the address it had"
               : "";
  }

  net::testing::sim_network net{5};
  neighbor_cache cache;
  named_host host{net, 2};
  std::unique_ptr<named_host> rival;
  io::cancel_source stop_others;
};

constexpr sweep_plan plan{.length = seconds(4),
                          .step = milliseconds(50),
                          .bound = milliseconds(1),
                          .settle = seconds(20),
                          .arrival = milliseconds(70)};

} // namespace

TEST_CASE("mdns: a stop at any moment leaves no record at a neighbor, and the responder runs "
          "again") {
  for (const bool rivalry : {false, true}) {
    const auto r = net::testing::sweep_stops(
        [rivalry] { return std::make_unique<named_world>(rivalry); }, plan);
    CHECK_EQ(r.failure, std::string());
  }
}

TEST_CASE("mdns: with another address from any moment on, neighbors know that one alone") {
  for (const bool rivalry : {false, true}) {
    const auto r = net::testing::sweep_events(
        [rivalry] { return std::make_unique<named_world>(rivalry); }, plan,
        [](named_world& world) { world.host.stack.configure({addr(9), 24, {}}); });
    CHECK_EQ(r.failure, std::string());
  }
}

TEST_CASE("mdns: a link that returns at any moment leaves the name known, and once") {
  const auto r =
      net::testing::sweep_events([] { return std::make_unique<named_world>(true); }, plan,
                                 [](named_world& world) { world.host.names.link_changed(true); });
  CHECK_EQ(r.failure, std::string());
}

TEST_CASE("mdns: a responder without a buffer for three seconds from any moment serves after") {
  std::vector<lease> held;
  const auto r = net::testing::sweep_events(
      [] { return std::make_unique<named_world>(false); }, plan,
      [&](named_world& world) {
        held.clear();
        for (lease next = world.host.pool.try_acquire(); !next.empty();
             next = world.host.pool.try_acquire()) {
          held.push_back(std::move(next));
          VTR_ASSERT(held.size() <= 8);
        }
        world.net.w.at(world.net.w.now() + seconds(3), [&held] { held.clear(); });
      });
  CHECK_EQ(r.failure, std::string());
}

namespace {
task<void> run_and_catch(named_world& world, io::cancel_token stop, bool* ended, bool* threw) {
  *ended = *threw = false;
  try {
    // Through a pointer that Clang cannot see through, or it would elide the frame.
    task<void> (web_responder::* volatile run)(io::cancel_token) = &web_responder::run;
    co_await (world.host.names.*run)(stop);
  } catch (const out_of_space&) {
    *threw = true;
  }
  *ended = true;
}
} // namespace

TEST_CASE("mdns: a frame refused, whichever it is, ends the run, and the responder runs again") {
  bool refused = true;
  std::size_t nth = 0;
  for (; refused; ++nth) {
    REQUIRE(nth < 200);
    named_world world(false);
    world.host.frames.refuse_after = nth;
    world.host.frames.refusals = 1;
    io::cancel_source stop;
    bool ended = false, threw = false;
    world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
    world.wait(seconds(5));
    refused = world.host.frames.refused != 0;
    CHECK_EQ(threw, refused);
    CHECK_EQ(ended, refused);
    if (refused) {
      CHECK_EQ(world.host.frames.in_use(), 0u);
      CHECK_EQ(world.host.pool.available(), 8u);
      world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
      world.wait(seconds(5));
      CHECK_EQ(world.works(), std::string());
    }
    stop.request_cancel();
    world.wait(milliseconds(10));
    CHECK(ended);
  }
  CHECK(nth >= 2);
}

namespace {
// Queries for box.local's address from `st`, `pause` apart, to the group.
task<void> ask(exec::executor& ex, net::stack& st, duration pause, unsigned count, bool* ended) {
  auto socket = group_socket(st);
  fixed_buffer_pool<2048, 8> pool;
  dns::name box;
  box.assign("box.local");
  for (unsigned i = 0; i < count; ++i) {
    lease query = pool.try_acquire();
    dns::writer w(query.spare());
    w.write_header({0, 0, 1, 0, 0, 0});
    w.write_question(box, dns::type_a, dns::class_in);
    query.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await socket.send_to(std::move(query), {mdns::group, mdns::port});
    co_await ex.sleep_for(pause);
  }
  *ended = true;
}

// Answers each probe with another address for the name it asks about.
task<void> claim_every_name(net::stack& st, unsigned* claimed, io::cancel_token stop) {
  auto socket = group_socket(st);
  fixed_buffer_pool<2048, 8> pool;
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      co_return;
    dns::reader r(got.buffer.bytes());
    const auto h = r.read_header();
    dns::reader::question q;
    if (!h || h->is_response() || h->nscount == 0 || !r.read_question(q))
      continue;
    lease claim = pool.try_acquire();
    dns::writer w(claim.spare());
    w.write_header({0, dns::flag_qr | dns::flag_aa, 0, 1, 0, 0});
    std::byte octets[4];
    store_be32(octets, addr(200).value);
    w.write_record(q.qname, dns::type_a, dns::class_in, 120, octets);
    claim.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await socket.send_to(std::move(claim), {mdns::group, mdns::port});
    ++*claimed;
  }
}
} // namespace

TEST_CASE("mdns: a thousand queries a second get one answer a second") {
  named_world world(false);
  io::cancel_source stop;
  bool ended = false, threw = false, asked = false;
  world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
  world.wait(seconds(5));
  const auto before = world.host.names.stats().answered_multicast;
  world.net.ex.spawn(ask(world.net.ex, world.net.add_host(5).net, milliseconds(1), 10'000, &asked));
  world.wait(seconds(12));
  REQUIRE(asked);
  const auto answers = world.host.names.stats().answered_multicast - before;
  CHECK(answers >= 9u);
  CHECK(answers <= 11u);
  CHECK_EQ(world.works(), std::string());
  stop.request_cancel();
  world.wait(milliseconds(70)); // the link's latency
  CHECK_EQ(world.left(), std::string());
}

TEST_CASE("mdns: a rival for every name is met with at most a name a second (RFC 6762 8.1)") {
  named_world world(false);
  unsigned claimed = 0;
  io::cancel_source stop;
  bool ended = false, threw = false;
  world.net.ex.spawn(claim_every_name(world.net.add_host(6).net, &claimed, stop.token()));
  world.net.ex.spawn(run_and_catch(world, stop.token(), &ended, &threw));
  world.wait(seconds(600));
  CHECK(world.host.names.current() == mdns::state::probing);
  CHECK(claimed >= 100u);
  CHECK(world.host.names.stats().probes <= 601u);
  CHECK_EQ(world.host.names.stats().announcements, 0u);
  CHECK(mdns::valid_hostname(world.host.names.hostname()));
  stop.request_cancel();
  world.wait(milliseconds(10));
  CHECK(ended);
}
