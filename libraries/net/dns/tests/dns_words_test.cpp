// A lookup in a line: a name of any kind of text that need not live on, a family, a limit, and
// words for how it ended.
#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::family;
using dns::testing::server_script;
using net::testing::addr;

namespace {

using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;

// Host 2 knows www.test, with an address of each family. Host 1 asks it.
struct lab {
  lab() {
    script.hosts[0] = {
        .name = "www.test", .address = addr(80), .address6 = *io::parse_ipv6("2001:db8::80")};
    sim.ex.spawn(serve(sim.add_host(2).net, script, stop.token()));
    const io::ipv4_endpoint server{addr(2), dns::server_port};
    resolver.set_servers(std::span(&server, 1));
  }
  ~lab() {
    stop.request_cancel();
    (void)sim.run_until([&] { return sim.ex.stats().live_tasks == 0; }, seconds(60));
  }
  static task<void> serve(net::stack& host, server_script& script, io::cancel_token stop) {
    fixed_buffer_pool<2048, 4> buffers;
    auto socket = host.udp_bind(dns::server_port);
    co_await dns::testing::serve(socket, buffers, script, stop);
  }
  static task<void> keep(task<dns::result> lookup, std::optional<dns::result>* out) {
    *out = co_await std::move(lookup);
  }
  dns::result run(task<dns::result> lookup) {
    std::optional<dns::result> out;
    const instant start = sim.ex.now();
    VTR_ASSERT(sim.run(keep(std::move(lookup), &out), seconds(120)));
    took = sim.ex.now() - start;
    return *out;
  }
  static task<dns::result> limited(lab& self, std::string_view host, duration limit,
                                   io::cancel_token stop) {
    co_return co_await self.resolver.resolve(host, family::ipv4, limit, stop);
  }

  net::testing::sim_network sim;
  net::stack& client = sim.add_host(1).net;
  server_script script;
  io::cancel_source stop;
  fixed_buffer_pool<2048, 4> pool;
  net::legacy::udp_socket_source source{net::udp_socket_source{&client}};
  resolver_type resolver{source, sim.ex, pool, dns::config{.seed = random::key{7, 7}}};
  duration took{};
};

} // namespace

TEST_CASE("dns words: a name is copied at the call, so its text may go before the lookup runs") {
  lab t;
  std::string text = "www.test and more";
  auto lookup = t.resolver.resolve(std::string_view(text).substr(0, 8), family::ipv4);
  text.assign(text.size(), 'x');
  const dns::result found = t.run(std::move(lookup));
  CHECK(found.code == dns::status::ok);
  CHECK(found.v4(0) == addr(80));
}

TEST_CASE("dns words: the family chooses the addresses") {
  lab t;
  const dns::result six = t.run(t.resolver.resolve("www.test", family::ipv6));
  CHECK_EQ(six.type, dns::type_aaaa);
  REQUIRE(six.count == 1);
  CHECK_EQ(std::string(io::text(six.v6(0)).c_str()), "2001:db8::80");
  CHECK_EQ(t.run(t.resolver.resolve("www.test", family::ipv4)).type, dns::type_a);
}

TEST_CASE("dns words: a text that no name can be is bad_name, and no server is asked") {
  lab t;
  for (const std::string& name : {std::string(255, 'a'), std::string("www.test\0.evil", 14),
                                  std::string(5000, 'a'), std::string()})
    CHECK(t.run(t.resolver.resolve(name, family::ipv4)).code == dns::status::bad_name);
  CHECK_EQ(t.script.queries, 0u);
}

TEST_CASE("dns words: the longest name that a question can carry is asked for") {
  // 253 characters: three labels of 63, one of 61, and their dots.
  const std::string label(63, 'a');
  const std::string longest = label + "." + label + "." + label + "." + std::string(61, 'b');
  REQUIRE(longest.size() == 253);
  lab t;
  CHECK(t.run(t.resolver.resolve(longest, family::ipv4)).code == dns::status::no_such_name);
  CHECK(t.run(t.resolver.resolve(longest + ".", family::ipv4)).code == dns::status::no_such_name);
  CHECK(t.script.queries != 0u);
  CHECK(t.run(t.resolver.resolve(longest + "b", family::ipv4)).code == dns::status::bad_name);
}

TEST_CASE("dns words: a limit ends a lookup as timed_out, and the program's token as canceled") {
  lab t;
  t.script.mode = server_script::reply::silent;
  CHECK(t.run(lab::limited(t, "www.test", milliseconds(700), {})).code == dns::status::timed_out);
  CHECK_EQ(t.took.ns, milliseconds(700).ns);
  io::cancel_source given_up;
  given_up.request_cancel();
  CHECK(t.run(lab::limited(t, "www.test", seconds(1), given_up.token())).code ==
        dns::status::canceled);
  t.script.mode = server_script::reply::answer;
  CHECK(t.run(lab::limited(t, "www.test", seconds(1), {})).code == dns::status::ok);
}

TEST_CASE("dns words: each way that a lookup or a connect can end has words of its own") {
  std::set<std::string> words;
  for (int code = 0; code <= static_cast<int>(dns::status::local_name); ++code)
    words.insert(dns::describe(static_cast<dns::status>(code)));
  CHECK_EQ(words.size(), 10u);
  words.clear();
  for (int code = 0; code <= static_cast<int>(dns::connect_status::no_resources); ++code)
    words.insert(dns::describe(static_cast<dns::connect_status>(code)));
  CHECK_EQ(words.size(), 7u);
  CHECK_EQ(std::string(dns::describe(dns::status::no_such_name)), "there is no such name");
  CHECK_EQ(std::string(dns::describe(dns::status::local_name)),
           "names under .local are asked for on the local network (mdns), not of a server");
  CHECK_EQ(std::string(dns::describe(dns::connect_status::no_resources)),
           "this machine has no socket or buffer free");
}
