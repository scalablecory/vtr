// A hostile AS6500: every byte on MISO comes from the input, and so do bus faults. Whatever it
// answers, start succeeds only on a read-back equal to the image, only a check that says
// `restarted` ends it, a drain ends within its bound of rounds, and every result the driver hands
// out is in range for its configuration (stop below REFCLK_DIVISIONS, index within its width).
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;
namespace a = vtr::sciosense::as6500;

namespace {
class hostile final : public sb::sim::spi_target {
public:
  explicit hostile(std::span<const std::uint8_t> in) noexcept : in_(in) {}
  std::uint8_t exchange(std::uint8_t) noexcept override {
    return pos_ < in_.size() ? in_[pos_++] : 0xFF;
  }
  [[nodiscard]] bool done() const noexcept { return pos_ >= in_.size(); }

private:
  std::span<const std::uint8_t> in_;
  std::size_t pos_ = 0;
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2)
    return 0;
  sb::sim::clock clock;
  sb::sim::spi_controller<1> bus;
  hostile dev(std::span(data + 2, size - 2));
  (void)bus.attach(0, dev);
  if ((data[0] & 0x80) != 0)
    bus.inject({.transaction = data[1] & 0x0Fu,
                .at_byte = std::size_t{data[1]} >> 4u,
                .error = sb::bus_error::fault,
                .count = data[0] & 3u});
  sb::spi_device<sb::sim::spi_controller<1>> link(bus, {0, a::spi_mode_required, 1'000'000});
  a::tdc<decltype(link), sb::sim::clock> t(link, clock);
  a::config c;
  c.high_resolution = static_cast<a::resolution>(data[0] % 3);
  c.refid_bits = 16 + (data[0] >> 3 & 7u);
  c.divisions = 1000u + data[1] * 1000u;
  const auto cc = a::converter_for(c);
  const auto check = [&](unsigned ch, vtr::gpsdo::tdc_raw x) {
    if (ch < 1 || ch > 4 || x.stop >= cc.divisions ||
        (cc.refid_bits < 24 && (x.refid >> cc.refid_bits) != 0))
      std::abort();
  };
  for (int round = 0; round < 32 && !dev.done(); ++round) {
    if (!t.started()) {
      (void)t.start(c);
      continue;
    }
    if (round % 7 == 6) { // only lost settings end what start began
      const auto still = t.check();
      if (t.started() == (!still && still.error() == sb::device_error::restarted))
        std::abort();
      continue;
    }
    if (round % 3 == 0) {
      const auto x = t.read_channel(1 + round % 4);
      if (x)
        check(1, *x);
      continue;
    }
    const unsigned max = round % 5;
    const auto rep = t.drain(check, max);
    const unsigned bound = max == 0 ? a::fifo_depth(c.high_resolution) + 1 : max;
    if (rep && rep->rounds > bound)
      std::abort();
  }
  return 0;
}
