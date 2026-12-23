// The guest's own cost of a frame through the network driver, each way, buffers from a pool
// included. The device is started on the simulated switch port of the tests; then the port
// stands still and this file is the host: it reads each packet's header from the guest's ring
// and answers it, on the same core, and never touches a frame. The guest's signals, which are
// hypercalls, are masked.
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace hv = vtr::hyperv;
namespace model = vtr::hyperv::testing;

namespace {

void require(bool holds) {
  if (!holds)
    std::abort();
}

// The host's ends of the two rings.
struct host_ends {
  hv::ring_header *out = nullptr, *in = nullptr;
  std::uint32_t capacity = 0; // of either, in bytes

  static std::byte* data(hv::ring_header* ring) {
    return reinterpret_cast<std::byte*>(ring) + sizeof *ring;
  }
  void put(std::span<const std::byte> packet) {
    const std::uint32_t at = in->write_index;
    const std::size_t first = std::min<std::size_t>(packet.size(), capacity - at);
    std::memcpy(data(in) + at, packet.data(), first);
    std::memcpy(data(in), packet.data() + first, packet.size() - first);
    __atomic_store_n(&in->write_index, static_cast<std::uint32_t>((at + packet.size()) % capacity),
                     __ATOMIC_RELEASE);
  }
  // Completes every packet the guest has sent.
  void complete() {
    // A header (type 11, 16 bytes of header, 56 of packet), the status, and the trailer.
    std::array<std::uint32_t, 16> answer = {11 | 2u << 16, 7, 0, 0, 108, 1};
    while (out->read_index != out->write_index) {
      std::array<std::uint16_t, 4> head; // type, header and packet length in 8 bytes, flags
      std::memcpy(head.data(), data(out) + out->read_index, sizeof head);
      const std::uint32_t id_at = (out->read_index + 8) % capacity;
      std::memcpy(&answer[2], data(out) + id_at, 8);
      put(std::as_bytes(std::span(answer)));
      out->read_index = (out->read_index + head[2] * 8u + 8u) % capacity;
    }
  }
  void read_everything() { out->read_index = out->write_index; }
};

struct machine {
  static constexpr std::size_t ring_pages = 5; // a header and 16 KiB of data, each way
  model::hypervisor hyper;
  model::virtual_loop loop;
  model::vmbus_host host{hyper, loop};
  model::guest_memory memory{host};
  std::array<hv::page, 2> pages;
  hv::basic_synic<model::access> synic{hv::features{~std::uint64_t{0}, true}, pages[0], pages[1],
                                       model::access{&hyper}};
  vtr::exec::executor ex{vtr::time::clock_ref(loop)};
  std::array<hv::offer_slot, 2> offers;
  std::array<hv::gpadl_slot, 3> gpadls;
  hv::vmbus bus{ex, host, synic, offers, gpadls};
  hv::vmbus_interrupts interrupts{synic};
  model::netvsp port{host};
  hv::netvsc nic{ex, bus, interrupts};
  vtr::fixed_buffer_pool<2048, 64> pool;
  host_ends ends;

  machine() {
    synic.enable_source(hv::vmbus_source, 0x40);
    host.add(port.device);
    vtr::exec::run(ex, start(*this), loop, bus, interrupts, nic);
    port.channel()->paused = true;
    ends.out->interrupt_mask = 1;
  }
  static vtr::task<void> start(machine& all) {
    (void)co_await all.bus.connect({.vp = 0});
    vtr::lease rings = all.memory.take(2 * ring_pages);
    auto* const first = reinterpret_cast<hv::page*>(rings.storage());
    all.ends = {.out = reinterpret_cast<hv::ring_header*>(first),
                .in = reinterpret_cast<hv::ring_header*>(first + ring_pages),
                .capacity = (ring_pages - 1) * sizeof(hv::page)};
    constexpr hv::netvsc_slots slots{.sends = 60, .received = 128, .transfers = 65};
    static_assert(slots.work_bytes() <= sizeof(hv::page) &&
                  slots.record_bytes() <= 3 * sizeof(hv::page));
    require(co_await all.nic.start(
        *all.bus.find_offer(hv::network_class),
        {std::move(rings), all.memory.take(16), all.memory.take(1), all.memory.take(3)},
        {.vp = 0, .out_ring_bytes = ring_pages * sizeof(hv::page), .slots = slots}));
  }
};

// Started once, and never stopped: the port that would answer stands still.
machine& started() {
  static machine* const all = new machine;
  return *all;
}

void send(std::uint64_t n, std::uint32_t bytes, unsigned batch) {
  machine& all = started();
  const std::uint64_t before = all.nic.stats().sent;
  std::uint64_t done = 0;
  for (; done < n; done += batch) {
    for (unsigned i = 0; i < batch; ++i) {
      vtr::lease frame = all.pool.try_acquire();
      frame.commit(bytes);
      require(all.nic.try_transmit(std::move(frame)).has_value());
    }
    all.ends.complete();
    all.nic.poll();
  }
  require(all.nic.stats().sent - before == done);
}

vtr::task<void> receiving(machine& all, std::uint64_t n, std::uint32_t bytes, unsigned batch) {
  constexpr std::uint32_t part = 1806;
  // A header (type 7, 32 bytes of header, 72 of packet), one range, the message, the trailer.
  std::array<std::uint32_t, 20> packet = {
      7 | 4u << 16, 9 | 1u << 16, 0, 0, 0xcafe, 1, bytes + 44, 0, 107, 0};
  for (unsigned i = 0; i < batch; ++i) {
    const std::array<std::uint32_t, 11> message = {1, bytes + 44, 36, bytes};
    std::memcpy(all.port.receive_byte(i * part), message.data(), sizeof message);
  }
  for (std::uint64_t done = 0; done < n; done += batch) {
    for (unsigned i = 0; i < batch; ++i) {
      packet[7] = i * part;
      all.ends.put(std::as_bytes(std::span(packet)));
    }
    all.nic.poll(); // completes the last round's packets as well
    all.ends.read_everything();
    for (unsigned i = 0; i < batch; ++i) {
      const auto got = co_await all.nic.receive(all.pool.try_acquire());
      require(got.status.has_value() && *got.status == bytes);
    }
  }
  all.nic.poll();
  all.ends.read_everything();
}

void receive(std::uint64_t n, std::uint32_t bytes, unsigned batch) {
  vtr::start_detached(receiving(started(), n, bytes, batch)); // each frame is there: no wait
}

} // namespace

BENCHMARK("netvsc: send 60 bytes, one at a time", n) { send(n, 60, 1); }
BENCHMARK("netvsc: send 60 bytes, of 16", n) { send(n, 60, 16); }
BENCHMARK("netvsc: send 1514 bytes, of 16", n) { send(n, 1514, 16); }
BENCHMARK("netvsc: receive 60 bytes, one at a time", n) { receive(n, 60, 1); }
BENCHMARK("netvsc: receive 60 bytes, of 16", n) { receive(n, 60, 16); }
BENCHMARK("netvsc: receive 1514 bytes, of 16", n) { receive(n, 1514, 16); }

VTR_BENCH_MAIN
