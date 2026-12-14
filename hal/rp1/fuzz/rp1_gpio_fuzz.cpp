// RP1 GPIO bank 0 over hostile registers: every BAR read the bank makes (the pads, RIO_IN,
// PCIE_INTS, each STATUS, CTRL) comes from the input, all ones and reserved bits included.
// Input: byte 0 picks the pins, then one dword per read in the order the bank reads
// (rp1_gpio_seeds.py writes seeds in that order). Checked: a PCIE_INTS with a reserved bit
// set is the only read of its poll (a dropped link is not 28 pins pending); a latch armed for
// rising edges reports only rising ones; a level wait ends or stays suspended, never past
// its waiter; every poll ends.
#include <coroutine>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <utility>
#include <vtr/pci/pci.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace {

// The input, a dword at a time (zeros once it runs out); counts the reads.
struct source {
  std::span<const std::uint8_t> in;
  std::size_t pos = 0;
  std::size_t reads = 0;
  std::uint32_t next() noexcept {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= std::uint32_t{pos < in.size() ? in[pos++] : std::uint8_t{0}} << (8 * i);
    ++reads;
    return v;
  }
};

// Configuration space that answers zeros and keeps nothing (start only writes COMMAND).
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
  if (!chip.start(dev, vtr::rp1::function_info{}, bars)) // read 1: CHIP_ID
    return 0;
  auto blocks = vtr::rp1::claim_gpio(chip);
  if (!blocks)
    std::abort(); // a started chip has every block free
  vtr::rp1::gpio_bank<hostile_window, true> bank(std::move(*blocks), vtr::rp1::bank_voltage::v3_3);
  const std::uint32_t a = data[0] % 28u, b = (data[0] / 28u) % 28u;
  auto rising = bank.take_input(a);                    // read: pad a
  auto both = bank.take_output(b, (data[0] & 1) != 0); // read: pad b (in_use if b == a)
  if (rising)
    (void)rising->arm(vtr::gpio::edge::rising);
  if (both)
    (void)both->arm(vtr::gpio::edge::both);
  if (rising) {
    auto level = rising->wait_level(true); // read: RIO_IN
    if (!level.await_ready())
      level.await_suspend(std::noop_coroutine());
    for (unsigned i = 0; i < 8; ++i) {
      const std::size_t before = bar.reads, at = bar.pos;
      (void)bank.poll(); // reads: PCIE_INTS, then a STATUS per flagged pin
      std::uint32_t ints = 0;
      for (unsigned k = 0; k < 4; ++k)
        ints |= std::uint32_t{at + k < bar.in.size() ? bar.in[at + k] : std::uint8_t{0}} << (8 * k);
      if ((ints & vtr::rp1::gpio_regs::ints_reserved) != 0 && bar.reads != before + 1)
        std::abort(); // a dropped link was decoded as pins pending
    }
    auto ev = rising->wait_edge();
    if (ev.await_ready()) {
      const auto got = ev.await_resume();
      if (got && got->seen != vtr::gpio::edge::rising)
        std::abort(); // a falling edge reached a pin armed for rising ones only
    }
  }
  (void)bank.pad(a);
  (void)bank.function(b);
  (void)bank.select(vtr::gpio::dynamic_index{a}, vtr::rp1::gpio_function::sys_rio);
  (void)bank.set_overrides(b, {});
  return 0;
}
