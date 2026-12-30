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
#include <vtr/pci/host.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

//
// For a program on all of its processor cores (net::run_on_every_core):
//
//   vtr::platform::multicore<pc_board<vtr::e1000::e1000e_chip, vtr::platform::mmio_again>>
//
// with vtr/platform/multicore_board.hpp.
template <class Chip, class Registers = vtr::platform::mmio>
class pc_board {
  using pci_type =
      vtr::pci::host<vtr::platform::config_access, Registers, vtr::platform::identity_dma>;

public:
  using card_type = vtr::e1000::card<Chip, pci_type, vtr::exec::executor>;

  pc_board() { lines_.set_sink(&interrupts_); }
  pc_board(const pc_board&) = delete;
  pc_board& operator=(const pc_board&) = delete;
  ~pc_board() { lines_.set_sink(nullptr); }
  // Its switch is the PC's, which no program hears of.
  [[nodiscard]] static vtr::io::cancel_token off() noexcept { return {}; }

  [[nodiscard]] vtr::exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] vtr::platform::entropy& entropy() noexcept { return entropy_; }
  card_type make_card(vtr::buffer_pool& frames) { return card_type(pci_, loop_, frames); }
  // Starts the first such card. Throws: `io_failure` when the PC has none, whose cards it prints,
  // and what the card throws.
  void start(card_type& card) {
    constexpr auto is_network = [](const auto& it) { return it.class_code() == 0x02; };
    for (const auto place : pci_.all(is_network))
      if (vtr::e1000::is_card<Chip>(pci_.function(place)))
        return card.start(place, {.interrupt = lines_.message_for(0)});
    // Vendor and device, as a search engine knows them, for who has to find another card.
    vtr::platform::print("this program needs the network card %04x:%04x\n",
                         vtr::e1000::pci_vendor_intel, Chip::pci_device);
    for (const auto place : pci_.all(is_network)) {
      const auto other = pci_.function(place);
      vtr::platform::print("this PC has the network card %04x:%04x\n", other.vendor(),
                           other.device_id());
    }
    card.start({}); // throws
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
  pci_type pci_{vtr::platform::pci_config(), vtr::platform::pci_bridge(), Registers{},
                vtr::platform::identity_dma{}};
  vtr::platform::entropy entropy_;
};
