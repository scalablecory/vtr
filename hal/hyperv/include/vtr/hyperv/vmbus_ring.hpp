// The two rings of a VMBus channel, in memory shared with the host: a page of indices and
// flags, then the data, whole pages used as a circle. The guest writes one ring and reads the
// other. Decisions 0200 and 0201 name the sources; no specification covers them.
//
// The host is untrusted and writes at any moment. Each side here keeps its own index in
// private memory and never reads it back; the host's index is loaded once, checked, and used
// from the copy; a packet is copied to the caller's memory and only then looked at. What
// cannot be true (an index outside the ring, a packet longer than what was written) makes
// the ring `corrupt` for good.
//
// Interrupts, as the protocol wants them, in both directions:
//   - A write signals the reader only if the ring was empty before it and the reader has not
//     masked interrupts.
//   - A read signals the writer only if the writer asked for an amount of space and this read
//     is what made it available.
//   - A side that is about to wait first says so (unmasks, or asks for space), then looks
//     once more. Each such pair is a store, a full fence and a load, against the same pair in
//     the other order on the other side. A reader that is polled while its core is awake waits
//     only when the core is about to sleep (ring_reader::before_sleep). Linux's network driver
//     has this order too (hv_end_read in its include/linux/hyperv.h): no document of Microsoft's
//     states it.
// The rings signal nothing themselves: they say when to. A host that is signaled for nothing
// may throttle the guest.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/hyperv/vmbus_message.hpp>

namespace vtr::hyperv {

// What a ring's packet is, which says what its descriptor holds.
enum class packet_type : std::uint16_t {
  in_band = 6,        // the payload is all there is
  transfer_pages = 7, // the descriptor names ranges of a GPADL shared earlier
  gpa_direct = 9,     // the descriptor lists pages of the guest's memory
  completion = 11,    // answers a packet that asked for it, by its transaction id
};

inline constexpr std::size_t packet_header_bytes = 16, packet_trailer_bytes = 8;

// A packet to send. The spans are read during the call only.
struct outgoing_packet {
  packet_type type = packet_type::in_band;
  bool completion_requested = false;
  std::uint64_t transaction = 0;              // comes back in the completion
  std::span<const std::byte> descriptor = {}; // what the type adds to the header, in 8 bytes
  std::span<const std::byte> payload = {};
};

// A packet as received, in the caller's memory. Its type may be any number.
struct incoming_packet {
  packet_type type{};
  bool completion_requested = false;
  std::uint64_t transaction = 0;
  std::span<const std::byte> descriptor;
  std::span<const std::byte> payload; // up to 7 bytes of padding included
};

// The bytes a packet with a descriptor and payload of these sizes takes in a ring.
constexpr std::size_t packet_bytes(std::size_t descriptor, std::size_t payload) noexcept {
  return ((packet_header_bytes + descriptor + payload + 7) & ~std::size_t{7}) +
         packet_trailer_bytes;
}

// The page before a ring's data. Every field but `features` changes while the ring is open.
struct ring_header {
  std::uint32_t write_index;        // the writer's: where the next packet goes, in bytes
  std::uint32_t read_index;         // the reader's: equal to the writer's when the ring is empty
  std::uint32_t interrupt_mask;     // the reader's: 1 while it needs no signal
  std::uint32_t pending_send_bytes; // the writer's: the space it waits for, or 0
  std::uint32_t reserved[12];
  std::uint32_t features; // the writer's: bit 0, it uses pending_send_bytes
  std::byte padding[shared_page_bytes - 68];
};
static_assert(sizeof(ring_header) == shared_page_bytes);
static_assert(offsetof(ring_header, features) == 64);

// What became of a packet to send.
enum class send_outcome : std::uint8_t {
  sent,
  sent_signal, // sent, and the host is to be signaled
  full,        // no space now
  corrupt,     // the host broke the ring
};

// The guest's end of the ring it writes. One user at a time, on the channel's core.
class ring_writer {
public:
  // `memory` is a header page and at least one page of data, at most 4 GiB together, not yet
  // known to the host; it outlives the object.
  explicit ring_writer(std::span<std::byte> memory) noexcept;

  // The longest packet (packet_bytes) that can ever be sent. Shorter than the ring by enough
  // that a host which counts free space either way can grant it.
  [[nodiscard]] std::size_t packet_max() const noexcept;

  // The packet is one packet_bytes(...) <= packet_max() long, with a descriptor that is a
  // multiple of 8 bytes: anything else panics.
  [[nodiscard]] send_outcome try_send(const outgoing_packet& packet) noexcept;

  // Whether `bytes` (packet_bytes, at most packet_max) can be sent now. If not, the host has
  // been asked to signal when they can. Of several requests the smallest stands, until
  // cancel_request. True of a corrupt ring: there is nothing to wait for.
  [[nodiscard]] bool request_space(std::size_t bytes) noexcept;

  // Withdraws every request: after a signal, before those still waiting ask again. A request
  // left standing costs at most a signal nobody needs.
  void cancel_request() noexcept;

  [[nodiscard]] bool corrupt() const noexcept { return corrupt_; }

private:
  std::uint32_t used(std::uint32_t read_index) const noexcept;
  bool load_read_index(std::uint32_t& out_index) noexcept;
  std::uint32_t put(std::uint32_t at, std::span<const std::byte> bytes) noexcept;

  ring_header* shared_;
  std::byte* data_;
  std::uint32_t capacity_;        // of the data, in bytes
  std::uint32_t write_index_ = 0; // what the host was last given
  std::uint32_t requested_ = 0;   // pending_send_bytes as last written
  bool corrupt_ = false;
};

// The guest's end of the ring it reads. One user at a time, on the channel's core.
class ring_reader {
public:
  // As ring_writer's.
  explicit ring_reader(std::span<std::byte> memory) noexcept;

  // Copies the next packet's descriptor and payload into `into`, which the spans of the
  // result refer to. A packet with more than fits there is dropped and counted.
  //
  // Empty means that the ring is empty, or corrupt. An empty ring has interrupts unmasked and
  // was looked at again after that, so the next packet signals. While there are packets,
  // interrupts are masked and the space read may not have been given back yet: the caller
  // goes on until it gets nothing. A quiet reader's interrupts stay masked then.
  [[nodiscard]] std::optional<incoming_packet> try_receive(std::span<std::byte> into) noexcept;

  // A quiet reader is for a loop that looks at the ring each time round and calls before_sleep()
  // before it sleeps. The host then interrupts a core that sleeps, and none that is awake. From
  // now on; a new reader is not quiet.
  void set_quiet(bool quiet) noexcept { quiet_ = quiet; }
  // The last look before the core sleeps: unmasks interrupts, and says whether it may sleep. True:
  // the next packet signals. False: a packet has come, and the loop goes round once more. True as
  // well, with nothing changed, while the user of the ring leaves packets in it that it knows of,
  // or has not come to its end, and of a corrupt ring: those are not what it waits for.
  [[nodiscard]] bool before_sleep() noexcept;

  // Whether try_receive has something to say: a packet, or that the ring is corrupt.
  [[nodiscard]] bool readable() noexcept;

  // True once after a read that gave the host the space it waits for: signal it.
  [[nodiscard]] bool take_signal() noexcept;

  [[nodiscard]] bool corrupt() const noexcept { return corrupt_; }
  // Of the data, in bytes; what the ring can hold is less.
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  // Packets dropped for being longer than the caller's memory.
  [[nodiscard]] std::uint64_t oversized() const noexcept { return oversized_; }

private:
  std::uint32_t distance(std::uint32_t from, std::uint32_t to) const noexcept;
  bool load_write_index() noexcept;
  void get(std::uint32_t at, std::span<std::byte> out) const noexcept;
  void give_back() noexcept;
  bool refill() noexcept;

  ring_header* shared_;
  const std::byte* data_;
  std::uint32_t capacity_;
  std::uint32_t read_index_ = 0;  // the next packet
  std::uint32_t given_index_ = 0; // what the host was last told: at or behind read_index_
  std::uint32_t end_ = 0;         // the host's index as last loaded and checked
  std::uint64_t oversized_ = 0;
  bool masked_ = false;
  bool quiet_ = false;  // an empty ring stays masked until before_sleep()
  bool signal_ = false; // owed to the host
  bool corrupt_ = false;
};

} // namespace vtr::hyperv
