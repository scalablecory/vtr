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
      dev(dma), fn(function_options()),
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
      c(hc, own_ex, rng, &print, sd_counters{&sd}, twin_pages{&pages}) {
#else
      c(hc, own_ex, rng, &print, {}, twin_pages{&pages}) {
#endif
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
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  // The card's first blocks: content the digest can tell apart from zeros or a shift.
  for (std::uint32_t lba = 0; lba < 16; ++lba)
    for (std::uint32_t j = 0; j < 512; ++j)
      sc.block(lba)[j] = static_cast<std::byte>((lba * 131) ^ (j * 7) ^ (j >> 8));
  sdev.inserted = sd_card_inserted;
  sc.removed = !sd_card_inserted;
  sdhci::options o;
  o.base_clock_hz = 250'000'000; // the tree's clock for the BCM2837's EMMC block
  o.card_detect_broken = true;
  VTR_ASSERT(sdhc.init(sdev.bus(), time::clock_ref(n.clock), o).has_value());
#endif
}

#if defined(VTR_WEB_APP_BOARD_RPI_3B)
bool sd_card_inserted = true;

task<void> app_host::bring_up() {
  co_await c.bring_up();
  co_await sd.read_at_boot(c.conn_pool.try_acquire(), &print);
}
#endif

void app_host::build_stack(network& n) {
  VTR_ASSERT(c.build_stack(time::clock_ref(n.clock), tcp_buffers.pools()));
  route_arenas(c.a->arena_pages, heap);
}

bool app_host::step() {
  bool progress = hc.poll();
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  progress |= sdhc.poll(); // the image's SD interrupt
#endif
  progress |= pump_frames(fn.from_host, bridge_pool, port, port_failed);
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

void app_host::refuse_growth(const buffer_pool* p, bool refuse) noexcept {
  refuse_growth_of({&c.conn_pool, &c.resp_pool, &c.mdns_pool, &c.dhcp_pool, &c.tx_pool, &c.rx_pool,
                    &c.reasm_pool, &c.usb_pool},
                   p, refuse);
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
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  for (const char* v : sdev.violations)
    std::fprintf(stderr, "  the driver broke an SDHCI rule: %s\n", v);
  for (const char* v : sc.violations)
    std::fprintf(stderr, "  the driver broke a card rule: %s\n", v);
  function_clean =
      function_clean && sdev.violations.empty() && sc.violations.empty() && sdev.s.faults() == 0;
#endif
  return dev.violations.empty() && dev.s.faults() == 0 && dev.toggle_mismatches == 0 &&
         dma.mismatched == 0 && function_clean;
}

namespace {
// Segment frames to the function (the other direction is step()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto r = co_await receive_frame(h.port, h.bridge_pool.try_acquire(), stop, h.port_failed);
    if (!r.status) {
      if (ends_receive_loop(r.status.error()))
        co_return;
      (void)co_await io::pause_until(h.own_ex, h.own_ex.now() + port_retry, stop);
      continue;
    }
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
