// The UEFI web host's machine (include/vtr/web/app.hpp): entropy, virtio-net on PCI with
// MSI-X, the native stack, the DHCP client, the console and the run loop. The bring-up
// follows examples/web-app/uefi.cpp's virtio path and its stack sizes
// (examples/web-app/native.hpp): mirrored there, change both until that file is rebuilt
// on this host.
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/net/device.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>
#include <vtr/web/app.hpp>

using namespace vtr;

// The platform heap backs coroutine frames that fit no fixed block and the requests'
// arenas (http::default_arenas, about 33 KB each with web_host::handler_room).
const std::size_t vtr::platform::heap_bytes = 4u << 20;

namespace vtr::web::uefi_host {
namespace {

using nic_type = virtio::net_device<virtio::pci_transport, platform::identity_dma>;

// The stack's tables and TCP buffers, as examples/web-app/native.hpp's.
constexpr net::stack_limits limits{.connections = 32,
                                   .listeners = 4,
                                   .udp_sockets = 4,
                                   .arp_pending = 16,
                                   .reassembly = 4,
                                   .path_mtus = 8};
using stack_type = net::sized_stack<limits>;
constexpr std::uint32_t tcp_rx = 128 * 1024;
constexpr std::uint32_t tcp_tx = net::default_tcp_buffer;

fixed_buffer_pool<16384, web_host::max_connections + 8> conn_buffers;
fixed_buffer_pool<4096, web_host::max_connections + 8> resp_buffers;
fixed_buffer_pool<2048, 8> dhcp_pool;
fixed_buffer_pool<2048, 256> tx_pool;
fixed_buffer_pool<9216, limits.reassembly> reasm_pool;
// 256 posted to the device (one per descriptor with MRG_RXBUF), the rest for swaps.
fixed_buffer_pool<2048, 384> rx_pool;
alignas(64) std::byte tcp_memory[stack_type::tcp_memory_needed(tcp_rx, tcp_tx)];
constexpr unsigned nic_line = 0;
constexpr unsigned link_line = 1; // virtio config changes (link state)

// Keyed from the platform's entropy in start() before anything draws from it.
random::generator root_rng(random::key{0, 0});
random::key new_key() noexcept { return random::key{root_rng.next(), root_rng.next()}; }

long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }

// What start() built, for run_loop.
struct parts {
  exec::interrupt_source* irq;
  nic_type* nic;
  bool link_irq;
};
parts built{};
machine* running = nullptr;
bool reported_ready = false;

// Link-state changes arrive as config-change interrupts; carrier loss and return reach
// DHCP, which confirms the lease on return.
vtr::task<void> watch_link(exec::interrupt_source& irq, nic_type& nic, dhcp_client& dhcp,
                           io::cancel_token stop) {
  while (!stop.requested()) {
    if (!co_await irq.wait(link_line, stop))
      co_return;
    if (auto up = nic.link_changed()) {
      platform::print("link %s\n", *up ? "up" : "down");
      dhcp.link_changed(*up);
    }
  }
}

vtr::task<void> main_task(machine& m, vtr::task<void> serving, io::cancel_source& stop) {
  m.ex.spawn(net::receive_loop(m.stack, *built.nic, rx_pool, stop.token()));
  m.ex.spawn(m.dhcp.run(stop.token()));
  if (built.link_irq)
    m.ex.spawn(watch_link(*built.irq, *built.nic, m.dhcp, stop.token()));
  co_await std::move(serving);
}

struct found_device {
  bool found = false;
  pci::address addr{};
};

} // namespace

void console_dhcp_host::changed() const noexcept {
  const io::ipv4_address address = stack_->interface().address;
  if (address == io::ipv4_address{}) {
    platform::print("address given up\n");
    return;
  }
  char text[16];
  text[io::format(address, text)] = 0;
  const long long now = running != nullptr ? ms(running->ex.now()) : 0;
  platform::print("address %s at %lld ms since power-on\n", text, now);
  if (!std::exchange(reported_ready, true))
    platform::print("ready: serving HTTP on http://%s/ at %lld ms since power-on\n", text, now);
}

buffer_pool& conn_pool() noexcept { return conn_buffers; }
buffer_pool& resp_pool() noexcept { return resp_buffers; }

machine* start() noexcept {
  platform::print_boot_timing();
  platform::entropy entropy;
  if (!random::seed_from(entropy, root_rng)) {
    platform::print("no working entropy source (RDSEED/RDRAND, RNDR)\n");
    return nullptr;
  }
  static platform::clock clock;
  static exec::executor ex{time::clock_ref(clock)};
  static exec::interrupt_source irq(ex);
  // The machine services through their HAL concepts (decision 0025).
  static platform::interrupt_lines lines;
  lines.set_sink(&irq);

  platform::config_access cfg = platform::pci_config();
  found_device nicdev;
  pci::enumerate(cfg, [&](pci::device<platform::config_access>& d) {
    if (!nicdev.found && d.vendor() == virtio::pci_vendor &&
        (d.device_id() == virtio::pci_device_net_modern ||
         d.device_id() == virtio::pci_device_net_transitional))
      nicdev = {true, d.addr()};
  });
  if (!nicdev.found) {
    platform::print("no virtio-net device\n");
    return nullptr;
  }
  // The transport keeps the device and the configuration access: both live as the image.
  static platform::config_access config = cfg;
  static pci::device<platform::config_access> pdev(config, nicdev.addr);
  static virtio::pci_transport transport;
  if (!transport.probe(pdev, platform::pci_bridge(), platform::mmio{})) {
    platform::print("virtio-net: no modern interface\n");
    return nullptr;
  }
  if (!transport.set_msix(0, lines.message_for(nic_line))) {
    platform::print("virtio-net: no MSI-X\n");
    return nullptr;
  }
  // The device keeps its memory and DMA mapper: they live as the image.
  static auto dma_mem = platform::memory().allocate(nic_type::memory_needed(256), 4096);
  if (!dma_mem)
    return nullptr;
  static platform::identity_dma dma;
  static nic_type nic;
  virtio::net_config nc;
  nc.rx_vector = 0;
  const bool link_irq = transport.set_msix(1, lines.message_for(link_line));
  if (link_irq)
    nc.config_vector = 1;
  if (auto r = nic.init(transport, dma, *dma_mem, rx_pool, nc); !r) {
    platform::print("virtio-net: init failed (%d)\n", static_cast<int>(r.error()));
    return nullptr;
  }
  const auto mac = nic.mac();
  platform::print("virtio-net %02x:%02x:%02x:%02x:%02x:%02x, link %s, at %lld ms since "
                  "power-on\n",
                  mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4],
                  mac.bytes[5], nic.link_up() ? "up" : "down", ms(clock.now()));

  net::stack_config scfg{.secret = new_key()};
  scfg.mac = mac;
  scfg.tcp_rx_buffer = tcp_rx;
  scfg.tcp_tx_buffer = tcp_tx;
  scfg.tcp_orphan_drain_limit = time::seconds(2);
  static stack_type st(scfg, time::clock_ref(clock), tx_pool, tcp_memory);
  net::attach_device(st, nic);
  st.enable_reassembly(reasm_pool);
  // Kept where it was bound: the image's life.
  static auto dhcp_sock = net::legacy::udp_bind(st, dhcp::client_port);
  if (!dhcp_sock)
    return nullptr;
  static console_dhcp_host host(st);
  dhcp::config dc{.seed = new_key()};
  dc.hostname = "vtr";
  static dhcp_client dhcp(*dhcp_sock, ex, host, mac, dhcp_pool, dc);
  net::report_address_loss(st, dhcp);
  built = {&irq, &nic, link_irq};
  static machine m{ex, st, dhcp, host};
  running = &m;
  return &m;
}

fetcher& fetcher_for(machine& m) noexcept {
  static fixed_buffer_pool<2048, 8> resolver_pool;
  static fixed_buffer_pool<8192, 16> client_pool; // two per get: request and response
  static net::legacy::udp_socket_source sockets(net::udp_socket_source{&m.stack});
  static net::legacy::tcp_stream_source streams(net::tcp_stream_source{&m.stack});
  static base_resolver resolver(sockets, m.ex, resolver_pool, dns::config{.seed = new_key()});
  static resolver_type following(resolver, m.host);
  static connector_type connector(following, streams, m.ex);
  static fetcher fetch(connector, m.ex, client_pool);
  return fetch;
}

void run_loop(machine& m, vtr::task<void> serving, io::cancel_source& stop) noexcept {
  platform::idle_source idle;
  exec::run(m.ex, main_task(m, std::move(serving), stop), idle, *built.irq, *built.nic, m.stack);
}

} // namespace vtr::web::uefi_host
