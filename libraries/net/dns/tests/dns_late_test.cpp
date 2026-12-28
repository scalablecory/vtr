// A name server that takes its time: an answer that comes after the server was asked again
// counts, and what a second packet to it says. How long a silent one gets. On the native stack
// over a simulated segment, for a resolver of each order (server_order.hpp).
#include <array>
#include <optional>
#include <vector>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::testing::server_script;
using net::testing::addr;
using reply = server_script::reply;

namespace {

using sockets = net::legacy::udp_socket_source;
template <class Order>
using resolver_of =
    dns::resolver<sockets, exec::executor, 8, alloc::default_pool, dns::no_streams, Order>;

// Host 1 asks host 2, which replies to each query `takes` after it came.
template <class Order>
struct slow_lab {
  struct packet {
    std::uint16_t id = 0, port = 0;
    duration at{}; // since the lab began
  };

  explicit slow_lab(duration takes, reply mode = reply::answer) : takes_(takes) {
    script.mode = mode;
    script.hosts[0] = {"www.test", addr(80), 300};
    net::stack& host = sim.add_host(2).net;
    sim.ex.spawn(serve(*this, host));
    const io::ipv4_endpoint server{addr(2), dns::server_port};
    asked.set_servers({&server, 1});
  }
  ~slow_lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  static task<void> serve(slow_lab& self, net::stack& host) {
    auto socket = host.udp_bind(dns::server_port);
    while (!self.stop.requested()) {
      auto query = co_await socket.receive_from(self.pool.try_acquire(), self.stop.token());
      if (!query.status)
        continue;
      const auto from = query.status->source;
      dns::reader in(query.buffer.bytes());
      const auto header = in.read_header();
      dns::reader::question question;
      VTR_ASSERT(header && in.read_question(question));
      self.packets.push_back({header->id, from.port(), self.sim.ex.now() - self.began});
      self.sim.ex.spawn(answer(self, socket, header->id, question, from));
    }
  }
  static task<void> answer(slow_lab& self, net::udp_socket& socket, std::uint16_t id,
                           dns::reader::question question, io::ipv4_endpoint to) {
    if (self.script.mode == reply::silent)
      co_return;
    co_await io::pause_until(self.sim.ex, self.sim.ex.now() + self.takes_, self.stop.token());
    if (self.stop.requested())
      co_return;
    vtr::lease out = self.pool.try_acquire();
    out.commit(static_cast<std::uint32_t>(
        dns::testing::build_reply(self.script, id, question, out.spare())));
    (void)co_await socket.send_to(std::move(out), to);
  }
  static task<void> look(slow_lab& self, std::optional<dns::result>* out) {
    *out = co_await self.asked.resolve("www.test", dns::type_a);
  }
  dns::result resolve() {
    std::optional<dns::result> out;
    VTR_ASSERT(sim.run(look(*this, &out), seconds(60)));
    return *out;
  }
  [[nodiscard]] duration age() { return sim.ex.now() - began; }

  net::testing::sim_network sim;
  net::stack& client = sim.add_host(1).net;
  const instant began = sim.ex.now();
  duration takes_;
  server_script script{};
  std::vector<packet> packets;
  io::cancel_source stop;
  fixed_buffer_pool<2048, 16> pool;
  sockets source{net::udp_socket_source{&client}};
  resolver_of<Order> asked{source, sim.ex, pool, dns::config{.seed = random::key{7, 7}}};
};

// `at` or a little later: the segment and its first address question take some milliseconds.
bool about(duration found, duration at) { return found >= at && found < at + milliseconds(50); }

template <class Order>
void late_answer_counts() {
  slow_lab<Order> t(seconds(3)); // over the first wait, of two seconds
  const auto found = t.resolve();
  CHECK_EQ(found.code, dns::status::ok);
  CHECK(about(t.age(), seconds(3)));
  REQUIRE(t.packets.size() == 2u);
  CHECK_EQ(t.packets[0].id, t.packets[1].id); // the same packet again
  CHECK_EQ(t.packets[0].port, t.packets[1].port);
  // Its time to live runs from the first question: the server may have looked then.
  CHECK(found.expires <= t.began + seconds(300) + milliseconds(50));
  CHECK_EQ(t.asked.stats().ignored, 0u);
}

template <class Order>
void silence_costs_ten_seconds() {
  slow_lab<Order> t({}, reply::silent);
  CHECK_EQ(t.resolve().code, dns::status::timed_out);
  CHECK(about(t.age(), seconds(10)));
  REQUIRE(t.packets.size() == 3u);
  CHECK(about(t.packets[1].at, seconds(2)));
  CHECK(about(t.packets[2].at, seconds(6))); // 4 s, and then 4 more: the wait has a top
}

template <class Order>
void a_reply_ends_the_question() {
  slow_lab<Order> t({}, reply::server_failure);
  CHECK_EQ(t.resolve().code, dns::status::server_failure);
  CHECK_EQ(t.packets.size(), 1u); // it has said so, and would say so again
  t.packets.clear();
  // With a silent one beside it there is a second round, and a third.
  const std::array both{io::ipv4_endpoint{addr(2), dns::server_port},
                        io::ipv4_endpoint{addr(99), dns::server_port}};
  t.asked.set_servers(both);
  CHECK_EQ(t.resolve().code, dns::status::server_failure);
  REQUIRE(t.packets.size() == 3u);
  for (std::size_t i = 1; i < 3; ++i) {
    CHECK(t.packets[i].id != t.packets[i - 1].id);
    CHECK(t.packets[i].port != t.packets[i - 1].port);
  }
}

template <class Order>
void a_flush_before_a_late_answer() {
  slow_lab<Order> t(seconds(3));
  std::optional<dns::result> out;
  t.sim.ex.spawn(slow_lab<Order>::look(t, &out));
  net::testing::detail::run_for(t.sim, milliseconds(1500));
  t.asked.flush();
  REQUIRE(t.sim.run_until([&] { return out.has_value(); }, seconds(5)));
  CHECK_EQ(out->code, dns::status::ok);
  CHECK(!t.resolve().from_cache); // it was asked for before the flush
}

} // namespace

TEST_CASE("dns late: an answer that comes after the server was asked again counts, and lives from "
          "the first question on") {
  late_answer_counts<dns::as_given>();
  late_answer_counts<dns::silent_last>();
}

TEST_CASE("dns late: a lone silent server gets 2 s, 4 s and 4 s") {
  silence_costs_ten_seconds<dns::as_given>();
  silence_costs_ten_seconds<dns::silent_last>();
}

TEST_CASE("dns late: a server that says that it cannot say is asked again only when another was "
          "silent, and then with another ID from another port") {
  a_reply_ends_the_question<dns::as_given>();
  a_reply_ends_the_question<dns::silent_last>();
}

TEST_CASE("dns late: an answer to a question from before a flush is given and not kept") {
  a_flush_before_a_late_answer<dns::as_given>();
  a_flush_before_a_late_answer<dns::silent_last>();
}
