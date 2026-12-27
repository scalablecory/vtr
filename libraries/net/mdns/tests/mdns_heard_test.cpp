// An observer of the responder with `heard(message, from)`: a mdns::browse_table that shares
// the responder's socket on port 5353 finds another responder's service, and what the
// responder does not take does not reach it. The native stack on a simulated segment.
#include <vtr/net/testing/sim_network.hpp>

#include <optional>
#include <string>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
namespace browse_test = mdns::testing;

namespace {

struct ear {
  net::testing::sim_network* net;
  mdns::browse_table<>* table;
  int* responses;
  int* queries;
  void state_changed(mdns::state, const char*) noexcept {}
  void heard(std::span<const std::byte> message, io::ipv4_endpoint from) noexcept {
    CHECK(from.address() != addr(1)); // never its own
    dns::reader r(message);
    const auto h = r.read_header();
    ++(h && h->is_response() ? *responses : *queries);
    table->heard(message, io::ipv6_address::mapped(from.address()), net->w.now());
  }
};

using plain_socket = net::legacy::udp_socket;
using hearing_responder = mdns::responder<plain_socket, exec::executor, ear>;
using serving_responder =
    mdns::responder<plain_socket, exec::executor, mdns::no_observer, alloc::default_pool, 1>;

task<void> run(auto& responder, io::cancel_token stop) { co_await responder.run(stop); }
task<void> send(plain_socket& from, std::vector<std::byte> bytes, io::ipv4_endpoint to) {
  fixed_buffer_pool<2048, 1> pool;
  auto buffer = pool.try_acquire();
  std::memcpy(buffer.spare().data(), bytes.data(), bytes.size());
  buffer.commit(static_cast<std::uint32_t>(bytes.size()));
  (void)co_await from.send_to(std::move(buffer), to);
}

// Host 1 listens, "coffee"; host 2 is "printer" with a service; host 3 sends what the test
// says from an ephemeral port.
struct house {
  net::testing::sim_network net;
  fixed_buffer_pool<2048, 16> pool;
  mdns::browse_table<> table{{.seed = {1, 2}, .type = "_ipp._tcp"}, instant{}};
  int responses = 0, queries = 0;
  io::cancel_source stop;
  const mdns::service laser[1] = {{.instance = "Laser", .type = "_ipp._tcp", .port = 631}};
  plain_socket sockets[3];
  std::optional<hearing_responder> coffee;
  std::optional<serving_responder> printer;

  house() {
    for (std::uint8_t i = 0; i < 3; ++i) {
      auto& host = net.add_host(static_cast<std::uint8_t>(i + 1));
      REQUIRE(host.net.join_group(mdns::group));
      auto bound = net::legacy::udp_bind(host.net, i < 2 ? mdns::port : 0);
      REQUIRE(bound.has_value());
      sockets[i] = std::move(*bound);
      const mdns::config c{.seed = {i, 1},
                           .hostname = i == 0 ? "coffee" : "printer",
                           .on_link = &net::interface_on_link};
      auto* const stack = static_cast<net::stack*>(&host.net);
      if (i == 0)
        coffee.emplace(sockets[i], net.ex, pool, &net::interface_address, stack, c,
                       ear{&net, &table, &responses, &queries});
      if (i == 1) {
        printer.emplace(sockets[i], net.ex, pool, &net::interface_address, stack, c);
        REQUIRE(printer->set_services(laser));
      }
    }
    net.ex.spawn(run(*coffee, stop.token()));
  }
  ~house() {
    stop.request_cancel();
    (void)net.run_until([&] { return net.ex.stats().live_tasks == 0; }, seconds(30));
  }
  void advance(duration d) {
    const instant end = net.w.now() + d;
    net.w.at(end, [] {});
    (void)net.run_until([&] { return net.w.now() >= end; }, d + seconds(1));
  }
  void say(browse_test::message m, io::ipv4_endpoint to) {
    const auto view = m.bytes();
    net.ex.spawn(send(sockets[2], {view.begin(), view.end()}, to));
    advance(milliseconds(50));
  }
};

} // namespace

TEST_CASE("mdns-heard: a browse table on the responder's socket learns what other hosts "
          "announce, and nothing of this host") {
  house h;
  h.net.ex.spawn(run(*h.printer, h.stop.token()));
  h.advance(seconds(5));
  const auto news = h.table.take_news(h.net.w.now());
  REQUIRE(news.has_value());
  CHECK_EQ(std::string(news->name), "Laser");
  CHECK_EQ(std::string(news->host), "printer.local");
  CHECK(news->address == addr(2));
  CHECK_EQ(news->port, 631);
  CHECK(h.responses >= 2); // the announcements
  CHECK(h.queries >= 3);   // the probes
}

TEST_CASE("mdns-heard: a response from another port, and a query to this host alone, are not "
          "for the table") {
  house h;
  h.advance(seconds(5));
  h.say(browse_test::message().printer("Laser", "printer.local", addr(3)),
        {mdns::group, mdns::port});
  CHECK_EQ(h.responses, 0);
  CHECK_EQ(h.table.known(), 0u);
  const auto question = [] {
    return browse_test::message(0).question(browse_test::named("_ipp._tcp.local"), dns::type_ptr);
  };
  h.say(question(), {addr(1), mdns::port});
  CHECK_EQ(h.queries, 0);
  h.say(question(), {mdns::group, mdns::port});
  CHECK_EQ(h.queries, 1);
}
