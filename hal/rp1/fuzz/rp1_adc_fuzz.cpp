// RP1's ADC over hostile registers: every BAR read the driver makes (CS at start, FCS, each
// FIFO entry) comes from the input, all ones, reserved bits and a LEVEL past the FIFO's
// depth included. Input: byte 0 picks the input and the capture's length, then one dword per
// read in the order the driver reads (rp1_adc_seeds.py writes seeds in that order).
// Checked: a capture appends no more than its samples, whole samples, after what its lease
// held; a read and a capture each end within their bounds; every poll ends.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/designware/testing/vclock.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/rp1/adc.hpp>
#include <vtr/rp1/rp1.hpp>

namespace {

// The input, a dword at a time (zeros once it runs out).
struct source {
  std::span<const std::uint8_t> in;
  std::size_t pos = 0;
  std::uint32_t next() noexcept {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= std::uint32_t{pos < in.size() ? in[pos++] : std::uint8_t{0}} << (8 * i);
    return v;
  }
};

// Configuration space that answers zeros and keeps nothing.
struct quiet_config {
  std::uint32_t read32(vtr::pci::address, std::uint16_t) noexcept { return 0; }
  void write32(vtr::pci::address, std::uint16_t, std::uint32_t) noexcept {}
};
static_assert(vtr::pci::config_access<quiet_config>);

class hostile_window {
public:
  constexpr hostile_window() noexcept = default;
  explicit hostile_window(source* s) noexcept : s_(s) {}
  template <vtr::regs::word T>
  T read(std::uint32_t) noexcept {
    return static_cast<T>(s_->next());
  }
  template <vtr::regs::word T>
  void write(std::uint32_t, T) noexcept {}
  [[nodiscard]] hostile_window at(std::uint32_t) const noexcept { return *this; }

private:
  source* s_ = nullptr;
};
static_assert(vtr::rp1::window<hostile_window>);

using block_t = vtr::rp1::adc_block<hostile_window, vtr::designware::testing::vclock>;

struct done_flag : vtr::detached_hook {
  bool done = false;
  done_flag() noexcept {
    on_done = [](vtr::detached_hook* h) noexcept { static_cast<done_flag*>(h)->done = true; };
  }
};

vtr::task<void> capture(block_t::channel& ch, vtr::lease buf, std::uint32_t samples,
                        vtr::adc::completion& out) {
  out = co_await ch.capture(std::move(buf), samples, 10'000);
}

vtr::task<void> read(block_t::channel& ch, vtr::adc::result<std::uint32_t>& out) {
  out = co_await ch.read();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1)
    return 0;
  source bar{std::span(data + 1, size - 1)};
  const hostile_window w(&bar);
  quiet_config cfg;
  vtr::pci::device<quiet_config> dev(cfg, {1, 0, 0});
  vtr::rp1::chip<hostile_window> chip;
  const vtr::rp1::bar_windows<hostile_window> bars{w, w, w, 4u << 20, 0};
  if (!chip.start(dev, vtr::rp1::function_info{}, bars)) // read: CHIP_ID
    return 0;
  chip.set_clock_hz(vtr::rp1::clock_id::adc, 48'000'000);
  auto claimed = chip.claim(vtr::rp1::block_id::adc);
  if (!claimed)
    std::abort(); // a started chip has every block free
  vtr::designware::testing::vclock clock;
  block_t adc(std::move(*claimed), clock);
  if (!adc.start()) // reads: CS, FCS, then its LEVEL's entries
    return 0;
  const std::uint32_t input = data[0] % vtr::rp1::adc_inputs;
  const std::uint32_t samples = 1 + (data[0] >> 3) % 16;
  auto ch = adc.attach(input);
  if (!ch)
    std::abort(); // a started block has every input free
  alignas(4) std::array<std::byte, 64> storage{};
  vtr::lease buf = vtr::lease::borrow(storage);
  buf.append(2); // what the lease held before the samples
  vtr::adc::completion cap;
  vtr::adc::result<std::uint32_t> got{std::unexpected(vtr::adc::error::fault)};
  done_flag cap_done, read_done;
  vtr::start_detached(capture(*ch, std::move(buf), samples, cap), &cap_done);
  vtr::start_detached(read(*ch, got), &read_done);
  // Each operation ends by its bound: a capture's is under 4 ms at 10 kHz and 16 samples, a
  // read's 1 ms; a step moves time to when the driver is due, at least 1 us.
  for (unsigned i = 0; i < 20'000 && !(cap_done.done && read_done.done); ++i) {
    (void)adc.poll();
    vtr::time::instant next = adc.next_due();
    if (next <= clock.at)
      next = clock.at + vtr::time::microseconds(1);
    if (next == vtr::time::instant::max())
      break;
    clock.at = next;
  }
  if (!cap_done.done || !read_done.done)
    std::abort(); // an operation outlived its bound
  if (cap.transferred > samples * vtr::adc::sample_bytes || cap.transferred % 2 != 0 ||
      cap.buffer.size() != 2 + cap.transferred)
    std::abort(); // a capture wrote past its samples or lost what its lease held
  return 0;
}
