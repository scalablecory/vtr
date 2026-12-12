// The Raspberry Pi compositions' USB path, shared by the kernel images (rpi.cpp) and their
// simulated twin (sim_rpi.cpp) so that both run this code rather than two copies of it:
// finding the CDC-ECM function (on the root port, or on the first port of the hub there
// that has one), following its link notifications, and the ECM and DWC2 counter groups.
// The board is chosen as in rpi.cpp: VTR_WEB_APP_BOARD_RPI_3B (behind a hub) or
// VTR_WEB_APP_BOARD_RPI_ZERO_2W (on the root port; no hub code). `print` is printf-like:
// the platform's serial print on the image.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
#include <vtr/usb/hub.hpp>
#elif !defined(VTR_WEB_APP_BOARD_RPI_ZERO_2W)
#error "a Raspberry Pi composition names its board: VTR_WEB_APP_BOARD_RPI_3B or _ZERO_2W"
#endif

namespace web_app::rpi {

namespace exec = vtr::exec;
namespace io = vtr::io;
namespace telemetry = vtr::telemetry;
namespace time = vtr::time;
namespace usb = vtr::usb;
using vtr::lease;
using vtr::task;
using print_fn = void (*)(const char* fmt, ...) noexcept;

#if defined(VTR_WEB_APP_BOARD_RPI_3B)
inline constexpr const char* board_name = "rpi-3b";
#else
inline constexpr const char* board_name = "rpi-zero-2w";
#endif

// The USB devices the composition keeps (the function's pipes point into them): the root
// port's, and on a 3B the function found behind the hub there.
template <class Host>
struct usb_tree {
  usb::device root;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  usb::device function;
  usb::hub_device<Host, exec::executor>* hub = nullptr;
  std::uint8_t found_on_port = 0;
#endif
  usb::device& ecm_device() noexcept {
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
    return function;
#else
    return root;
#endif
  }
};

// The first configuration of `d` with a CDC-ECM function.
template <class Host>
task<io::result<usb::cdc::ecm_function>> find_function(Host& hc, exec::executor& ex, usb::device& d,
                                                       lease& scratch) {
  for (std::uint8_t i = 0; i < d.descriptor.configurations; ++i)
    if (co_await usb::read_configuration(hc, ex, d, i, scratch, {}))
      if (auto f = usb::cdc::find_ecm(scratch.bytes()))
        co_return *f;
  co_return std::unexpected(io::error::unsupported);
}

// Resets the root port, enumerates its device and finds the ECM function: there (Zero 2 W),
// or on the first hub port that has one (3B; `hub_scratch` is the hub driver's).
template <class Host>
task<io::result<usb::cdc::ecm_function>>
find_ecm(Host& hc, exec::executor& ex, usb_tree<Host>& t, lease& scratch,
         [[maybe_unused]] lease hub_scratch, [[maybe_unused]] print_fn print) {
  // The device connects some time after init powered the port: reset_root_port waits for
  // it (root_connect_limit) and its debounce.
  auto spd = co_await usb::reset_root_port(hc, ex, {});
  if (!spd)
    co_return std::unexpected(spd.error());
  if (auto r = co_await usb::enumerate(hc, ex, *spd, 1, scratch, t.root, {}); !r)
    co_return std::unexpected(r.error());
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  if (auto r = co_await t.hub->start(t.root, std::move(hub_scratch), {}); !r) {
    print("usb: the device on the root port is not a working hub (%d)\n",
          static_cast<int>(r.error()));
    co_return std::unexpected(r.error());
  }
  print("usb: hub %04x:%04x, %u ports\n", t.root.descriptor.vendor, t.root.descriptor.product,
        t.hub->ports());
  for (std::uint8_t p = 1; p <= t.hub->ports(); ++p) {
    // Address 1 is the hub; a device on port p gets 1 + p (at most 16), so one left
    // addressed on an earlier port (not ECM) never shares an address with the next, and
    // one that failed enumeration is left behind a disabled port (enumerate_port).
    const auto address = static_cast<std::uint8_t>(1 + p);
    if (!co_await t.hub->enumerate_port(p, address, scratch, t.function, {}))
      continue;
    if (auto f = co_await find_function(hc, ex, t.function, scratch)) {
      print("usb: CDC-ECM on hub port %u\n", p);
      t.found_on_port = p;
      co_return *f;
    }
  }
  co_return std::unexpected(io::error::not_connected);
#else
  co_return co_await find_function(hc, ex, t.root, scratch);
#endif
}

// The function's link notifications (ECM's NETWORK_CONNECTION), read by nic.run, reach
// DHCP and mDNS as the virtio composition's link interrupts do. The ECM driver records
// them; this looks at the record every 250 ms. `events` counts the changes passed on.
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

// The "ecm" and "dwc2" counter groups.
template <class Emit, class Nic, class Host>
void report_usb(Emit&& emit, const Nic& nic, const Host& hc) {
  const auto& n = nic.stats();
  const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                  {"tx_frames", n.tx_frames},
                                  {"tx_full", n.tx_full},
                                  {"tx_errors", n.tx_errors},
                                  {"rx_errors", n.rx_errors},
                                  {"rx_runts", n.rx_runts},
                                  {"rx_too_long", n.rx_too_long},
                                  {"link_changes", n.link_changes},
                                  {"notify_errors", n.notify_errors}};
  emit("ecm", std::span<const telemetry::counter>(v));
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
