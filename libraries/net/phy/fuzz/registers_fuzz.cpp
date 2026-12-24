// A PHY whose registers say anything: every read on the bus takes its value (or a bus
// failure) from the input, so the drivers see arbitrary identifiers, capabilities,
// advertisements, partner abilities, latched bits and speed selections, in clause 22 and
// clause 45, directly and through the MMD indirect registers. The drivers must not crash,
// and every status they report must be consistent: up with a known speed, or down with
// nothing else set.
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/phy.hpp>

using namespace vtr;

namespace {
struct input_bus {
  const std::uint8_t* p;
  std::size_t n;
  std::expected<std::uint16_t, phy::mdio_error> next() noexcept {
    if (n < 2)
      return std::uint16_t{0xffff};
    const auto v = static_cast<std::uint16_t>(p[0] | (p[1] << 8));
    p += 2;
    n -= 2;
    if (v == 0xdead) // a bus failure, now and then
      return std::unexpected(phy::mdio_error::timeout);
    return v;
  }
  std::expected<std::uint16_t, phy::mdio_error> read(std::uint8_t, std::uint8_t) noexcept {
    return next();
  }
  std::expected<void, phy::mdio_error> write(std::uint8_t, std::uint8_t, std::uint16_t) noexcept {
    return {};
  }
  std::expected<std::uint16_t, phy::mdio_error> read45(std::uint8_t, std::uint8_t,
                                                       std::uint16_t) noexcept {
    return next();
  }
  std::expected<void, phy::mdio_error> write45(std::uint8_t, std::uint8_t, std::uint16_t,
                                               std::uint16_t) noexcept {
    return {};
  }
};
static_assert(phy::mdio_bus<input_bus> && phy::mdio45_bus<input_bus>);

void check(const std::expected<phy::link_status, phy::error>& s) {
  if (!s)
    return;
  if (s->up) {
    const auto m = s->mbps;
    if (m != 10 && m != 100 && m != 1000 && m != 2'500 && m != 5'000 && m != 10'000 &&
        m != 25'000 && m != 40'000 && m != 50'000 && m != 100'000)
      __builtin_trap();
    if ((s->tx_pause || s->rx_pause) && !s->full_duplex)
      __builtin_trap();
  } else if (!(*s == phy::link_status{})) {
    __builtin_trap();
  }
}
void check(const std::expected<std::optional<phy::link_status>, phy::error>& c) {
  if (c && *c)
    check(std::expected<phy::link_status, phy::error>(**c));
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  input_bus bus{data + 1, size - 1};
  const std::uint8_t mode = data[0];
  if (mode & 1) {
    phy::c22_phy p(bus, static_cast<std::uint8_t>(mode >> 3));
    (void)p.identify();
    phy::advertisement a;
    a.half_duplex = mode & 2;
    a.pause = mode & 4;
    (void)p.start_autoneg(a);
    for (int i = 0; i < 8; ++i) {
      check(p.status());
      check(p.link_changed());
    }
    (void)p.force(100, mode & 2);
    (void)p.set_loopback(mode & 4);
    check(p.status());
    phy::link_follower port(p, {.offer = a, .started = (mode & 4) != 0});
    for (int i = 0; i < 8; ++i) {
      const bool before = port.link().up;
      const auto told = port.poll(port.next_deadline());
      check(std::expected<phy::link_status, phy::error>(port.link()));
      if (told ? *told != port.link() : before != port.link().up)
        __builtin_trap(); // a change that it did not tell
      if (port.trouble() == phy::error::absent && port.link().up)
        __builtin_trap();
    }
  } else if (mode & 2) {
    phy::c45_phy p(bus, static_cast<std::uint8_t>(mode >> 3));
    (void)p.identify();
    (void)p.restart_autoneg();
    for (int i = 0; i < 8; ++i) {
      check(p.status());
      check(p.link_changed());
    }
    (void)p.set_loopback(mode & 4);
  } else {
    phy::mmd_over_c22 m(bus);
    phy::c45_phy p(m, static_cast<std::uint8_t>(mode >> 3));
    (void)p.identify();
    for (int i = 0; i < 4; ++i)
      check(p.link_changed());
  }
  return 0;
}
