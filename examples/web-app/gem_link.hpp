// The GEM composition's link path, shared by the kernel image (kernel.cpp) and its simulated
// twin (sim/board_gem.hpp) so that both run this code rather than two copies of it: the
// PHY's bring-up, the PHY poll that carries link changes to the MAC, DHCP and mDNS, and
// the "gem" counter group. `print` is printf-like: the platform's serial print on the
// image.
//
// The poll is an event source the run loop polls after every wake (exec::run's polled
// sources, with next_deadline()), not a task sleeping on the executor's timers: QEMU's GEM
// raises no interrupt for a link change (a board's PHY interrupt is wired to a GPIO this
// platform does not drive), so the PHY is read once a second, and a timer heap that is
// full for a while (every slot taken) cannot stop it. A poll while the link is up is up
// to 8 MDIO frames (about 0.2 ms of busy-waiting on silicon). What a stuck port or a PHY that
// is gone does to the link, and to how often it is read, is phy::link_follower's.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/exec/executor.hpp>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/phy.hpp>
#include <vtr/telemetry/counters.hpp>

namespace web_app::gem {

namespace exec = vtr::exec;
namespace phy = vtr::phy;
namespace telemetry = vtr::telemetry;
namespace time = vtr::time;
using print_fn = void (*)(const char* fmt, ...) noexcept;

// What the PHY's bring-up found: its identifier and the link as negotiation left it (at
// once on QEMU; a board's PHY takes seconds and the first polls report it).
struct phy_start {
  phy::phy_id id;
  phy::link_status link;
};

// Identifies the PHY, starts auto-negotiation and sets the MAC's mode from the link it
// reports now (before DHCP starts, which assumes a link). Empty if the PHY does not answer.
template <class Phy, class Nic>
std::optional<phy_start> start_phy(Phy& p, Nic& nic) noexcept {
  const auto id = p.identify();
  if (!id || !p.start_autoneg())
    return std::nullopt;
  phy_start s{*id, {}};
  if (const auto l = p.link_changed(); l && *l) {
    s.link = **l;
    (void)nic.set_link(s.link);
  }
  return s;
}

// The PHY poll (an io::event_source with a deadline), over the PHY that start_phy started. A
// change sets the MAC's speed and duplex and reaches DHCP (which confirms the lease on return)
// and mDNS (which probes and announces again). A PHY that stops answering is reported once.
template <class Phy, class Nic, class Dhcp, class App>
class link_watch {
public:
  link_watch(exec::executor& ex, const Phy& p, Nic& nic, Dhcp& dhcp, App& a,
             print_fn print) noexcept
      : ex_(&ex), port_(p, {.started = true}), nic_(&nic), dhcp_(&dhcp), app_(&a), print_(print) {}
  link_watch(const link_watch&) = delete;
  link_watch& operator=(const link_watch&) = delete;

  // Reads the PHY when its interval has passed; true if the link changed (work for the
  // tasks it woke).
  bool poll() noexcept {
    const time::instant now = ex_->now();
    if (now < port_.next_deadline())
      return false;
    ++polls_;
    const auto changed = port_.poll(now);
    if (const bool failing = port_.trouble().has_value(); failing != failing_) {
      failing_ = failing;
      print_(failing ? "phy: no answer on MDIO\n" : "phy: answering again\n");
    }
    if (!changed)
      return false;
    (void)nic_->set_link(*changed);
    if (changed->up)
      print_("link up, %u Mb/s %s duplex\n", changed->mbps, changed->full_duplex ? "full" : "half");
    else
      print_("link down\n");
    ++events_;
    dhcp_->link_changed(changed->up);
    app_->responder.link_changed(changed->up);
    return true;
  }
  [[nodiscard]] time::instant next_deadline() const noexcept { return port_.next_deadline(); }
  [[nodiscard]] unsigned events() const noexcept { return events_; } // changes passed on
  [[nodiscard]] std::uint64_t polls() const noexcept { return polls_; }
  [[nodiscard]] std::uint32_t interval() const noexcept { return port_.interval_seconds(); }

private:
  exec::executor* ex_;
  phy::link_follower<Phy> port_;
  Nic* nic_;
  Dhcp* dhcp_;
  App* app_;
  print_fn print_;
  bool failing_ = false;
  unsigned events_ = 0;
  std::uint64_t polls_ = 0;
};

// The "gem" counter group.
template <class Emit, class Nic>
void report_gem(Emit&& emit, const Nic& nic) {
  const auto& n = nic.stats();
  const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                  {"tx_frames", n.tx_frames},
                                  {"tx_full", n.tx_full},
                                  {"tx_errors", n.tx_errors},
                                  {"rx_fragmented", n.rx_fragmented},
                                  {"rx_bad_length", n.rx_bad_length},
                                  {"rx_copied", n.rx_copied},
                                  {"rx_misaligned", n.rx_misaligned},
                                  {"dma_map_failures", n.dma_map_failures},
                                  {"rx_restarts", n.rx_restarts},
                                  {"tx_restarts", n.tx_restarts},
                                  {"tx_resets", n.tx_resets},
                                  {"tx_dropped", n.tx_dropped},
                                  {"rx_overruns", n.rx_overruns},
                                  {"bus_errors", n.bus_errors},
                                  {"interrupts", n.interrupts},
                                  {"link_changes", n.link_changes}};
  emit("gem", std::span<const telemetry::counter>(v));
}

// The "phy" counter group: the polls made, the link changes passed on, the interval now.
template <class Emit, class Watch>
void report_phy(Emit&& emit, const Watch& w) {
  const telemetry::counter v[] = {{"polls", w.polls()},
                                  {"link_events", w.events()},
                                  telemetry::gauge("interval_s", w.interval())};
  emit("phy", std::span<const telemetry::counter>(v));
}

} // namespace web_app::gem
