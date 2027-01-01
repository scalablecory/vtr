// The twin's host for the GEM kernel image (board_gem.hpp): its bring-up, as kernel.cpp's
// app_main, and the tasks that move frames between the segment and the GEM's model.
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
    : port(n.seg, mac), rng(random::key{seed, 0x67656d}), own_ex(time::clock_ref(n.clock)),
      dev(dma) { // the model's address is QEMU's -nic mac, `mac`
  const std::size_t need = nic_type::memory_needed(ring, ring);
  dma_mem.resize(need + ring_align);
  auto mem = std::span(dma_mem).subspan(
      (ring_align - reinterpret_cast<std::uintptr_t>(dma_mem.data()) % ring_align) % ring_align,
      need);
  cadence::gem_config nc;
  nc.rx_ring = ring;
  nc.tx_ring = ring;
  nc.pclk_hz = 100'000'000; // the zcu102 tree's pclk (dts/zcu102.dts)
  VTR_ASSERT(nic.init(dev.bus(), dma, mem, rx_pool, n.clock, nc).has_value());
  VTR_ASSERT(nic.mac() == mac); // from specific address 1, as on QEMU
  mdio.emplace(nic.mdio());
  const auto phy_addr = phy::find_c22(*mdio);
  VTR_ASSERT(phy_addr.has_value());
  phy_dev.emplace(*mdio, *phy_addr);
  VTR_ASSERT(web_app::gem::start_phy(*phy_dev, nic).has_value());

  net::stack_config cfg{.secret = random::key{rng.next(), rng.next()}};
  cfg.mac = nic.mac();
  apply_native_config(cfg);
  st.emplace(cfg, native_limits, time::clock_ref(n.clock), tx_pool, tcp_buffers.pools());
  net::attach_device(*st, nic);
  st->enable_reassembly(reasm_pool);
  listener.emplace(*net::legacy::tcp_listen(*st, 80));
  mdns.emplace(st->udp_bind(mdns::port));
  dhcp_sock.emplace(st->udp_bind(dhcp::client_port));
  st->join_group(mdns::group);
  adapter.emplace(*st);
  dhcp::config dc{.seed = random::key{rng.next(), rng.next()}};
  dc.hostname = "vtr";
  dhcp.emplace(*dhcp_sock, own_ex, *adapter, nic.mac(), dhcp_pool, dc);
  net::report_address_loss(*st, *dhcp);
  e.h = this;
  service.emplace(e);
  route_arenas(service->arena_pages, heap);
  adapter->on_change(
      [](void* p) noexcept { static_cast<app_host*>(p)->service->address_changed(); }, this);
  watch.emplace(own_ex, *phy_dev, nic, *dhcp, *service, &print);
}

bool app_host::step() {
  bool progress = false;
  if (dev.line()) { // the image's service_nic: the causes read and cleared
    (void)nic.acknowledge();
    progress = true;
  }
  progress |= nic.poll();
  progress |= pump_frames(dev.sent, bridge_pool, port, port_failed);
  progress |= watch->poll();
  return progress;
}

buffer_pool* app_host::pool(resource r) noexcept {
  switch (r) {
  case resource::conn_pool:
    return &conn_pool;
  case resource::resp_pool:
    return &resp_pool;
  case resource::mdns_pool:
    return &mdns_pool;
  case resource::dhcp_pool:
    return &dhcp_pool;
  case resource::tx_pool:
    return &tx_pool;
  case resource::rx_pool:
    return &rx_pool;
  case resource::reasm_pool:
    return &reasm_pool;
  default:
    return nullptr;
  }
}

void app_host::refuse_growth(const buffer_pool* p, bool refuse) noexcept {
  refuse_growth_of(
      {&conn_pool, &resp_pool, &mdns_pool, &dhcp_pool, &tx_pool, &rx_pool, &reasm_pool}, p, refuse);
}

bool app_host::device_clean() const {
  for (const char* v : dev.violations)
    std::fprintf(stderr, "  the driver broke a device rule: %s\n", v);
  return dev.violations.empty() && dev.s.faults() == 0 && dma.mismatched == 0;
}

namespace {
// Segment frames to the GEM's model (the other direction is step()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await receive_frame(h.port, h.bridge_pool.try_acquire(), stop, h.port_failed);
    if (!c.status) {
      if (ends_receive_loop(c.status.error()))
        co_return;
      (void)co_await io::pause_until(h.own_ex, h.own_ex.now() + port_retry, stop);
      continue;
    }
    ++h.bridged;
    (void)h.dev.deliver(c.buffer.bytes());
  }
}
} // namespace

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.own_ex.spawn(net::receive_loop(*h.st, h.nic, h.rx_pool, stop));
  h.own_ex.spawn(bridge_in(h, stop));
  co_await h.service->run(stop);
}
} // namespace m1_sim
