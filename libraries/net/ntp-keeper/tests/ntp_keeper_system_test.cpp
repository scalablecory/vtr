// ntp::ask on this computer's own network, asking a server that is in the test: both are on the
// loopback interface, and nothing leaves it.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

// Answers each question at `at` with this computer's time and `ahead` seconds more.
task<void> answer_all(net::system_network& net, net::system_network::socket_type& at,
                      std::uint32_t ahead, io::cancel_token stop) {
  while (!stop.requested()) {
    std::array<std::byte, 256> room;
    const auto got = co_await at.receive_from(lease::borrow(room), stop);
    if (!got.status)
      co_return;
    const auto question = ntp::decode(got.buffer.bytes());
    REQUIRE(question.has_value());
    const std::uint64_t ms = net.wall_clock().unix_ms();
    ntp::packet says;
    says.mode = 4;
    says.stratum = 1;
    says.precision = -9; // 2 ms: this one counts milliseconds
    says.origin = question->transmit;
    says.receive =
        says.transmit = {static_cast<std::uint32_t>(ms / 1000 + ntp::unix_epoch + ahead),
                         static_cast<std::uint32_t>(((2 * (ms % 1000) + 1) << 32) / 2000)};
    std::array<std::byte, ntp::packet_size> bytes;
    lease out = lease::borrow(bytes);
    out.commit(static_cast<std::uint32_t>(ntp::encode(says, bytes)));
    (void)co_await at.send_to(std::move(out), got.status->source, stop);
  }
}

using answered = std::optional<ntp::compared_answer>;

task<void> ask_beside(net::system_network& net, net::system_network::socket_type& server,
                      const char* name, exec::open_scope& scope, answered& out) {
  scope.start(answer_all(net, server, 100, scope.token()));
  out = co_await ntp::ask(net, name, {.port = server.local_endpoint().port()});
  scope.cancel();
}
task<void> ask_own(net::system_network& net, io::ipv6_address own, const char* name,
                   answered& out) {
  auto server = net.bind({own, 0});
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return ask_beside(net, server, name, scope, out); });
}

// What `ask` says of a server on `own` that is 100 seconds ahead.
ntp::compared_answer ask_at(const io::ipv6_address& own, const char* name) {
  answered told;
  net::run([&](net::system_network& net) { return ask_own(net, own, name, told); });
  REQUIRE(told.has_value());
  return *told;
}

} // namespace

TEST_CASE("ntp-keeper: this computer's clock against a server on 127.0.0.1") {
  const auto told =
      ask_at(io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1)), "127.0.0.1");
  const double behind = told.offset.behind().seconds();
  CHECK(behind > 99.99 && behind < 100.01);
  CHECK(told.error < 1_s);
  CHECK_EQ(int{told.stratum}, 1);
}

TEST_CASE("ntp-keeper: this computer's clock against a server on ::1") {
  const auto told = ask_at(io::ipv6_address::loopback(), "::1");
  const double behind = told.offset.behind().seconds();
  CHECK(behind > 99.99 && behind < 100.01);
  CHECK(told.server == io::ipv6_address::loopback());
}

TEST_CASE("ntp-keeper: a port of this computer where nobody answers is silence") {
  bool silent = false;
  try {
    net::run([](net::system_network& net) -> task<void> {
      auto closed = net.bind({io::ipv6_address::loopback(), 0});
      const std::uint16_t port = closed.local_endpoint().port(); // it hears, and says nothing
      (void)co_await ntp::ask(net, "::1", {.within = 200_ms, .port = port});
    });
  } catch (const connection_failure& e) {
    silent = e.is(ntp::ask_error::nobody_answers);
  }
  CHECK(silent);
}
