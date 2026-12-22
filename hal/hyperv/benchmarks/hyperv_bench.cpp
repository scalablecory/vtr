// The guest's own cost of the per-event paths: reading the time from a valid reference TSC
// page (the real RDTSC), taking a message from a slot, and draining event flags, with a
// controller whose registers are plain memory (a register's exit to the hypervisor is not
// measured); and sending and receiving packets through a VMBus ring, signals not included.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>

namespace hv = vtr::hyperv;

namespace {
struct plain_access {
  static std::uint64_t read(hv::reg) noexcept { return 0; }
  static void write(hv::reg, std::uint64_t) noexcept {}
  static void make_executable(std::uint64_t) noexcept {}
};
constexpr hv::features everything{~std::uint64_t{0}, true};
} // namespace

BENCHMARK("hyperv: reference time, valid page", n) {
  const auto shared = std::make_unique<hv::page>();
  const hv::basic_reference_clock clock(everything, *shared, plain_access{});
  const hv::reference_tsc_page filled{1, 0, 1ull << 56, 0};
  std::memcpy(shared->bytes, &filled, sizeof filled);
  std::int64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    sum += clock.now().ns & 1;
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("hyperv: take a message", n) {
  const auto messages = std::make_unique<hv::page>(), events = std::make_unique<hv::page>();
  hv::basic_synic synic(everything, *messages, *events, plain_access{});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    messages->bytes[2 * hv::message_slot_bytes] = std::byte{1};
    messages->bytes[2 * hv::message_slot_bytes + 4] = std::byte{24};
    sum += synic.take(2)->payload_size;
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("hyperv: take one event of 2048", n) {
  const auto messages = std::make_unique<hv::page>(), events = std::make_unique<hv::page>();
  hv::basic_synic synic(everything, *messages, *events, plain_access{});
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    events->bytes[2 * 256 + (i & 255)] = std::byte{1};
    synic.take_events(2, [&](unsigned flag) noexcept { sum += flag; });
  }
  vtr::bench::do_not_optimize(sum);
}

namespace {
// A ring whose host is this code, on the same core: it only moves its indices.
struct ring_memory {
  hv::page pages[5]; // the header, and 16 KiB of data
  std::span<std::byte> bytes() noexcept { return std::as_writable_bytes(std::span(pages)); }
  hv::ring_header& header() noexcept { return *reinterpret_cast<hv::ring_header*>(pages); }
};

// The guest writes, and the host has read everything each time it looks.
void send(std::uint64_t n, std::size_t length) {
  const auto memory = std::make_unique<ring_memory>();
  hv::ring_writer writer(memory->bytes());
  const std::vector<std::byte> payload(length);
  std::uint64_t signals = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    signals += writer.try_send({.payload = payload}) == hv::send_outcome::sent_signal;
    memory->header().read_index = memory->header().write_index;
  }
  vtr::bench::do_not_optimize(signals);
}

// The host keeps `batch` packets in the ring: the ring is filled with one packet's bytes over
// and over, then only the host's index moves.
void receive(std::uint64_t n, std::size_t length, unsigned batch) {
  const auto memory = std::make_unique<ring_memory>();
  const std::vector<std::byte> payload(length);
  const std::size_t total = hv::packet_bytes(0, length);
  constexpr std::size_t capacity = sizeof(ring_memory) - sizeof(hv::page);
  {
    hv::ring_writer host(memory->bytes());
    for (std::size_t at = 0; at < capacity; at += total) {
      (void)host.try_send({.payload = payload});
      memory->header().read_index = memory->header().write_index;
    }
  }
  hv::ring_reader reader(memory->bytes());
  std::vector<std::byte> into(length);
  std::uint64_t got = 0;
  std::size_t index = 0;
  while (got < n) {
    index = (index + batch * total) % capacity;
    __atomic_store_n(&memory->header().write_index, static_cast<std::uint32_t>(index),
                     __ATOMIC_RELEASE);
    while (reader.try_receive(into))
      ++got;
    if (reader.corrupt())
      std::abort();
  }
  vtr::bench::do_not_optimize(got);
}
} // namespace

// 40 and 1000 bytes make packets of 64 and 1024, which divide the ring.
BENCHMARK("vmbus: send 40 bytes", n) { send(n, 40); }
BENCHMARK("vmbus: send 1000 bytes", n) { send(n, 1000); }
BENCHMARK("vmbus: receive 40 bytes, one at a time", n) { receive(n, 40, 1); }
BENCHMARK("vmbus: receive 40 bytes, of 16", n) { receive(n, 40, 16); }
BENCHMARK("vmbus: receive 1000 bytes, of 8", n) { receive(n, 1000, 8); }

VTR_BENCH_MAIN
