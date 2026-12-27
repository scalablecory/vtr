// What a PC without an operating system has below its network card, as net::machine takes it
// (net::board): the clock, the processor's sleep and its interrupts, random numbers, the PCI bus
// with an Intel card of the kind `Chip`, and the serial line for net::machine::tell. x86-64 and
// AArch64 PCs with UEFI. One for a program: the interrupt lines are the processor's.
#pragma once

#include <string_view>
#include <vtr/e1000/card.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/platform/pci_devices.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

template <class Chip>
class pc_board {
public:
  using card_type = vtr::e1000::card<Chip, vtr::platform::pci_machine, vtr::exec::executor>;

  pc_board() { lines_.set_sink(&interrupts_); }
  pc_board(const pc_board&) = delete;
  pc_board& operator=(const pc_board&) = delete;
  ~pc_board() { lines_.set_sink(nullptr); }
  // Its switch is the PC's, which no program hears of.
  [[nodiscard]] static vtr::io::cancel_token off() noexcept { return {}; }

  [[nodiscard]] vtr::exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] vtr::platform::entropy& entropy() noexcept { return entropy_; }
  card_type make_card(vtr::buffer_pool& frames) { return card_type(pci_, loop_, frames); }
  // Starts the first such card. Throws: `connection_failure` when the PC has none, and what the
  // card throws.
  void start(card_type& card) {
    card.start(pci_.first(vtr::e1000::is_card<Chip>), {.interrupt = lines_.message_for(0)});
  }
  bool poll() noexcept {
    const bool woken = idle_.poll();
    return interrupts_.poll() || woken;
  }
  void wait(vtr::time::instant deadline) noexcept { idle_.wait(deadline); }
  void tell(std::string_view line) noexcept {
    vtr::platform::write(line.data(), line.size());
    vtr::platform::write("\n");
  }

private:
  vtr::platform::clock clock_;
  vtr::exec::executor loop_{vtr::time::clock_ref(clock_)};
  vtr::exec::interrupt_source interrupts_{loop_};
  vtr::platform::interrupt_lines lines_;
  vtr::platform::idle_source idle_;
  vtr::platform::pci_machine pci_ = vtr::platform::pci_devices();
  vtr::platform::entropy entropy_;
};
