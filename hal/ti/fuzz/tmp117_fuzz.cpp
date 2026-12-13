// A hostile TMP117: every byte the driver reads, and whether each address and written byte
// is acknowledged, comes from the input. Whatever it answers, every operation ends within
// its bound of waits, and a temperature the driver returns is plausible (never the reset
// value, never outside -60 to +160 °C).
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/tmp117.hpp>

namespace sb = vtr::serial_bus;
namespace t = vtr::ti::tmp117;

namespace {
class hostile final : public sb::sim::i2c_target {
public:
  explicit hostile(std::span<const std::uint8_t> in) noexcept : in_(in) {}
  bool start(bool) noexcept override { return (next() & 0x0F) != 0; }
  bool write(std::uint8_t) noexcept override { return (next() & 0x1F) != 0; }
  std::uint8_t read() noexcept override { return next(); }
  [[nodiscard]] bool done() const noexcept { return pos_ >= in_.size(); }

private:
  std::uint8_t next() noexcept { return pos_ < in_.size() ? in_[pos_++] : 0; }
  std::span<const std::uint8_t> in_;
  std::size_t pos_ = 0;
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  sb::sim::clock clock;
  sb::sim::i2c_controller<1> bus;
  hostile dev(std::span(data + 1, size - 1));
  (void)bus.attach(0x48, dev);
  sb::i2c_device<sb::sim::i2c_controller<1>> link(bus, 0x48);
  t::sensor<decltype(link), sb::sim::clock> s(link, clock, {.poll_us = 250u + data[0]});
  const t::config c{t::mode::shutdown, static_cast<std::uint8_t>(data[0] & 7),
                    static_cast<t::averaging>(data[0] >> 6), false};
  const std::uint64_t per_op =
      t::conversion_max_us * 64 / 250 + t::eeprom_busy_max_us / 250 + t::reset_us + 8;
  for (int round = 0; round < 64 && !dev.done(); ++round) {
    const std::uint64_t w0 = clock.waits();
    switch (round % 6) {
    case 0:
      (void)s.probe();
      break;
    case 1:
      (void)s.configure(c);
      break;
    case 2: {
      const auto v = s.measure();
      if (v && (v->raw == static_cast<std::int16_t>(t::reset_temperature) ||
                v->raw < t::plausible_min || v->raw > t::plausible_max))
        std::abort();
      break;
    }
    case 3: {
      const auto v = s.read();
      if (v && (v->raw < t::plausible_min || v->raw > t::plausible_max))
        std::abort();
      break;
    }
    case 4:
      (void)s.data_ready();
      break;
    default:
      (void)s.soft_reset();
      break;
    }
    if (clock.waits() - w0 > per_op)
      std::abort();
  }
  return 0;
}
