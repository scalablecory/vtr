// A hostile virtual switch port. The first byte picks what the rest is:
//   'p'  4 bytes for a message's length, then the start of a PACKET message;
//   'c'  a control message;
//   'd'  the whole driver on the simulated host (testing/netvsp_model.hpp): 6 bytes for a
//        word of an answer to change while it starts, then steps, each an operation and its
//        operands;
//   'x'  the rest is hexadecimal text (blanks and line ends ignored) for one of the above, as
//        the seeds are.
// Whatever the host does, every lease comes back exactly once: a frame when the host completes
// it or is gone, the shared memory when the driver has stopped.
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
#include <vtr/hyperv/netvsc.hpp>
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
  // A copy of its exact size of up to `most` of what is left.
  std::pair<std::unique_ptr<std::byte[]>, std::size_t> copy(std::size_t most) {
    const std::size_t size = std::min(left, most);
    std::unique_ptr<std::byte[]> out(new std::byte[size]);
    if (size != 0)
      std::memcpy(out.get(), at, size);
    at += size;
    left -= size;
    return {std::move(out), size};
  }
};

void one_packet(cursor in) {
  const std::uint32_t bytes = in.word();
  const auto [head, size] = in.copy(hv::rndis_head_bytes);
  const auto got = hv::parse_rndis_packet({head.get(), size}, bytes);
  if (!got)
    return;
  check(got->bytes != 0 && got->offset >= hv::rndis_packet_bytes);
  check(std::uint64_t{got->offset} + got->bytes <= bytes);
}

void one_control(cursor in) {
  const auto [message, size] = in.copy(hv::rndis_head_bytes);
  const auto got = hv::parse_rndis_control({message.get(), size});
  if (!got || got->value.empty())
    return;
  check(got->value.data() >= message.get() + 24);
  check(got->value.data() + got->value.size() <= message.get() + size);
}

// --- the driver -------------------------------------------------------------------------

// Leases of exactly the size asked for, counted.
struct frames {
  int out = 0;
  vtr::lease take(std::size_t bytes) {
    ++out;
    return {new std::byte[bytes], static_cast<std::uint32_t>(bytes),
            [](void* self, std::byte* storage) noexcept {
              delete[] storage;
              --static_cast<frames*>(self)->out;
            },
            this};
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
  model::netvsp port{host};
  frames pool;
  hv::netvsc nic{ex, bus, interrupts};
  bool receiving = false;

  void run(vtr::task<void> work) {
    vtr::exec::run(ex, std::move(work), loop, bus, interrupts, nic);
  }
};

vtr::task<void> starting(machine& all, bool& out_started) {
  try {
    (void)co_await all.bus.connect({.vp = 0});
    const auto offer = all.bus.find_offer(hv::network_class);
    check(offer.has_value());
    constexpr hv::netvsc_slots few{.sends = 4, .received = 8, .transfers = 4};
    static_assert(few.work_bytes() <= 4096 && few.record_bytes() <= 8192);
    out_started = co_await all.nic.start(
        *offer, {all.memory.take(6), all.memory.take(8), all.memory.take(1), all.memory.take(2)},
        {.vp = 0, .out_ring_bytes = 8192, .slots = few});
  } catch (const vtr::failure&) {
    out_started = false;
  }
}

vtr::task<void> stopping(machine& all) {
  const hv::netvsc_memory back = co_await all.nic.stop();
  check(!back.rings.empty() && !back.receive_buffer.empty() && !back.work.empty());
}

vtr::task<void> receiving(machine& all, std::size_t room) {
  try {
    const auto got = co_await all.nic.receive(all.pool.take(room));
    check(!got.status || (*got.status == got.buffer.size() && *got.status <= room));
  } catch (const vtr::failure&) {
  }
  all.receiving = false;
}

vtr::task<void> pause(machine& all, vtr::time::duration span = vtr::time::microseconds(5)) {
  (void)co_await all.ex.sleep_for(span);
}

void send(machine& all, std::size_t bytes) {
  vtr::lease frame = all.pool.take(bytes);
  std::ranges::fill(frame.append(static_cast<std::uint32_t>(bytes)), std::byte{0x81});
  try {
    (void)all.nic.try_transmit(std::move(frame));
  } catch (const vtr::failure&) {
  }
}

void one_step(machine& all, cursor& in) {
  switch (in.byte() % 16) { // 10 to 15 do nothing
  case 0: {                 // what is in the receive buffer
    const std::size_t at = in.half() % (8 * 4096);
    const std::uint32_t bytes = in.byte();
    for (std::size_t i = 0; i < bytes; ++i)
      if (std::byte* const to = all.port.receive_byte(at + i))
        *to = static_cast<std::byte>(in.byte());
    return;
  }
  case 1: { // a packet that points there
    std::vector<std::array<std::uint32_t, 2>> ranges(in.byte() % 8);
    for (auto& range : ranges)
      range = {in.half(), in.half()};
    const std::uint32_t odd = in.byte();
    return all.port.transfer(ranges, {}, odd & 1, odd == 254 ? 1 : 0xcafe,
                             odd == 255 ? std::optional(in.word()) : std::nullopt);
  }
  case 2: { // any packet; many ids are of something
    const std::uint32_t type = in.byte(), id = in.byte(), high = in.half();
    const std::uint64_t full = id | std::uint64_t{high} << 32 | std::uint64_t{high >> 15} << 63;
    if (type == 11) // it may complete a frame, which the port then no longer reads
      all.port.forget_send(full);
    return all.port.say(static_cast<std::uint16_t>(type), 0, full, {in.word(), in.word()},
                        {in.byte(), in.byte(), in.word()});
  }
  case 3:
    return send(all, 1 + in.half() % 1600);
  case 4:
    if (!std::exchange(all.receiving, true))
      vtr::start_detached(receiving(all, 1 + in.half() % 1600));
    return;
  case 5:
    all.port.hold_sends = !all.port.hold_sends;
    all.port.release_sends(in.byte() % 4);
    return;
  case 6: // a frame, honestly
    return all.port.arrive(model::frame_bytes(1 + in.half() % 1514, std::byte{0x81}));
  case 7:
    if (in.byte() == 7)
      all.host.rescind(all.port.device);
    else if (auto* const channel = all.port.channel(); channel != nullptr && channel->open)
      all.host.set_index(*channel, in.byte() % 2 != 0, in.byte() % 4, in.half());
    return;
  case 8: { // the host answers keepalives, says no to them, or stops answering
    const std::uint32_t how = in.byte() % 3;
    all.port.mute_rndis.clear();
    if (how == 2)
      all.port.mute_rndis.insert(8);
    all.port.rndis_status[8] = how;
    return;
  }
  case 9: { // time without a word, up to 16 s: keepalives go out, and may find no answer
    all.run(pause(all, vtr::time::milliseconds(in.byte() * 64)));
    return;
  }
  default:
    return;
  }
}

void one_driver(cursor in) {
  machine all;
  all.synic.enable_source(hv::vmbus_source, 0x40);
  all.host.add(all.port.device);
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
    check(all.nic.sending() <= 4);
  }
  if (!started && all.memory.out == 0)
    return; // the channel was never opened
  all.run(stopping(all));
  all.run(pause(all)); // a receive still pending ends as closed
  check(!all.receiving && all.pool.out == 0 && all.memory.out == 0);
}

void run(cursor in) {
  switch (in.byte()) {
  case 'p':
    return one_packet(in);
  case 'c':
    return one_control(in);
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
