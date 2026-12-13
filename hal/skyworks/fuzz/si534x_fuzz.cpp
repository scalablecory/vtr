// A hostile Si534x: every byte the driver reads, and whether each address and written byte
// is acknowledged, comes from the input. Whatever it answers, bring-up and the DCO end
// within their bounds of waits, a DCO never writes a numerator outside its bound, and a
// numerator write is followed by its update only when the numerator went through whole.
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>

namespace sb = vtr::serial_bus;
namespace s = vtr::skyworks::si534x;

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

// Counts transfers so the numerator/update order can be checked from the driver's side.
struct watch {
  sb::i2c_device<sb::sim::i2c_controller<1>> inner;
  std::uint64_t failed_num_then_update = 0;
  bool last_num_failed = false;
  sb::bus_result<void> write_read(std::span<const std::uint8_t> w,
                                  std::span<std::uint8_t> r) noexcept {
    return inner.write_read(w, r);
  }
  sb::bus_result<void> write(std::span<const std::uint8_t> w) noexcept {
    const bool update = w.size() == 2 &&
                        (w[0] == 0x0C || w[0] == 0x17 || w[0] == 0x22 || w[0] == 0x2D) && w[1] == 1;
    if (update && last_num_failed)
      ++failed_num_then_update;
    const auto x = inner.write(w);
    if (w.size() == 7)
      last_num_failed = !x;
    else if (!update && w.size() != 2)
      last_num_failed = false;
    return x;
  }
  sb::bus_result<void> read(std::span<std::uint8_t> r) noexcept { return inner.read(r); }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  sb::sim::clock clock;
  sb::sim::i2c_controller<1> bus;
  hostile dev(std::span(data + 1, size - 1));
  (void)bus.attach(0x74, dev);
  watch link{{bus, 0x74}};
  const s::timing tm{
      .poll_us = 1000, .ready_max_us = 20'000, .preamble_wait_us = 300'000, .lock_max_us = 50'000};
  s::synth<watch, sb::sim::clock> syn(link, clock, {}, tm);
  const std::array<s::reg_write, 4> list{{{0x0102, 1}, {0x0103, 2}, {0x0208, 3}, {0x0302, 4}}};
  // Waits: the ready polls, the preamble's one, the lock polls.
  const std::uint64_t bound = tm.ready_max_us / 1000 + 2 + 1 + tm.lock_max_us / 1000 + 2;
  const std::uint64_t w0 = clock.waits();
  (void)syn.bring_up(list);
  if (clock.waits() - w0 > bound)
    std::abort();
  const double max = 1e-6 * (1 + (data[0] & 7));
  for (int round = 0; round < 16 && !dev.done(); ++round) {
    auto d = vtr::skyworks::si534x::dco<decltype(syn)>::open(syn, data[0] >> 6, max);
    if (!d)
      continue;
    const double y = ((round * 37) % 21 - 10) * max / 9.0;
    const auto r = d->set_offset(y);
    if (r && !(*r >= -max * 1.0001 && *r <= max * 1.0001))
      std::abort();
    if (d->numerator() == 0 || d->numerator() > s::num_max)
      std::abort();
    (void)syn.read_status();
  }
  if (link.failed_num_then_update != 0)
    std::abort();
  return 0;
}
