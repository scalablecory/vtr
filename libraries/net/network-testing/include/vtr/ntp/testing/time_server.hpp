// A time server on a made_up_network, for the tests of a program that asks for the time:
//
//   net::testing::made_up_network net;                             // 1 July 2026, noon
//   ntp::testing::time_server lab(net, "time.lab.example");        // says what the network's
//   ntp::testing::time_server liar(net, "liar.example",            // clock says, or not
//                                  {.clock = timebase::ahead(1_h)});
//
// A server that is ahead is, for the program, a computer whose clock is behind. The test links
// vtr::network-testing.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <utility>
#include <vtr/net/testing/datagram_server.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/time/time.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::ntp::testing {

// How a server behaves. A test may change it while the network does not run, or from an event.
struct manner {
  timebase::offset clock{};            // against the network's: timebase::ahead(2_s)
  time::duration thinks{};             // before it answers, as its answer says
  time::duration detour{};             // so much longer the next answer is on its way
  unsigned loses = 0;                  // the next so many questions do not arrive
  unsigned times = 1;                  // it says each answer so often; 0: never
  std::function<void(packet&)> edit{}; // what it says instead, at the end
};

// The server. It ends before its network.
class time_server {
public:
  time_server(net::testing::made_up_network& net, std::string_view host, manner behaves = {},
              std::uint16_t at = ntp::port)
      : how(std::move(behaves)), net_(&net),
        port_(net, host, at, [this](auto& port, const auto& got) { answer(port, got); }) {}

  // The questions that arrived, lost ones too.
  [[nodiscard]] unsigned asked() const noexcept { return asked_; }

  manner how;

private:
  void answer(net::testing::datagram_server& port, const net::testing::heard_datagram& got) {
    ++asked_;
    const auto question = decode(got.bytes);
    if (!question || question->mode != static_cast<std::uint8_t>(mode::client))
      return;
    if (how.loses != 0) {
      --how.loses;
      return;
    }
    packet says;
    says.version = question->version;
    says.mode = static_cast<std::uint8_t>(mode::server);
    says.stratum = 2;
    says.precision = -20;
    says.root_delay = to_short(timebase::duration::nanoseconds(2'000'000));
    says.root_dispersion = to_short(timebase::duration::nanoseconds(1'000'000));
    says.reference_id = 0xc0000201; // 192.0.2.1
    says.origin = question->transmit;
    const auto ahead = time::nanoseconds(static_cast<std::int64_t>(how.clock.ahead().ns()));
    says.reference = clock(ahead - time::seconds(60));
    says.receive = clock(ahead);
    says.transmit = clock(ahead + how.thinks);
    if (how.edit)
      how.edit(says);
    std::array<std::byte, packet_size> bytes;
    (void)encode(says, bytes);
    const time::duration late = how.thinks + std::exchange(how.detour, {});
    for (unsigned i = 0; i < how.times; ++i)
      port.says(got, bytes, late);
  }
  // The network's clock counts milliseconds; its loop has the rest.
  [[nodiscard]] timestamp clock(time::duration more) const {
    const std::int64_t ns =
        static_cast<std::int64_t>(net_->wall_clock().unix_ms() % 1000) * 1'000'000 +
        net_->loop().now().ns % 1'000'000 + more.ns;
    const std::int64_t whole = ns >= 0 ? ns / a_second : -((a_second - 1 - ns) / a_second);
    const auto seconds = static_cast<std::int64_t>(net_->wall_clock().unix_ms() / 1000) + whole;
    const auto rest = static_cast<std::uint64_t>(ns - whole * a_second);
    return {static_cast<std::uint32_t>(seconds + unix_epoch),
            static_cast<std::uint32_t>((rest << 32) / a_second)};
  }
  static constexpr std::int64_t a_second = 1'000'000'000;

  net::testing::made_up_network* net_;
  unsigned asked_ = 0;
  net::testing::datagram_server port_;
};

} // namespace vtr::ntp::testing
