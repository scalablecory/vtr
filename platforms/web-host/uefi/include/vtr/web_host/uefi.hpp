// The UEFI web host's machine and its hook for services: what `web::run<Api>`
// (<vtr/web/app.hpp>) runs on, and what an image that serves more than a route table runs
// on directly (examples/web-app/uefi.cpp: mDNS, the test services, TLS). The machine, built
// by src/host.cpp: the root generator seeded from the platform's entropy (RDSEED or
// RDRAND, RNDR; the image refuses to start without it), virtio-net on PCI with its MSI-X
// wired to the executor's interrupt source, the native stack, the DHCP client, and the
// console's boot timing, NIC, address and link lines.
//
// A service set `S` is what an image runs on the machine:
//
//   struct my_services {
//     explicit my_services(uefi_host::machine& m);   // binds its sockets on m.stack
//     vtr::task<void> run(io::cancel_token stop);     // serves until stop
//   };
//   int vtr::platform::app_main() noexcept { return uefi_host::run_services<my_services>(); }
//
// Optional members, each found at compile time (absent, nothing of it is built):
//   static constexpr net::stack_limits stack_limits   the stack's tables (default_limits
//                                                     otherwise)
//   static constexpr bool reports_ready = true         S prints its own ready line; the
//                                                     host's, at the first lease, is not
//   void address_changed() noexcept                    after each lease bound or given up
//   void link_changed(bool up) noexcept                after each carrier change, once DHCP
//                                                     has been told
// S is built once, after the machine and before the run loop, and lives as the image; it
// panics when it cannot bind what it serves (the stack is fresh, so that is a sizing bug).
// run_services returns only when the machine cannot start (1); the image then halts.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>

namespace vtr::web::uefi_host {

using nic_type = virtio::net_device<virtio::pci_transport, platform::identity_dma>;

// The stack's tables when the services name none; the TCP buffers below are every
// machine's. Mirrored in examples/web-app/native.hpp (native_limits, native_tcp_rx,
// native_tcp_tx, native_orphan_drain_limit): change both.
inline constexpr net::stack_limits default_limits{.connections = 32,
                                                  .listeners = 4,
                                                  .udp_sockets = 4,
                                                  .arp_pending = 16,
                                                  .reassembly = 4,
                                                  .path_mtus = 8};
inline constexpr std::uint32_t tcp_rx = 128 * 1024;
inline constexpr std::uint32_t tcp_tx = net::default_tcp_buffer;

// The DHCP host: applies the lease to the stack (as net::dhcp_host_adapter does), prints
// the address it gives on the console with the time since power-on, and then tells the
// services (address_changed). Mirrored in examples/web-app/native.hpp
// (notifying_dhcp_host): change both.
class console_dhcp_host : public net::dhcp_host_adapter {
public:
  // `st` must outlive this.
  explicit console_dhcp_host(net::stack& st) noexcept : dhcp_host_adapter(st), stack_(&st) {}
  template <class Lease>
  void bind(const Lease& lease) noexcept {
    dhcp_host_adapter::bind(lease);
    dns_ = lease.dns;
    changed();
  }
  void unbind() noexcept {
    dhcp_host_adapter::unbind();
    dns_ = {};
    changed();
  }
  // The lease's DNS server; unspecified before a lease, after one is given up, or when the
  // lease names none.
  [[nodiscard]] io::ipv4_address dns_server() const noexcept { return dns_; }

private:
  void changed() const noexcept;
  net::stack* stack_;
  io::ipv4_address dns_{}; // the bound lease's DNS server; bind and unbind change it
};

using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, console_dhcp_host>;

// The running machine: what start() brought up, for the image's life.
struct machine {
  exec::executor& ex;
  net::stack& stack;
  dhcp_client& dhcp;
  console_dhcp_host& host;
  nic_type& nic;
  random::generator& rng; // keyed from the platform's entropy before start() returns
  // The host's own pools, for a service set's counters.
  const buffer_pool& tx_pool;
  const buffer_pool& rx_pool;
  const buffer_pool& reasm_pool;
  const buffer_pool& dhcp_pool;

  // A fresh key from the root generator (a seed for a service's own generator).
  [[nodiscard]] random::key new_key() noexcept { return random::key{rng.next(), rng.next()}; }
};

// Every connection's input and response buffers, for the host's server and a service
// set's (examples/web-app's app takes them as its conn_pool and resp_pool).
buffer_pool& conn_pool() noexcept;
buffer_pool& resp_pool() noexcept;

// What the host calls on a service set, type-erased so the run loop stays in src/host.cpp.
struct service_hooks {
  void* services = nullptr;
  void (*address_changed)(void* services) noexcept = nullptr;
  void (*link_changed)(void* services, bool up) noexcept = nullptr;
  bool reports_ready = false; // the services print the ready line; the host prints none
};

// The bring-up in steps (src/host.cpp), for start<Limits>.
namespace detail {
// Seeds the root generator, builds the executor and finds and starts the NIC; false, with
// the reason on the console, when the image cannot start.
bool start_device() noexcept;
// The stack's configuration (a fresh secret, the NIC's address, the TCP buffers), its
// clock, and its transmit pool.
net::stack_config stack_config() noexcept;
time::clock_ref stack_clock() noexcept;
buffer_pool& tx_buffers() noexcept;
// Attaches the NIC to `st`, binds the DHCP socket and builds the DHCP client; null when the
// socket cannot be bound.
machine* finish_start(net::stack& st) noexcept;
} // namespace detail

// Brings the machine up with a stack of `Limits` (see the header comment); null, with the
// reason on the console, when it cannot start. Called once per image.
template <net::stack_limits Limits = default_limits>
machine* start() noexcept {
  using stack_type = net::sized_stack<Limits>;
  static_assert(Limits.reassembly <= default_limits.reassembly,
                "web host: the reassembly pool holds default_limits.reassembly datagrams");
  if (!detail::start_device())
    return nullptr;
  alignas(64) static std::byte tcp_memory[stack_type::tcp_memory_needed(tcp_rx, tcp_tx)];
  static stack_type st(detail::stack_config(), detail::stack_clock(), detail::tx_buffers(),
                       tcp_memory);
  return detail::finish_start(st);
}

// Runs `serving` with the receive loop, the DHCP client and the link watch until it ends,
// calling `hooks` on address and link changes.
void run_loop(machine& running, vtr::task<void> serving, io::cancel_source& stop,
              const service_hooks& hooks) noexcept;

namespace detail {
template <class S>
consteval net::stack_limits limits_of() noexcept {
  if constexpr (requires { S::stack_limits; })
    return S::stack_limits;
  else
    return default_limits;
}
template <class S>
void address_hook(void* s) noexcept {
  static_cast<S*>(s)->address_changed();
}
template <class S>
void link_hook(void* s, bool up) noexcept {
  static_cast<S*>(s)->link_changed(up);
}
} // namespace detail

// Brings the machine up, builds `S` from it and `args`, and runs it (the header comment).
template <class S, class... Args>
  requires std::constructible_from<S, machine&, Args&&...> &&
           requires(S& s, io::cancel_token stop) {
             { s.run(stop) } -> std::same_as<vtr::task<void>>;
           }
int run_services(Args&&... args) {
  machine* m = start<detail::limits_of<S>()>();
  if (m == nullptr)
    return 1;
  static S s(*m, std::forward<Args>(args)...);
  service_hooks hooks{.services = &s};
  if constexpr (requires { s.address_changed(); })
    hooks.address_changed = &detail::address_hook<S>;
  if constexpr (requires { s.link_changed(true); })
    hooks.link_changed = &detail::link_hook<S>;
  if constexpr (requires { S::reports_ready; })
    hooks.reports_ready = S::reports_ready;
  io::cancel_source stop;
  run_loop(*m, s.run(stop.token()), stop, hooks);
  return 0;
}

// Binds a listener or a socket a service set serves; panics when it cannot (the header
// comment).
net::legacy::tcp_listener listen_or_panic(net::stack& st, std::uint16_t port) noexcept;
net::legacy::udp_socket bind_or_panic(net::stack& st, std::uint16_t port) noexcept;

} // namespace vtr::web::uefi_host
