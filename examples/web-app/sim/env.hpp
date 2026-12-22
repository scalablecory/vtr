// The app's environment on the twin's own hosts (board_nic.hpp, board_gem.hpp): the app
// reaches the host's executor, sockets, pools and DHCP client through it, as the images'
// environments do. env.cpp defines it; each board defines report_counters (its groups).
// The Pi boards take the image's environment instead (rpi_app.hpp).
#pragma once

namespace m1_sim {
struct app_host;

struct env {
  app_host* h;
  static constexpr bool address_events = true; // app_host wires the DHCP host's hook
  exec::executor& timers();
  exec::executor& spawner();
  net::legacy::tcp_listener& http_listener();
  net::legacy::udp_socket& mdns_socket();
  io::ipv4_address address() const noexcept;
  bool on_link(io::ipv4_address a) const noexcept;
  buffer_pool& conn_pool();
  buffer_pool& resp_pool();
  buffer_pool& mdns_pool();
  const char* name() const { return "simulated"; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng();
  task<void> configure_network(io::cancel_token stop);
  static constexpr bool stats_route = true;
  template <class Emit>
  void report_counters(Emit&& emit) const;
#ifdef VTR_WEB_APP_SIM_HTTPS
  web_app::https_server<net::legacy::tcp_listener>& https();
  net::legacy::tcp_listener& https_listener();
#endif
};
} // namespace m1_sim
