// The twin's host for the UEFI images (board_nic.hpp): its construction and the tasks that
// move frames between the segment and the device model.
#include "host.hpp"

namespace m1_sim {

app_host::app_host(network& n, std::uint64_t seed)
    : port(n.seg, mac), rng(random::key{seed, 0x617070}), own_ex(time::clock_ref(n.clock)),
      ex(&own_ex) {
#ifdef VTR_WEB_APP_SIM_INTEL
  device_model::options o;
  o.mac = mac; // what the image reads from receive address 0
  dev = std::make_unique<device_model>(dma, o);
  e1000::nic_config nc;
  nc.rx_ring = 128;
  nc.tx_ring = 128;
  nc.rx_vector = 0; // as the image: receive interrupts re-armed, link changes acknowledged
  nc.link_vector = 1;
  const std::size_t need = nic_type::memory_needed(128, 128);
#else
  device_model::options o;
  dev = std::make_unique<device_model>(o);
  virtio::net_config nc;
  nc.queue_size = 128;
  const std::size_t need = nic_type::memory_needed(128);
#endif
  dma_mem.resize(need + ring_align);
  auto mem = std::span(dma_mem).subspan(
      (ring_align - reinterpret_cast<std::uintptr_t>(dma_mem.data()) % ring_align) % ring_align,
      need);
#ifdef VTR_WEB_APP_SIM_INTEL
  VTR_ASSERT(nic.init(dev->bus(), dma, mem, nic_rx_pool, nc).has_value());
#else
  VTR_ASSERT(nic.init(*dev, dma, mem, nic_rx_pool, nc).has_value());
#endif
  net::stack_config cfg{.secret = random::key{rng.next(), rng.next()}};
  cfg.mac = mac;
  apply_native_config(cfg);
  st.emplace(cfg, native_limits, time::clock_ref(n.clock), tx_pool, tcp_buffers.pools());
  net::attach_device(*st, nic);
  st->enable_reassembly(reasm_pool);
  st->use_segmentation(tso_pool);
#ifdef VTR_WEB_APP_SIM_WAITS
  listener.emplace(buffers.carry(*net::legacy::tcp_listen(*st, 80)));
#else
  listener.emplace(*net::legacy::tcp_listen(*st, 80));
#endif
  mdns.emplace(st->udp_bind(mdns::port));
  dhcp_sock.emplace(st->udp_bind(dhcp::client_port));
  st->join_group(mdns::group);
  adapter.emplace(*st);
  dhcp::config dc{.seed = random::key{rng.next(), rng.next()}};
  dc.hostname = "vtr";
  dhcp.emplace(*dhcp_sock, own_ex, *adapter, mac, dhcp_pool, dc);
  net::report_address_loss(*st, *dhcp);
#ifdef VTR_WEB_APP_SIM_HTTPS
  tls = std::make_unique<server_tls>(seed, own_ex);
  secure.emplace(*net::legacy::tcp_listen(*st, 443));
#endif
  e.h = this;
  a.emplace(e);
  route_arenas(a->arena_pages, heap);
  // As the images do: the address reaches the responder from the DHCP host, not a poll.
  adapter->on_change([](void* p) noexcept { static_cast<app_host*>(p)->a->address_changed(); },
                     this);
}

bool app_host::step() {
  bool progress = nic.poll();
  progress |= pump_frames(dev->sent, bridge_pool, port, port_failed);
  // The image's link-change interrupt (the UEFI web host's watch_link,
  // <vtr/web_host/uefi.hpp>'s detail::watch_link), here checked on every pass.
  if (auto up = nic.link_changed()) {
    ++link_events;
    dhcp->link_changed(*up);
    a->responder.link_changed(*up);
    progress = true;
  }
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
  case resource::nic_rx_pool:
    return &nic_rx_pool;
  case resource::rx_pool:
    return &rx_pool;
  case resource::reasm_pool:
    return &reasm_pool;
  case resource::tso_pool:
    return &tso_pool;
  default:
    return nullptr;
  }
}

void app_host::refuse_growth(const buffer_pool* p, bool refuse) noexcept {
#ifdef VTR_WEB_APP_SIM_WAITS
  if (p == &conn_pool)
    conn_pages.refuse = refuse;
  if (p == &resp_pool)
    resp_pages.refuse = refuse;
#else
  refuse_growth_of({&conn_pool, &resp_pool}, p, refuse);
#endif
  refuse_growth_of(
      {&mdns_pool, &dhcp_pool, &tx_pool, &nic_rx_pool, &rx_pool, &reasm_pool, &tso_pool}, p,
      refuse);
}

namespace {
// Whether a host backend with checksum validation would mark this frame DATA_VALID: an
// unfragmented IPv4 TCP or UDP frame whose transport checksum is right. Corruption on the
// simulated wire must not be vouched for (a real backend checks before it says so). The
// Intel twins vouch for nothing (the driver reports no receive checksum).
[[maybe_unused]] bool l4_checksum_valid(std::span<const std::byte> f) {
  if (f.size() < 14 + 20 || f[12] != std::byte{0x08} || f[13] != std::byte{0x00})
    return false;
  auto pk = ip::parse(f.subspan(14), true);
  if (!pk || pk->h.more_fragments || pk->h.fragment_offset)
    return false;
  if (pk->h.protocol == ip::proto::tcp)
    return tcp::parse(pk->payload, pk->h.source, pk->h.destination, true).has_value();
  if (pk->h.protocol == ip::proto::udp)
    return udp::parse(pk->payload, pk->h.source, pk->h.destination, true).has_value();
  return false;
}

// Segment frames to the device model (the other direction is step()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await receive_frame(h.port, h.bridge_pool.try_acquire(), stop, h.port_failed);
    if (!c.status) {
      if (ends_receive_loop(c.status.error()))
        co_return;
      (void)co_await io::pause_until(*h.ex, h.ex->now() + port_retry, stop);
      continue;
    }
    ++h.bridged;
#ifndef VTR_WEB_APP_SIM_INTEL
    h.dev->rx_flags =
        h.vouch_all || l4_checksum_valid(c.buffer.bytes()) ? virtio::net_hdr::data_valid : 0;
#endif
    (void)h.dev->deliver(c.buffer.bytes());
  }
}
} // namespace

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.ex->spawn(net::receive_loop(*h.st, h.nic, h.rx_pool, stop));
  h.ex->spawn(bridge_in(h, stop));
  co_await h.a->run(stop);
}
} // namespace m1_sim
