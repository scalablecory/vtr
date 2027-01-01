// The twin's host for the Hyper-V image (board_hyperv.hpp): the machine under the image's
// composition, and the task that moves frames from the segment to the switch port.
#include "host.hpp"

#include <cstdarg>
#include <vtr/web_host/hyperv_pages.hpp>

namespace m1_sim {
std::string serial;

void print(const char* fmt, ...) noexcept {
  char line[256];
  va_list args;
  va_start(args, fmt);
  const int n = std::vsnprintf(line, sizeof line, fmt, args);
  va_end(args);
  if (n > 0)
    serial.append(line, std::min<std::size_t>(static_cast<std::size_t>(n), sizeof line - 1));
}

namespace {
// The image's record_pages (hyperv_pages.hpp), refused while `refuse`.
io::op_page_source record_pages(bool* refuse) noexcept {
  io::op_page_source heap = web_app::hyperv::record_pages();
  heap.ctx = refuse;
  heap.take = [](void* refused, std::size_t bytes) noexcept -> void* {
    return *static_cast<const bool*>(refused) ? nullptr : alloc::pages::allocate(bytes);
  };
  return heap;
}
} // namespace

app_host::app_host(network& n, std::uint64_t seed)
    : loop(n.w.now()), port(n.seg, mac), rng(random::key{seed, 0x687966}),
      own_ex(time::clock_ref(n.clock)),
      bus(own_ex, host, synic, {}, {}, record_pages(&refuse_records)),
      net_adapter(own_ex, bus, interrupts, 0, shared_pages{&memory, &refuse_shared}, &print),
      disk(own_ex, bus, interrupts, 0, shared_pages{&memory, &refuse_shared}, &print),
      machine(own_ex, rng, &print, device_counters{&net_adapter, &disk}, "Hyper-V, NetVSC",
              twin_pages{&pages}) {
  serial.clear();
  synic.enable_source(hv::vmbus_source, 0x40);
  interrupts.asks_before_sleep();
  // Content the digest can tell apart from zeros or a shift.
  for (std::size_t i = 0; i < medium.stable.size(); ++i)
    medium.stable[i] = static_cast<std::byte>((i / 512 * 131) ^ (i * 7) ^ (i >> 8));
  storage.attach(medium, 0);
  host.add(port_model.device);
  host.add(storage.device);
}

task<void> app_host::bring_up() {
  booted = co_await web_app::hyperv::bring_up(bus, {.vp = 0}, net_adapter, &print, {});
  brought_up = booted == web_app::hyperv::boot::netvsc;
}

void app_host::build_stack(network& n) {
  VTR_ASSERT(machine.build_stack(net_adapter.nic, time::clock_ref(n.clock), tcp_buffers.pools()));
  route_arenas(service->arena_pages, heap);
}

bool app_host::step() {
  loop.follow(own_ex.now());
  hyper.looks();
  bool progress = loop.poll();
  progress |= bus.poll();
  progress |= interrupts.poll();
  progress |= disk.controller.poll();
  progress |= disk.poll();
  progress |= net_adapter.nic.poll();
  progress |= st && net_adapter.poll(); // the image's loop at boot has the device alone
  progress |= watch.poll();
  progress |= pump_frames(port_model.sent, bridge_pool, port, port_failed);
  // The world may sleep after a pass whose polls did nothing: asked here, as the image asks
  // (hyperv.cpp).
  return progress || !interrupts.before_sleep() || hyper.woken();
}

buffer_pool* app_host::pool(resource r) noexcept {
  switch (r) {
  case resource::conn_pool:
    return &machine.conn_pool;
  case resource::resp_pool:
    return &machine.resp_pool;
  case resource::mdns_pool:
    return &machine.mdns_pool;
  case resource::dhcp_pool:
    return &machine.dhcp_pool;
  case resource::tx_pool:
    return &machine.tx_pool;
  case resource::rx_pool:
    return &machine.rx_pool;
  case resource::reasm_pool:
    return &machine.reasm_pool;
  default:
    return nullptr;
  }
}

void app_host::refuse_growth(const buffer_pool* p, bool refuse) noexcept {
  refuse_growth_of({&machine.conn_pool, &machine.resp_pool, &machine.mdns_pool, &machine.dhcp_pool,
                    &machine.tx_pool, &machine.rx_pool, &machine.reasm_pool},
                   p, refuse);
}

void app_host::stall_switch(bool stalled) {
  switch_stalled = stalled;
  if (model::host_channel* const channel = port_model.channel()) {
    channel->paused = true;
    if (!stalled)
      host.resume(*channel);
  }
}

bool app_host::device_clean() const {
  for (const std::string& v : host.violations)
    std::fprintf(stderr, "  the guest broke a rule of the host's: %s\n", v.c_str());
  return host.violations.empty() && hyper.faults == 0;
}

namespace {
// Segment frames to the switch port (the other direction is step()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto r = co_await receive_frame(h.port, h.bridge_pool.try_acquire(), stop, h.port_failed);
    if (!r.status) {
      if (ends_receive_loop(r.status.error()))
        co_return;
      (void)co_await io::pause_until(h.own_ex, h.own_ex.now() + port_retry, stop);
      continue;
    }
    ++h.bridged;
    const auto b = r.buffer.bytes();
    if (!h.switch_stalled)
      h.port_model.arrive(model::frame_bytes(b.begin(), b.end()));
  }
}

// hyperv.cpp's ending as shipped, with a reset that is only counted.
struct ending {
  app_host* host;
  io::cancel_token stop;
  task<void> operator()(web_app::hyperv::adapter_end end) const {
    host->ended = end;
    co_await web_app::hyperv::reset_after(
        host->own_ex, &print, [out = &host->resets] { ++*out; }, stop);
  }
};
} // namespace

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.own_ex.spawn(bridge_in(h, stop));
  co_await web_app::hyperv::serve_to_end(h.machine, h.net_adapter, h.disk, ending{&h, stop}, stop);
}
} // namespace m1_sim
