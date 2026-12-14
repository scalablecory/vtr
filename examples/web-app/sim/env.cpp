// The app's environment on the twin's own hosts (env.hpp), and the TLS build's keys.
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

web_app::https_server<net::legacy::tcp_listener>& env::https() { return h->tls->server; }
net::legacy::tcp_listener& env::https_listener() { return *h->secure; }
#endif

exec::executor& env::timers() { return h->own_ex; }
exec::executor& env::spawner() { return h->own_ex; }
net::legacy::tcp_listener& env::http_listener() { return *h->listener; }
net::legacy::udp_socket& env::mdns_socket() { return *h->mdns; }
io::ipv4_address env::address() const noexcept { return h->st->interface().address; }
bool env::on_link(io::ipv4_address a) const noexcept { return h->st->interface().on_link(a); }
buffer_pool& env::conn_pool() { return h->conn_pool; }
buffer_pool& env::resp_pool() { return h->resp_pool; }
buffer_pool& env::mdns_pool() { return h->mdns_pool; }
random::generator& env::rng() { return h->rng; }
task<void> env::configure_network(io::cancel_token stop) { co_await h->dhcp->run(stop); }
} // namespace m1_sim
