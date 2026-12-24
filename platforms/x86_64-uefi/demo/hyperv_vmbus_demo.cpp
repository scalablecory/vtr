// VMBus (hal/hyperv) in a booted guest, against QEMU's vmbus-bridge with its hv-balloon as
// the channel: every message QEMU's bus implements. In order:
// - contact, down the list of versions to one QEMU speaks, and the offers;
// - memory shared in one message and in several, and taken back;
// - a channel opened, the Dynamic Memory handshake on it (dynamic_memory.hpp), answers left
//   waiting while it is open, and closed; twice, as a closed channel can be opened again;
// - the bus unloaded and connected again, and the same handshake;
// - a bus object dropped while connected, as firmware may leave it, and a new one that
//   starts afresh.
// A host without VMBus must end in "vmbus refused: ..." and a failure status.
#include "dynamic_memory.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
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

hyperv::page hypercall_code, reference_page, message_page, event_page;

int failures = 0;
void check(bool ok, const char* what) noexcept {
  if (!ok) {
    print("vmbus demo FAILED: %s\n", what);
    ++failures;
  }
}

constexpr unsigned line = 9;
constexpr std::size_t page_bytes = 4096;

struct guest {
  hyperv::features offered = hyperv::require_hyperv();
  hyperv::hypercall_page calls{offered, hypercall_code};
  hyperv::reference_clock clock{offered, reference_page};
  std::uint32_t vp = hyperv::vp_index(offered);
  hyperv::synic synic{offered, message_page, event_page};
  hyperv::idle_source idle{offered, clock, synic};
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq{ex};
  hyperv::vmbus_interrupts interrupts{synic};
  std::array<hyperv::offer_slot, 4> offers;
  std::array<hyperv::gpadl_slot, 4> gpadls;
  std::optional<hyperv::vmbus> bus;

  guest() {
    platform::set_interrupt_sink(&irq);
    synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + line);
    bus.emplace(ex, calls, synic, offers, gpadls);
  }
  ~guest() { platform::set_interrupt_sink(nullptr); }
  void run(task<void> work) { exec::run(ex, std::move(work), idle, irq, *bus, interrupts); }
};

task<void> connect(guest& g) {
  const auto version = co_await g.bus->connect({.vp = g.vp});
  const auto number = static_cast<std::uint32_t>(version.value_or(hyperv::vmbus_version{}));
  print("vmbus: version %u.%u, dynamic memory %s\n", number >> 16, number & 0xffff,
        g.bus->find_offer(demo::dynamic_memory_class) ? "offered" : "not offered");
}

task<void> share(guest& g, std::size_t pages) {
  const auto offer = g.bus->find_offer(demo::dynamic_memory_class);
  if (!offer)
    co_return;
  const auto id = co_await g.bus->share(*offer, demo::page_lease(pages * page_bytes));
  check(id.has_value(), "memory was not shared");
  if (!id)
    co_return;
  const lease back = co_await g.bus->unshare(*id);
  check(back.capacity() == pages * page_bytes, "memory did not come back");
  print("vmbus: %u pages shared and taken back\n", static_cast<unsigned>(pages));
}

task<void> share_quietly(guest& g, hyperv::channel_offer offer) {
  const auto id = co_await g.bus->share(offer, demo::page_lease(page_bytes));
  if (id)
    (void)co_await g.bus->unshare(*id);
}
// Three answers while this core looks away, so that the host finds the message slot full, and
// has to be told when it is free again. With a channel open: its interrupts share the source.
task<void> answers_held_up(guest& g, hyperv::channel_offer offer) {
  const time::instant start = g.ex.now();
  for (int i = 0; i < 10; ++i) {
    exec::task_scope all(g.ex);
    for (int each = 0; each < 3; ++each)
      all.spawn(share_quietly(g, offer));
    co_await g.ex.sleep_for(time::microseconds(5)); // they are posted
    const time::instant until = g.clock.now() + time::milliseconds(1);
    while (g.clock.now() < until)
      x86_64::cpu::pause();
    co_await all.join();
  }
  const time::duration took = g.ex.now() - start;
  print("vmbus: answers held up 10 times: %lld us\n", static_cast<long long>(took.ns / 1000));
  check(took < time::seconds(1), "an answer was late");
}

// Opens the channel, shakes hands and closes it. 40 pages take a header and a body.
task<void> converse(guest& g) {
  const auto offer = g.bus->find_offer(demo::dynamic_memory_class);
  check(offer.has_value(), "the device was not offered");
  if (!offer)
    co_return;
  hyperv::vmbus_channel channel(g.ex);
  const bool open = co_await g.bus->open(channel, *offer, demo::page_lease(40 * page_bytes),
                                         {.vp = g.vp, .out_ring_bytes = 20 * page_bytes});
  check(open, "the channel did not open");
  g.interrupts.attach(channel);
  const bool shaken = co_await demo::dm_handshake(g.ex, channel);
  check(shaken, "the handshake failed");
  co_await answers_held_up(g, *offer);
  g.interrupts.detach(channel);
  const lease rings = co_await g.bus->close(channel);
  check(rings.capacity() == 40 * page_bytes, "the rings did not come back");
}

task<void> app(guest& g) {
  co_await connect(g);
  co_await share(g, 1);
  co_await share(g, 100);
  co_await converse(g);
  co_await converse(g);
  const bool unloaded = co_await g.bus->disconnect();
  print("vmbus: unloaded: %s\n", unloaded ? "yes" : "no");
  co_await connect(g);
  co_await converse(g);
}

task<void> after_firmware(guest& g) {
  co_await connect(g);
  co_await converse(g);
  (void)co_await g.bus->disconnect();
}

// Names what escapes, which would otherwise end in exec::run's panic.
task<void> reported(task<void> work) {
  try {
    co_await std::move(work);
  } catch (const failure& e) {
    print("vmbus refused: %s\n", e.what());
    ++failures;
  }
}

void run() {
  guest g;
  g.run(reported(app(g)));
  if (failures != 0)
    return;
  g.bus.reset(); // still connected
  g.bus.emplace(g.ex, g.calls, g.synic, g.offers, g.gpadls);
  g.run(reported(after_firmware(g)));
  check(g.bus->withheld_pages() == 0, "the host kept memory");
  check(g.bus->unexpected() == 0, "the host said something unexpected");
  check(g.synic.malformed() == 0, "a message was malformed");
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    run();
  } catch (const failure& e) {
    print("vmbus refused: %s\n", e.what());
    return 1;
  }
  if (failures == 0)
    print("vmbus demo ok\n");
  return failures == 0 ? 0 : 1;
}
