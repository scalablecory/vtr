// The UEFI web host's machine and its hook for services: what `web::run<Api>`
// (<vtr/web/app.hpp>) runs on, and what the host's option set (uefi_services.hpp; its
// application examples/web-app/uefi.cpp) and any other service set run on. The machine, built
// by src/host.cpp and the NIC's start: the root generator seeded from the platform's
// entropy (RDSEED or RDRAND, RNDR; the image refuses to start without it), the NIC on PCI
// with its MSI-X wired to the executor's interrupt source, the native stack, the DHCP
// client, and the console's boot timing, NIC, address and link lines.
//
// The NIC is a template parameter, chosen at compile time, so an image holds one NIC's
// driver alone (decision 0060): `virtio_nic` (<vtr/web_host/virtio_nic.hpp>, x86-64 and
// AArch64), `e1000e_nic` and `igb_nic` (<vtr/web_host/intel_nic.hpp>, x86-64). A NIC type
// `Nic` has
//
//   using device = ...;   // a packet device with mac() and link_changed() (net/device.hpp)
//   static started_nic<device> start(const nic_wiring& wiring) noexcept;
//
// where start finds the device on PCI, routes its receive vector to nic_line and its
// link-state vector (when it has one) to link_line through `wiring.lines`, initializes it
// with `wiring.rx_pool` as its receive pool, prints its console line, and returns the
// device, which lives as the image; or prints why and returns a null device.
//
// A NIC type that finds its device at boot (decision 0208) may have two members more, each
// found at compile time:
//
//   template <auto Edit> void device::attach_to(net::stack& st) noexcept;
//       attaches what it found, as net::attach_device (Edit null) or attach_device<Edit> does
//   template <bool Timed, class M> static void run(M& m, vtr::task<void> serving,
//                                                  io::cancel_source& stop) noexcept;
//       the run loop of `m`, a nic_machine, on what it found, in place of detail::main_task's;
//       with `Timed`, its idle waits timed into web_host::host_busy_meter as run_loop's are
//
// A service set `S` is what an image runs on the machine:
//
//   struct my_services {
//     explicit my_services(uefi_host::nic_machine<virtio_nic>& m); // or machine&
//     vtr::task<void> run(io::cancel_token stop);                    // serves until stop
//   };
//   int vtr::platform::app_main() noexcept {
//     return uefi_host::run_services<my_services, uefi_host::virtio_nic>();
//   }
//
// Optional members, each found at compile time (absent, nothing of it is built):
//   static constexpr net::stack_protocols stack_protocols   the protocols the stack links
//                                                     (protocols_of(default_limits) otherwise)
//   static net::stack_limits stack_limits(const Args&... args) noexcept   the stack's tables,
//                                                     at run time from run_services' arguments
//                                                     (default_limits otherwise)
//   static constexpr bool reports_ready = true         S prints its own ready line; the
//                                                     host's, at the first lease, is not
//   static constexpr bool measures_busy = true         the run loop times its idle waits
//                                                     into web_host::host_busy_meter
//                                                     (<vtr/web_host/busy_meter.hpp>)
//   using dhcp_host = link_local_dhcp_host;          the DHCP client's host type, and so
//                                                     nic_machine<Nic, dhcp_host>, which S is
//                                                     built from (console_dhcp_host otherwise)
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
#include <new>
#include <type_traits>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/web_host/arena_pages.hpp>
#include <vtr/web_host/busy_meter.hpp>
#include <vtr/web_host/host_boot.hpp>
#include <vtr/web_host/host_input.hpp>
#include <vtr/web_host/machine.hpp>

namespace vtr::web_host {
struct limits_report; // <vtr/web_host/limits_report.hpp>
} // namespace vtr::web_host

namespace vtr::web::uefi_host {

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
// Each connection's input and response buffers (conn_pool, resp_pool).
inline constexpr std::uint32_t conn_buffer_bytes = 16384;
inline constexpr std::uint32_t resp_buffer_bytes = 4096;

// The interrupt lines a NIC's start routes its vectors to: receive, and link-state changes.
inline constexpr unsigned nic_line = 0;
inline constexpr unsigned link_line = 1;

// What a NIC's start is given (the header comment): the platform's interrupt lines, the
// receive pool, and the clock for the console line's time since power-on. Each lives as
// the image.
struct nic_wiring {
  platform::interrupt_lines& lines;
  buffer_pool& rx_pool;
  machine_clock& clock;
};

// What a NIC's start returns: the device (null when the image cannot start), and whether
// its link-state vector is wired to link_line (otherwise no link watch runs).
template <class Device>
struct started_nic {
  Device* device = nullptr;
  bool link_irq = false;
};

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

// The DHCP host of a service set with web::link_local (decision 0112 item 8; the set names
// it as its dhcp_host): the client sets the BROADCAST flag while no lease is held, as the
// host may hold a link-local address a server's unicast reply would not reach
// (dhcp::broadcast_host, RFC 2131 4.1). Every other image's host is console_dhcp_host.
// Its probes of a lease go through its own share of the stack's probe series
// (net::probe_series), as the link-local agent's do: a lease's probe replaces the agent's
// series, and neither reads the other's verdict.
class link_local_dhcp_host : public console_dhcp_host {
public:
  // `st` must outlive this.
  explicit link_local_dhcp_host(net::stack& st) noexcept : console_dhcp_host(st), series_(st) {}
  void probe(io::ipv4_address address) noexcept { series_.probe(address); }
  void probe_done() noexcept { series_.done(); }
  [[nodiscard]] bool conflict() const noexcept { return series_.conflict(); }
  template <class Lease>
  void bind(const Lease& lease) noexcept {
    leased_ = true;
    console_dhcp_host::bind(lease);
  }
  void unbind() noexcept {
    leased_ = false;
    console_dhcp_host::unbind();
  }
  [[nodiscard]] bool broadcast_replies() const noexcept { return !leased_; }

private:
  net::probe_series series_;
  bool leased_ = false; // bind sets, unbind clears
};

// The DHCP host of a service set with web::event_log: `Base` (console_dhcp_host or
// link_local_dhcp_host) following the client's exchange (dhcp::state_host) and what it
// waits on (dhcp::wait_host), each passed to the event-log part once it is built (report_to;
// until then, none is). The set names it as its dhcp_host only with the event log, so other
// images build no call.
template <class Base>
class reported_dhcp_host : public Base {
public:
  using changed_fn = void (*)(void* target, dhcp::state from, dhcp::state to,
                              io::ipv4_address address) noexcept;
  // A wait that starts.
  using waits_fn = void (*)(void* target, const dhcp::wait& started) noexcept;
  // `st` must outlive this.
  explicit reported_dhcp_host(net::stack& st) noexcept : Base(st) {}
  // Where the changes and waits go from now on; `target` must outlive the client's run.
  void report_to(void* target, changed_fn changed, waits_fn waits) noexcept {
    target_ = target;
    changed_ = changed;
    waits_ = waits;
  }
  void state_changed(dhcp::state from, dhcp::state to, io::ipv4_address address) noexcept {
    if (changed_ != nullptr)
      changed_(target_, from, to, address);
  }
  void waiting(const dhcp::wait& started) noexcept {
    if (waits_ != nullptr)
      waits_(target_, started);
  }
  // A wait's end: the state change that ends it reports itself (state_changed).
  void waited() noexcept {}

private:
  void* target_ = nullptr;       // the event-log part; set by report_to
  changed_fn changed_ = nullptr; // its hooks; null until report_to
  waits_fn waits_ = nullptr;
};

// The DHCP client over the host `Host` (console_dhcp_host or link_local_dhcp_host).
template <class Host>
using dhcp_client_for = dhcp::client<net::legacy::udp_socket, exec::executor, Host>;
using dhcp_client = dhcp_client_for<console_dhcp_host>;

// The running machine, whatever its NIC and DHCP host: what start() brought up, for the
// image's life.
struct machine {
  exec::executor& ex;
  net::stack& stack;
  console_dhcp_host& host; // the DHCP client's host, whichever type it is
  random::generator& rng;  // keyed from the platform's entropy before start() returns
  // The host's own pools, for a service set's counters.
  const buffer_pool& tx_pool;
  const buffer_pool& rx_pool;
  const buffer_pool& reasm_pool;
  const buffer_pool& dhcp_pool;

  // A fresh key from the root generator (a seed for a service's own generator).
  [[nodiscard]] random::key new_key() noexcept { return random::key{rng.next(), rng.next()}; }
};

// The machine with its NIC `Nic` (the header comment), for a service set's NIC counters, and
// its DHCP client over `Host` (the set's dhcp_host).
template <class Nic, class Host = console_dhcp_host>
struct nic_machine : machine {
  using dhcp_host = Host;
  dhcp_client_for<Host>& dhcp;
  typename Nic::device& nic;
  bool link_irq; // the NIC's link-state vector is wired: the run loop watches it
};

// Every connection's input and response buffers, for the host's server and a service
// set's (examples/web-app's app takes them as its conn_pool and resp_pool).
buffer_pool& conn_pool() noexcept;
buffer_pool& resp_pool() noexcept;
// The request arenas' memory: heap pages of web_host::default_arena_page_bytes taken on
// demand, one spare kept (<vtr/web_host/arena_pages.hpp>).
alloc::arena_memory& arena_memory() noexcept;

// What the host calls on a service set, type-erased so the console's DHCP host stays in
// src/host.cpp.
struct service_hooks {
  void* services = nullptr;
  void (*address_changed)(void* services) noexcept = nullptr;
  void (*link_changed)(void* services, bool up) noexcept = nullptr;
  bool reports_ready = false; // the services print the ready line; the host prints none
};

// The bring-up and run loop in steps (src/host.cpp), for start and run_loop.
namespace detail {
// Seeds the root generator, builds the executor, its interrupt source and the platform's
// interrupt lines; null, with the reason on the console, when the image cannot start.
const nic_wiring* start_platform() noexcept;
// The stack's configuration (a fresh secret, the NIC's address `mac`, the TCP buffers), its
// clock, and its transmit pool.
net::stack_config stack_config(io::mac_address mac) noexcept;
time::clock_ref stack_clock() noexcept;
buffer_pool& tx_buffers() noexcept;
// An IPv6 stack's own configuration (web::ipv6): the RFC 7217 secret, drawn from the root
// generator at each boot (the image keeps nothing across restarts, so its stable addresses
// are stable for one boot), and the reassembly pool, IPv4's too.
net::ipv6_config ipv6_config() noexcept;
// Says on the console that the stack could not be built (the system pages refused its
// tables' run; or print_bad_limits: `limits` are ones its protocols cannot use, a count past
// its slot numbers), for start's null.
void print_no_stack() noexcept;
void print_bad_limits(const net::stack_limits& limits) noexcept;
// What finish_start built: the machine and its DHCP client (both null when it failed).
template <class Host>
struct started_machine {
  machine* base = nullptr;
  dhcp_client_for<Host>* dhcp = nullptr;
};
// Enables reassembly on `st` (the NIC already attached), binds the DHCP socket and builds
// the DHCP client over a `Host` for `mac`; null when the socket cannot be bound. Defined in
// src/host.cpp for console_dhcp_host and link_local_dhcp_host, called once per image.
template <class Host>
started_machine<Host> finish_start(net::stack& st, io::mac_address mac) noexcept;
extern template started_machine<console_dhcp_host> finish_start(net::stack&,
                                                                io::mac_address) noexcept;
extern template started_machine<link_local_dhcp_host> finish_start(net::stack&,
                                                                   io::mac_address) noexcept;
// The receive pool and the executor's interrupt source start_platform built.
buffer_pool& rx_buffers() noexcept;
exec::interrupt_source& interrupts() noexcept;
// The image's executor, for a NIC whose start awaits. After start_platform.
exec::executor& loop_executor() noexcept;
// Attaches `device` to `st`: through its attach_to when it has one (the header comment), else
// as net::attach_device, with `Edit` when given.
template <auto Edit = nullptr, class Device>
void attach_nic(net::stack& st, Device& device) noexcept {
  if constexpr (requires { device.template attach_to<Edit>(st); })
    device.template attach_to<Edit>(st);
  else if constexpr (std::is_null_pointer_v<decltype(Edit)>)
    net::attach_device(st, device);
  else
    net::attach_device<Edit>(st, device);
}
// Installs the running service set's hooks (run_loop), and tells it of a carrier change.
void use_hooks(const service_hooks& hooks) noexcept;
void tell_link(bool up) noexcept;
// The connections' buffers, leased from the pages as connections open (decision 0113): the
// stack's (start, the first call), and with web::metrics the set's list of pools.
inline net::tcp_buffer_pools<>& tcp_pools() noexcept {
  static net::tcp_buffer_pools<> pools(tcp_rx, tcp_tx);
  return pools;
}

// Link-state changes arrive on link_line; carrier loss and return reach DHCP, which
// confirms the lease on return, and then the services.
template <class Device, class Dhcp>
vtr::task<void> watch_link(Device& nic, Dhcp& dhcp, io::cancel_token stop) {
  exec::interrupt_source& irq = interrupts();
  while (!stop.requested()) {
    if (!co_await irq.wait(link_line, stop))
      co_return;
    if (auto up = nic.link_changed()) {
      platform::print("link %s\n", *up ? "up" : "down");
      dhcp.link_changed(*up);
      tell_link(*up);
    }
  }
}

template <class Nic, class Host>
vtr::task<void> main_task(nic_machine<Nic, Host>& m, vtr::task<void> serving,
                          io::cancel_source& stop) {
#ifdef VTR_WEB_HOST_EVENT_LOG
  m.ex.spawn(net::receive_loop(m.stack, m.nic, rx_buffers(), stop.token(), pass_host_input()));
#else
  m.ex.spawn(net::receive_loop(m.stack, m.nic, rx_buffers(), stop.token()));
#endif
  m.ex.spawn(m.dhcp.run(stop.token()));
  if (m.link_irq)
    m.ex.spawn(watch_link(m.nic, m.dhcp, stop.token()));
  co_await std::move(serving);
}
} // namespace detail

// Brings the machine up on `Nic` with a stack linking the protocols `P` and a DHCP client
// over `Host` (see the header comment); null, with the reason on the console, when it cannot
// start (the system pages refuse the tables, or `limits` are ones `P` cannot use). Called
// once per image. The stack is built with `limits`, a run-time value, its tables and its
// connections' buffers from the system pages as connections come.
template <class Nic, net::stack_protocols P = net::protocols_of(default_limits),
          class Host = console_dhcp_host>
nic_machine<Nic, Host>* start(const net::stack_limits& limits) noexcept {
  using stack_type = net::protocol_stack<P>;
  const nic_wiring* wiring = detail::start_platform();
  if (wiring == nullptr)
    return nullptr;
  const started_nic<typename Nic::device> nic = Nic::start(*wiring);
  if (nic.device == nullptr)
    return nullptr;
#ifdef VTR_WEB_HOST_EVENT_LOG
  // For the event log's boot timeline (host_boot.hpp): when the NIC came up.
  if constexpr (requires { nic.device->link_up(); })
    note_nic(detail::stack_clock().now(), nic.device->link_up());
  else
    note_nic(detail::stack_clock().now(), true);
#endif
  const net::tcp_pools tcp_buffers = detail::tcp_pools().pools();
  alignas(stack_type) static std::byte stack_place[sizeof(stack_type)];
  stack_type* built = nullptr;
  try {
    if constexpr (P.ipv6)
      built = ::new (stack_place)
          stack_type(detail::stack_config(nic.device->mac()), limits, detail::ipv6_config(),
                     detail::stack_clock(), detail::tx_buffers(), tcp_buffers);
    else
      built =
          ::new (stack_place) stack_type(detail::stack_config(nic.device->mac()), limits,
                                         detail::stack_clock(), detail::tx_buffers(), tcp_buffers);
  } catch (const vtr::invalid_argument&) {
    detail::print_bad_limits(limits);
    return nullptr;
  } catch (const vtr::failure&) {
    detail::print_no_stack();
    return nullptr;
  }
  stack_type& st = *built; // lives as the image: never destroyed
  detail::attach_nic(st, *nic.device);
  const detail::started_machine<Host> base = detail::finish_start<Host>(st, nic.device->mac());
  if (base.base == nullptr)
    return nullptr;
  static nic_machine<Nic, Host> running{*base.base, *base.dhcp, *nic.device, nic.link_irq};
  return &running;
}

// Runs `serving` with the receive loop, the DHCP client and the link watch until it ends,
// calling `hooks` on address and link changes; with `Timed`, its idle waits timed into
// web_host::host_busy_meter (a NIC with its own run loop times its own: the header comment).
template <bool Timed = false, class Nic, class Host>
void run_loop(nic_machine<Nic, Host>& running, vtr::task<void> serving, io::cancel_source& stop,
              const service_hooks& hooks) noexcept {
  detail::use_hooks(hooks);
  if constexpr (requires { Nic::template run<Timed>(running, std::move(serving), stop); }) {
    Nic::template run<Timed>(running, std::move(serving), stop);
  } else if constexpr (Timed) {
    web_host::timed_idle<platform::idle_source> idle({}, web_host::host_busy_meter(),
                                                     detail::stack_clock());
    exec::run(running.ex, detail::main_task(running, std::move(serving), stop), idle,
              detail::interrupts(), running.nic, running.stack);
  } else {
    platform::idle_source idle;
    exec::run(running.ex, detail::main_task(running, std::move(serving), stop), idle,
              detail::interrupts(), running.nic, running.stack);
  }
}

namespace detail {
template <class S>
consteval net::stack_protocols protocols_of() noexcept {
  if constexpr (requires { S::stack_protocols; })
    return S::stack_protocols;
  else
    return net::protocols_of(default_limits);
}
template <class S, class... Args>
net::stack_limits limits_of(const Args&... args) noexcept {
  if constexpr (requires { S::stack_limits(args...); })
    return S::stack_limits(args...);
  else
    return default_limits;
}
// The DHCP host `S` names (dhcp_host), or console_dhcp_host.
template <class S>
struct dhcp_host_of {
  using type = console_dhcp_host;
};
template <class S>
  requires requires { typename S::dhcp_host; }
struct dhcp_host_of<S> {
  using type = typename S::dhcp_host;
};
template <class S>
void address_hook(void* s) noexcept {
  static_cast<S*>(s)->address_changed();
}
template <class S>
void link_hook(void* s, bool up) noexcept {
  static_cast<S*>(s)->link_changed(up);
}
} // namespace detail

// Brings the machine up on `Nic`, builds `S` from it and `args`, and runs it (the header
// comment).
template <class S, class Nic, class... Args>
  requires std::constructible_from<S, nic_machine<Nic, typename detail::dhcp_host_of<S>::type>&,
                                   Args&&...> &&
           requires(S& s, io::cancel_token stop) {
             { s.run(stop) } -> std::same_as<vtr::task<void>>;
           }
int run_services(Args&&... args) {
  using host_type = typename detail::dhcp_host_of<S>::type;
  nic_machine<Nic, host_type>* m =
      start<Nic, detail::protocols_of<S>(), host_type>(detail::limits_of<S>(args...));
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
  run_loop<requires { requires S::measures_busy; }>(*m, s.run(stop.token()), stop, hooks);
  return 0;
}

// Binds a listener a service set serves; panics when it cannot (the header comment).
net::legacy::tcp_listener listen_or_panic(net::stack& st, std::uint16_t port) noexcept;
// The same for a dual-stack listener (IPv6 connections, and IPv4 ones seen mapped) on a
// stack with IPv6.
net::legacy::tcp6_listener listen6_or_panic(net::stack& st, std::uint16_t port) noexcept;

// The ready line of a service set that reports its own (reports_ready): "ready:
// <hostname>.local serving HTTP[ and HTTPS] at <ms> ms since power-on", printed at the
// first call and again whenever a call names another hostname (a conflict's rename, RFC
// 6762 9), never twice in a row for one name (the mDNS part calls it each time its name is
// announced).
void print_ready(const char* hostname, bool https) noexcept;

// The boot report of a service set's limits (decision 0113 item 15): the connection and
// request-head limits and the memory they imply at worst, by what holds it, beside the RAM
// the firmware's map gave (`report.present` is set here), flagged when the worst case is
// past it. Reported, not refused: memory is taken as connections come, and past it a
// connection is refused as back-pressure (a SYN dropped, a 503).
void print_limits(web_host::limits_report report) noexcept;
// The same with web::h3: its QUIC connections' slots (`h3_bytes`) are a part of their own
// and of the worst case (decision 0116 amendment A6). Apart so a set without web::h3 links
// none of it.
void print_limits(web_host::limits_report report, std::uint64_t h3_bytes) noexcept;

} // namespace vtr::web::uefi_host
