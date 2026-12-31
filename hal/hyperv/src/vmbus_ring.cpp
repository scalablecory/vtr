// VMBus rings. Fences are the C++ ones: the host's side is another processor, not a device
// that masters the bus.
#include <algorithm>
#include <cstring>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>

namespace vtr::hyperv {

namespace {

constexpr std::uint16_t completion_flag = 1;

// The fixed part of a packet: sizes are in units of 8 bytes, the trailer not counted.
struct packet_header {
  std::uint16_t type;
  std::uint16_t payload_at;
  std::uint16_t length;
  std::uint16_t flags;
  std::uint64_t transaction;
};
static_assert(sizeof(packet_header) == packet_header_bytes);

std::uint32_t load(const std::uint32_t& shared) noexcept {
  return __atomic_load_n(&shared, __ATOMIC_ACQUIRE);
}
void store(std::uint32_t& shared, std::uint32_t value) noexcept {
  __atomic_store_n(&shared, value, __ATOMIC_RELEASE);
}
void full_fence() noexcept { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

std::uint32_t data_bytes(std::span<std::byte> memory) noexcept {
  VTR_ASSERT(memory.size() >= 2 * shared_page_bytes && memory.size() % shared_page_bytes == 0 &&
             memory.size() <= UINT32_MAX &&
             reinterpret_cast<std::uintptr_t>(memory.data()) % shared_page_bytes == 0);
  return static_cast<std::uint32_t>(memory.size() - shared_page_bytes);
}
ring_header* start_ring(std::span<std::byte> memory) noexcept {
  (void)data_bytes(memory); // checks it
  std::memset(memory.data(), 0, shared_page_bytes);
  return reinterpret_cast<ring_header*>(memory.data());
}

} // namespace

// --- the ring the guest writes ----------------------------------------------------------

ring_writer::ring_writer(std::span<std::byte> memory) noexcept
    : shared_(start_ring(memory)), data_(memory.data() + shared_page_bytes),
      capacity_(data_bytes(memory)) {
  shared_->features = 1;
}

std::size_t ring_writer::packet_max() const noexcept {
  // Lengths are 16 bits, in units of 8 bytes. A ring is never filled, as full would look
  // empty; and a request for space asks for 8 more than the packet (request_space).
  constexpr std::size_t length_max = std::size_t{0xffff} * 8 + packet_trailer_bytes;
  return std::min<std::size_t>(capacity_ - 16, length_max);
}

std::uint32_t ring_writer::used(std::uint32_t read_index) const noexcept {
  return write_index_ >= read_index ? write_index_ - read_index
                                    : capacity_ - read_index + write_index_;
}

bool ring_writer::load_read_index(std::uint32_t& out_index) noexcept {
  out_index = load(shared_->read_index);
  if (out_index >= capacity_ || out_index % 8 != 0)
    corrupt_ = true;
  return !corrupt_;
}

std::uint32_t ring_writer::put(std::uint32_t at, std::span<const std::byte> bytes) noexcept {
  const std::size_t first = std::min<std::size_t>(bytes.size(), capacity_ - at);
  if (first != 0)
    std::memcpy(data_ + at, bytes.data(), first);
  if (first != bytes.size())
    std::memcpy(data_, bytes.data() + first, bytes.size() - first);
  const std::size_t end = at + bytes.size();
  return static_cast<std::uint32_t>(end >= capacity_ ? end - capacity_ : end);
}

send_outcome ring_writer::try_send(const outgoing_packet& packet) noexcept {
  const std::size_t total = packet_bytes(packet.descriptor.size(), packet.payload.size());
  VTR_ASSERT(total <= packet_max() && packet.descriptor.size() % 8 == 0);
  std::uint32_t read_index = 0;
  if (corrupt_ || !load_read_index(read_index))
    return send_outcome::corrupt;
  if (total >= capacity_ - used(read_index))
    return send_outcome::full;

  const packet_header header{
      .type = static_cast<std::uint16_t>(packet.type),
      .payload_at =
          static_cast<std::uint16_t>((packet_header_bytes + packet.descriptor.size()) / 8),
      .length = static_cast<std::uint16_t>((total - packet_trailer_bytes) / 8),
      .flags = packet.completion_requested ? completion_flag : std::uint16_t{0},
      .transaction = packet.transaction};
  // The trailer holds where the packet started, in its upper half.
  const std::uint64_t trailer = std::uint64_t{write_index_} << 32;
  constexpr std::byte zeros[8] = {};
  std::uint32_t at = put(write_index_, std::as_bytes(std::span(&header, 1)));
  at = put(at, packet.descriptor);
  at = put(at, packet.payload);
  at = put(at, std::span(zeros).first((8 - packet.payload.size() % 8) % 8));
  at = put(at, std::as_bytes(std::span(&trailer, 1)));

  const std::uint32_t before = write_index_;
  write_index_ = at;
  store(shared_->write_index, at);
  full_fence(); // against the host's: unmask or give back space, fence, look at write_index
  if (load(shared_->interrupt_mask) != 0)
    return send_outcome::sent;
  return load(shared_->read_index) == before ? send_outcome::sent_signal : send_outcome::sent;
}

bool ring_writer::request_space(std::size_t bytes) noexcept {
  VTR_ASSERT(bytes <= packet_max());
  std::uint32_t read_index = 0;
  const auto enough = [&]() noexcept {
    return corrupt_ || !load_read_index(read_index) || bytes < capacity_ - used(read_index);
  };
  if (enough())
    return true;
  // Hosts differ on whether the last 8 bytes, never written, count as free: asking for 8 more
  // than the packet is right for both.
  const std::uint32_t wanted = static_cast<std::uint32_t>(bytes) + 8;
  if (requested_ == 0 || wanted < requested_) {
    requested_ = wanted;
    store(shared_->pending_send_bytes, requested_);
  }
  full_fence(); // against the host's: store read_index, fence, look at pending_send_bytes
  return enough();
}

void ring_writer::cancel_request() noexcept {
  if (requested_ == 0)
    return;
  requested_ = 0;
  store(shared_->pending_send_bytes, 0);
}

// --- the ring the guest reads -----------------------------------------------------------

ring_reader::ring_reader(std::span<std::byte> memory) noexcept
    : shared_(start_ring(memory)), data_(memory.data() + shared_page_bytes),
      capacity_(data_bytes(memory)) {}

std::uint32_t ring_reader::distance(std::uint32_t from, std::uint32_t to) const noexcept {
  return to >= from ? to - from : capacity_ - from + to;
}

// Called with everything up to end_ read, so whatever index the host gives is of new packets,
// each of which is checked against it.
bool ring_reader::load_write_index() noexcept {
  const std::uint32_t index = load(shared_->write_index);
  if (index >= capacity_ || index % 8 != 0)
    corrupt_ = true;
  else
    end_ = index;
  return !corrupt_;
}

void ring_reader::get(std::uint32_t at, std::span<std::byte> out) const noexcept {
  const std::size_t first = std::min<std::size_t>(out.size(), capacity_ - at);
  if (first != 0)
    std::memcpy(out.data(), data_ + at, first);
  if (first != out.size())
    std::memcpy(out.data() + first, data_, out.size() - first);
}

// Tells the host what was read, and notes whether that is what it waits for. The caller has
// stored nothing since that needs the fence, and loads write_index after.
void ring_reader::give_back() noexcept {
  const std::uint32_t freed = distance(given_index_, read_index_);
  if (freed != 0) {
    given_index_ = read_index_;
    store(shared_->read_index, read_index_);
  }
  full_fence();
  if (freed == 0)
    return;
  const std::uint32_t wanted = load(shared_->pending_send_bytes);
  if (wanted == 0)
    return;
  const std::uint32_t index = load(shared_->write_index);
  if (index >= capacity_)
    return; // the next load_write_index finds it
  const std::uint32_t free = capacity_ - distance(read_index_, index);
  // `freed` can exceed `free` when the host wrote more since.
  const std::uint32_t free_before = free > freed ? free - freed : 0;
  if (free >= wanted && free_before <= wanted)
    signal_ = true;
}

// Looks for packets past end_. False with interrupts unmasked if there are none, or left as they
// are for a quiet reader.
bool ring_reader::refill() noexcept {
  if (!load_write_index())
    return false;
  if (end_ == read_index_) {
    if ((!masked_ || quiet_) && given_index_ == read_index_)
      return false; // no fence for an idle poll: all was said before, or waits for before_sleep()
    if (quiet_) {
      give_back();
      return false;
    }
    if (masked_) {
      masked_ = false;
      store(shared_->interrupt_mask, 0);
    }
    give_back();
    if (!load_write_index() || end_ == read_index_)
      return false;
  }
  if (!masked_) {
    masked_ = true;
    store(shared_->interrupt_mask, 1);
  }
  return true;
}

std::optional<incoming_packet> ring_reader::try_receive(std::span<std::byte> into) noexcept {
  std::uint32_t dropped = 0; // by this call, in bytes
  while (!corrupt_) {
    if (end_ == read_index_ && !refill())
      break;
    const std::uint32_t available = distance(read_index_, end_);
    packet_header header;
    if (available < sizeof header + packet_trailer_bytes) {
      corrupt_ = true;
      break;
    }
    get(read_index_, std::as_writable_bytes(std::span(&header, 1)));
    const std::uint32_t length = header.length * 8u, payload_at = header.payload_at * 8u;
    if (payload_at < sizeof header || payload_at > length ||
        length + packet_trailer_bytes > available) {
      corrupt_ = true;
      break;
    }
    const std::uint32_t start = read_index_;
    const auto total = static_cast<std::uint32_t>(length + packet_trailer_bytes);
    read_index_ = start + total >= capacity_ ? start + total - capacity_ : start + total;
    if (length - sizeof header > into.size()) {
      ++oversized_;
      dropped += total;
      // A host that writes as fast as this drops would keep the caller here for good.
      if (dropped >= capacity_)
        corrupt_ = true;
      continue;
    }
    const std::uint32_t body_at =
        start + sizeof header >= capacity_
            ? start + static_cast<std::uint32_t>(sizeof header) - capacity_
            : start + static_cast<std::uint32_t>(sizeof header);
    const auto body = into.first(length - sizeof header);
    get(body_at, body);
    // Let a host that waits for space go on long before the ring is drained.
    if (distance(given_index_, read_index_) >= capacity_ / 4)
      give_back();
    return incoming_packet{.type = static_cast<packet_type>(header.type),
                           .completion_requested = (header.flags & completion_flag) != 0,
                           .transaction = header.transaction,
                           .descriptor = body.first(payload_at - sizeof header),
                           .payload = body.subspan(payload_at - sizeof header)};
  }
  return std::nullopt;
}

bool ring_reader::readable() noexcept {
  return corrupt_ || end_ != read_index_ || refill() || corrupt_; // refill may find it so
}

// The host's order is: store write_index, fence, load interrupt_mask, load read_index. Its write
// is seen here, or it sees both of ours. What is found is left to refill(), which masks again: a
// packet is only ever read with interrupts masked, so unmasked means that nothing was read since
// the look here.
bool ring_reader::before_sleep() noexcept {
  if (!masked_ || corrupt_ || end_ != read_index_ || given_index_ != read_index_)
    return true;
  masked_ = false;
  store(shared_->interrupt_mask, 0);
  full_fence();
  return load(shared_->write_index) == read_index_;
}

bool ring_reader::take_signal() noexcept {
  const bool owed = signal_;
  signal_ = false;
  return owed;
}

} // namespace vtr::hyperv
