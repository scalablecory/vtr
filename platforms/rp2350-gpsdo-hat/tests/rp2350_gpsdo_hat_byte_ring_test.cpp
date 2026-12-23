// The board's byte ring and the pump into a transmit FIFO (byte_ring.hpp), against a FIFO
// of the PL022's depth that drains a few bytes between two services, as the Pi's clock
// does.
#include <cstddef>
#include <cstdint>
#include <vector>

#include <vtr/gpsdo_hat/byte_ring.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
struct fifo {
  static constexpr std::size_t depth = 8; // the PL022's transmit FIFO
  std::vector<std::uint8_t> waiting, sent;
  unsigned refused = 0;

  bool put(std::uint8_t byte) noexcept {
    if (waiting.size() == depth) {
      ++refused;
      return false;
    }
    waiting.push_back(byte);
    return true;
  }
  void clock_out(std::size_t count) {
    while (count-- > 0 && !waiting.empty()) {
      sent.push_back(waiting.front());
      waiting.erase(waiting.begin());
    }
  }
};
} // namespace

TEST_CASE("gpsdo hat: frames reach the Pi in order through a full transmit FIFO") {
  gpsdo_hat::byte_ring<64> ring;
  fifo spi;
  std::vector<std::uint8_t> frame;
  for (std::uint8_t i = 0; i < 60; ++i) {
    frame.push_back(i);
    ring.put(i);
  }
  int services = 0;
  while (!gpsdo_hat::send_waiting(ring, spi) && ++services < 100)
    spi.clock_out(1 + static_cast<std::size_t>(services) % 3); // it is full again each time
  CHECK(spi.refused > 10);
  CHECK_EQ(ring.size(), 0u);
  spi.clock_out(fifo::depth);
  CHECK(spi.sent == frame);
  CHECK_EQ(ring.lost(), 0u);
}

TEST_CASE("gpsdo hat: the pump says whether bytes still wait") {
  gpsdo_hat::byte_ring<16> ring;
  fifo spi;
  CHECK(gpsdo_hat::send_waiting(ring, spi)); // nothing to send
  for (std::uint8_t i = 0; i < 9; ++i)
    ring.put(i);
  CHECK(!gpsdo_hat::send_waiting(ring, spi)); // the ninth: ATTN stays up for it
  CHECK_EQ(ring.size(), 1u);
  spi.clock_out(1);
  CHECK(gpsdo_hat::send_waiting(ring, spi));
}
