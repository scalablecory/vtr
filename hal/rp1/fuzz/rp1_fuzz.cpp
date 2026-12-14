// A hostile RP1: every configuration-space dword and every BAR read the endpoint layer
// makes comes from the input (CHIP_ID, INTSTAT, a PLL's CS, all ones included). Whatever it
// answers, identify, start, claims, routes, pending and the PLL and firmware waits end
// within their bounds, a started chip read C0's CHIP_ID, and a pending check reports device
// gone exactly when INTSTATH read all ones.
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vtr/pci/pci.hpp>
#include <vtr/rp1/clocks.hpp>
#include <vtr/rp1/rp1.hpp>

namespace {
// The input, consumed a dword at a time by every read (zeros once it runs out).
struct source {
  std::span<const std::uint8_t> in;
  std::size_t pos = 0;
  std::uint32_t last = 0;
  std::uint32_t next() noexcept {
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= std::uint32_t{pos < in.size() ? in[pos++] : std::uint8_t{0}} << (8 * i);
    return last = v;
  }
};

struct hostile_config {
  source* in;
  std::uint32_t read32(vtr::pci::address, std::uint16_t) noexcept { return in->next(); }
  void write32(vtr::pci::address, std::uint16_t, std::uint32_t) noexcept {}
};
static_assert(vtr::pci::config_access<hostile_config>);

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

struct msi_lines {
  unsigned count;
  [[nodiscard]] unsigned lines() const noexcept { return count; }
  [[nodiscard]] vtr::machine::msi_message message_for(unsigned line) const noexcept {
    return {vtr::dma_addr{0x0800'0040}, line};
  }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2)
    return 0;
  // Configuration space reads the first half of the rest, the BARs the second.
  const std::size_t half = (size - 2) / 2;
  source cs{std::span(data + 2, half)};
  source bar_reads{std::span(data + 2 + half, size - 2 - half)};
  hostile_config cfg{&cs};
  vtr::pci::device<hostile_config> dev(cfg, {1, 0, 0});
  (void)vtr::rp1::identify(dev);

  vtr::rp1::firmware_wait<hostile_config> fw(dev, 0, {.bound_us = 64, .poll_us = 1});
  unsigned polls = 0;
  std::uint64_t now = 0;
  while (const auto next = fw.poll(now)) {
    now = *next;
    if (++polls > 65)
      std::abort(); // the bound did not end it
  }

  const hostile_window w(&bar_reads);
  vtr::rp1::function_info f;
  f.msix.table_size = static_cast<std::uint16_t>(data[0] % 70);
  f.msix_usable = (data[1] & 1) != 0;
  vtr::rp1::bar_windows<hostile_window> bars{w, w, w, std::uint64_t{data[1]} << 16,
                                             f.msix.table_size};
  vtr::rp1::chip<hostile_window> chip;
  const std::size_t before = bar_reads.pos;
  if (chip.start(dev, f, bars)) {
    // CHIP_ID is the first BAR read start makes.
    const std::size_t at = before;
    std::uint32_t id = 0;
    for (unsigned i = 0; i < 4; ++i)
      id |= std::uint32_t{at + i < bar_reads.in.size() ? bar_reads.in[at + i] : std::uint8_t{0}}
            << (8 * i);
    if (id != vtr::rp1::chip_id_c0)
      std::abort();
    for (unsigned b = 0; b < vtr::rp1::block_count; b += 1 + data[1] % 7) {
      auto p = chip.claim(static_cast<vtr::rp1::block_id>(b));
      if (!p)
        continue;
      for (unsigned k = 0; k < p->sources(); ++k) {
        (void)p->route(k, msi_lines{data[0] % 66u}, k);
        p->acknowledge(k);
        const auto pending = p->pending(k);
        if (!pending && pending.error() == vtr::rp1::error::device_gone &&
            bar_reads.last != 0xffffffffu)
          std::abort();
      }
    }
    if (auto pll = chip.claim(vtr::rp1::block_id::pll_sys)) {
      vtr::rp1::pll_lock<hostile_window> lock(pll->registers(), {.fbdiv_int = 20, .postdiv1 = 5}, 0,
                                              {.bound_us = 32, .poll_us = 1});
      polls = 0;
      now = 0;
      while (const auto next = lock.poll(now)) {
        now = *next;
        if (++polls > 33)
          std::abort();
      }
    }
    if (auto clocks = chip.claim(vtr::rp1::block_id::clocks_main))
      for (unsigned g = 0; g < vtr::rp1::generator_count; ++g)
        (void)vtr::rp1::read_generator(clocks->registers(), static_cast<vtr::rp1::generator>(g));
  }
  return 0;
}
