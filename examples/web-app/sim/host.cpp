// The simulated twin's application host (host.hpp): its construction, the app's environment
// and the tasks that move frames and link changes between the device model and the app.
#include "host.hpp"

namespace m1_sim {

#ifdef VTR_WEB_APP_SIM_HTTPS
crypto::hmac_drbg make_drbg(random::seeded_source& s) {
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s)});
  VTR_ASSERT(d.has_value());
  return std::move(*d);
}
web_app::tls_signer test_key() {
  std::array<std::byte, 32> d{};
  for (std::size_t i = 0; i < d.size(); ++i)
    d[i] = static_cast<std::byte>(web_app::credentials::key[i]);
  auto k = web_app::tls_signer::from_private(d);
  VTR_ASSERT(k.has_value());
  return std::move(*k);
}
#endif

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
  tcp_mem.resize(native_stack::tcp_memory_needed(cfg));
  st.emplace(cfg, time::clock_ref(n.clock), tx_pool, tcp_mem);
  net::attach_device(*st, nic);
  st->enable_reassembly(reasm_pool);
  st->use_segmentation(tso_pool);
  listener.emplace(*st->tcp_listen(80));
  mdns.emplace(*st->udp_bind(mdns::port));
  dhcp_sock.emplace(*st->udp_bind(dhcp::client_port));
  st->join_group(mdns::group);
  adapter.emplace(*st);
  dhcp::config dc{.seed = random::key{rng.next(), rng.next()}};
  dc.hostname = "vtr";
  dhcp.emplace(*dhcp_sock, own_ex, *adapter, mac, dhcp_pool, dc);
  net::report_address_loss(*st, *dhcp);
#ifdef VTR_WEB_APP_SIM_HTTPS
  tls = std::make_unique<server_tls>(seed, own_ex);
  secure.emplace(*st->tcp_listen(443));
#endif
  e.h = this;
  a.emplace(e);
  // As the images do: the address reaches the responder from the DHCP host, not a poll.
  adapter->on_change([](void* p) noexcept { static_cast<app_host*>(p)->a->address_changed(); },
                     this);
}

exec::executor& env::timers() { return *h->ex; }
exec::executor& env::spawner() { return *h->ex; }
net::tcp_listener& env::http_listener() { return *h->listener; }
net::udp_socket& env::mdns_socket() { return *h->mdns; }
io::ipv4_address env::address() const noexcept { return h->st->interface().address; }
bool env::on_link(io::ipv4_address a) const noexcept { return h->st->interface().on_link(a); }
buffer_pool& env::conn_pool() { return h->conn_pool; }
buffer_pool& env::resp_pool() { return h->resp_pool; }
buffer_pool& env::mdns_pool() { return h->mdns_pool; }
random::generator& env::rng() { return h->rng; }
task<void> env::configure_network(io::cancel_token stop) { co_await h->dhcp->run(stop); }
#ifdef VTR_WEB_APP_SIM_HTTPS
web_app::https_server<net::tcp_listener>& env::https() { return h->tls->server; }
net::tcp_listener& env::https_listener() { return *h->secure; }
#endif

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

// Segment frames to the device model (the other direction is pump()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await h.port.receive(h.bridge_pool.try_acquire(), stop);
    if (!c.status)
      co_return;
#ifndef VTR_WEB_APP_SIM_INTEL
    h.dev->rx_flags =
        h.vouch_all || l4_checksum_valid(c.buffer.bytes()) ? virtio::net_hdr::data_valid : 0;
#endif
    (void)h.dev->deliver(c.buffer.bytes());
  }
}

// What the bootable image does on a config-change interrupt, here by polling.
task<void> watch_link(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    if (!co_await h.ex->sleep_for(milliseconds(100), stop))
      co_return;
    if (auto up = h.nic.link_changed()) {
      ++h.link_events;
      h.dhcp->link_changed(*up);
      h.a->responder.link_changed(*up);
    }
  }
}
} // namespace

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.ex->spawn(net::receive_loop(*h.st, h.nic, h.rx_pool, stop));
  h.ex->spawn(bridge_in(h, stop));
  h.ex->spawn(watch_link(h, stop));
  co_await h.a->run(stop);
}
} // namespace m1_sim
