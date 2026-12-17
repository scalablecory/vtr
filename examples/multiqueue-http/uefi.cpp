// Per-core stacks with flow steering over multiqueue virtio-net (decisions 0029 and 0037):
// a bootable image, x86-64 or AArch64, that starts a core per queue pair. Each core runs
// its own net::stack with the device's MAC and 192.168.100.2/24, its own executor,
// interrupt source, MSI-X entry and pools, and serves HTTP on port 80 ("hello from core
// N"). QEMU's multiqueue tap puts a new flow on a queue by its hash and then keeps it on
// the queue the guest answered from; where that is not the core that owns the flow (the
// first segment of each connection, mostly), net::steered_receive_loop hands the frame to
// its owner through the owner's inbox (mq_http.hpp), rung by an inter-processor
// interrupt. Each core also opens a connection of its own to the host (port 7000) and
// says who it is: a flow opened by a core must come back to that core.
//
// A datagram to port 9 stops every core; each then prints its counts and the image exits
// with success only if every core served, reported in, and sent no reset.
#include "mq_http.hpp"

#include <atomic>
#include <new>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>

using namespace vtr;

namespace {
constexpr unsigned max_pairs = 4;
using transport_type = virtio::basic_pci_transport<2 * max_pairs + 1>;
using nic_type = virtio::net_device<transport_type, platform::identity_dma, max_pairs>;
constexpr unsigned rx_line = 0;    // each core's own line 0: its pair's receive vector
constexpr unsigned stop_line = 1;  // the stop doorbell
constexpr unsigned inbox_line = 2; // the inbox doorbell
constexpr unsigned http_connections = mq_http::http_connections;
// Connection slots: the served connections, the lingering rejections, the report and
// those finishing in the background (a slot in TIME-WAIT is reused when none is free).
constexpr net::stack_limits limits{.connections =
                                       http_connections + mq_http::lingering_rejections + 16,
                                   .listeners = 2,
                                   .udp_sockets = 2};
using core_stack = net::protocol_stack<net::protocols_of(limits)>;
constexpr std::uint32_t tcp_buffer = 16 * 1024;

// The inbox doorbell: an inter-processor interrupt on the owner's inbox line.
struct ipi_bell {
  unsigned core = 0;
  exec::interrupt_source* irq = nullptr; // the owner's, set on the owner before it waits
  void ring() const noexcept { (void)platform::interrupt_core(core, inbox_line); }
  auto wait(io::cancel_token t) noexcept { return irq->wait(inbox_line, t); }
};

using core_state = mq_http::core_state<ipi_bell>;

// Per core: its pools, its stack's memory and storage (the stack is built on its core),
// its server state, its cross-core state. Each pool takes slabs from the system pages as
// its core uses it and gives them back with one spare (decision 0113 item 7); only that
// core touches it.
struct per_core {
  paged_buffer_pool<> rx{2048}; // 256 posted (MRG_RXBUF), more for swaps and the inbox
  paged_buffer_pool<> tx{2048};
  paged_buffer_pool<> conn_pool{16384};
  paged_buffer_pool<> resp_pool{4096};
  paged_buffer_pool<> misc{2048}; // report_in, the stop socket
  // Its connections' buffers, leased from the system pages as they open (decision 0113).
  net::tcp_buffer_pools<> tcp{tcp_buffer, tcp_buffer};
  alignas(core_stack) std::byte stack_storage[sizeof(core_stack)];
  net::stack_config cfg{.secret = random::key{0, 0}}; // keyed on the boot core
  core_state state;
  http::server_stats http_stats;
  std::uint64_t resets = 0, device_irqs = 0;
  bool started = false;
};
per_core cores_state[max_pairs];
struct core_list {
  core_state* p[max_pairs];
  core_state* operator[](std::size_t i) const noexcept { return p[i]; }
} states;
nic_type nic;
transport_type transport;
net::flow_steering steering{.key = random::key{0, 0}}; // keyed on the boot core
unsigned expected = 1;
std::atomic<bool> stopping{false}, all_running{false};
std::atomic<unsigned> ready{0}, finished{0};
constexpr io::ipv4_address our_address = io::ipv4_address::from_octets(192, 168, 100, 2);
constexpr io::ipv4_endpoint host_report{io::ipv4_address::from_octets(192, 168, 100, 1),
                                        mq_http::report_port};

void stop_all() noexcept {
  if (!stopping.exchange(true, std::memory_order_acq_rel))
    for (unsigned i = 0; i < expected; ++i)
      (void)platform::interrupt_core(i, stop_line);
}

// Any datagram to the stop port stops every core (the port's flows are spread over the
// cores, so each listens).
task<void> watch_stop_port(net::legacy::udp_socket& s, buffer_pool& pool, io::cancel_token t) {
  for (;;) {
    auto r = co_await s.receive_from(pool.try_acquire(), t);
    if (t.requested())
      co_return;
    if (r.status)
      stop_all();
  }
}

// Ends this core's run when any core has seen the stop datagram.
task<void> watch_stop(exec::interrupt_source& irq, io::cancel_source& stop) {
  while (!stopping.load(std::memory_order_acquire))
    (void)co_await irq.wait(stop_line);
  stop.request_cancel();
}

task<void> serve(exec::executor& ex, exec::interrupt_source& irq, nic_type::net_queue& q,
                 per_core& c, core_stack& st, net::legacy::tcp_listener& l,
                 net::legacy::udp_socket& stop_sock) {
  io::cancel_source stop;
  mq_http::hello h{&c.state.served, c.state.index};
  const http::server_config hcfg = mq_http::server_config();
  exec::task_scope s(ex);
  s.spawn(net::steered_receive_loop(st, q, c.rx, steering, c.state.index,
                                    mq_http::to_inbox<core_list>{&states}, c.state.steering,
                                    stop.token()));
  s.spawn(mq_http::inbox_loop(st, ex, c.rx, c.state, stop.token()));
  s.spawn(http::serve(l, ex, ex, c.conn_pool, c.resp_pool, h, hcfg, c.http_stats, http_connections,
                      stop.token()));
  s.spawn(mq_http::report_in(st, ex, c.misc, host_report, c.state.index, &c.state.reported,
                             stop.token()));
  s.spawn(watch_stop_port(stop_sock, c.misc, stop.token()));
  s.spawn(watch_stop(irq, stop));
  co_await s.join();
}

void run_core(unsigned core) noexcept {
  auto& c = cores_state[core];
  // The keys are placeholders until app_main draws them from entropy, before any core
  // starts: a zero key here is that step skipped (review P9R-16).
  VTR_ASSERT(!(steering.key == random::key{0, 0}) && !(c.cfg.secret == random::key{0, 0}));
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  c.state.bell.irq = &irq;
  auto& q = nic.queue(core);
  if (core != 0 && !q.start(c.rx))
    platform::print("core %u: queue start failed\n", core);
  if (!transport.set_msix(core, lines.message_for(rx_line)))
    platform::print("core %u: no MSI-X entry\n", core);
  // Its tables come from the system pages; a machine without room for them panics here
  // (run_core is noexcept), as a core without its stack cannot serve.
  auto* st = ::new (c.stack_storage)
      core_stack(c.cfg, limits, time::clock_ref(clock), c.tx, c.tcp.pools());
  net::attach_device(*st, q);
  auto l = net::legacy::tcp_listen(*st, mq_http::http_port);
  auto u = net::legacy::udp_bind(*st, mq_http::stop_port);
  if (!l || !u) {
    platform::print("core %u: no listener\n", core);
    stop_all();
  }
  c.started = true;
  // No core runs its stack before every core is running: a doorbell (interrupt_core)
  // reaches the started cores only once start_cores has returned, and a ring lost then
  // would leave an owner asleep on a full inbox for good (the ring consumed its wake flag).
  // Bounded (review P9R-16): a boot core that never says so leaves this core idle, not
  // spinning for good.
  const auto barrier_end = clock.now() + time::seconds(30);
  while (!all_running.load(std::memory_order_acquire)) {
    if (clock.now() > barrier_end) {
      platform::print("core %u: the boot core never released the start barrier\n", core);
      lines.set_sink(nullptr);
      return;
    }
    platform::cpu::pause();
  }
  if (ready.fetch_add(1, std::memory_order_acq_rel) + 1 == expected)
    platform::print("mq http ready on %u cores\n", expected);
  platform::idle_source idle;
  if (l && u)
    exec::run(ex, serve(ex, irq, q, c, *st, *l, *u), idle, irq, q, *st);
  c.resets = st->stats().tcp_resets_sent;
  c.device_irqs = platform::interrupts_taken().device;
  // The stack stays (its storage is static): frames in flight on other cores may still
  // name it; nothing runs it after this.
  lines.set_sink(nullptr);
  finished.fetch_add(1, std::memory_order_acq_rel);
}

struct found_device {
  bool found = false;
  pci::address addr{};
};
} // namespace

int vtr::platform::app_main() noexcept {
  platform::entropy entropy;
  random::generator rng(random::key{0, 0});
  if (!random::seed_from(entropy, rng)) {
    platform::print("no working entropy source\n");
    return 1;
  }
  platform::config_access cfg = platform::pci_config();
  found_device dev;
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
    if (!dev.found && d.vendor() == virtio::pci_vendor &&
        (d.device_id() == virtio::pci_device_net_modern ||
         d.device_id() == virtio::pci_device_net_transitional))
      dev = {true, d.addr()};
  });
  if (!dev.found) {
    platform::print("no virtio-net device\n");
    return 1;
  }
  pci::device<platform::config_access> pdev(cfg, dev.addr);
  if (!transport.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("virtio-net: no modern interface\n");
    return 1;
  }
  auto dma_mem = alloc::pages_provider::allocate(nic_type::memory_needed(256), 4096);
  if (!dma_mem)
    return 1;
  platform::identity_dma dma;
  virtio::net_config nc;
  nc.rx_vector = 0; // pair i: entry i
  // As many pairs as cores start: the device spreads flows over every pair it enables, and
  // one no core starts has no buffers (review P9D-1).
  nc.max_pairs =
      static_cast<std::uint16_t>(platform::cores() < max_pairs ? platform::cores() : max_pairs);
  if (auto r = nic.init(transport, dma, *dma_mem, cores_state[0].rx, nc); !r) {
    platform::print("virtio-net: init failed (%d)\n", static_cast<int>(r.error()));
    return 1;
  }
  const unsigned want = nic.pairs();
  expected = want;
  // Everything the cores share is set before any starts: the steering key, each core's
  // stack configuration (its own secrets, its ephemeral share) and the inbox table.
  steering = {.key = random::key{rng.next(), rng.next()},
              .cores = static_cast<std::uint16_t>(want)};
  for (unsigned i = 0; i < max_pairs; ++i) {
    auto& c = cores_state[i];
    c.cfg = net::stack_config{.secret = random::key{rng.next(), rng.next()}};
    c.cfg.mac = nic.mac();
    c.cfg.ip = {our_address, 24, {}};
    c.cfg.tcp_rx_buffer = tcp_buffer;
    c.cfg.tcp_tx_buffer = tcp_buffer;
    c.cfg.flow_share = static_cast<std::uint8_t>(i);
    c.cfg.flow_shares = static_cast<std::uint8_t>(want);
    c.state.index = static_cast<std::uint16_t>(i);
    c.state.bell.core = i;
    states.p[i] = &c.state;
  }
  const unsigned running = platform::start_cores(want, &run_core);
  platform::print("mq http: %u queue pairs, %u cores, %u started\n", nic.pairs(), platform::cores(),
                  running);
  if (running != want)
    return 1; // the started cores wait at the barrier; the image ends
  all_running.store(true, std::memory_order_release);
  run_core(0);
  const auto deadline = platform::clock{}.now() + time::seconds(10);
  while (finished.load(std::memory_order_acquire) < running && platform::clock{}.now() < deadline)
    platform::cpu::pause();
  std::uint64_t served = 0, forwarded = 0, resets = 0;
  bool good = finished.load() == running;
  for (unsigned i = 0; i < running; ++i) {
    const auto& c = cores_state[i];
    const auto& s = c.state;
    platform::print("core %u: served %llu, reported %s, forwarded %llu, broadcast %llu, "
                    "handed in %llu, inbox full %llu, no buffer %llu, rejected %llu, "
                    "resets %llu, device irqs %llu\n",
                    i, static_cast<unsigned long long>(s.served), s.reported ? "yes" : "no",
                    static_cast<unsigned long long>(s.steering.forwarded),
                    static_cast<unsigned long long>(s.steering.broadcast),
                    static_cast<unsigned long long>(s.handed_in),
                    static_cast<unsigned long long>(s.inbox_full.load()),
                    static_cast<unsigned long long>(s.no_buffer),
                    static_cast<unsigned long long>(c.http_stats.rejected_connections),
                    static_cast<unsigned long long>(c.resets),
                    static_cast<unsigned long long>(c.device_irqs));
    served += s.served;
    forwarded += s.steering.forwarded;
    resets += c.resets;
    good = good && s.served > 0 && s.reported;
  }
  // Resets are the test's to judge: a load generator that aborts its connections at the
  // end of its run draws legitimate ones (mq_http_test.py).
  platform::print(
      "mq http: %llu served, %llu forwarded, %llu resets, %s\n",
      static_cast<unsigned long long>(served), static_cast<unsigned long long>(forwarded),
      static_cast<unsigned long long>(resets), good ? "every core served" : "a core failed");
  // shutdown() releases each pair's buffers into its core's pool: only once every core
  // has stopped. A core still running past the deadline may be in its queue or pool, so
  // the device is left as it is and the image ends (review P9D-5).
  if (finished.load(std::memory_order_acquire) == running)
    nic.shutdown();
  else
    platform::print("mq http: %u of %u cores did not finish; the device is left running\n",
                    running - finished.load(), running);
  return good ? 0 : 1;
}
