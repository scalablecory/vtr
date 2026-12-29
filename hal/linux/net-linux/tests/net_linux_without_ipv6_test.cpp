// A machine without IPv6, of either kind (poor_system.hpp): a program that names no IPv6 address
// notices nothing, and one that does is told at once what is missing.
#include "poor_system.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/system_network_checks.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::loopback4;
using net_linux_test::said_in_child;

namespace {

using lacking = bool (*)(); // makes this process a machine without IPv6
constexpr lacking kinds[] = {&net_linux_test::no_ipv6_sockets, &net_linux_test::ipv6_switched_off};

// What `call` says on a machine of the kind, which has to be possible here.
template <class F>
std::string said_without_ipv6(lacking make, F call) {
  if (!testing::holds_in_child([make] { return make(); }))
    SKIP("this system gives no network namespace, or no filter of system calls");
  return said_in_child([make, call] {
    if (make())
      call();
  });
}

constexpr auto lab6 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);

// What `call` throws.
template <class F>
void say_failure(const char* before, F call) {
  std::fputs(before, stderr);
  try {
    call();
    std::fputs("nothing", stderr);
  } catch (const vtr::failure& e) {
    std::fprintf(stderr, "%s: %s", io::testing::name_of(io::testing::kind_of(e)), e.what());
  }
}

void run_suite() {
  std::fputs(net::testing::passes_suite<net::system_network>(loopback4) ? "the suite passes"
                                                                        : "the suite fails",
             stderr);
}

vtr::lease four_bytes(std::array<std::byte, 4>& of) {
  vtr::lease out = vtr::lease::borrow(of);
  out.commit(of.size());
  return out;
}
task<void> connects(net::system_network& net, io::ipv6_address to) {
  (void)co_await net.connect({to, 9});
}
task<void> sends(net::system_network& net, io::ipv6_address to) {
  auto from = net.bind({io::ipv6_address::any(), 0});
  std::array<std::byte, 4> few{};
  (void)co_await from.send_to(four_bytes(few), {to, 9});
}
task<void> sends_closed(net::system_network& net) {
  auto from = net.bind({io::ipv6_address::any(), 0});
  from.close();
  std::array<std::byte, 4> few{};
  (void)co_await from.send_to(four_bytes(few), {lab6, 9});
}
void asks_for_ipv6() {
  say_failure("connect: ", [] { net::run([](auto& net) { return connects(net, lab6); }); });
  say_failure("; send: ", [] { net::run([](auto& net) { return sends(net, lab6); }); });
  net::system_network net;
  say_failure("; listen: ", [&] { (void)net.listen({io::ipv6_address::loopback(), 0}); });
  say_failure("; bind: ", [&] { (void)net.bind({io::ipv6_address::loopback(), 0}); });
}

// Listens and binds at every address, `::`, and says how what comes from 127.0.0.1 looks.
void say_endpoint(const char* what, const io::ipv6_endpoint& at, std::uint16_t port) {
  std::array<char, 64> text{};
  text[io::format(at.address(), text.data())] = 0;
  std::fprintf(stderr, "%s %s %s; ", what, text.data(),
               at.port() == port ? "same port" : "another port");
}
task<void> says_endpoints(net::system_network& net) {
  auto door = net.listen({io::ipv6_address::any(), 0});
  const std::uint16_t open = door.local_endpoint().port();
  say_endpoint("door", door.local_endpoint(), open);
  auto from = co_await net.connect({loopback4, open});
  auto to = co_await door.accept();
  if (!from || !to)
    co_return;
  const std::uint16_t caller = from->local_endpoint().port();
  say_endpoint("its peer", from->peer_endpoint(), open);
  say_endpoint("caller", from->local_endpoint(), caller);
  say_endpoint("seen as", to->peer_endpoint(), caller);
  say_endpoint("at", to->local_endpoint(), open);

  auto box = net.bind({io::ipv6_address::any(), 0});
  auto sender = net.bind({loopback4, 0});
  say_endpoint("box", box.local_endpoint(), box.local_endpoint().port());
  std::array<std::byte, 4> few{};
  (void)co_await sender.send_to(four_bytes(few), {loopback4, box.local_endpoint().port()});
  std::array<std::byte, 3> room{}; // for less than what comes
  const auto got = co_await box.receive_from(vtr::lease::borrow(room));
  if (!got.status)
    co_return;
  say_endpoint("from", got.status->source, sender.local_endpoint().port());
  say_endpoint("to", {got.status->destination, 1}, 1);
  std::fprintf(stderr, "%u bytes%s", got.buffer.size(), got.status->truncated ? ", cut" : "");

  (void)co_await sender.send_to(four_bytes(few), {loopback4, box.local_endpoint().port()});
  std::array<io::waiting_datagram<io::ipv6_endpoint>, 1> waits{{{.room = room}}};
  if (box.receive_waiting(waits) != 1)
    co_return;
  say_endpoint("; at once from", waits[0].source, sender.local_endpoint().port());
  std::fprintf(stderr, "%zu bytes%s", waits[0].size, waits[0].truncated ? ", cut" : "");
}
void say_endpoints() {
  net::run([](auto& net) { return says_endpoints(net); });
}

// Whether two networks can take one port, at every address.
void take_a_port_twice() {
  net::system_network net;
  const auto door = net.listen({io::ipv6_address::any(), 0});
  const auto box = net.bind({io::ipv6_address::any(), 0});
  say_failure("listen: ", [&] { (void)net.listen(door.local_endpoint()); });
  say_failure("; bind: ", [&] { (void)net.bind(box.local_endpoint()); });
}

// A server ends its connection first, which the system remembers for a minute, and goes. Another
// takes the port.
task<void> starts_again(net::system_network& net) {
  io::ipv6_endpoint at;
  {
    auto door = net.listen({loopback4, 0});
    at = door.local_endpoint();
    auto from = co_await net.connect(at);
    auto to = co_await door.accept();
    if (!from || !to)
      co_return;
    to->close();
    std::array<std::byte, 4> room{};
    (void)co_await from->read(vtr::lease::borrow(room)); // its end
  }
  const auto door = net.listen(at);
  if (door.local_endpoint() == at)
    std::fputs("it listens again", stderr);
}
void start_again() {
  net::run([](auto& net) { return starts_again(net); });
}

// A program that asks for the time, as one that uses UDP without a thought of the family.
task<void> asks_the_time(net::system_network& net, const char* server) {
  auto silent = net.bind({io::ipv6_address::any(), 0});
  const std::uint16_t port = silent.local_endpoint().port();
  const time::instant begin = net.loop().now();
  try {
    (void)co_await ntp::ask(net, server, {.within = 2_s, .port = port});
  } catch (const vtr::failure& e) {
    std::fprintf(stderr, "%s, %s; ", e.what(),
                 net.loop().now() - begin < 1_s ? "at once" : "after a while");
  }
  std::array<std::byte, 64> room;
  io::cancel_source over;
  const exec::executor::deadline limit(net.loop(), over, net.loop().now() + 50_ms);
  const auto got = co_await silent.receive_from(vtr::lease::borrow(room), over.token());
  std::fputs(got.status ? "it was asked" : "nobody was asked", stderr);
}

} // namespace

TEST_CASE("net linux without IPv6: the contract suite passes over IPv4") {
  for (const lacking each : kinds)
    CHECK_EQ(said_without_ipv6(each, &run_suite), "the suite passes");
}

TEST_CASE("net linux without IPv6: an IPv6 address is told to be what fails") {
  for (const lacking each : kinds)
    CHECK_EQ(said_without_ipv6(each, &asks_for_ipv6),
             "connect: connection_failure: this system has no IPv6, and that address needs it; "
             "send: invalid_argument: this system has no IPv6, and that address needs it; "
             "listen: invalid_argument: this system has no IPv6, and that address needs it; "
             "bind: invalid_argument: this system has no IPv6, and that address needs it");
}

TEST_CASE("net linux without IPv6: every address is `::`, and endpoints are as with IPv6") {
  constexpr const char* same =
      "door :: same port; its peer ::ffff:127.0.0.1 same port; "
      "caller ::ffff:127.0.0.1 same port; seen as ::ffff:127.0.0.1 same port; "
      "at ::ffff:127.0.0.1 same port; box :: same port; from ::ffff:127.0.0.1 same port; "
      "to ::ffff:127.0.0.1 same port; 3 bytes, cut; "
      "at once from ::ffff:127.0.0.1 same port; 3 bytes, cut";
  CHECK_EQ(said_in_child(&say_endpoints), same); // with IPv6
  for (const lacking each : kinds)
    CHECK_EQ(said_without_ipv6(each, &say_endpoints), same);
}

TEST_CASE("net linux without IPv6: a port that is taken is told as with IPv6") {
  const std::string with = said_in_child(&take_a_port_twice);
  CHECK(with.starts_with("listen: state_conflict: "));
  for (const lacking each : kinds)
    CHECK_EQ(said_without_ipv6(each, &take_a_port_twice), with);
}

TEST_CASE("net linux without IPv6: a send from a socket that was closed says that, not why else") {
  constexpr auto send = [] {
    say_failure("", [] { net::run([](auto& net) { return sends_closed(net); }); });
  };
  for (const lacking each : kinds)
    CHECK(said_without_ipv6(each, send).starts_with("state_conflict: "));
}

TEST_CASE("net linux without IPv6: a server that starts again gets its port back") {
  CHECK_EQ(said_in_child(&start_again), "it listens again"); // with IPv6
  for (const lacking each : kinds)
    CHECK_EQ(said_without_ipv6(each, &start_again), "it listens again");
}

TEST_CASE("net linux: with IPv6, an address that is not here is not blamed on it") {
  net::system_network net;
  std::string told;
  try {
    (void)net.bind({lab6, 0});
  } catch (const vtr::invalid_argument& e) {
    told = e.what();
  }
  CHECK_EQ(told, "address unavailable");
}

TEST_CASE("net linux: a system that keeps the families apart is told not to") {
  CHECK_EQ(said_without_ipv6(&net_linux_test::families_apart, &run_suite), "the suite passes");
  CHECK(said_without_ipv6(&net_linux_test::families_apart, &say_endpoints)
            .starts_with("door :: same port; its peer ::ffff:127.0.0.1 same port; "));
}

TEST_CASE("net linux without IPv6: ntp::ask reaches a server on IPv4, and says at once why it "
          "reaches none on IPv6") {
  for (const lacking each : kinds) {
    const auto ask = [&](const char* server) {
      return said_without_ipv6(
          each, [server] { net::run([=](auto& net) { return asks_the_time(net, server); }); });
    };
    CHECK_EQ(ask("127.0.0.1"), "nobody there says the time, after a while; it was asked");
    for (const char* const server : {"2001:db8::1", "::1"})
      CHECK_EQ(ask(server), "it is reached over IPv6 alone, which this machine does not have, "
                            "at once; nobody was asked");
  }
}
