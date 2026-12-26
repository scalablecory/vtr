// net::run, and net::connect with names that the test makes up, on this system's network. All
// of it stays on the loopback interface.
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/net/testing/system_network_checks.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/pool.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/sync/sync.hpp>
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
  const io::ipv6_address at = elsewhere ? loopback6 : known.address;
  auto door = net.listen({at, 0});
  net::testing::connection<net::system_network> held; // the port of `from` has no listener
  net::run(net, [&](auto& on) { return net::testing::connect_to_itself(on, at, &held); });
  const std::uint16_t port = (listens ? door.local_endpoint() : held.from.local_endpoint()).port();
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
using stream_type = net::system_network::stream_type;
// Reads until `stream` or its peer is closed and then sleeps, nobody's task.
task<void> reads_and_sleeps(net::system_network& net, stream_type& stream, bool* ended) {
  std::array<std::byte, 4> room;
  try {
    (void)co_await stream.read(vtr::lease::borrow(room));
  } catch (const state_conflict&) { // closed
    *ended = false;
  }
  stream.close();
  (void)co_await net.loop().sleep_for(time::milliseconds(1));
  *ended = true;
}
task<void> reads_one(stream_type& stream) {
  std::array<std::byte, 1> room;
  (void)co_await stream.read(vtr::lease::borrow(room));
}
task<void> writes_later(net::system_network& net, stream_type& stream) {
  (void)co_await net.loop().sleep_for(time::milliseconds(5));
  std::array<std::byte, 1> sent;
  (void)co_await stream.write(net::testing::network_cases::holding(sent, "x"));
}
// Ends right after it has closed a stream that a coroutine of nobody's reads, or its peer's. Its
// last step is the end of a read, after which the loop does not look for what the close ends.
task<void> leaves_a_reader(net::system_network& net, std::optional<stream_type>* kept, bool peers,
                           bool* ended) {
  net::testing::connection<net::system_network> one, other;
  co_await net::testing::connect_to_itself(net, loopback6, &one);
  co_await net::testing::connect_to_itself(net, loopback6, &other);
  kept->emplace(std::move(one.from));
  start_detached(reads_and_sleeps(net, **kept, ended));
  (void)co_await when_all(reads_one(other.to), writes_later(net, other.from));
  (peers ? one.to : **kept).close();
}
// A server's usual loop, nobody's task.
task<void> receives_for_ever(net::system_network::socket_type& socket) {
  std::array<std::byte, 8> room;
  for (;;)
    (void)co_await socket.receive_from(vtr::lease::borrow(room));
}
struct says_so {
  using lives_on_network = void;
};
// For the types of the libraries' clients and servers, which nobody makes here.
struct sockets {
  using socket_type = io::legacy_datagram_socket<net::system_network::socket_type>;
  static io::result<socket_type> open() { return std::unexpected(io::error::no_descriptors); }
};
struct tai {
  static ntp::instant tai_now() noexcept { return {}; }
  static ntp::server_status status() noexcept { return {}; }
};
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
  CHECK(net::needs_network<std::span<stream>, net_type>);
  CHECK(net::needs_network<std::span<const std::optional<stream>, 2>, net_type>);
  CHECK(net::needs_network<exec::executor*, net_type>);
  CHECK(net::needs_network<std::vector<says_so>, net_type>);
  CHECK(net::needs_network<task<int>, net_type>);
  // Templates over a number, and classes that are none, which say it themselves.
  using timers = exec::executor;
  using socket = net_type::socket_type;
  using full_client = ntp::full_client<socket, timers, tai>;
  CHECK(net::needs_network<std::unique_ptr<timers::deadline>, net_type>);
  CHECK(net::needs_network<std::unique_ptr<exec::task_scope>, net_type>);
  CHECK(net::needs_network<std::unique_ptr<dns::resolver<sockets, timers>>, net_type>);
  CHECK(net::needs_network<std::unique_ptr<mdns::responder<socket, timers>>, net_type>);
  CHECK(net::needs_network<http::pipelined_client<stream, timers, sync::wait_list>*, net_type>);
  CHECK(net::needs_network<full_client*, net_type>);
  CHECK(net::needs_network<ntp::pool<full_client, made_up_names, timers>*, net_type>);
  CHECK(net::needs_network<ntp::server<socket, timers, tai>*, net_type>);
  CHECK(!net::needs_network<std::span<const std::byte>, net_type>);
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

TEST_CASE("network: run waits for what a function started that then threw before its task began") {
  bool ended = false;
  net::system_network own; // outlives the run, so it is not its end that waits
  const auto caught = io::testing::caught_from([&] {
    net::run(own, [&](auto& net) -> task<void> { // no coroutine: it throws from the call
      net.loop().spawn(sleeps(net, time::milliseconds(20), &ended));
      raise<state_conflict>(errc::address_in_use);
    });
  });
  CHECK(caught.kind == io::testing::thrown::state_conflict);
  CHECK(caught.code == errc::address_in_use);
  CHECK(ended);
}

TEST_CASE("network: a network whose loop somebody still waits on after a second panics") {
  const auto start = std::chrono::steady_clock::now();
  CHECK(testing::panics([] {
    bool ended = false;
    net::system_network net;
    start_detached(sleeps(net, time::seconds(6), &ended));
  }));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

TEST_CASE("network: a coroutine that nobody counts ends before the network's loop goes") {
  const auto reader_ends = [](bool peers) {
    return testing::holds_in_child([peers] {
      std::optional<stream_type> kept;
      bool ended = false;
      net::run([&](auto& net) { return leaves_a_reader(net, &kept, peers, &ended); });
      return ended;
    });
  };
  CHECK(reader_ends(false));
  CHECK(reader_ends(true));
}

TEST_CASE("network: a program that threw beside a service without an end panics in a second") {
  const auto start = std::chrono::steady_clock::now();
  bool ended = false;
  const auto [panicked, text] = testing::panics_with(
      [&] { net::run([&](auto& net) { return leaves(net, time::seconds(50), &ended, true); }); });
  CHECK(panicked && text.contains("while a task that it had spawned still ran"));
  CHECK(text.contains(io_failure(errc::io_failure).what()));
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
}

TEST_CASE("network: a coroutine that receives again and again on an open socket is named") {
  const auto start = std::chrono::steady_clock::now();
  const auto [panicked, text] = testing::panics_with([] {
    // A network that waits for it ends this process as one that did not panic.
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::seconds(10));
      std::_Exit(0);
    }).detach();
    std::optional<net::system_network::socket_type> socket;
    net::system_network net;
    socket.emplace(net.bind({loopback6, 0}));
    start_detached(receives_for_ever(*socket));
  });
  CHECK(panicked && text.contains("still open, with an operation under way"));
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
  CHECK_EQ(connecting({"lab.example", {}, status::local_name}),
           "connection_failure: names under .local are found on the local network, by mDNS, which "
           "was not asked");
  CHECK_EQ(connecting({"lab.example", {}, status::no_resources}),
           "out_of_space: this machine has no socket or memory left for a connection");
  CHECK_EQ(connecting({"lab.example", loopback6}, false),
           "connection_failure: nobody answers there");
}

TEST_CASE("network: a connect that is stopped in its lookup gives nothing") {
  CHECK_EQ(connecting({"lab.example", loopback6, dns::status::ok, true}, true, true), "stopped");
}
