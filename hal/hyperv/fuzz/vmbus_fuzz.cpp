// A hostile VMBus host: any channel message, and rings whose indices, flags and data it
// writes at any moment. The first byte picks which:
//   'm'  the rest is a channel message;
//   'r'  a ring the guest reads: 2 bytes for the size of its packet memory, then steps;
//   'w'  a ring the guest writes: steps;
//   'x'  the rest is hexadecimal text (blanks and line ends ignored) for one of the above, as
//        the seeds are.
// A step is 2 bytes for the index the host stores, 1 for its other fields. What the steps
// leave is also the ring's data. Memory is allocated at its exact size.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>

namespace hv = vtr::hyperv;

namespace {

void check(bool holds) {
  if (!holds)
    std::abort();
}

// The input, read from the front; zeros past its end.
struct cursor {
  const std::uint8_t* at;
  std::size_t left;
  std::uint8_t byte() {
    if (left == 0)
      return 0;
    --left;
    return *at++;
  }
  std::uint32_t word() {
    const std::uint32_t low = byte();
    return low | std::uint32_t{byte()} << 8;
  }
};

void one_message(cursor in) {
  const std::unique_ptr<std::byte[]> exact(new std::byte[in.left]);
  if (in.left != 0)
    std::memcpy(exact.get(), in.at, in.left);
  const auto got = hv::decode_channel_message({exact.get(), in.left});
  if (!got)
    return;
  using type = hv::channel_message_type;
  const bool names_channel = got->type == type::offer || got->type == type::rescind ||
                             got->type == type::open_result || got->type == type::gpadl_created;
  check(names_channel == (got->relid != 0) && got->relid <= hv::relid_max);
  check((got->type != type::gpadl_created && got->type != type::gpadl_torndown) || got->gpadl != 0);
  check(got->type != type::offer || got->offer.relid == got->relid);
}

constexpr std::size_t capacity = 4096;

struct shared_ring {
  std::unique_ptr<hv::page[]> pages = std::make_unique<hv::page[]>(2);
  std::span<std::byte> memory() { return {pages[0].bytes, 2 * sizeof(hv::page)}; }
  hv::ring_header& header() { return *reinterpret_cast<hv::ring_header*>(pages[0].bytes); }
  void fill(cursor in) {
    for (std::size_t i = 0; i < capacity && in.left != 0; ++i)
      pages[1].bytes[i] = static_cast<std::byte>(in.byte());
  }
};

// Mostly a possible index, as every impossible one ends the ring.
std::uint32_t hostile_index(std::uint32_t raw) {
  return raw % 64 == 63 ? raw << 16 | raw : (raw * 8) % capacity;
}

void read_ring(cursor in) {
  shared_ring ring;
  hv::ring_reader reader(ring.memory());
  ring.fill(in);
  const std::size_t room = in.word() % 8192;
  const std::unique_ptr<std::byte[]> into(new std::byte[room]);
  for (int step = 0; step < 64 && in.left != 0; ++step) {
    ring.header().write_index = hostile_index(in.word());
    ring.header().pending_send_bytes = in.byte() * 40u;
    // A wait asks this first, and must hear of a ring it finds corrupt.
    if (step % 2 != 0) {
      const bool readable = reader.readable();
      check(readable || !reader.corrupt());
    }
    // Every packet takes 24 bytes or more, so a ring holds no more than this many.
    int packets = 0;
    while (const auto got = reader.try_receive({into.get(), room})) {
      check(++packets <= static_cast<int>(capacity / 24));
      const std::byte* const begin = into.get();
      check(got->descriptor.data() >= begin && got->payload.data() >= begin);
      check(got->descriptor.data() + got->descriptor.size() <= begin + room);
      check(got->payload.data() + got->payload.size() <= begin + room);
    }
    (void)reader.take_signal();
    check(ring.header().read_index < capacity && ring.header().read_index % 8 == 0);
    // Drained, it interrupts for what comes next.
    check(reader.corrupt() || ring.header().interrupt_mask == 0);
    check(reader.readable() == reader.corrupt());
  }
}

void write_ring(cursor in) {
  shared_ring ring;
  hv::ring_writer writer(ring.memory());
  for (int step = 0; step < 64 && in.left != 0; ++step) {
    ring.header().read_index = hostile_index(in.word());
    const unsigned flags = in.byte();
    ring.header().interrupt_mask = flags & 1;
    const std::vector<std::byte> payload((flags >> 1) * 31u);
    const std::size_t total = hv::packet_bytes(0, payload.size());
    if (total > writer.packet_max())
      continue;
    const bool space = writer.request_space(total);
    const auto sent = writer.try_send({.payload = payload});
    check(space == (sent != hv::send_outcome::full));
    check(writer.corrupt() == (sent == hv::send_outcome::corrupt));
    check(ring.header().write_index < capacity && ring.header().write_index % 8 == 0);
    check(!(flags & 1) || sent != hv::send_outcome::sent_signal);
  }
}

void run(cursor in) {
  switch (in.byte()) {
  case 'm':
    return one_message(in);
  case 'r':
    return read_ring(in);
  case 'w':
    return write_ring(in);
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
