// The Raspberry Pi compositions' USB path, shared by the kernel images (rpi.cpp) and their
// simulated twin (sim_rpi.cpp) so that both run this code rather than two copies of it:
// the path to the CDC-ECM function the supervisor (vtr/usb/recovery.hpp) brings up and
// keeps up (on the root port, or behind the hub there), what the bring-up prints, the
// link watch, and the ECM, recovery and DWC2 counter groups. The board is chosen as in
// rpi.cpp: VTR_WEB_APP_BOARD_RPI_3B (behind a hub) or VTR_WEB_APP_BOARD_RPI_ZERO_2W (on
// the root port; no hub code). `print` is printf-like: the platform's serial print on the
// image.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/exec/executor.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/recovery.hpp>
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
#include <vtr/usb/hub_path.hpp>
#elif !defined(VTR_WEB_APP_BOARD_RPI_ZERO_2W)
#error "a Raspberry Pi composition names its board: VTR_WEB_APP_BOARD_RPI_3B or _ZERO_2W"
#endif

namespace web_app::rpi {

namespace exec = vtr::exec;
namespace io = vtr::io;
namespace telemetry = vtr::telemetry;
namespace time = vtr::time;
namespace usb = vtr::usb;
using vtr::task;
using print_fn = void (*)(const char* fmt, ...) noexcept;

// The path to the function (recovery.hpp): the first port of the hub on the root port
// that has one (3B; the hub at address 1, a device on port p at 1 + p), or the root port
// (Zero 2 W). A hub_path is constructed with the hub's lease (hub_path.hpp).
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
inline constexpr const char* board_name = "rpi-3b";
template <class Host>
using path_for = usb::cdc::hub_path<Host, exec::executor>;
#else
inline constexpr const char* board_name = "rpi-zero-2w";
template <class Host>
using path_for = usb::cdc::root_path<Host, exec::executor>;
#endif

// What the first bring-up found, on the serial line; true if the function is up.
template <class Path>
bool report_bring_up([[maybe_unused]] Path& path, const io::result<void>& r, print_fn print) {
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  if (path.hub().ready())
    print("usb: hub %04x:%04x, %u ports\n", path.hub_dev().descriptor.vendor,
          path.hub_dev().descriptor.product, path.hub().ports());
  else if (path.hub_dev().address != 0)
    print("usb: the device on the root port is not a working hub\n");
  if (path.port() != 0)
    print("usb: CDC-ECM on hub port %u\n", path.port());
#endif
  if (!r) {
    print("usb: no CDC-ECM function (%d)\n", static_cast<int>(r.error()));
    return false;
  }
  return true;
}

// The function's link notifications (ECM's NETWORK_CONNECTION), read by nic.run, and the
// supervisor's detach and start, reach DHCP and mDNS as the virtio composition's link
// interrupts do. The ECM driver records them; this looks at the record every 250 ms.
// `events` counts the changes passed on.
template <class Nic, class Dhcp, class App>
task<void> watch_link(exec::executor& ex, Nic& nic, Dhcp& dhcp, App& a, print_fn print,
                      unsigned& events, io::cancel_token stop) {
  while (co_await ex.sleep_for(time::milliseconds(250), stop)) {
    if (auto up = nic.link_changed()) {
      ++events;
      print("link %s\n", *up ? "up" : "down");
      dhcp.link_changed(*up);
      a.responder.link_changed(*up);
    }
  }
}

// The "ecm", "usb_recovery" (when there is a supervisor) and "dwc2" counter groups.
template <class Emit, class Nic, class Supervisor, class Host>
void report_usb(Emit&& emit, const Nic& nic, const Supervisor* recovery, const Host& hc) {
  const auto& n = nic.stats();
  const telemetry::counter v[] = {
      {"rx_frames", n.rx_frames},       {"tx_frames", n.tx_frames},
      {"tx_full", n.tx_full},           {"tx_errors", n.tx_errors},
      {"tx_timeouts", n.tx_timeouts},   {"detaches", n.detaches},
      {"refused", n.refused},           {"rx_errors", n.rx_errors},
      {"rx_runts", n.rx_runts},         {"rx_too_long", n.rx_too_long},
      {"link_changes", n.link_changes}, {"notify_errors", n.notify_errors}};
  emit("ecm", std::span<const telemetry::counter>(v));
  if (recovery != nullptr) {
    const auto& s = recovery->stats();
    const telemetry::counter rc[] = {{"losses", s.losses},
                                     {"recoveries", s.recoveries},
                                     {"failed_attempts", s.failed_attempts},
                                     {"detach_timeouts", s.detach_timeouts},
                                     {"timer_failures", s.timer_failures}};
    emit("usb_recovery", std::span<const telemetry::counter>(rc));
  }
  const auto& u = hc.stats();
  const telemetry::counter w[] = {{"transfers", u.transfers},
                                  {"stages", u.stages},
                                  {"stalls", u.stalls},
                                  {"transaction_errors", u.transaction_errors},
                                  {"babble", u.babble},
                                  {"bounced", u.bounced},
                                  {"dma_map_failures", u.dma_map_failures},
                                  {"cancels", u.cancels},
                                  {"port_losses", u.port_losses}};
  emit("dwc2", std::span<const telemetry::counter>(w));
}

} // namespace web_app::rpi
