// Tests a program that speaks to a lamp over TLS, without the lamp: a server on this machine
// has a certificate for `server.test`, and the clock stands where the case wants it.
#include <array>
#include <print>
#include <string>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: app
// The program's own: the first word that a lamp says, "on" or "off".
task<std::string> lamp_state(auto& net, auto& names, std::string_view host, std::uint16_t port,
                             tls::trust authorities, tls::time_source clock) {
  static constexpr std::string_view spoken[] = {"lamp/2", "lamp/1"};
  auto lamp = co_await tls::connect(
      net, names, host, port,
      {.within = 2_s, .authorities = authorities, .clock = clock, .alpn = spoken});
  std::array<char, 16> word;
  const auto got = co_await lamp.read(lease::borrow(std::as_writable_bytes(std::span(word))));
  std::string said(lamp.alpn());
  said.append(": ").append(word.data(), *got.status);
  co_await lamp.finish();
  co_return said;
}
// guide: end

// guide: lamp
task<void> be_a_lamp(auto& net, auto& door, const tls::testing::test_credentials& ours) {
  static constexpr std::string_view old[] = {"lamp/1"};
  auto caller = co_await door.accept();
  tls::testing::secure_peer lamp(net, std::move(*caller), ours.who(old));
  if (const bool trusted = co_await lamp.greet(); trusted) {
    co_await lamp.say("on");
    co_await lamp.finish();
  }
  co_await lamp.quiet();
}

task<std::string> state_on(auto& net, std::string_view host, std::uint64_t later_ms) {
  constexpr auto here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  tls::testing::test_credentials ours;
  ours.clock.ms += later_ms;
  auto door = net.listen({here, 0});
  task<void> lamp = be_a_lamp(net, door, ours);
  net::testing::made_up_names names(net.loop(), {{"server.test", here}, {"other.test", here}});
  net.loop().spawn(std::move(lamp));
  std::string said;
  try {
    said = co_await lamp_state(net, names, host, door.local_endpoint().port(), ours.authorities(),
                               ours.clock);
  } catch (const failure& e) {
    said = e.what();
  }
  co_await net.loop().sleep_for(50_ms); // the lamp still uses all of this
  co_return said;
}
// guide: end

int main() try {
  // guide: cases
  const auto state = [](std::string_view host, std::uint64_t later_ms) {
    return net::run([&](auto& net) { return state_on(net, host, later_ms); });
  };
  std::println("today:       {}", state("server.test", 0));
  std::println("in a year:   {}", state("server.test", 365 * 86'400'000ULL));
  std::println("another one: {}", state("other.test", 0));
  // guide: end
} catch (const failure& e) {
  std::println("{}", e.what());
  return 1;
}
