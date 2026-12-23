// The bodies of gpio.hpp's templates: the bank's pin set-up, mux, pads and interrupt path.
// Contracts are in gpio.hpp.
#pragma once

#include <vtr/rp1/gpio.hpp>

namespace vtr::rp1 {

template <window W, bool Edges>
gpio_bank<W, Edges>::gpio_bank(gpio_blocks<W>&& blocks, bank_voltage voltage) noexcept
    : blocks_(std::move(blocks)), io_(blocks_.io_.registers()), rio_(blocks_.rio_.registers()),
      pads_(blocks_.pads_.registers()) {
  pads_.template write<std::uint32_t>(gpio_regs::voltage_select,
                                      static_cast<std::uint32_t>(voltage));
}

// The order moves the line once (gpio.hpp's header comment): RIO's level and enable, the
// pad, then the function. CTRL is written whole: FUNCSEL SYS_RIO, F_M at its reset value, no
// override, no interrupt enabled (a pin is taken disarmed).
template <window W, bool Edges>
template <class R>
R gpio_bank<W, Edges>::take_as(R p, bool output, bool level, gpio::pull pull) noexcept {
  using namespace gpio_regs;
  if (!p)
    return p;
  const std::uint32_t n = p->index().value(), bit = 1u << n;
  const std::uint32_t old = pads_.template read<std::uint32_t>(gpio_regs::pad(n));
  if ((old & pad_reserved) != 0)
    return std::unexpected(gpio::error::fault); // p's destructor gives the pin back
  std::uint32_t w = (old | pad_ie) & ~pad_od;
  if (output) {
    p->write(level);
    rio_.template write<std::uint32_t>(set_alias + rio_oe, bit);
  } else {
    rio_.template write<std::uint32_t>(clr_alias + rio_oe, bit);
    w |= pad_od;
    if (pull != gpio::pull::leave)
      w = (w & ~(pad_pue | pad_pde)) | (pull == gpio::pull::up     ? pad_pue
                                        : pull == gpio::pull::down ? pad_pde
                                                                   : 0u);
  }
  if (w != old)
    pads_.template write<std::uint32_t>(gpio_regs::pad(n), w);
  io_.template write<std::uint32_t>(ctrl(n), static_cast<std::uint32_t>(gpio_function::sys_rio) |
                                                 ctrl_fm_reset << ctrl_fm_shift);
  return p;
}

template <window W, bool Edges>
void gpio_bank<W, Edges>::give_back(std::uint32_t n) noexcept {
  if constexpr (Edges) {
    (void)arm(n, gpio::edge::none);
    if (e_.levels[n] != nullptr)
      e_.disarmed |= 1u << n; // the waiter completes with disarmed at the next poll
  }
  rio_.template write<std::uint32_t>(gpio_regs::clr_alias + gpio_regs::rio_oe, 1u << n);
  claims_.release(n);
}

// --- pin_mux ---------------------------------------------------------------------------------

template <window W, bool Edges>
template <gpio::pin_index I>
gpio::result<void> gpio_bank<W, Edges>::select(I index, gpio_function fn) noexcept {
  using namespace gpio_regs;
  const std::uint32_t n = index.value();
  const gpio_function f = fn;
  if (n >= count || !is_function(f))
    return std::unexpected(gpio::error::invalid_argument);
  if (!has_function(n, f))
    return std::unexpected(gpio::error::unsupported);
  const std::uint32_t v = io_.template read<std::uint32_t>(ctrl(n));
  if (v == 0xffff'ffffu)
    return std::unexpected(gpio::error::fault);
  io_.template write<std::uint32_t>(ctrl(n), (v & ~ctrl_funcsel_mask & ~ctrl_irqreset) |
                                                 static_cast<std::uint32_t>(f));
  return {};
}

template <window W, bool Edges>
gpio::result<gpio_function> gpio_bank<W, Edges>::function(std::uint32_t number) noexcept {
  const std::uint32_t n = number;
  if (n >= count)
    return std::unexpected(gpio::error::invalid_argument);
  const std::uint32_t v = io_.template read<std::uint32_t>(gpio_regs::ctrl(n));
  if (v == 0xffff'ffffu)
    return std::unexpected(gpio::error::fault);
  return static_cast<gpio_function>(v & gpio_regs::ctrl_funcsel_mask);
}

template <window W, bool Edges>
gpio::result<void> gpio_bank<W, Edges>::set_overrides(std::uint32_t number,
                                                      const pin_overrides& modes) noexcept {
  using namespace gpio_regs;
  const std::uint32_t n = number;
  const pin_overrides& o = modes;
  if (n >= count)
    return std::unexpected(gpio::error::invalid_argument);
  const std::uint32_t v = io_.template read<std::uint32_t>(ctrl(n));
  if (v == 0xffff'ffffu)
    return std::unexpected(gpio::error::fault);
  const std::uint32_t fields = static_cast<std::uint32_t>(o.output) << ctrl_outover_shift |
                               static_cast<std::uint32_t>(o.output_enable) << ctrl_oeover_shift |
                               static_cast<std::uint32_t>(o.input) << ctrl_inover_shift;
  io_.template write<std::uint32_t>(ctrl(n), (v & ~ctrl_overrides_mask & ~ctrl_irqreset) | fields);
  return {};
}

// --- pads ------------------------------------------------------------------------------------

template <window W, bool Edges>
template <gpio::pin_index I>
gpio::result<void> gpio_bank<W, Edges>::configure_pad(I index,
                                                      const gpio::pad_config& config) noexcept {
  using namespace gpio_regs;
  if (index.value() >= count)
    return std::unexpected(gpio::error::invalid_argument);
  std::uint32_t drive = 0;
  switch (config.drive_ma) {
  case 0:
  case 2:
    break;
  case 4:
    drive = 1;
    break;
  case 8:
    drive = 2;
    break;
  case 12:
    drive = 3;
    break;
  default:
    return std::unexpected(gpio::error::unsupported);
  }
  const std::uint32_t at = gpio_regs::pad(index.value());
  const std::uint32_t old = pads_.template read<std::uint32_t>(at);
  if ((old & pad_reserved) != 0)
    return std::unexpected(gpio::error::fault);
  std::uint32_t w = old;
  const gpio::pad_config& c = config;
  if (c.pull != gpio::pull::leave)
    w = (w & ~(pad_pue | pad_pde)) | (c.pull == gpio::pull::up     ? pad_pue
                                      : c.pull == gpio::pull::down ? pad_pde
                                                                   : 0u);
  if (c.drive_ma != 0)
    w = (w & ~pad_drive_mask) | drive << pad_drive_shift;
  if (c.slew != gpio::slew::leave)
    w = c.slew == gpio::slew::fast ? w | pad_slewfast : w & ~pad_slewfast;
  if (c.schmitt != gpio::schmitt::leave)
    w = c.schmitt == gpio::schmitt::on ? w | pad_schmitt : w & ~pad_schmitt;
  pads_.template write<std::uint32_t>(at, w);
  return {};
}

template <window W, bool Edges>
gpio::result<void> gpio_bank<W, Edges>::set_pad(std::uint32_t number,
                                                const pad_settings& settings) noexcept {
  if (number >= count)
    return std::unexpected(gpio::error::invalid_argument);
  pads_.template write<std::uint32_t>(gpio_regs::pad(number), pad_word(settings));
  return {};
}

template <window W, bool Edges>
gpio::result<pad_settings> gpio_bank<W, Edges>::pad(std::uint32_t number) noexcept {
  if (number >= count)
    return std::unexpected(gpio::error::invalid_argument);
  const std::uint32_t w = pads_.template read<std::uint32_t>(gpio_regs::pad(number));
  if ((w & gpio_regs::pad_reserved) != 0)
    return std::unexpected(gpio::error::fault);
  return decode_pad(w);
}

// --- interrupts ------------------------------------------------------------------------------

template <window W, bool Edges>
void gpio_bank<W, Edges>::update_enable(std::uint32_t n) noexcept
  requires Edges
{
  const std::uint32_t bit = 1u << n;
  const bool wanted = (e_.armed & bit) != 0 || e_.levels[n] != nullptr;
  io_.template write<std::uint32_t>(
      (wanted ? gpio_regs::set_alias : gpio_regs::clr_alias) + gpio_regs::pcie_inte, bit);
  if (!wanted)
    e_.ack_owed = true; // an MSI it sent may have left source 0 masked
}

// Edge detection off, the latched edges reset, then the new enables (a set alias store each:
// the bank's other pins are untouched).
template <window W, bool Edges>
gpio::result<void> gpio_bank<W, Edges>::arm(std::uint32_t n, gpio::edge e) noexcept
  requires Edges
{
  using namespace gpio_regs;
  io_.template write<std::uint32_t>(clr_alias + ctrl(n), ctrl_irq_edge_low | ctrl_irq_edge_high);
  io_.template write<std::uint32_t>(set_alias + ctrl(n), ctrl_irqreset);
  if (e == gpio::edge::none) {
    e_.armed &= ~(1u << n);
    e_.latches[n].disarm();
    update_enable(n);
    return {};
  }
  const std::uint32_t bits =
      ((e & gpio::edge::rising) != gpio::edge::none ? ctrl_irq_edge_high : 0u) |
      ((e & gpio::edge::falling) != gpio::edge::none ? ctrl_irq_edge_low : 0u);
  io_.template write<std::uint32_t>(set_alias + ctrl(n), bits);
  e_.armed |= 1u << n;
  e_.latches[n].arm(e);
  update_enable(n);
  return {};
}

template <window W, bool Edges>
void gpio_bank<W, Edges>::begin_level_wait(std::uint32_t n, level_awaiter* w) noexcept
  requires Edges
{
  e_.levels[n] = w;
  e_.disarmed &= ~(1u << n);
  io_.template write<std::uint32_t>(gpio_regs::set_alias + gpio_regs::ctrl(n), level_bit(w->high_));
  update_enable(n);
}

template <window W, bool Edges>
void gpio_bank<W, Edges>::end_level_wait(std::uint32_t n) noexcept
  requires Edges
{
  io_.template write<std::uint32_t>(gpio_regs::clr_alias + gpio_regs::ctrl(n),
                                    gpio_regs::ctrl_irq_level_low | gpio_regs::ctrl_irq_level_high);
  e_.levels[n] = nullptr;
  e_.disarmed &= ~(1u << n);
  update_enable(n);
}

namespace detail {
// STATUS's latched edges as gpio::edge.
[[nodiscard]] constexpr gpio::edge edges_of(std::uint32_t status) noexcept {
  return ((status & gpio_regs::st_edge_high) != 0 ? gpio::edge::rising : gpio::edge::none) |
         ((status & gpio_regs::st_edge_low) != 0 ? gpio::edge::falling : gpio::edge::none);
}
} // namespace detail

// The last edge before the IRQRESET just written, which the STATUS read before it may have
// missed: the one that led to the level IRQRESET found. A second STATUS gives that level: the
// one it shows, or the one before the edge it has latched since. none when both kinds were
// latched since (the level is not known; the next poll delivers both) and for a dropped link
// (counted).
template <window W, bool Edges>
gpio::edge gpio_bank<W, Edges>::last_before_reset(std::uint32_t n) noexcept
  requires Edges
{
  using namespace gpio_regs;
  const std::uint32_t st = io_.template read<std::uint32_t>(status(n));
  if ((st & st_reserved) != 0) {
    ++e_.gone;
    return gpio::edge::none;
  }
  const gpio::edge since = detail::edges_of(st);
  if (since == gpio::edge::both)
    return gpio::edge::none;
  const bool at_reset =
      since == gpio::edge::none ? (st & st_level_high) != 0 : since == gpio::edge::falling;
  return at_reset ? gpio::edge::rising : gpio::edge::falling;
}

// One pin whose PCIE_INTS bit was set: its edges cleared and delivered, its level wait done.
template <window W, bool Edges>
void gpio_bank<W, Edges>::handle_pin(std::uint32_t n) noexcept
  requires Edges
{
  using namespace gpio_regs;
  const std::uint32_t st = io_.template read<std::uint32_t>(status(n));
  if ((st & st_reserved) != 0) {
    ++e_.gone;
    return;
  }
  bool used = false;
  if (const std::uint32_t latched = st & (st_edge_low | st_edge_high); latched != 0) {
    io_.template write<std::uint32_t>(set_alias + ctrl(n), ctrl_irqreset);
    if ((e_.armed & (1u << n)) != 0) {
      gpio::edge seen = detail::edges_of(latched);
      const gpio::edge armed = e_.latches[n].armed();
      if ((seen & armed) != armed)
        seen = seen | last_before_reset(n);
      used = (seen & armed) != gpio::edge::none;
      e_.latches[n].deliver(seen);
    }
  }
  if (level_awaiter* w = e_.levels[n];
      w != nullptr && !w->done_ && (st & (w->high_ ? st_level_high : st_level_low)) != 0) {
    // Off before poll's acknowledge, so the level that stays sends no new MSI.
    io_.template write<std::uint32_t>(clr_alias + ctrl(n), level_bit(w->high_));
    w->result_ = {};
    w->done_ = true;
    used = true;
  }
  if (!used)
    ++e_.stray;
}

// Resumes pin n's level waiter if it has an outcome: its level, a cancel, a give-back.
template <window W, bool Edges>
bool gpio_bank<W, Edges>::service_level(std::uint32_t n) noexcept
  requires Edges
{
  level_awaiter* w = e_.levels[n];
  if (w == nullptr)
    return false;
  if (w->cancel_requested_)
    w->result_ = std::unexpected(gpio::error::canceled);
  else if ((e_.disarmed & (1u << n)) != 0)
    w->result_ = std::unexpected(gpio::error::disarmed);
  else if (!w->done_)
    return false;
  end_level_wait(n);
  w->waiter_.resume();
  return true;
}

template <window W, bool Edges>
bool gpio_bank<W, Edges>::poll() noexcept
  requires Edges
{
  bool waits = e_.armed != 0;
  for (const level_awaiter* w : e_.levels)
    waits = waits || w != nullptr;
  if (waits || e_.ack_owed) {
    const std::uint32_t ints = io_.template read<std::uint32_t>(gpio_regs::pcie_ints);
    if ((ints & gpio_regs::ints_reserved) != 0)
      ++e_.gone; // all ones: the link is down; nothing is delivered
    else
      for (std::uint32_t m = ints; m != 0; m &= m - 1)
        handle_pin(static_cast<std::uint32_t>(__builtin_ctz(m)));
    e_.ack_owed = false;
    blocks_.io_.acknowledge(0); // after the causes are cleared: one still high sends anew
  }
  bool any = false;
  for (std::uint32_t n = 0; n < count; ++n) {
    any = e_.latches[n].service() || any;
    any = service_level(n) || any;
  }
  return any;
}

template <window W, bool Edges>
bool gpio_bank<W, Edges>::level_awaiter::await_ready() noexcept {
  if (token_.requested())
    return result_ = std::unexpected(gpio::error::canceled), true;
  if (bank_->e_.levels[pin_] != nullptr)
    return result_ = std::unexpected(gpio::error::busy), true;
  const std::uint32_t in = bank_->rio_.template read<std::uint32_t>(gpio_regs::rio_in);
  if ((in & gpio_regs::ints_reserved) != 0)
    return result_ = std::unexpected(gpio::error::fault), true; // all ones: the link is down
  if ((((in >> pin_) & 1u) != 0) == high_)
    return result_ = {}, true;
  return false;
}

// Registered first, then the level interrupt enabled: a pin already at the level asserts
// at once (levels are not latched, 3.1.2) and the next poll completes the wait.
template <window W, bool Edges>
void gpio_bank<W, Edges>::level_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  waiter_ = h;
  bank_->begin_level_wait(pin_, this);
  token_.register_callback(*this, &on_cancel);
}

} // namespace vtr::rp1
