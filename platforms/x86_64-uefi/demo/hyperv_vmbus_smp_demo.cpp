// A VMBus channel owned by another core than the bus's (hal/hyperv), on QEMU's hv-balloon.
// Core 0 has the bus: it opens the channel for core 1's virtual processor and later unloads.
// Core 1 has the channel: its interrupts arrive at core 1's SynIC, and its loop there runs
// the Dynamic Memory handshake (dynamic_memory.hpp), then waits with no deadline for the host
// to say more. What ends that wait is the unloading on core 0, which rings core 1.
#include "dynamic_memory.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace {
using namespace vtr;
using platform::print;

constexpr unsigned vmbus_line = 9, bell_line = 6;
constexpr std::size_t page_bytes = 4096;

hyperv::page hypercall_code, reference_page, message_pages[2], event_pages[2];
hyperv::reference_clock* shared_clock = nullptr;

// How far the two have got. Core 0 writes `ready` to `open`, core 1 the rest.
enum class progress : unsigned { start, ready, open, shaken, waiting, detached, failed };
std::atomic<progress> state{progress::start};
std::atomic<std::uint32_t> channel_vp{0};
std::optional<hyperv::vmbus_channel> channel; // made by core 1, before `ready`
std::atomic<std::uint64_t> channel_interrupts{0};

// Looks once a millisecond, for five seconds.
task<bool> reached(exec::executor& ex, progress wanted) {
  for (int i = 0; i < 5000; ++i) {
    const progress now = state.load(std::memory_order_acquire);
    if (now >= wanted)
      co_return now != progress::failed;
    co_await ex.sleep_for(time::milliseconds(1));
  }
  co_return false;
}

task<void> own_channel(exec::executor& ex, hyperv::vmbus_interrupts& interrupts) {
  if (!co_await reached(ex, progress::open))
    co_return;
  interrupts.attach(*channel);
  bool good = false;
  hyperv::wait_outcome how{};
  try {
    good = co_await demo::dm_handshake(ex, *channel);
    state.store(progress::waiting, std::memory_order_release);
    how = co_await channel->readable();
  } catch (const failure& e) {
    print("vmbus smp: core 1: %s\n", e.what());
    good = false;
  }
  good = good && how == hyperv::wait_outcome::ready && channel->ended();
  interrupts.detach(*channel);
  channel_interrupts.store(platform::interrupts_taken().device, std::memory_order_relaxed);
  state.store(good ? progress::detached : progress::failed, std::memory_order_release);
}

void run_core_1(unsigned core) noexcept {
  if (core != 1)
    return;
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::synic synic(offered, message_pages[1], event_pages[1]);
  hyperv::idle_source idle(offered, *shared_clock, synic);
  exec::executor ex{time::clock_ref(*shared_clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + vmbus_line);
  hyperv::vmbus_interrupts interrupts(
      synic, [](void*) noexcept { (void)platform::interrupt_core(1, bell_line); }, nullptr);
  channel.emplace(ex);
  channel_vp.store(hyperv::vp_index(offered), std::memory_order_relaxed);
  state.store(progress::ready, std::memory_order_release);
  exec::run(ex, own_channel(ex, interrupts), idle, irq, interrupts);
  platform::set_interrupt_sink(nullptr);
}

task<void> own_bus(exec::executor& ex, hyperv::vmbus& bus, std::uint32_t vp, bool& good) {
  try {
    if (!co_await reached(ex, progress::ready))
      co_return;
    (void)co_await bus.connect({.vp = vp});
    const auto offer = bus.find_offer(demo::dynamic_memory_class);
    if (!offer)
      co_return;
    const bool open = co_await bus.open(
        *channel, *offer, demo::page_lease(8 * page_bytes),
        {.vp = channel_vp.load(std::memory_order_relaxed), .out_ring_bytes = 4 * page_bytes});
    if (!open)
      co_return;
    state.store(progress::open, std::memory_order_release);
    if (!co_await reached(ex, progress::waiting))
      co_return;
    co_await ex.sleep_for(time::milliseconds(5)); // until core 1 sleeps
    (void)co_await bus.disconnect();
    if (!co_await reached(ex, progress::detached))
      co_return;
    const lease rings = co_await bus.close(*channel);
    good = rings.capacity() == 8 * page_bytes;
  } catch (const failure& e) {
    print("vmbus refused: %s\n", e.what());
  }
}

int run() {
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::hypercall_page calls(offered, hypercall_code);
  hyperv::reference_clock clock(offered, reference_page);
  shared_clock = &clock;
  if (platform::start_cores(2, &run_core_1) != 2) {
    print("vmbus smp FAILED: core 1 did not start\n");
    return 1;
  }
  hyperv::synic synic(offered, message_pages[0], event_pages[0]);
  hyperv::idle_source idle(offered, clock, synic);
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + vmbus_line);
  std::array<hyperv::offer_slot, 4> offers;
  std::array<hyperv::gpadl_slot, 4> gpadls;
  hyperv::vmbus bus(ex, calls, synic, offers, gpadls);
  bool good = false;
  exec::run(ex, own_bus(ex, bus, hyperv::vp_index(offered), good), idle, irq, bus);
  print("vmbus smp: the channel on vp %u, %llu interrupts there\n", channel_vp.load(),
        static_cast<unsigned long long>(channel_interrupts.load()));
  print(good ? "vmbus smp ok\n" : "vmbus smp FAILED\n");
  platform::set_interrupt_sink(nullptr);
  return good ? 0 : 1;
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    return run();
  } catch (const failure& e) {
    print("vmbus refused: %s\n", e.what());
    return 1;
  }
}
