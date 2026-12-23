// The guest's own cost of a disk request, from the call to the coroutine's resumption. The disk
// is opened on the simulated storage controller of the tests; then that stands still and this
// file is the host: it reads each packet's header from the guest's ring and answers it, on the
// same core, and never touches the data. The guest's signals, which are hypercalls, are masked.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/hyperv/vmbus.hpp>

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
  // Completes every command the guest has sent, as a success of `bytes`.
  void complete(std::uint32_t bytes) {
    // A header (type 11, 16 bytes of header, 80 of packet), the answer, and the trailer.
    std::array<std::uint32_t, 22> answer = {11 | 2u << 16, 10, 0, 0,    1, 0, 0,
                                            0x01'0034,     0,  0, bytes};
    while (out->read_index != out->write_index) {
      std::array<std::uint16_t, 4> head; // type, header and packet length in 8 bytes, flags
      std::memcpy(head.data(), data(out) + out->read_index, sizeof head);
      const std::uint32_t id_at = (out->read_index + 8) % capacity;
      std::memcpy(&answer[2], data(out) + id_at, 8);
      put(std::as_bytes(std::span(answer)));
      out->read_index = (out->read_index + head[2] * 8u + 8u) % capacity;
    }
  }
};

// Memory that stays: its leases release nothing.
vtr::lease standing(std::span<hv::page> pages) {
  return {pages[0].bytes, static_cast<std::uint32_t>(pages.size_bytes()),
          [](void*, std::byte*) noexcept {}, nullptr};
}

struct machine {
  static constexpr std::size_t ring_pages = 9; // a header and 32 KiB of data, each way
  static constexpr std::size_t data_pages = 64;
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
  model::storvsp port{host};
  model::scsi_disk medium{4096, 512};
  hv::storvsc controller{ex, bus, interrupts};
  hv::storvsc_disk disk{controller, {}};
  std::unique_ptr<hv::page[]> data = std::make_unique<hv::page[]>(data_pages);
  host_ends ends;
  std::uint64_t done = 0; // requests

  machine() {
    synic.enable_source(hv::vmbus_source, 0x40);
    host.add(port.device);
    port.attach(medium, 0);
    vtr::exec::run(ex, start(*this), loop, bus, interrupts, controller);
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
    require(
        co_await all.controller.start(*all.bus.find_offer(hv::scsi_class), std::move(rings),
                                      {.vp = 0, .out_ring_bytes = ring_pages * sizeof(hv::page)}));
    require(co_await all.disk.open(standing({all.data.get(), 1})));
  }
};

// Started once, and never stopped: the host that would answer stands still.
machine& started() {
  static machine* const all = new machine;
  return *all;
}

enum class operation : std::uint8_t { read, write, flush };

// One caller of a queue: a request after another, each resumed by the controller's poll.
vtr::task<void> requests(machine& all, operation what, std::uint64_t n, std::uint32_t pages) {
  const std::uint32_t bytes = pages * 4096;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease data = standing({all.data.get(), pages});
    if (what == operation::read) {
      const auto got = co_await all.disk.read_blocks(i % 1024, bytes / 512, std::move(data));
      require(got.status.has_value() && *got.status == bytes);
    } else if (what == operation::write) {
      data.commit(bytes);
      const auto put = co_await all.disk.write_blocks(i % 1024, std::move(data));
      require(put.status.has_value() && *put.status == bytes);
    } else {
      const auto flushed = co_await all.disk.flush();
      require(flushed.has_value());
    }
    ++all.done;
  }
}

// `n` requests, `depth` of them in flight at a time.
void run(std::uint64_t n, operation what, std::uint32_t pages, unsigned depth) {
  machine& all = started();
  const std::uint64_t each = (n + depth - 1) / depth, goal = all.done + each * depth;
  for (unsigned i = 0; i < depth; ++i)
    vtr::start_detached(requests(all, what, each, pages));
  while (all.done != goal) {
    all.ends.complete(what == operation::flush ? 0 : pages * 4096);
    require(all.controller.poll());
  }
}

} // namespace

BENCHMARK("storvsc: read 4 KiB, one at a time", n) { run(n, operation::read, 1, 1); }
BENCHMARK("storvsc: read 4 KiB, 32 in flight", n) { run(n, operation::read, 1, 32); }
BENCHMARK("storvsc: write 4 KiB, one at a time", n) { run(n, operation::write, 1, 1); }
BENCHMARK("storvsc: write 4 KiB, 32 in flight", n) { run(n, operation::write, 1, 32); }
BENCHMARK("storvsc: read 256 KiB, one at a time", n) { run(n, operation::read, 64, 1); }
BENCHMARK("storvsc: flush, one at a time", n) { run(n, operation::flush, 0, 1); }

VTR_BENCH_MAIN
