// The twin's host for the Raspberry Pi kernel images (board_rpi.hpp): the machine under the
// image's composition, and the tasks that move frames between the segment and the function.
#include "host.hpp"

#include <cstdarg>

namespace m1_sim {
std::string serial;

void print(const char* fmt, ...) noexcept {
  char line[256];
  va_list args;
  va_start(args, fmt);
  const int n = std::vsnprintf(line, sizeof line, fmt, args);
  va_end(args);
  if (n > 0)
    serial.append(line, std::min<std::size_t>(static_cast<std::size_t>(n), sizeof line - 1));
}

app_host::app_host(network& n, std::uint64_t seed)
    : port(n.seg, mac), rng(random::key{seed, 0x727069}), own_ex(time::clock_ref(n.clock)),
      dev(dma), fn(function_options()), c(hc, own_ex, rng, &print) {
#if defined(VTR_WEB_APP_NIC_LAN95XX)
  hub_fn.plug(1, &fn); // the LAN9514's own Ethernet, as on the board
  dev.attach(&hub_fn);
#elif defined(VTR_WEB_APP_BOARD_RPI_3B)
  hub_fn.plug(1, &lan9514_eth); // enumerated, its configurations read, and passed over
  hub_fn.plug(function_port, &fn);
  dev.attach(&hub_fn);
#else
  dev.attach(&fn);
#endif
  VTR_ASSERT(hc.init(dev.bus(), dma).has_value());
}

void app_host::build_stack(network& n) {
  tcp_mem.resize(native_tcp_memory);
  VTR_ASSERT(c.build_stack(time::clock_ref(n.clock), tcp_mem));
}

bool app_host::step() {
  bool progress = hc.poll();
  progress |= pump_frames(fn.from_host, bridge_pool, port);
  progress |= c.link.poll();
  return progress;
}

buffer_pool* app_host::pool(resource r) noexcept {
  switch (r) {
  case resource::conn_pool:
    return &c.conn_pool;
  case resource::resp_pool:
    return &c.resp_pool;
  case resource::mdns_pool:
    return &c.mdns_pool;
  case resource::dhcp_pool:
    return &c.dhcp_pool;
  case resource::tx_pool:
    return &c.tx_pool;
  case resource::rx_pool:
    return &c.rx_pool;
  case resource::reasm_pool:
    return &c.reasm_pool;
  case resource::usb_pool:
    return &c.usb_pool;
  default:
    return nullptr;
  }
}

bool app_host::device_clean() const {
  for (const char* v : dev.violations)
    std::fprintf(stderr, "  the driver broke a device rule: %s\n", v);
  bool function_clean = true;
#if defined(VTR_WEB_APP_NIC_LAN95XX)
  for (const char* v : fn.violations)
    std::fprintf(stderr, "  the driver broke a LAN95xx rule: %s\n", v);
  function_clean = fn.violations.empty();
#endif
  return dev.violations.empty() && dev.s.faults() == 0 && dev.toggle_mismatches == 0 &&
         dma.mismatched == 0 && function_clean;
}

namespace {
// Segment frames to the function (the other direction is step()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto r = co_await h.port.receive(h.bridge_pool.try_acquire(), stop);
    if (!r.status)
      co_return;
    ++h.bridged;
    const auto b = r.buffer.bytes();
    h.fn.to_host.emplace_back(b.begin(), b.end());
  }
}
} // namespace

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.own_ex.spawn(bridge_in(h, stop));
  co_await h.c.serve(stop);
}
} // namespace m1_sim
