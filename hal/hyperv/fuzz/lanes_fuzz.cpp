// A hostile virtual switch port with several channels. The first byte picks what the rest is:
//   's'  an answer to the question what the host can spread over;
//   'd'  the driver with several channels on the simulated host (testing/netvsp_model.hpp), its
//        three cores played by one thread: a byte for the channels the host gives, 6 bytes for a
//        word of an answer to change while it starts, then steps, each an operation and its
//        operands;
//   'x'  see seed_text.hpp.
// Whatever the host does, the adapter stops, every lease comes back exactly once, and none while
// the host may still use it or on another core than its pool's.
#include "seed_text.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/netvsc_lanes.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/hyperv/vmbus.hpp>

namespace hv = vtr::hyperv;
namespace model = vtr::hyperv::testing;

namespace {

void check(bool holds) {
  if (!holds)
    std::abort();
}

// The input, read from the front; zeros past its end.
struct cursor {
  const std::uint8_t* at;
  std::size_t left;
  std::uint32_t byte() {
    if (left == 0)
      return 0;
    --left;
    return *at++;
  }
  std::uint32_t half() {
    const std::uint32_t low = byte();
    return low | byte() << 8;
  }
  std::uint32_t word() {
    const std::uint32_t low = half();
    return low | half() << 16;
  }
};

void one_answer(cursor in) {
  const std::unique_ptr<std::byte[]> value(new std::byte[in.left]); // of its exact size
  if (in.left != 0)
    std::memcpy(value.get(), in.at, in.left);
  if (hv::parse_spread_capabilities({value.get(), in.left}))
    check(in.left >= 18);
}

// --- the driver -------------------------------------------------------------------------

constexpr std::size_t others = 2; // cores beside the first
constexpr hv::netvsc_slots few{.sends = 4, .received = 8, .transfers = 4};
static_assert(hv::netvsc_lanes::work_bytes(few) <= 4096 && few.record_bytes() <= 8192);

struct machine {
  struct cores_type {
    machine* world;
    bool poll() noexcept { return world->turn_cores(); }
  };

  model::hypervisor hyper;
  model::virtual_loop loop;
  model::vmbus_host host{hyper, loop};
  model::guest_memory memory{host};
  std::unique_ptr<std::array<hv::page, 2>> pages = std::make_unique<std::array<hv::page, 2>>();
  hv::basic_synic<model::access> synic{hv::features{~std::uint64_t{0}, true}, (*pages)[0],
                                       (*pages)[1], model::access{&hyper}};
  vtr::exec::executor ex{vtr::time::clock_ref(loop)};
  std::array<hv::offer_slot, 8> offers;
  std::array<hv::gpadl_slot, 12> gpadls;
  hv::vmbus bus{ex, host, synic, offers, gpadls};
  hv::vmbus_interrupts interrupts{synic};
  model::netvsp port{host};
  std::array<hv::netvsc_further, others> further{hv::netvsc_further(ex, {&nothing, nullptr}),
                                                 hv::netvsc_further(ex, {&nothing, nullptr})};
  hv::netvsc_lanes nic{ex, bus, interrupts, further};
  std::array<bool, others> still{}; // a core that computes
  cores_type cores{this};

  static void nothing(void*) noexcept {}
  bool turn_cores() noexcept {
    bool progress = false;
    for (std::uint32_t i = 0; i < others; ++i) {
      if (still[i])
        continue;
      memory.core = i + 1;
      progress = further[i].poll() || progress;
    }
    memory.core = 0;
    return progress;
  }
  bool idle() const {
    return std::ranges::all_of(further, [](const auto& lane) { return lane.idle(); });
  }
  void run(vtr::task<void> work) {
    vtr::exec::run(ex, std::move(work), loop, bus, interrupts, nic, cores);
  }
};

vtr::lease pages_for_lane(void* context, std::size_t bytes) noexcept {
  return static_cast<machine*>(context)->memory.take(bytes / 4096);
}

vtr::task<void> starting(machine& all, bool& out_started) {
  try {
    (void)co_await all.bus.connect({.vp = 0});
    const auto offer = all.bus.find_offer(hv::network_class);
    check(offer.has_value());
    out_started = co_await all.nic.start(
        *offer, {all.memory.take(6), all.memory.take(8), all.memory.take(1), all.memory.take(2)},
        {.vp = 0, .out_ring_bytes = 8192, .slots = few},
        {.key = {},
         .slots = few,
         .ring_bytes = 6 * std::size_t{4096},
         .out_ring_bytes = 8192,
         .pages = &pages_for_lane,
         .context = &all});
  } catch (const vtr::failure&) {
    out_started = false;
  }
}

vtr::task<void> stopping(machine& all, bool& out_stopped) {
  try {
    (void)co_await all.nic.stop();
    out_stopped = true;
  } catch (const vtr::failure&) { // the host has the memory
  }
}

vtr::task<void> leaving(machine& all) { (void)co_await all.bus.disconnect(); }

vtr::task<void> pause(machine& all, vtr::time::duration span = vtr::time::microseconds(5)) {
  (void)co_await all.ex.sleep_for(span);
}

// A core sends, or takes what has come to it.
void use(machine& all, std::uint32_t core, std::size_t bytes) {
  all.memory.core = core;
  try {
    vtr::lease frame = all.memory.take_of(core, 1);
    if (bytes != 0) {
      std::ranges::fill(frame.append(static_cast<std::uint32_t>(bytes)), std::byte{0x81});
      (void)(core == 0 ? all.nic.try_transmit(std::move(frame))
                       : all.further[core - 1].try_transmit(std::move(frame)));
    } else {
      const auto got =
          core == 0 ? all.nic.try_receive(frame) : all.further[core - 1].try_receive(frame);
      check(!got || !got->status || *got->status == got->buffer.size());
    }
  } catch (const vtr::failure&) {
  }
  all.memory.core = 0;
}

void one_step(machine& all, cursor& in) {
  const std::uint32_t what = in.byte() % 16, where = in.byte() % (others + 1);
  switch (what) { // 10 to 15 do nothing
  case 0:
    return use(all, where, 1 + in.half() % 1600);
  case 1:
    return use(all, where, 0);
  case 2: // a frame, honestly
    all.port.spread.only = where;
    return all.port.arrive(model::frame_bytes(1 + in.half() % 1514, std::byte{0x81}));
  case 3: { // a packet that points anywhere, or that names another count or buffer
    std::vector<std::array<std::uint32_t, 2>> ranges(in.byte() % 8);
    for (auto& range : ranges)
      range = {in.half(), in.half()};
    const std::uint32_t odd = in.byte();
    return all.port.transfer(ranges, {}, odd & 1, odd == 254 ? 1 : 0xcafe,
                             odd == 255 ? std::optional(in.word()) : std::nullopt, where);
  }
  case 4: { // any packet; many ids are of something
    const std::uint32_t type = in.byte(), id = in.byte(), high = in.half();
    const std::uint64_t full = id | std::uint64_t{high} << 32 | std::uint64_t{high >> 15} << 63;
    if (type == 11) // it may complete a frame, which the port then no longer reads
      all.port.forget_send(full);
    return all.port.say(static_cast<std::uint16_t>(type), 0, full, {in.word(), in.word()},
                        {in.byte(), in.byte(), in.word()}, where);
  }
  case 5:
    all.port.hold_sends = !all.port.hold_sends;
    all.port.release_sends(in.byte() % 4);
    return;
  case 6: // one channel is withdrawn, or the adapter
    if (where == 0)
      return all.port.take_all_away();
    if (all.port.channel(where) != nullptr)
      all.port.take_away(where);
    return;
  case 7:
    if (auto* const channel = all.port.channel(where); channel != nullptr && channel->open)
      all.host.set_index(*channel, in.byte() % 2 != 0, in.byte() % 4, in.half());
    return;
  case 8:
    if (where != 0)
      all.still[where - 1] = !all.still[where - 1];
    return;
  case 9: // up to 16 s
    all.run(pause(all, vtr::time::milliseconds(in.byte() * 64)));
    return;
  default:
    return;
  }
}

void one_driver(cursor in) {
  machine all;
  all.synic.enable_source(hv::vmbus_source, 0x40);
  all.host.add(all.port.device);
  all.memory.read_by_device = [&](std::span<const std::byte> part) { return all.port.reads(part); };
  for (std::uint32_t i = 0; i < others; ++i)
    all.further[i].join({&all.ex, &all.interrupts, i + 1, {&machine::nothing, nullptr}});
  all.port.most_further = in.byte() % 8;
  const std::uint32_t answer = in.byte(), index = in.byte(), value = in.word();
  std::uint32_t answers = 0;
  all.port.edit = [&](model::words& message) {
    if (++answers == answer && index < message.size())
      message[index] = value;
  };
  bool started = false;
  all.run(starting(all, started));
  for (int step = 0; started && step < 64 && in.left != 0; ++step) {
    one_step(all, in);
    if (in.byte() % 2 == 0)
      all.run(pause(all));
    for (const hv::netvsc_further& lane : all.further)
      check(lane.sending() <= few.sends);
  }
  all.still.fill(false);
  bool stopped = false;
  all.run(stopping(all, stopped));
  all.run(leaving(all));
  if (!stopped)
    all.run(stopping(all, stopped));
  for (int i = 0; i < 100 && !all.idle(); ++i)
    all.run(pause(all, vtr::time::milliseconds(100)));
  check(stopped && all.idle() && all.memory.out == 0);
  for (const std::string_view each : all.host.violations)
    check(!each.starts_with("released"));
}

void run(cursor in) {
  switch (in.byte()) {
  case 's':
    return one_answer(in);
  case 'd':
    return one_driver(in);
  default:
    return;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  seed::decode({data, size}, [](auto in) { run({in.data(), in.size()}); });
  return 0;
}
