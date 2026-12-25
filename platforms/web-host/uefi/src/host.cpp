// The UEFI web host's machine (include/vtr/web_host/uefi.hpp), whatever its NIC: entropy,
// the executor and its interrupt lines, the pools, the native stack's configuration, the
// DHCP client, the console and the hooks; and the fetcher's parts
// (include/vtr/web_host/uefi_routes.hpp). The NIC's bring-up is its own type's
// (virtio_nic.cpp, intel_nic.hpp), and the run loop a template in the header, so this file
// names no NIC driver.
#include <string_view>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/limits_report.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_routes.hpp>

using namespace vtr;

namespace vtr::web::uefi_host {
namespace {

// Every pool takes slabs from the system pages as it is used and gives them back with one
// spare (decision 0113 item 7), so an idle machine holds what it uses; the connection limit
// and the stack's tables bound them, not the pools.
paged_buffer_pool<> conn_buffers{conn_buffer_bytes};
paged_buffer_pool<> resp_buffers{resp_buffer_bytes};
// The request arenas' memory (web_host::arena_pages' policy): pages of the default size
// from the heap, which takes them from the chunked page heap on demand, one spare kept.
alloc::arena_memory arena_pages{.page_bytes = web_host::default_arena_page_bytes};
paged_buffer_pool<> dhcp_pool{2048};
paged_buffer_pool<> tx_pool{2048};
paged_buffer_pool<> reasm_pool{9216};
// 256 posted to the device (a ring or queue of 256 descriptors), more for swaps.
paged_buffer_pool<> rx_pool{2048};

// The fetcher's pools (fetcher_for, fetcher_pools_of), built at the first call of
// fetch_storage: only an
// image whose table fetches links them or their initialization.
struct fetch_pools {
  paged_buffer_pool<> resolver{2048};
  paged_buffer_pool<> client{8192}; // two per get: request and response
};
fetch_pools& fetch_storage() noexcept {
  static fetch_pools pools;
  return pools;
}

// Keyed from the platform's entropy in start_platform() before anything draws from it.
random::generator root_rng(random::key{0, 0});
random::key new_key() noexcept { return random::key{root_rng.next(), root_rng.next()}; }

long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

// What start_platform() built, for the rest of the bring-up and the run loop.
machine_clock* clock_in_use = nullptr;
exec::executor* executor_in_use = nullptr;
exec::interrupt_source* irq_in_use = nullptr;
machine* running = nullptr;
service_hooks hooks_in_use{}; // the running service set's, from run_loop
bool reported_ready = false;  // the lease's ready line printed (no mDNS ready line)
// The name the last mDNS ready line gave (print_ready; empty before the first), the size
// of the responder's label.
char ready_name[64] = {};

} // namespace

void console_dhcp_host::changed() const noexcept {
  const io::ipv4_address address = stack_->interface().address;
  const long long now = running != nullptr ? ms(running->ex.now()) : 0;
  if (address == io::ipv4_address{}) {
    platform::print("address given up\n");
  } else {
    char text[16];
    text[io::format(address, text)] = 0;
    platform::print("address %s at %lld ms since power-on\n", text, now);
    if (!hooks_in_use.reports_ready && !std::exchange(reported_ready, true))
      platform::print("ready: serving HTTP on http://%s/ at %lld ms since power-on\n", text, now);
  }
  if (hooks_in_use.address_changed != nullptr)
    hooks_in_use.address_changed(hooks_in_use.services);
}

buffer_pool& conn_pool() noexcept { return conn_buffers; }
buffer_pool& resp_pool() noexcept { return resp_buffers; }
alloc::arena_memory& arena_memory() noexcept { return arena_pages; }

namespace detail {

const nic_wiring* start_platform() noexcept {
  platform::print_boot_timing();
  platform::entropy entropy;
  if (!random::seed_from(entropy, root_rng)) {
    platform::print("no working entropy source (RDSEED/RDRAND, RNDR)\n");
    return nullptr;
  }
  static machine_clock clock; // the platform's, or one found now (machine.hpp)
  static exec::executor ex{clock_of(clock)};
  static exec::interrupt_source irq(ex);
  // The machine services through their HAL concepts (decision 0025).
  static platform::interrupt_lines lines;
  lines.set_sink(&irq);
  clock_in_use = &clock;
  executor_in_use = &ex;
  irq_in_use = &irq;
  static const nic_wiring wiring{lines, rx_pool, clock};
  return &wiring;
}

net::stack_config stack_config(io::mac_address mac) noexcept {
  net::stack_config scfg{.secret = new_key()};
  scfg.mac = mac;
  scfg.tcp_rx_buffer = tcp_rx;
  scfg.tcp_tx_buffer = tcp_tx;
  scfg.tcp_orphan_drain_limit = time::seconds(2);
  return scfg;
}

time::clock_ref stack_clock() noexcept { return clock_of(*clock_in_use); }

buffer_pool& tx_buffers() noexcept { return tx_pool; }

net::ipv6_config ipv6_config() noexcept {
  // reasm_pool's 9216-byte leases are over net::ipv6_min_reassembly_lease (the stack checks).
  return net::ipv6_config{.stable_secret = new_key(), .reassembly = reasm_pool};
}

void print_no_stack() noexcept { platform::print("no memory for the network stack's tables\n"); }

void print_bad_limits(const net::stack_limits& limits) noexcept {
  platform::print("the network stack refuses its limits (%llu TCP connections, %llu listeners, "
                  "%llu UDP sockets)\n",
                  static_cast<unsigned long long>(limits.connections),
                  static_cast<unsigned long long>(limits.listeners),
                  static_cast<unsigned long long>(limits.udp_sockets));
}

template <class Host>
started_machine<Host> finish_start(net::stack& st, io::mac_address mac) noexcept {
  st.enable_reassembly(reasm_pool);
  // Kept where it was bound: the image's life.
  static auto dhcp_sock = net::legacy::udp_bind(st, dhcp::client_port);
  if (!dhcp_sock)
    return {};
  static Host host(st);
  dhcp::config dc{.seed = new_key()};
  dc.hostname = "vtr";
  static dhcp_client_for<Host> dhcp(*dhcp_sock, *executor_in_use, host, mac, dhcp_pool, dc);
  net::report_address_loss(st, dhcp);
  static machine m{*executor_in_use, st, host, root_rng, tx_pool, rx_pool, reasm_pool, dhcp_pool};
  running = &m;
  return {&m, &dhcp};
}
// The image's call names one; the linker drops the other.
template started_machine<console_dhcp_host> finish_start(net::stack&, io::mac_address) noexcept;
template started_machine<link_local_dhcp_host> finish_start(net::stack&, io::mac_address) noexcept;
template started_machine<reported_dhcp_host<console_dhcp_host>>
finish_start(net::stack&, io::mac_address) noexcept;
template started_machine<reported_dhcp_host<link_local_dhcp_host>>
finish_start(net::stack&, io::mac_address) noexcept;

buffer_pool& rx_buffers() noexcept { return rx_pool; }

exec::interrupt_source& interrupts() noexcept { return *irq_in_use; }

exec::executor& loop_executor() noexcept { return *executor_in_use; }

void use_hooks(const service_hooks& hooks) noexcept { hooks_in_use = hooks; }

void tell_link(bool up) noexcept {
  if (hooks_in_use.link_changed != nullptr)
    hooks_in_use.link_changed(hooks_in_use.services, up);
}

} // namespace detail

net::legacy::tcp_listener listen_or_panic(net::stack& st, std::uint16_t port) noexcept {
  auto listener = net::legacy::tcp_listen(st, port);
  if (!listener) {
    platform::print("cannot listen on port %u\n", static_cast<unsigned>(port));
    vtr::panic("web host: a service's listener (the stack's listener table is too small)");
  }
  return std::move(*listener);
}

net::legacy::tcp6_listener listen6_or_panic(net::stack& st, std::uint16_t port) noexcept {
  auto listener = net::legacy::tcp6_listen(st, port);
  if (!listener) {
    platform::print("cannot listen on port %u (IPv6)\n", static_cast<unsigned>(port));
    vtr::panic("web host: a service's listener (the stack's listener table is too small)");
  }
  return std::move(*listener);
}

void print_ready(const char* hostname, bool https) noexcept {
  const std::string_view name(hostname);
  if (name == std::string_view(ready_name))
    return;
  ready_name[name.copy(ready_name, sizeof ready_name - 1)] = 0;
  const long long now = running != nullptr ? ms(running->ex.now()) : 0;
  platform::print("ready: %s.local serving %s at %lld ms since power-on\n", hostname,
                  https ? "HTTP and HTTPS" : "HTTP", now);
}

void print_limits(web_host::limits_report report) noexcept {
  report.present = platform::info().conventional_bytes;
  const auto kib = [](std::uint64_t bytes) {
    return static_cast<unsigned long long>((bytes + 1023) / 1024);
  };
  // hello_qemu_test.py reads this line: change both.
  platform::print("limits: %u connections, request head %u bytes; at worst %llu KiB (tables of "
                  "%llu TCP connections %llu KiB, TCP buffers %llu KiB, HTTP %llu KiB, bodies "
                  "%llu KiB, TLS %llu KiB) of %llu MiB of RAM\n",
                  report.connections, static_cast<unsigned>(report.head_bytes), kib(report.total()),
                  static_cast<unsigned long long>(report.tcp_connections), kib(report.tables),
                  kib(report.tcp_buffers), kib(report.http), kib(report.bodies), kib(report.tls),
                  static_cast<unsigned long long>(report.present >> 20));
  if (report.overcommitted())
    platform::print("limits: at worst more than the RAM present: a connection past what memory "
                    "holds is refused (a SYN dropped, a 503)\n");
}

// Mirrored from print_limits(report) above, HTTP/3's slots added: change both.
void print_limits(web_host::limits_report report, std::uint64_t h3_bytes) noexcept {
  report.present = platform::info().conventional_bytes;
  const auto kib = [](std::uint64_t bytes) {
    return static_cast<unsigned long long>((bytes + 1023) / 1024);
  };
  const std::uint64_t total = report.total() + h3_bytes;
  // hello_qemu_test.py reads this line: change both.
  platform::print("limits: %u connections, request head %u bytes; at worst %llu KiB (tables of "
                  "%llu TCP connections %llu KiB, TCP buffers %llu KiB, HTTP %llu KiB, bodies "
                  "%llu KiB, TLS %llu KiB, HTTP/3 %llu KiB) of %llu MiB of RAM\n",
                  report.connections, static_cast<unsigned>(report.head_bytes), kib(total),
                  static_cast<unsigned long long>(report.tcp_connections), kib(report.tables),
                  kib(report.tcp_buffers), kib(report.http), kib(report.bodies), kib(report.tls),
                  kib(h3_bytes), static_cast<unsigned long long>(report.present >> 20));
  if (report.present != 0 && total > report.present)
    platform::print("limits: at worst more than the RAM present: a connection past what memory "
                    "holds is refused (a SYN dropped, a 503)\n");
}

fetcher& fetcher_for(machine& m, web_host::dns_hook reports) noexcept {
  fetch_pools& pools = fetch_storage();
  static net::legacy::udp_socket_source sockets(net::udp_socket_source{&m.stack});
  static net::legacy::tcp_stream_source streams(net::tcp_stream_source{&m.stack});
  static base_resolver resolver(sockets, m.ex, pools.resolver, dns::config{.seed = new_key()});
  static resolver_type following(resolver, m.host);
  static connector_type connector(following, streams, m.ex);
  static fetcher fetch(connector, m.ex, pools.client);
  following.report_to(reports);
  return fetch;
}

namespace {

// What fetcher6_for's resolver reads its servers from: the machine's lease and the IPv6
// part's view, both alive as the image.
struct fetch6_sources {
  const machine* running = nullptr;
  const web_host::ipv6_view* view = nullptr;
};
// The DNS servers now (web_host::server_list_fn): the lease's, mapped, then DHCPv6's.
std::size_t fetch6_servers(const void* context,
                           std::span<io::ipv6_address, web_host::max_listed_servers> out) noexcept {
  const auto* from = static_cast<const fetch6_sources*>(context);
  std::size_t count = 0;
  const io::ipv4_address leased = from->running->host.dns_server();
  if (leased != io::ipv4_address{})
    out[count++] = io::ipv6_address::mapped(leased);
  for (const io::ipv6_address& server : from->view->dns_servers())
    if (count < out.size())
      out[count++] = server;
  return count;
}

} // namespace

fetcher6& fetcher6_for(machine& m, web_host::dns_hook reports,
                       const web_host::ipv6_view& view) noexcept {
  fetch_pools& pools = fetch_storage();
  static const fetch6_sources sources{&m, &view};
  static net::legacy::udp6_socket_source sockets(net::udp6_socket_source{&m.stack});
  static net::legacy::tcp6_stream_source streams(net::tcp6_stream_source{&m.stack});
  static base_resolver6 resolver(sockets, m.ex, pools.resolver, dns::config{.seed = new_key()});
  static resolver6_type listed(resolver, &fetch6_servers, &sources);
  static connector6_type connector(listed, streams, m.ex);
  static fetcher6 fetch(connector, m.ex, pools.client);
  listed.report_to(reports);
  return fetch;
}

fetcher_pools fetcher_pools_of() noexcept {
  const fetch_pools& pools = fetch_storage();
  return {pools.resolver, pools.client};
}

} // namespace vtr::web::uefi_host
