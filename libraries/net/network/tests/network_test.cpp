// net::run, and net::connect with names that the test makes up, on this system's network. All
// of it stays on the loopback interface.
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::testing::made_up_names;

namespace {

constexpr io::ipv6_address loopback6 = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
constexpr io::ipv6_address loopback4 =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

task<bool> connect_to(net::system_network& net, made_up_names::entry known, std::uint16_t port,
                      bool stop_at_once) {
  made_up_names names(net.loop(), {known});
  if (!stop_at_once) {
    auto stream = co_await net::connect(net, names, "lab.example", port);
    stream.close();
    co_return true;
  }
  io::cancel_source stop;
  const exec::executor::deadline soon(net.loop(), stop, net.loop().now() + time::milliseconds(5));
  const auto made = co_await net::connect(net, names, "lab.example", port, stop.token());
  co_return made.has_value();
}

// How connecting to lab.example ends: "connected", "stopped", or what it threw. Somebody
// listens there, unless nobody does.
std::string connecting(const made_up_names::entry& known, bool listens = true, bool stops = false) {
  net::system_network net;
  const bool elsewhere = known.address == io::ipv6_address{};
  auto door = net.listen({elsewhere ? loopback6 : known.address, 0});
  const std::uint16_t port = door.local_endpoint().port();
  if (!listens)
    door.close();
  try {
    return net::run(net, [&](auto& on) { return connect_to(on, known, port, stops); }) ? "connected"
                                                                                       : "stopped";
  } catch (const vtr::failure& e) {
    return std::string(io::testing::name_of(io::testing::kind_of(e))) + ": " + e.what();
  }
}

task<int> three(net::system_network& /*net*/) { co_return 3; }
task<void> refuses(net::system_network& /*net*/) {
  raise<state_conflict>(errc::exists);
  co_return;
}
task<void> sleeps(net::system_network& net, time::duration how_long, bool* ended) {
  (void)co_await net.loop().sleep_for(how_long);
  *ended = true;
}
// Starts a task that goes on when this one has ended.
task<void> leaves(net::system_network& net, time::duration how_long, bool* ended, bool throws) {
  net.loop().spawn(sleeps(net, how_long, ended));
  if (throws)
    raise<io_failure>();
  co_return;
}

} // namespace

TEST_CASE("network: run gives what the program returned") {
  net::system_network net;
  CHECK(net::run(net, three) == 3);
  CHECK(net::run(net, [](auto& on) { return three(on); }) == 3); // the same network again
  CHECK(net::run(three) == 3);
}

TEST_CASE("network: what needs its network is told from what may leave the program") {
  using net_type = net::system_network;
  using stream = net_type::stream_type;
  CHECK(net::needs_network<net_type, net_type>);
  CHECK(net::needs_network<stream, net_type>);
  CHECK(net::needs_network<net_type::listener_type, net_type>);
  CHECK(net::needs_network<net_type::socket_type, net_type>);
  CHECK(net::needs_network<net_type::resolver_type, net_type>);
  CHECK(net::needs_network<net_type*, net_type>);
  CHECK(net::needs_network<const net_type&, net_type>);
  CHECK(net::needs_network<std::array<stream, 2>, net_type>);
  CHECK(net::needs_network<std::vector<std::optional<stream>>, net_type>);
  CHECK(net::needs_network<std::pair<int, std::unique_ptr<stream>>, net_type>);
  CHECK(!net::needs_network<void, net_type>);
  CHECK(!net::needs_network<std::string, net_type>);
  CHECK(!net::needs_network<std::vector<std::optional<int>>, net_type>);
  // What it cannot see, as its comment says.
  struct holder {
    stream inside;
  };
  CHECK(!net::needs_network<holder, net_type>);
  CHECK(!net::needs_network<std::function<void()>, net_type>);
}

TEST_CASE("network: run throws what the program threw") {
  const auto caught = io::testing::caught_from([] { net::run(refuses); });
  CHECK(caught.kind == io::testing::thrown::state_conflict);
  CHECK(caught.code == errc::exists);
}

TEST_CASE("network: run waits for what the program left, also after a throw") {
  constexpr time::duration a_moment = time::milliseconds(20);
  bool ended = false;
  net::run([&](auto& net) { return leaves(net, a_moment, &ended, false); });
  CHECK(ended);
  ended = false;
  const auto caught = io::testing::caught_from(
      [&] { net::run([&](auto& net) { return leaves(net, a_moment, &ended, true); }); });
  CHECK(caught.kind == io::testing::thrown::io_failure);
  CHECK(ended);
}

TEST_CASE("network: a program that threw beside a service without an end panics in a second") {
  const auto start = std::chrono::steady_clock::now();
  bool ended = false;
  const auto [panicked, text] = testing::panics_with(
      [&] { net::run([&](auto& net) { return leaves(net, time::seconds(50), &ended, true); }); });
  CHECK(panicked && text.contains("threw while a task that it had spawned still ran"));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
}

TEST_CASE("network: connect finds a name's address of either family") {
  CHECK_EQ(connecting({"lab.example", loopback6}), "connected");
  CHECK_EQ(connecting({"lab.example", loopback4}), "connected");
}

TEST_CASE("network: connect says which step failed") {
  using dns::status;
  CHECK_EQ(connecting({"other.example", loopback6}), "connection_failure: there is no such name");
  CHECK_EQ(connecting({"lab.example", {}, status::timed_out}),
           "connection_failure: no name server answered");
  CHECK_EQ(connecting({"lab.example", {}, status::server_failure}),
           "connection_failure: the name servers could not say, or none is set");
  CHECK_EQ(connecting({"lab.example", {}, status::no_resources}),
           "out_of_space: this machine has no socket or memory left for a connection");
  CHECK_EQ(connecting({"lab.example", loopback6}, false),
           "connection_failure: nobody answers there");
}

TEST_CASE("network: a connect that is stopped in its lookup gives nothing") {
  CHECK_EQ(connecting({"lab.example", loopback6, dns::status::ok, true}, true, true), "stopped");
}
