// The rings, with the host's end written out in each test: its indices are set by hand, so
// every order of the two sides' steps that matters can be made. vmbus_host.hpp's own ring code
// checks the layout again, from the other side, in hyperv_vmbus_test.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::hyperv;

namespace {

constexpr std::size_t capacity = 4096;

// One ring's memory, and the host's view of it.
struct shared_ring {
  std::unique_ptr<page[]> pages = std::make_unique<page[]>(1 + capacity / 4096);
  std::span<std::byte> memory() { return {pages[0].bytes, 4096 + capacity}; }
  ring_header& header() { return *reinterpret_cast<ring_header*>(pages[0].bytes); }
  std::byte* data() { return pages[1].bytes; }

  // Writes a packet's bytes as the host does, wherever they fall, and moves its index.
  void host_write(std::vector<std::uint16_t> head, std::uint64_t transaction, std::size_t length) {
    std::vector<std::byte> bytes(std::max<std::size_t>(length, 16) + 8);
    std::memcpy(bytes.data(), head.data(), 8);
    std::memcpy(bytes.data() + 8, &transaction, 8);
    for (std::size_t i = 16; i < length; ++i)
      bytes[i] = static_cast<std::byte>(i);
    for (const std::byte b : bytes) {
      data()[header().write_index] = b;
      header().write_index = (header().write_index + 1) % capacity;
    }
  }
  // An in-band packet with `payload` bytes, a multiple of 8.
  void host_send(std::size_t payload, std::uint64_t transaction = 1) {
    const auto units = static_cast<std::uint16_t>((16 + payload) / 8);
    host_write({6, 2, units, 0}, transaction, 16 + payload);
  }
};

std::vector<std::byte> pattern(std::size_t n) {
  std::vector<std::byte> out(n);
  for (std::size_t i = 0; i < n; ++i)
    out[i] = static_cast<std::byte>(i * 7 + 1);
  return out;
}
outgoing_packet in_band(std::span<const std::byte> payload) { return {.payload = payload}; }

} // namespace

// --- writing ----------------------------------------------------------------------------

TEST_CASE("a new ring is empty, and says it uses requests for space") {
  shared_ring ring;
  std::memset(ring.pages[0].bytes, 0xff, 4096);
  const ring_writer writer(ring.memory());
  CHECK_EQ(ring.header().write_index, 0u);
  CHECK_EQ(ring.header().read_index, 0u);
  CHECK_EQ(ring.header().interrupt_mask, 0u);
  CHECK_EQ(ring.header().pending_send_bytes, 0u);
  CHECK_EQ(ring.header().features, 1u);
}

TEST_CASE("a packet is its header, descriptor, padded payload and trailer") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  std::memset(ring.data(), 0xee, capacity);
  const auto first = pattern(8), descriptor = pattern(16), payload = pattern(5);
  CHECK(writer.try_send(in_band(first)) == send_outcome::sent_signal);
  CHECK(writer.try_send({.type = packet_type::gpa_direct,
                         .completion_requested = true,
                         .transaction = 0x1122334455667788,
                         .descriptor = descriptor,
                         .payload = payload}) == send_outcome::sent);
  constexpr std::uint32_t start = 32;
  CHECK_EQ(packet_bytes(16, 5), 48u);
  CHECK_EQ(ring.header().write_index, start + 48);
  std::uint16_t head[4];
  std::memcpy(head, ring.data() + start, 8);
  CHECK_EQ(unsigned{head[0]}, 9u);
  CHECK_EQ(unsigned{head[1]}, 4u); // (16 + 16) / 8
  CHECK_EQ(unsigned{head[2]}, 5u); // and the payload's one unit; not the trailer
  CHECK_EQ(unsigned{head[3]}, 1u);
  std::uint64_t transaction = 0;
  std::memcpy(&transaction, ring.data() + start + 8, 8);
  CHECK_EQ(transaction, 0x1122334455667788u);
  CHECK(std::memcmp(ring.data() + start + 16, descriptor.data(), 16) == 0);
  CHECK(std::memcmp(ring.data() + start + 32, payload.data(), 5) == 0);
  constexpr std::byte zeros[3] = {};
  CHECK(std::memcmp(ring.data() + start + 37, zeros, 3) == 0); // no stale bytes leave
  std::uint32_t trailer[2];
  std::memcpy(trailer, ring.data() + start + 40, 8);
  CHECK_EQ(trailer[0], 0u);
  CHECK_EQ(trailer[1], start);
}

TEST_CASE("a packet wraps at the ring's end") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  const auto filler = pattern(4040), payload = pattern(64);
  CHECK(writer.try_send(in_band(filler)) == send_outcome::sent_signal);
  CHECK_EQ(ring.header().write_index, 4064u);
  ring.header().read_index = 4064;
  CHECK(writer.try_send(in_band(payload)) == send_outcome::sent_signal);
  CHECK_EQ(ring.header().write_index, 4064u + 88 - 4096);
  CHECK(std::memcmp(ring.data() + 4080, payload.data(), 16) == 0);
  CHECK(std::memcmp(ring.data(), payload.data() + 16, 48) == 0);
}

TEST_CASE("the host is signaled only when it had read everything and wants signals") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  const auto payload = pattern(8);
  CHECK(writer.try_send(in_band(payload)) == send_outcome::sent_signal);
  CHECK(writer.try_send(in_band(payload)) == send_outcome::sent); // it has one to read
  ring.header().read_index = 32;
  CHECK(writer.try_send(in_band(payload)) == send_outcome::sent); // still
  ring.header().read_index = 96;
  ring.header().interrupt_mask = 1;
  CHECK(writer.try_send(in_band(payload)) == send_outcome::sent); // it is reading
  ring.header().read_index = 128;
  ring.header().interrupt_mask = 0;
  CHECK(writer.try_send(in_band(payload)) == send_outcome::sent_signal);
}

TEST_CASE("a ring is never filled, as full would look empty") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  const auto most = pattern(capacity - 16 - 24);
  CHECK_EQ(packet_bytes(0, most.size()), writer.packet_max());
  CHECK(writer.try_send(in_band(most)) == send_outcome::sent_signal);
  // 16 bytes are left; the least packet has 24.
  CHECK(writer.try_send(in_band({})) == send_outcome::full);
  ring.header().read_index = 8; // 24 left: they would fill it
  CHECK(writer.try_send(in_band({})) == send_outcome::full);
  CHECK_EQ(ring.header().write_index, 4080u);
  ring.header().read_index = 16;
  CHECK(writer.try_send(in_band({})) == send_outcome::sent);
}

TEST_CASE("a packet longer than packet_max is the caller's error") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  const auto payload = pattern(capacity - 16 - 24 + 1);
  CHECK(vtr::testing::panics([&] { (void)writer.try_send(in_band(payload)); }));
}

TEST_CASE("a request for space is for 8 more than the packet, and the smallest stands") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  const auto most = pattern(capacity - 16 - 24);
  CHECK(writer.request_space(1000)); // there is room: nothing to ask for
  CHECK_EQ(ring.header().pending_send_bytes, 0u);
  CHECK(writer.try_send(in_band(most)) == send_outcome::sent_signal);
  CHECK(!writer.request_space(1000));
  CHECK_EQ(ring.header().pending_send_bytes, 1008u);
  CHECK(!writer.request_space(2000));
  CHECK_EQ(ring.header().pending_send_bytes, 1008u);
  CHECK(!writer.request_space(104));
  CHECK_EQ(ring.header().pending_send_bytes, 112u);
  ring.header().read_index = 1000;
  CHECK(writer.request_space(1000));
  CHECK_EQ(ring.header().pending_send_bytes, 112u);
  writer.cancel_request();
  CHECK_EQ(ring.header().pending_send_bytes, 0u);
  CHECK(!writer.request_space(2000));
  CHECK_EQ(ring.header().pending_send_bytes, 2008u);
}

TEST_CASE("a read index outside the ring or between units corrupts it for good") {
  for (const std::uint32_t bad : {std::uint32_t{capacity}, 0xfffffff8u, 4u}) {
    shared_ring ring;
    ring_writer writer(ring.memory());
    ring.header().read_index = bad;
    CHECK(writer.try_send(in_band({})) == send_outcome::corrupt);
    CHECK(writer.corrupt());
    CHECK_EQ(ring.header().write_index, 0u);
    ring.header().read_index = 0;
    CHECK(writer.try_send(in_band({})) == send_outcome::corrupt);
    CHECK(writer.request_space(100)); // nothing to wait for
  }
}

TEST_CASE("what the host writes over the guest's own index changes nothing") {
  shared_ring ring;
  ring_writer writer(ring.memory());
  CHECK(writer.try_send(in_band({})) == send_outcome::sent_signal);
  ring.header().write_index = 0xfffffff0;
  CHECK(writer.try_send(in_band({})) == send_outcome::sent);
  CHECK_EQ(ring.header().write_index, 48u);
}

// --- reading ----------------------------------------------------------------------------

TEST_CASE("a packet is copied out with its descriptor and payload apart") {
  shared_ring ring;
  ring_reader reader(ring.memory());
  ring.host_write({7, 4, 6, 1}, 99, 48);
  std::vector<std::byte> into(256);
  const auto got = reader.try_receive(into);
  REQUIRE(got.has_value());
  CHECK(got->type == packet_type::transfer_pages);
  CHECK(got->completion_requested);
  CHECK_EQ(got->transaction, 99u);
  REQUIRE(got->descriptor.size() == 16);
  REQUIRE(got->payload.size() == 16);
  CHECK_EQ(std::to_integer<unsigned>(got->descriptor[0]), 16u);
  CHECK_EQ(std::to_integer<unsigned>(got->payload[0]), 32u);
  CHECK(got->payload.data() >= into.data() && got->payload.data() < into.data() + into.size());
  std::memset(ring.data(), 0xff, capacity); // a later change of the shared bytes
  CHECK_EQ(std::to_integer<unsigned>(got->payload[15]), 47u);
  CHECK(!reader.try_receive(into).has_value());
  CHECK(!reader.corrupt());
}

TEST_CASE("packets are read across the ring's end, for every place it can cut one") {
  shared_ring ring;
  ring_reader reader(ring.memory());
  std::vector<std::byte> into(256);
  bool good = true;
  int wrapped = 0;
  for (std::uint64_t i = 0; i < 2000; ++i) {
    const std::uint32_t before = ring.header().write_index;
    ring.host_send(40, i);
    wrapped += ring.header().write_index < before ? 1 : 0;
    const auto got = reader.try_receive(into);
    good = good && got && got->transaction == i && got->payload.size() == 40 &&
           got->payload[39] == std::byte{55};
  }
  CHECK(good);
  CHECK(wrapped > 20);
}

TEST_CASE("interrupts are off while there are packets and on when there are none") {
  shared_ring ring;
  ring_reader reader(ring.memory());
  std::vector<std::byte> into(256);
  ring.host_send(8);
  ring.host_send(8);
  CHECK(reader.try_receive(into).has_value());
  CHECK_EQ(ring.header().interrupt_mask, 1u);
  CHECK(reader.try_receive(into).has_value());
  CHECK_EQ(ring.header().interrupt_mask, 1u);
  CHECK(!reader.try_receive(into).has_value());
  CHECK_EQ(ring.header().interrupt_mask, 0u);
  CHECK_EQ(ring.header().read_index, 64u);
  ring.host_send(8);
  CHECK(reader.readable());
  CHECK_EQ(ring.header().interrupt_mask, 1u);
}

TEST_CASE("the space read is given back before the ring is drained") {
  shared_ring ring;
  ring_reader reader(ring.memory());
  std::vector<std::byte> into(1024);
  for (int i = 0; i < 4; ++i)
    ring.host_send(1000 - 16);
  CHECK(reader.try_receive(into).has_value());
  CHECK_EQ(ring.header().read_index, 0u);
  CHECK(reader.try_receive(into).has_value());
  CHECK_EQ(ring.header().read_index, 2 * 1008u);
}

TEST_CASE("the host is signaled when a read makes the space it asked for, and only then") {
  // Four packets of 1008 bytes: 64 bytes are free, 2080 after the first two are given back.
  const auto signals = [](std::uint32_t wanted) {
    shared_ring ring;
    ring_reader reader(ring.memory());
    std::vector<std::byte> into(1024);
    for (int i = 0; i < 4; ++i)
      ring.host_send(1000 - 16);
    ring.header().pending_send_bytes = wanted;
    std::vector<int> at;
    for (int i = 0; i < 5; ++i) {
      (void)reader.try_receive(into);
      if (reader.take_signal())
        at.push_back(i);
    }
    return at;
  };
  CHECK(signals(0).empty());
  CHECK(signals(56).empty()); // it had that already
  CHECK(signals(72) == std::vector{1});
  CHECK(signals(2080) == std::vector<int>({1, 3})); // whichever way the host counts
  CHECK(signals(2088) == std::vector{3});
  CHECK(signals(4096) == std::vector{3});
}

TEST_CASE("a packet longer than the caller's memory is dropped and counted") {
  shared_ring ring;
  ring_reader reader(ring.memory());
  std::vector<std::byte> into(64);
  ring.host_send(72, 1);
  ring.host_send(64, 2);
  const auto got = reader.try_receive(into);
  REQUIRE(got.has_value());
  CHECK_EQ(got->transaction, 2u);
  CHECK_EQ(reader.oversized(), 1u);
}

TEST_CASE("a write index that cannot be corrupts the ring for good") {
  for (const std::uint32_t bad : {std::uint32_t{capacity}, 0xfffffff8u, 36u}) {
    shared_ring ring;
    ring_reader reader(ring.memory());
    std::vector<std::byte> into(256);
    ring.host_send(8); // 32 bytes, whole before any of these
    ring.header().write_index = bad;
    CHECK(!reader.try_receive(into).has_value());
    CHECK(reader.corrupt());
    CHECK(reader.readable()); // so that a waiter learns of it
    ring.header().write_index = 0;
    CHECK(!reader.try_receive(into).has_value());
    CHECK(reader.corrupt());
  }
}

TEST_CASE("a packet that claims more than was written, or less than a header, is refused") {
  struct shape {
    std::uint16_t payload_at, length;
    std::size_t written;
  };
  for (const shape bad : {shape{2, 5, 32},      // 48 bytes with the trailer, of 40
                          shape{1, 4, 32},      // the payload inside the header
                          shape{5, 4, 32},      // the payload past the packet
                          shape{0, 0, 16},      // nothing at all
                          shape{2, 0xffff, 32}, // as long as can be said
                          shape{0xffff, 4, 32}}) {
    shared_ring ring;
    ring_reader reader(ring.memory());
    const std::size_t room = 1u << 20;
    std::vector<std::byte> into(room);
    ring.host_write({6, bad.payload_at, bad.length, 0}, 1, bad.written);
    CHECK(!reader.try_receive(into).has_value());
    CHECK(reader.corrupt());
  }
  shared_ring ring;
  ring_reader reader(ring.memory());
  std::vector<std::byte> into(256);
  ring.header().write_index = 16; // less than a header and a trailer
  CHECK(!reader.try_receive(into).has_value());
  CHECK(reader.corrupt());
}

TEST_CASE("a write index that goes back does not touch what was announced before") {
  shared_ring ring;
  ring_reader reader(ring.memory());
  std::vector<std::byte> into(256);
  ring.host_send(8);
  ring.host_send(8);
  CHECK(reader.try_receive(into).has_value());
  ring.header().write_index = 40;               // inside the second packet, already announced whole
  CHECK(reader.try_receive(into).has_value());  // from what was loaded and checked before
  CHECK(!reader.try_receive(into).has_value()); // the rest of the ring, which holds no packet
  CHECK(reader.corrupt());
}

TEST_CASE("memory that is no ring is the caller's error") {
  shared_ring ring;
  CHECK(vtr::testing::panics([&] { ring_reader reader(ring.memory().first(4096)); }));
  CHECK(vtr::testing::panics([&] { ring_writer writer(ring.memory().subspan(8)); }));
}
