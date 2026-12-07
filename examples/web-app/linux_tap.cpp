// Composition root: Linux process running the native TCP/IP stack on a TAP device driven by
// io_uring. The same stack, DHCP client and app as the bootable image; only the packet
// device and the run loop's blocking source differ. The development vehicle for the no-OS
// path. Usage: web_app_tap --interface tap0 [--port 80] [--hostname vtr]
// [--lease-file path]
#include "app.hpp"
#include "linux_common.hpp"

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/uring/tap.hpp>

using namespace vtr;
namespace lh = web_app::linux_host;

namespace {
fixed_buffer_pool<16384, 40> conn_pool;
fixed_buffer_pool<4096, 40> resp_pool;
fixed_buffer_pool<2048, 16> mdns_pool;
fixed_buffer_pool<2048, 8> dhcp_pool;
fixed_buffer_pool<2048, 256> tx_pool;
// IPv4 reassembly: 4 datagrams in progress, up to 9 KiB each (the largest mDNS message,
// RFC 6762 17).
fixed_buffer_pool<9216, 4> reasm_pool;
fixed_buffer_pool<2048, 128> rx_pool;
alignas(64) std::byte tcp_memory[net::stack::tcp_memory_needed()];

// The lease (address and server) in a small file, so a restart confirms it with
// INIT-REBOOT instead of discovering again. Without --lease-file nothing is stored.
struct file_lease_store {
  const char* path = nullptr;
  std::optional<dhcp::stored_lease> load() noexcept {
    if (!path)
      return std::nullopt;
    std::FILE* f = std::fopen(path, "r");
    if (!f)
      return std::nullopt;
    unsigned a = 0, s = 0; // address and server as 32-bit hex words
    const int n = std::fscanf(f, "%x %x", &a, &s);
    std::fclose(f);
    if (n != 2)
      return std::nullopt;
    return dhcp::stored_lease{io::ipv4_address{a}, io::ipv4_address{s}};
  }
  void save(const dhcp::stored_lease& l) noexcept {
    if (!path)
      return;
    std::FILE* f = std::fopen(path, "w");
    if (!f)
      return;
    std::fprintf(f, "%08x %08x\n", l.address.value, l.server.value);
    std::fclose(f);
  }
  void clear() noexcept {
    if (path)
      std::remove(path);
  }
};

using dhcp_client =
    dhcp::client<net::udp_socket, exec::executor, net::dhcp_host_adapter, file_lease_store>;

struct env {
  exec::executor& ex;
  net::stack& st;
  net::tcp_listener& listener;
  net::udp_socket& mdns;
  dhcp_client& dhcp;
  const char* host;
  net::tcp_listener& discard;
  net::tcp_listener& chargen;

  exec::executor& timers() { return ex; }
  exec::executor& spawner() { return ex; }
  net::tcp_listener& http_listener() { return listener; }
  net::tcp_listener& discard_listener() { return discard; }
  net::tcp_listener& chargen_listener() { return chargen; }
  net::udp_socket& mdns_socket() { return mdns; }
  io::ipv4_address address() const noexcept { return st.interface().address; }
  buffer_pool& conn_pool() { return ::conn_pool; }
  buffer_pool& resp_pool() { return ::resp_pool; }
  buffer_pool& mdns_pool() { return ::mdns_pool; }
  const char* name() const { return "linux-native-tap"; }
  std::int64_t unix_time() const { return web_app::linux_host::unix_time(); }
  const char* hostname() const { return host; }
  random::generator& rng() { return lh::root_rng(); }
  task<void> configure_network(io::cancel_token stop) { co_await dhcp.run(stop); }
};

task<void> report_lease(exec::executor& ex, net::stack& st, io::cancel_token stop) {
  io::ipv4_address last{};
  while (!stop.requested()) {
    if (st.interface().address != last) {
      last = st.interface().address;
      char text[16];
      text[io::format(last, text)] = 0;
      lh::say("address %s\n", text);
    }
    (void)co_await ex.sleep_for(time::milliseconds(50), stop);
  }
}

task<void> main_task(exec::executor& ex, net::stack& st, uring::tap_device& tap,
                     web_app::app<env>& a, io::cancel_source& stop) {
  ex.spawn(lh::watch_signals(ex, stop));
  ex.spawn(net::receive_loop(st, tap, rx_pool, stop.token()));
  ex.spawn(report_lease(ex, st, stop.token()));
  co_await a.run(stop.token());
}
} // namespace

int main(int argc, char** argv) {
  const auto opt = lh::parse(argc, argv);
  lh::install_signals();
  uring::ring ring;
  if (!ring.init())
    return 1;
  uring::monotonic_clock clock;
  exec::fixed_executor<256> ex{time::clock_ref(clock)};
  const io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x01}};
  auto tap = uring::tap_device::open(ring, opt.interface, mac);
  if (!tap) {
    std::fprintf(stderr, "cannot open TAP %s\n", opt.interface);
    return 1;
  }
  net::stack_config cfg{.secret = lh::new_key()};
  cfg.mac = mac;
  net::stack st(cfg, time::clock_ref(clock), tx_pool, tcp_memory);
  net::attach_device(st, *tap);
  st.enable_reassembly(reasm_pool);
  auto listener = st.tcp_listen(opt.port);
  auto mdns_sock = st.udp_bind(mdns::port);
  auto dhcp_sock = st.udp_bind(dhcp::client_port);
  auto discard = st.tcp_listen(opt.discard_port);
  auto chargen = st.tcp_listen(opt.chargen_port);
  if (!listener || !mdns_sock || !dhcp_sock || !discard || !chargen)
    return 1;
  st.join_group(mdns::group);
  net::dhcp_host_adapter host(st);
  dhcp::config dc{.seed = lh::new_key()};
  dc.hostname = opt.hostname;
  // With a lease file, stopping keeps the lease for the next start instead of releasing it.
  dc.release_on_stop = opt.lease_file == nullptr;
  dhcp_client dhcp(*dhcp_sock, ex, host, mac, dhcp_pool, dc, file_lease_store{opt.lease_file});
  env e{ex, st, *listener, *mdns_sock, dhcp, opt.hostname, *discard, *chargen};
  web_app::app<env> a(e);
  lh::say("ready port %u\n", static_cast<unsigned>(opt.port));
  io::cancel_source stop;
  exec::run(ex, main_task(ex, st, *tap, a, stop), ring, st);
  const auto& s = st.stats();
  const telemetry::counter net_c[] = {{"rx_frames", s.rx_frames},
                                      {"tx_frames", s.tx_frames},
                                      {"rx_dropped", s.rx_dropped},
                                      {"tx_dropped", s.tx_dropped},
                                      {"arp_requests", s.arp_requests},
                                      {"icmp_echo", s.icmp_echo},
                                      {"tcp_resets_sent", s.tcp_resets_sent},
                                      {"no_buffer", s.no_buffer}};
  const auto& d = dhcp.stats();
  const telemetry::counter dhcp_c[] = {{"discovers", d.discovers},
                                       {"requests", d.requests},
                                       {"acks", d.acks},
                                       {"naks", d.naks},
                                       {"declines", d.declines}};
  const telemetry::counter http_c[] = {{"requests", a.http_stats.requests},
                                       {"connections", a.http_stats.connections}};
  telemetry::dump("net", net_c, lh::to_stderr, nullptr);
  telemetry::dump("dhcp", dhcp_c, lh::to_stderr, nullptr);
  telemetry::dump("http", http_c, lh::to_stderr, nullptr);
  return 0;
}
