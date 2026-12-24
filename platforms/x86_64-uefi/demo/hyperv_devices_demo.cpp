// The devices of a real Hyper-V host, which QEMU does not have: the SCSI controller, with the
// disk the image was booted from, and the network adapter. It prints what the host offers and
// says, for a person to read, and goes on for 65 s, so that whoever runs it can take devices
// away and add others meanwhile (tools/hyperv):
// - every offer of the bus;
// - the controller's version and disks; each disk's size, block 1, and how the host answers a
//   flush; then, once a second, whether the disks still answer, what the controller has when
//   it says that disks came or went, and a disk added later again when that one changed;
// - the adapter's version, address and MTU, and its counters every 10 s. One frame is sent,
//   and then nothing but the driver's keepalives. An adapter that goes is stopped, and the
//   next one offered is started.
// The boot disk is only read. A disk that comes later is written to if its first MiB and its
// last 64 KiB are zeros (testing/blank_disk.hpp). Data that lies only between them is not
// seen, so this runs in the test VM of tools/hyperv alone, whose runner makes that disk.
#include "dynamic_memory.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/testing/blank_disk.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace {
using namespace vtr;
using platform::print;

hyperv::page hypercall_code, reference_page, message_page, event_page;

constexpr unsigned line = 9;
constexpr std::size_t page_bytes = 4096, ring_bytes = 64 * page_bytes;
constexpr time::duration run_time = time::seconds(65);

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
  std::array<hyperv::offer_slot, 32> offers;
  std::array<hyperv::gpadl_slot, 8> gpadls;
  std::optional<hyperv::vmbus> bus;
  std::optional<hyperv::storvsc> controller;
  std::optional<hyperv::netvsc> adapter;
  time::instant start = clock.now(), end = start + run_time;

  guest() {
    platform::set_interrupt_sink(&irq);
    synic.enable_source(hyperv::vmbus_source, x86_64::msi_vector_base + line);
    bus.emplace(ex, calls, synic, offers, gpadls);
    controller.emplace(ex, *bus, interrupts);
    adapter.emplace(ex, *bus, interrupts);
  }
  ~guest() { platform::set_interrupt_sink(nullptr); }
  void run(task<void> work) {
    exec::run(ex, std::move(work), idle, irq, *bus, interrupts, *controller, *adapter);
  }
  // Since the start, for the lines printed.
  [[nodiscard]] unsigned seconds() const {
    return static_cast<unsigned>((ex.now() - start).ns / 1'000'000'000);
  }
};

void print_offers(const guest& g) {
  for (const hyperv::offer_slot& slot : g.offers) {
    if (!slot.live)
      continue;
    const auto& type = slot.offer.type.bytes;
    print("offer: relid %u, connection %x, subchannel %u, flags %x, class "
          "%02x%02x%02x%02x-%02x%02x-%02x%02x\n",
          slot.offer.relid, slot.offer.connection, slot.offer.subchannel, slot.offer.flags, type[3],
          type[2], type[1], type[0], type[5], type[4], type[7], type[6]);
  }
}

// --- the controller --------------------------------------------------------------------------

using units = std::array<std::uint8_t, 16>;

void print_failure(const hyperv::storvsc_disk& disk) {
  if (const auto& last = disk.last_failure())
    print("disk %u: the last failure: host status %x, adapter status %x, disk status %x, "
          "sense %x\n",
          disk.address().lun, last->host_status, last->adapter, last->disk,
          last->sense ? last->sense->key << 16 | last->sense->code << 8 | last->sense->qualifier
                      : 0);
}

// Reads a block, and says so if that fails. Empty if nothing was read.
task<lease> read_block(hyperv::storvsc_disk& disk, std::uint64_t block) {
  try {
    auto got = co_await disk.read_blocks(block, 1, demo::page_lease(page_bytes));
    if (got.status)
      co_return std::move(got.buffer);
    print("disk %u: a read: no room\n", disk.address().lun);
  } catch (const failure& e) {
    print("disk %u: a read: %s\n", disk.address().lun, e.what());
    print_failure(disk);
  }
  co_return lease{};
}
task<void> flush(hyperv::storvsc_disk& disk) {
  try {
    const auto flushed = co_await disk.flush();
    print("disk %u: a flush: %s\n", disk.address().lun, flushed ? "ok" : "no room");
  } catch (const failure& e) {
    print("disk %u: a flush: %s\n", disk.address().lun, e.what());
  }
}

// Where a blank disk is written to: within what looks_blank has read, at any block size.
constexpr std::uint32_t write_at_byte = 512'000;
static_assert(write_at_byte + page_bytes <= hyperv::testing::blank_front_bytes);

// Writes a block of a disk with nothing on it, by each way of making it last, and reads it.
task<void> write_blank(hyperv::storvsc_disk& disk) {
  const std::uint64_t block = write_at_byte / disk.geometry().block_size;
  for (const auto option : {io::block_write::none, io::block_write::fua}) {
    const bool forced = option == io::block_write::fua;
    const auto pattern = static_cast<std::byte>(forced ? 0xa5 : 0x5a);
    lease data = demo::page_lease(page_bytes);
    data.commit(disk.geometry().block_size);
    std::ranges::fill(data.bytes(), pattern);
    const auto written = co_await disk.write_blocks(block, std::move(data), {}, option);
    print("disk %u: a write%s: %s\n", disk.address().lun, forced ? ", forced" : "",
          written.status ? "ok" : "no room");
    co_await flush(disk);
    const lease back = co_await read_block(disk, block);
    const bool same =
        !back.bytes().empty() && back.bytes().front() == pattern && back.bytes().back() == pattern;
    print("disk %u: it reads back: %s\n", disk.address().lun, same ? "yes" : "no");
  }
}

// Opens a disk and says what it is. `writable`: it is not the boot disk.
task<void> examine(hyperv::storvsc_disk& disk, bool writable) {
  const unsigned unit = disk.address().lun;
  try {
    (void)co_await disk.open(demo::page_lease(page_bytes));
    const io::block_geometry shape = disk.geometry();
    print("disk %u: %llu blocks of %u bytes, cache %d, forced writes %d, read only %d\n", unit,
          static_cast<unsigned long long>(shape.block_count), shape.block_size,
          shape.volatile_cache, shape.native_fua, shape.read_only);
    const lease second = co_await read_block(disk, 1);
    const bool table =
        second.bytes().size() >= 8 && std::memcmp(second.bytes().data(), "EFI PART", 8) == 0;
    const bool blank =
        co_await hyperv::testing::looks_blank(disk, demo::page_lease(16 * page_bytes));
    print("disk %u: %s\n", unit, table ? "a partition table" : blank ? "blank" : "something else");
    co_await flush(disk);
    if (writable && blank)
      co_await write_blank(disk);
  } catch (const failure& e) {
    print("disk %u: %s\n", unit, e.what());
    print_failure(disk);
  }
}

task<unsigned> list(guest& g, units& out) {
  const auto found = co_await g.controller->find_disks(0, out, demo::page_lease(page_bytes));
  const auto count = static_cast<unsigned>(std::min(found.value_or(0), out.size()));
  print("%u s: storage: %u units:", g.seconds(), count);
  for (unsigned i = 0; i < count; ++i)
    print(" %u", out[i]);
  print("\n");
  co_return count;
}

// Whether `disk` answers a read; a line when that is not as `before`.
task<bool> answers(guest& g, hyperv::storvsc_disk& disk, bool before) {
  bool now = false;
  try {
    const auto got = co_await disk.read_blocks(1, 1, demo::page_lease(page_bytes));
    now = got.status.has_value();
  } catch (const failure& e) {
    if (before) {
      print("%u s: disk %u: %s\n", g.seconds(), disk.address().lun, e.what());
      print_failure(disk);
    }
  }
  if (now && !before)
    print("%u s: disk %u answers\n", g.seconds(), disk.address().lun);
  co_return now;
}

task<void> storage(guest& g) {
  const auto offer = g.bus->find_offer(hyperv::scsi_class);
  if (!offer) {
    print("storage: no controller offered\n");
    co_return;
  }
  (void)co_await g.controller->start(*offer, demo::page_lease(2 * ring_bytes),
                                     {.vp = g.vp, .out_ring_bytes = ring_bytes});
  print("storage: version %x, at most %u bytes to a request\n",
        static_cast<unsigned>(g.controller->version()), g.controller->max_transfer_bytes());
  units found{};
  const unsigned at_boot = co_await list(g, found);
  if (at_boot == 0)
    co_return;
  const std::uint8_t boot_unit = found[0];
  hyperv::storvsc_disk boot(*g.controller, {.lun = boot_unit});
  co_await examine(boot, false);
  std::optional<hyperv::storvsc_disk> later;
  bool boot_answers = true, later_answers = false;
  std::uint64_t changes = g.controller->bus_changes();
  while (g.ex.now() < g.end && g.controller->running()) {
    co_await g.ex.sleep_for(time::seconds(1));
    if (g.controller->bus_changes() != changes) {
      changes = g.controller->bus_changes();
      const unsigned count = co_await list(g, found);
      for (unsigned i = 0; i < count; ++i) {
        if (found[i] == boot_unit)
          continue;
        if (!later)
          later.emplace(*g.controller, hyperv::scsi_address{.lun = found[i]});
        if (later->address().lun == found[i]) {
          co_await examine(*later, true);
        } else { // a second one, or a DVD drive: looked at once
          hyperv::storvsc_disk other(*g.controller, {.lun = found[i]});
          co_await examine(other, false);
        }
      }
    }
    boot_answers = co_await answers(g, boot, boot_answers);
    if (later) {
      later_answers = co_await answers(g, *later, later_answers);
      if (later->changed()) {
        print("%u s: disk %u says that it changed\n", g.seconds(), later->address().lun);
        print_failure(*later);
        co_await examine(*later, true);
      }
    }
  }
  print("%u s: storage: %s\n", g.seconds(), g.controller->running() ? "still runs" : "ended");
  const lease rings = co_await g.controller->stop();
  print("storage: stopped, %u bytes of rings back\n", static_cast<unsigned>(rings.capacity()));
}

// --- the adapter -----------------------------------------------------------------------------

void print_counters(const guest& g) {
  const hyperv::netvsc_stats& s = g.adapter->stats();
  const auto number = [](std::uint64_t n) { return static_cast<unsigned long long>(n); };
  print("%u s: network: link %s, received %llu, sent %llu, failed %llu, dropped %llu, "
        "malformed %llu, unexpected %llu, called invalid %llu, keepalives %llu\n",
        g.seconds(), g.adapter->link_up() ? "up" : "down", number(s.received), number(s.sent),
        number(s.send_failed), number(s.receive_dropped), number(s.receive_malformed),
        number(s.unexpected), number(s.called_invalid), number(s.keepalives));
}

// An ARP probe for 192.0.2.1, an address nobody has.
lease arp_probe(const io::mac_address& from) {
  constexpr std::uint8_t kind[] = {0x08, 0x06, 0, 1, 8, 0, 6, 4, 0, 1}, target[] = {192, 0, 2, 1};
  lease frame = demo::page_lease(page_bytes);
  frame.commit(60);
  std::ranges::fill(frame.bytes(), std::byte{0});
  std::byte* const at = frame.bytes().data();
  std::memset(at, 0xff, 6);
  std::memcpy(at + 6, from.bytes.data(), 6);
  std::memcpy(at + 12, kind, sizeof kind);
  std::memcpy(at + 22, from.bytes.data(), 6);
  std::memcpy(at + 38, target, sizeof target);
  return frame;
}

// Takes what comes until the time is up. Throws what ended the device.
task<void> listen(guest& g) {
  time::instant report = g.ex.now() + time::seconds(10);
  bool link = g.adapter->link_up();
  while (g.ex.now() < g.end) {
    io::cancel_source stop;
    const exec::executor::deadline limit(g.ex, stop, g.ex.now() + time::milliseconds(500));
    (void)co_await g.adapter->receive(demo::page_lease(page_bytes), stop.token());
    if (g.adapter->link_up() != link || g.ex.now() >= report) {
      link = g.adapter->link_up();
      print_counters(g);
      report = g.ex.now() + time::seconds(10);
    }
  }
}

task<void> run_adapter(guest& g, hyperv::channel_offer offer) {
  try {
    constexpr std::size_t receive_bytes = std::size_t{1} << 20;
    constexpr auto slots = hyperv::netvsc_slots::most(ring_bytes, receive_bytes);
    (void)co_await g.adapter->start(
        offer,
        {demo::page_lease(2 * ring_bytes), demo::page_lease(receive_bytes),
         demo::page_lease(slots.work_bytes()), demo::page_lease(slots.record_bytes())},
        {.vp = g.vp, .out_ring_bytes = ring_bytes, .slots = slots});
    const auto mac = g.adapter->mac().bytes;
    print("%u s: network: version %x, address %02x:%02x:%02x:%02x:%02x:%02x, MTU %u\n", g.seconds(),
          static_cast<unsigned>(g.adapter->version()), mac[0], mac[1], mac[2], mac[3], mac[4],
          mac[5], static_cast<unsigned>(g.adapter->capabilities().mtu));
    (void)g.adapter->try_transmit(arp_probe(g.adapter->mac()));
    print_counters(g);
    co_await listen(g);
  } catch (const failure& e) {
    print("%u s: network: ended: %s\n", g.seconds(), e.what());
  }
  const auto memory = co_await g.adapter->stop();
  print("%u s: network: stopped, %u bytes of receive buffer back\n", g.seconds(),
        static_cast<unsigned>(memory.receive_buffer.capacity()));
}

task<void> network(guest& g) {
  while (g.ex.now() < g.end) {
    const auto offer = co_await g.bus->wait_offer(hyperv::network_class, 0, g.end);
    if (!offer)
      break;
    co_await run_adapter(g, *offer);
  }
  print("%u s: network: done\n", g.seconds());
}

// --- both ------------------------------------------------------------------------------------

int failures = 0;

// Names what escapes, and goes on.
task<void> reported(const char* what, task<void> work) {
  try {
    co_await std::move(work);
  } catch (const failure& e) {
    print("%s FAILED: %s\n", what, e.what());
    ++failures;
  }
}

task<void> app(guest& g) {
  const auto version = co_await g.bus->connect({.vp = g.vp});
  const auto number = static_cast<std::uint32_t>(version.value_or(hyperv::vmbus_version{}));
  print("vmbus: version %u.%u\n", number >> 16, number & 0xffff);
  print_offers(g);
  exec::task_scope both(g.ex);
  both.spawn(reported("storage", storage(g)));
  both.spawn(reported("network", network(g)));
  co_await both.join();
  print("vmbus: %u pages withheld, %u unexpected\n", static_cast<unsigned>(g.bus->withheld_pages()),
        static_cast<unsigned>(g.bus->unexpected()));
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    guest g;
    g.run(reported("bus", app(g)));
  } catch (const failure& e) {
    print("devices refused: %s\n", e.what());
    return 1;
  }
  print("devices demo %s.\n", failures == 0 ? "ok" : "failed");
  return failures == 0 ? 0 : 1;
}
