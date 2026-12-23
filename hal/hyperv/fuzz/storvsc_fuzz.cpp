// A hostile storage controller, and hostile disks. The first byte picks what the rest is:
//   'a'  an answer to a command, or to a set-up step;
//   'q'  a byte for the question, then the disk's answer to it;
//   'd'  the whole driver on the simulated host (testing/storvsp_model.hpp): 3 bytes to
//        change one byte of one answer while it starts, 3 to change one of a disk's answers, then
//        steps, each an operation and its operands;
//   'x'  the rest is hexadecimal text (blanks and line ends ignored) for one of the above, as
//        the seeds are.
// Whatever the host does, every lease comes back exactly once, none while the host may still
// use it, and a write is a success only if the host was heard to say so, for all of it. While
// the host has not lied, no flush is a success for a write made to another disk, or through a
// channel since closed.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/storvsc.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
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
  // A copy of its exact size of all that is left.
  std::pair<std::unique_ptr<std::byte[]>, std::size_t> copy() {
    std::unique_ptr<std::byte[]> out(new std::byte[left]);
    if (left != 0)
      std::memcpy(out.get(), at, left);
    return {std::move(out), std::exchange(left, 0)};
  }
};

void one_answer(cursor in) {
  const auto [packet, size] = in.copy();
  const std::span<const std::byte> bytes(packet.get(), size);
  (void)hv::storage_operation_of(bytes);
  (void)hv::parse_storage_reply(bytes);
  const auto result = hv::parse_scsi_result(bytes);
  if (result && hv::judge(*result) == hv::scsi_verdict::good)
    check(result->adapter == 1 && result->disk == 0 && result->host_status == 0);
}

void one_question(cursor in) {
  const std::uint32_t which = in.byte();
  const auto [memory, size] = in.copy();
  const std::span<const std::byte> answer(memory.get(), size);
  switch (which % 5) {
  case 0:
    (void)hv::parse_inquiry(answer);
    return;
  case 1:
  case 2: {
    const auto got = which % 5 == 1 ? hv::parse_capacity_10(answer) : hv::parse_capacity_16(answer);
    check(!got || (got->block_bytes >= 512 && std::has_single_bit(got->block_bytes)));
    check(!got || which % 5 == 1 || got->blocks != 0);
    return;
  }
  case 3:
    (void)hv::parse_mode_sense(answer);
    return;
  default: {
    std::unique_ptr<std::uint8_t[]> units(new std::uint8_t[which / 5]);
    (void)hv::parse_report_luns(answer, {units.get(), which / 5});
  }
  }
}

// --- the driver -------------------------------------------------------------------------

// Leases of exactly the size asked for, counted; none is released while the host has it.
struct data_blocks {
  model::storvsp* port = nullptr;
  int out = 0;
  struct block {
    data_blocks* owner;
    std::size_t bytes;
  };
  vtr::lease take(std::size_t bytes) {
    ++out;
    return {static_cast<std::byte*>(::operator new(bytes, std::align_val_t{4096})),
            static_cast<std::uint32_t>(bytes),
            [](void* self, std::byte* storage) noexcept {
              const std::unique_ptr<block> released(static_cast<block*>(self));
              check(!released->owner->port->holds(storage, released->bytes));
              ::operator delete(storage, std::align_val_t{4096});
              --released->owner->out;
            },
            new block{this, bytes}};
  }
};

struct machine {
  model::hypervisor hyper;
  model::virtual_loop loop;
  model::vmbus_host host{hyper, loop};
  model::guest_memory memory{host};
  std::unique_ptr<std::array<hv::page, 2>> pages = std::make_unique<std::array<hv::page, 2>>();
  hv::basic_synic<model::access> synic{hv::features{~std::uint64_t{0}, true}, (*pages)[0],
                                       (*pages)[1], model::access{&hyper}};
  vtr::exec::executor ex{vtr::time::clock_ref(loop)};
  std::array<hv::offer_slot, 2> offers;
  std::array<hv::gpadl_slot, 3> gpadls;
  hv::vmbus bus{ex, host, synic, offers, gpadls};
  hv::vmbus_interrupts interrupts{synic};
  model::storvsp port{host};
  model::scsi_disk first{64, 512}, second{64, 512};
  model::scsi_disk* medium = &first; // the one in place
  data_blocks blocks{&port};
  hv::storvsc controller{ex, bus, interrupts};
  hv::storvsc_disk disk{controller, {}};
  std::uint64_t successes = 0; // that the host said, and no write has used yet
  int under_way = 0;

  // Unforced writes completed that no flush has answered for: each one's number, and the life
  // it was asked for in. A life ends when the disk is swapped or the controller stopped.
  struct cached_write {
    std::uint64_t number;
    std::uint32_t life;
  };
  std::vector<cached_write> cached;
  std::uint64_t completed = 0;
  std::uint32_t life = 0;
  bool honest = true; // the host has said only what is so

  void swap() {
    medium = medium == &first ? &second : &first;
    medium->attentions = {{6, 0x28, 0}};
    port.attach(*medium, 0);
    ++life;
  }

  void hear(std::span<const std::byte> packet) {
    const auto result = hv::parse_scsi_result(packet);
    if (result && result->adapter == 1 && result->disk == 0 && result->host_status == 0)
      ++successes;
  }

  void run(vtr::task<void> work) {
    vtr::exec::run(ex, std::move(work), loop, bus, interrupts, controller);
  }
};

vtr::task<void> starting(machine& all, bool& out_started) {
  try {
    (void)co_await all.bus.connect({.vp = 0});
    const auto offer = all.bus.find_offer(hv::scsi_class);
    check(offer.has_value());
    out_started = co_await all.controller.start(*offer, all.memory.take(6),
                                                {.vp = 0, .out_ring_bytes = 8192});
  } catch (const vtr::failure&) {
    out_started = false;
  }
}

vtr::task<void> opening(machine& all) {
  try {
    (void)co_await all.disk.open(all.blocks.take(64));
    check(vtr::io::valid_geometry(all.disk.geometry()));
  } catch (const vtr::failure&) {
  }
}

vtr::task<void> finding(machine& all, std::size_t room) {
  std::array<std::uint8_t, 4> units{};
  try {
    (void)co_await all.controller.find_disks(0, units, all.blocks.take(room));
  } catch (const vtr::failure&) {
  }
}

vtr::task<void> stopping(machine& all) {
  const bool has_rings = all.memory.out != 0;
  const vtr::lease rings = co_await all.controller.stop();
  check(rings.empty() != has_rings);
}
vtr::task<void> restarting(machine& all) {
  co_await stopping(all);
  ++all.life;
  const auto offer = all.bus.find_offer(hv::scsi_class);
  if (!offer) // rescinded
    co_return;
  try {
    (void)co_await all.controller.start(*offer, all.memory.take(6),
                                        {.vp = 0, .out_ring_bytes = 8192});
  } catch (const vtr::failure&) {
  }
}

vtr::task<void> pause(machine& all, std::int64_t microseconds) {
  (void)co_await all.ex.sleep_for(vtr::time::microseconds(microseconds));
}

vtr::task<void> writing(machine& all, std::uint64_t lba, std::uint32_t bytes, bool forced) {
  ++all.under_way;
  const std::uint32_t life = all.life;
  vtr::lease data = all.blocks.take(bytes);
  std::ranges::fill(data.append(bytes), std::byte{0x81});
  try {
    const auto done = co_await all.disk.write_blocks(
        lba, std::move(data), {}, forced ? vtr::io::block_write::fua : vtr::io::block_write::none);
    if (done.status) {
      check(*done.status == bytes && done.buffer.size() == bytes && all.successes != 0);
      --all.successes;
      if (!forced)
        all.cached.push_back({all.completed++, life});
    }
  } catch (const vtr::failure&) {
  }
  --all.under_way;
}

vtr::task<void> reading(machine& all, std::uint64_t lba, std::uint32_t count) {
  ++all.under_way;
  try {
    const std::size_t bytes = std::size_t{count} * all.disk.geometry().block_size;
    const auto done = co_await all.disk.read_blocks(
        lba, count, all.blocks.take(std::min<std::size_t>(bytes, 1u << 18)));
    check(!done.status || (*done.status == bytes && done.buffer.size() == bytes));
  } catch (const vtr::failure&) {
  }
  --all.under_way;
}

vtr::task<void> flushing(machine& all) {
  ++all.under_way;
  const std::uint64_t asked = all.completed;
  const std::uint32_t life = all.life;
  bool answered = false; // for the writes before it, one way or the other
  try {
    const auto done = co_await all.disk.flush();
    answered = done.has_value();
    for (const machine::cached_write& each : all.cached)
      check(!done || !all.honest || each.number >= asked || each.life == life);
  } catch (const vtr::failure& failed) {
    answered = failed.code() == vtr::errc::io_failure;
  }
  if (answered)
    std::erase_if(all.cached, [asked](const auto& each) { return each.number < asked; });
  --all.under_way;
}

void one_step(machine& all, cursor& in) {
  switch (in.byte() % 9) {
  case 0: {
    const std::uint32_t lba = in.byte(), count = 1 + in.byte() % 16, forced = in.byte();
    vtr::start_detached(writing(all, lba, count * 512, forced % 2 != 0));
    return;
  }
  case 1: {
    const std::uint32_t lba = in.byte();
    vtr::start_detached(reading(all, lba, in.byte() % 17));
    return;
  }
  case 2:
    vtr::start_detached(flushing(all));
    return;
  case 3:
    all.port.hold = !all.port.hold;
    return all.port.release(in.byte() % 4);
  case 4: { // the end of a command held back, as the input has it, or of none
    all.honest = false;
    const std::uint32_t index = in.byte(), odd = in.byte();
    const std::uint64_t id =
        index < all.port.held() ? all.port.held_id(index) : index | std::uint64_t{in.byte()} << 32;
    all.port.drop(id);
    model::scsi_ending end{.adapter = static_cast<std::uint8_t>(in.byte()),
                           .disk = static_cast<std::uint8_t>(in.byte()),
                           .host_status = in.byte(),
                           .transferred = in.half()};
    if (odd % 2 != 0)
      end.sense =
          hv::scsi_sense{static_cast<std::uint8_t>(in.byte()), static_cast<std::uint8_t>(in.byte()),
                         static_cast<std::uint8_t>(in.byte())};
    return all.port.complete(id, end);
  }
  case 5: { // any packet
    all.honest = false;
    const std::uint32_t type = in.byte(), id = in.byte(), high = in.half();
    std::vector<std::byte> payload(in.byte() % 11 * 8);
    for (std::byte& each : payload)
      each = static_cast<std::byte>(in.byte());
    const std::uint64_t full = id | std::uint64_t{high} << 32;
    if (type == 11) { // it may complete a command, whose data the port then no longer reads
      all.port.drop(full);
      all.hear(payload);
    }
    return all.port.say(static_cast<std::uint16_t>(type), full, std::move(payload));
  }
  case 6: // things for the disk to say
    all.medium->attentions.push_back({static_cast<std::uint8_t>(in.byte()),
                                      static_cast<std::uint8_t>(in.byte()),
                                      static_cast<std::uint8_t>(in.byte())});
    return;
  case 7:
    if (const std::uint32_t what = in.byte(); what == 7)
      all.host.rescind(all.port.device);
    else if (what == 8)
      all.run(pause(all, 230'000'000)); // whatever is held times out
    else if (what == 10)
      all.swap();
    else if (what == 11)
      all.port.detach(0);
    else if (what == 12)
      all.port.attach(*all.medium, 0);
    else if (what == 13)
      all.run(restarting(all));
    else if (auto* const channel = all.port.channel();
             what == 9 && channel != nullptr && channel->open) {
      all.honest = false;
      all.host.set_index(*channel, in.byte() % 2 != 0, in.byte() % 4, in.half());
    }
    return;
  default:
    return all.run(in.byte() % 2 != 0 ? opening(all) : finding(all, 16 + in.byte() % 64));
  }
}

void one_driver(cursor in) {
  machine all;
  all.synic.enable_source(hv::vmbus_source, 0x40);
  all.host.add(all.port.device);
  all.port.attach(*all.medium, 0);
  const std::uint32_t answer = in.byte(), index = in.byte(), value = in.byte();
  std::uint32_t answers = 0;
  all.port.edit = [&](std::vector<std::byte>& packet) {
    if (++answers == answer)
      packet[index % packet.size()] = static_cast<std::byte>(value);
  };
  const std::uint32_t question = in.byte(), at = in.byte(), told = in.byte();
  all.honest = question == 0;
  std::uint32_t questions = 0;
  all.port.edit_data = [&](std::vector<std::byte>& data) {
    if (++questions == question && !data.empty())
      data[at % data.size()] = static_cast<std::byte>(told);
  };
  // A write's success needs one of these.
  all.port.edit_completion = [&](std::vector<std::byte>& packet) { all.hear(packet); };
  bool started = false;
  all.run(starting(all, started));
  if (started)
    all.run(opening(all));
  for (int step = 0; started && step < 64 && in.left != 0; ++step) {
    one_step(all, in);
    if (in.byte() % 2 == 0)
      all.run(pause(all, 5));
    check(all.controller.in_flight() <= hv::storvsc_requests);
  }
  if (!started && all.memory.out == 0)
    return; // the channel was never opened
  all.run(stopping(all));
  check(all.under_way == 0 && all.blocks.out == 0 && all.memory.out == 0);
}

void run(cursor in) {
  switch (in.byte()) {
  case 'a':
    return one_answer(in);
  case 'q':
    return one_question(in);
  case 'd':
    return one_driver(in);
  default:
    return;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || data[0] != 'x') {
    run({data, size});
    return 0;
  }
  std::vector<std::uint8_t> decoded;
  int high = -1;
  for (std::size_t i = 1; i < size; ++i) {
    const char c = static_cast<char>(data[i]);
    const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (digit < 0)
      continue;
    if (high < 0) {
      high = digit;
    } else {
      decoded.push_back(static_cast<std::uint8_t>(high << 4 | digit));
      high = -1;
    }
  }
  run({decoded.data(), decoded.size()});
  return 0;
}
