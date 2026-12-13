// The Raspberry Pi compositions' USB path, shared by the kernel images (rpi.cpp) and their
// simulated twin (through rpi_app.hpp) so that both run this code rather than two copies
// of it: the path to the CDC-ECM function the supervisor (vtr/usb/recovery.hpp) brings up
// and keeps up (on the root port, or behind the hub there), what the bring-up prints, and
// the ECM, recovery and DWC2 counter groups. The board is chosen as in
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
#if defined(VTR_WEB_APP_NIC_LAN95XX)
#if !defined(VTR_WEB_APP_BOARD_RPI_3B)
#error "VTR_WEB_APP_NIC_LAN95XX is the Pi 3B's own Ethernet (the LAN9514)"
#endif
#include <vtr/lan95xx/lan95xx.hpp>
#include <vtr/usb/enumerate.hpp>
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

#if defined(VTR_WEB_APP_NIC_LAN95XX)
inline constexpr const char* nic_name = "LAN9514";
// The Pi 3B's own Ethernet (VTR_WEB_APP_NIC_LAN95XX, the board build `web_app_rpi_3b_lan`):
// the LAN9514's Ethernet function (0424:EC00) on port 1 of its hub, the hub at address 1
// on the root port, the function at 2. Brought up once: a LAN95xx has no supervisor
// (recovery.hpp's is CDC-ECM's), so a USB loss is not recovered from in this build.
template <class Host>
class lan_path {
public:
  static constexpr std::uint8_t hub_address = 1, lan_port = 1;

  // `hub_buffer`: at least 64 bytes, for the hub's requests (hub_device::start keeps it).
  lan_path(Host& h, exec::executor& ex, vtr::lease hub_buffer) noexcept
      : h_(&h), ex_(&ex), hub_(h, ex), buf_(std::move(hub_buffer)) {}
  lan_path(const lan_path&) = delete;
  lan_path& operator=(const lan_path&) = delete;

  // The function's interface and endpoints, its configuration read into `scratch`.
  task<io::result<vtr::lan95xx::function>> attach(vtr::lease& scratch, io::cancel_token stop) {
    auto spd = co_await usb::reset_root_port(*h_, *ex_, stop);
    if (!spd)
      co_return std::unexpected(spd.error());
    if (auto r = co_await usb::enumerate(*h_, *ex_, *spd, hub_address, scratch, hub_dev_, stop); !r)
      co_return std::unexpected(r.error());
    if (auto r = co_await hub_.start(hub_dev_, std::move(buf_), stop); !r)
      co_return std::unexpected(r.error());
    if (!co_await hub_.enumerate_port(lan_port, hub_address + lan_port, scratch, function_, stop) ||
        !vtr::lan95xx::is_lan95xx(function_.descriptor))
      co_return std::unexpected(io::error::not_connected);
    if (auto r = co_await usb::read_configuration(*h_, *ex_, function_, 0, scratch, stop); !r)
      co_return std::unexpected(r.error());
    const auto f = vtr::lan95xx::find_function(scratch.bytes());
    if (!f)
      co_return std::unexpected(io::error::unsupported);
    co_return *f;
  }

  [[nodiscard]] usb::device& function() noexcept { return function_; }
  [[nodiscard]] usb::device& hub_dev() noexcept { return hub_dev_; }
  [[nodiscard]] usb::hub_device<Host, exec::executor>& hub() noexcept { return hub_; }
  [[nodiscard]] std::uint8_t port() const noexcept { return function_.address ? lan_port : 0; }

private:
  Host* h_;
  exec::executor* ex_;
  usb::hub_device<Host, exec::executor> hub_;
  vtr::lease buf_;
  usb::device hub_dev_{}, function_{};
};
#else
inline constexpr const char* nic_name = "CDC-ECM";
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
    print("usb: %s on hub port %u\n", nic_name, path.port());
#endif
  if (!r) {
    print("usb: no %s function (%d)\n", nic_name, static_cast<int>(r.error()));
    return false;
  }
  return true;
}

// The "dwc2" counter group.
template <class Emit, class Host>
void report_dwc2(Emit&& emit, const Host& hc) {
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
  report_dwc2(emit, hc);
}

#if defined(VTR_WEB_APP_NIC_LAN95XX)
// The "lan95xx" and "dwc2" counter groups.
template <class Emit, class Nic, class Host>
void report_lan(Emit&& emit, const Nic& nic, const Host& hc) {
  const auto& n = nic.stats();
  const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                  {"tx_frames", n.tx_frames},
                                  {"tx_full", n.tx_full},
                                  {"tx_errors", n.tx_errors},
                                  {"halts", n.halts},
                                  {"disconnects", n.disconnects},
                                  {"rx_errors", n.rx_errors},
                                  {"rx_runts", n.rx_runts},
                                  {"rx_bad", n.rx_bad},
                                  {"rx_too_long", n.rx_too_long},
                                  {"link_changes", n.link_changes},
                                  {"notify_errors", n.notify_errors},
                                  {"register_errors", n.register_errors},
                                  {"timer_failures", n.timer_failures}};
  emit("lan95xx", std::span<const telemetry::counter>(v));
  report_dwc2(emit, hc);
}
#endif

} // namespace web_app::rpi
