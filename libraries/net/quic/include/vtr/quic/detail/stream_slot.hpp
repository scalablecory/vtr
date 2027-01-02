// What a QUIC connection keeps for each open stream: the bytes to send and those received, each
// in a ring, the states of both directions (RFC 9000 3) and what is owed to the peer and to the
// application. The connection's CRYPTO streams have the two rings alone. Part of
// connection.hpp; the bodies are in src/buffers.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/ranges.hpp>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

inline constexpr std::size_t buffer_ranges = 8; // byte ranges per stream direction

namespace detail {

// A record of a connection's from the core's default pool, and back. Without memory for it the
// program ends.
template <class T, class... Args>
[[nodiscard]] T* take_record(Args&&... args) noexcept {
  void* const place = alloc::default_pool::allocate<sizeof(T), alignof(T)>();
  if (place == nullptr)
    vtr::out_of_memory("quic", sizeof(T));
  return ::new (place) T(std::forward<Args>(args)...);
}
template <class T>
void give_record(T* record) noexcept {
  record->~T();
  alloc::default_pool::deallocate<sizeof(T), alignof(T)>(record);
}

// Bytes we send on one stream (or one CRYPTO level), kept until acknowledged.
struct send_buffer {
  std::byte* mem = nullptr;
  std::uint32_t cap = 0;
  std::uint64_t base = 0;         // everything below is acknowledged and freed
  std::uint64_t end = 0;          // written by the application
  std::uint64_t next = 0;         // the first byte never sent
  range_set<buffer_ranges> acked; // above base
  range_set<buffer_ranges> lost;  // to send again; not empty: next_range has something

  [[nodiscard]] std::size_t room() const noexcept {
    return cap - static_cast<std::size_t>(end - base);
  }
  std::size_t write(std::span<const std::byte> d) noexcept;
  // The next range to send: lost bytes first, then new ones below `limit`. False if none.
  [[nodiscard]] bool next_range(std::uint64_t limit, std::size_t max, std::uint64_t& off,
                                std::size_t& len, bool& resend) const noexcept;
  void sent(std::uint64_t off, std::size_t len, bool resend) noexcept;
  // Returns false when the acknowledgement could not be recorded (sent again instead).
  bool on_ack(std::uint64_t lo, std::uint64_t hi) noexcept;
  void on_lost(std::uint64_t lo, std::uint64_t hi) noexcept;
  // Up to `len` of the first bytes without an acknowledgement go again. A peer that remembers no
  // more gaps, and so drops what lies behind another one, can take these (recv_buffer::insert).
  void first_again(std::size_t len) noexcept {
    on_lost(base, base + len < next ? base + len : next);
  }
  void copy_out(std::uint64_t off, std::span<std::byte> dst) const noexcept;
  void keep_lost() noexcept; // after each change of `lost` and `acked`
  [[nodiscard]] bool has_lost() const noexcept { return !lost.empty(); }
  // Goes on in the larger ring `m`; the bytes kept move there.
  void move_to(std::byte* m, std::uint32_t c) noexcept;
  void reset(std::byte* m, std::uint32_t c) noexcept {
    *this = send_buffer{};
    mem = m;
    cap = c;
  }
};

// Bytes we receive on one stream (or CRYPTO level), reassembled in a ring of `cap` bytes
// starting at `read`.
struct recv_buffer {
  std::byte* mem = nullptr;
  std::uint32_t cap = 0;
  std::uint64_t read = 0;    // consumed
  std::uint64_t highest = 0; // one past the largest offset received
  range_set<buffer_ranges> have;

  // beyond: past the ring's end; no_room: one gap too many to remember; no_ring: there is none.
  enum class insert_result : std::uint8_t { ok, beyond, no_room, no_ring };
  insert_result insert(std::uint64_t off, std::span<const std::byte> d) noexcept;
  [[nodiscard]] std::size_t contiguous() const noexcept;
  // The first contiguous piece (the ring may split it in two).
  [[nodiscard]] std::span<const std::byte> peek() const noexcept;
  std::size_t consume(std::span<std::byte> dst) noexcept;
  void skip(std::size_t n) noexcept;
  void reset(std::byte* m, std::uint32_t c) noexcept {
    *this = recv_buffer{};
    mem = m;
    cap = c;
  }
};

// The sending half of a stream (RFC 9000 3.1); none: the peer's one-way stream.
enum class send_state : std::uint8_t {
  none,
  ready,
  send,
  data_sent,
  data_recvd,
  reset_sent,
  reset_recvd
};
// The receiving half (3.2); none: our one-way stream.
enum class recv_state : std::uint8_t {
  none,
  recv,
  size_known,
  data_recvd,
  data_read,
  reset_recvd,
  reset_read
};

// The rings of one stream in a storage that has them from the start (connection_storage).
struct stream_rings {
  std::span<std::byte> tx, rx;
  stream_rings* next = nullptr; // the connection's: the next one that no stream has
};

// A ring for a few bytes to send on a one-way stream of ours. It goes with the lease on it.
struct small_ring {
  static constexpr std::size_t size = 256;
  std::array<std::byte, size> bytes;

  [[nodiscard]] static vtr::lease take() noexcept {
    small_ring* const ring = take_record<small_ring>();
    return vtr::lease::lend(ring->bytes, *ring);
  }
  void give_back() noexcept { give_record(this); }
};

// Where a stream waits to send bytes that have never gone (connection::touch says which).
enum class data_turn : std::uint8_t {
  ready, // they may go: a packet's worth, a flush or the end
  held,  // less than a packet's worth, written with io::more
  tail,  // the end of a write that a full ring cut short (connection::tail_waits), not flushed
  late,  // the same, flushed: it goes along with whatever goes
  none   // no such bytes, or the stream's window is shut
};
inline constexpr std::size_t data_turns = 4; // those with a list

// What connection::release_held has to do for such a stream.
enum class hold : std::uint8_t {
  more, // it is to go: written with io::more, and nobody flushed it
  tail, // its end stays (connection::tail_waits), unless all is to go now
  late, // the same of a write that was flushed
  none  // no such bytes, or flushed whole
};
inline constexpr std::size_t holds = 3; // those with a list

// The lists of its connection that a stream is in: of those with an event to poll, of those that
// owe a frame or lost bytes, of its data_turn and of its hold.
struct event_hook : list_hook {};
struct owed_hook : list_hook {};
struct data_hook : list_hook {};
struct hold_hook : list_hook {};

// One of the peer's that is open only because a higher one is (RFC 9000 3.2): nothing came on it.
struct passed_stream {
  stream_id id = 0;
  passed_stream* below[2] = {}; // the connection's id_tree
};

// The record of one open stream.
struct stream_slot : event_hook, owed_hook, data_hook, hold_hook {
  stream_id id = 0;
  stream_slot* below[2] = {}; // the connection's id_tree
  send_state tx_state = send_state::none;
  recv_state rx_state = recv_state::none;
  data_turn turn = data_turn::none;
  hold held_as = hold::none;
  send_buffer tx;
  recv_buffer rx;
  std::uint64_t tx_limit = 0;   // the peer's MAX_STREAM_DATA
  std::uint64_t rx_limit = 0;   // our advertised MAX_STREAM_DATA
  std::uint64_t final_size = 0; // receive side, once known
  std::uint64_t fin_at = 0;     // send side: the final size once shut down
  bool fin = false;             // send side shut down
  bool fin_pending = false;     // FIN still to be sent (again)
  bool fin_acked = false;
  bool flush = false;           // send what is buffered without waiting for a full packet
  std::uint64_t reset_code = 0; // our RESET_STREAM, also one that a STOP_SENDING asked for
  std::uint64_t stop_code = 0;  // our STOP_SENDING
  std::uint64_t peer_code = 0;  // the peer's RESET_STREAM
  bool max_data_pending = false, blocked_pending = false, reset_pending = false,
       stop_pending = false;
  std::uint64_t blocked_at = 0;
  // Events not yet polled.
  bool ev_opened = false, ev_readable = false, ev_writable = false, ev_reset = false,
       ev_stop = false, ev_acknowledged = false;
  bool was_blocked = false; // a write found no room: report writable later
  bool cut = false;   // the last write did, and its writer has not heard of room since (tail_waits)
  bool large = false; // `lent` is one of config::send_rings
  bool unsettled = false; // it counts in connection::unsettled_
  // connection::works_for; and the stream has ended meanwhile, and counts in connection::outlived_.
  bool worked_for = false, outlived = false;
  // Of the bytes from tx.next on, those up to the end of the last write that was taken whole and
  // is to go (any level but io::more).
  std::uint32_t promised = 0;
  // The storage's rings, which tx and rx work in unless one is lent. Null with rings on demand
  // (connection_memory::pools): with nothing lent, tx.mem is then null and tx.cap the size of a
  // ring to come. The same for rx and rx_ring.
  stream_rings* rings = nullptr;
  vtr::lease lent, rx_ring;

  [[nodiscard]] bool owes_frame() const noexcept {
    return max_data_pending || blocked_pending || reset_pending || stop_pending;
  }
  [[nodiscard]] bool has_event() const noexcept {
    return ev_opened || ev_readable || ev_writable || ev_reset || ev_stop || ev_acknowledged;
  }
  // The octets that wait only because they were written with io::more: neither the stream's window
  // nor the connection's `credit` holds them back.
  [[nodiscard]] std::uint64_t held(std::uint64_t credit) const noexcept {
    if (tx_state != send_state::send || flush || fin)
      return 0;
    const std::uint64_t end = std::min(tx.end, tx_limit);
    return tx.next < end ? std::min(end - tx.next, credit) : 0;
  }

  // Takes a ring of `from` if this one is what holds the stream back: a ring's worth was
  // acknowledged, and less than `packet` bytes wait to be sent.
  void grow(buffer_pool& from, std::size_t packet) noexcept;

  // The rest is for rings on demand, and does nothing in a stream with rings of a storage.
  // `ring` is tx's, which has none.
  void take_send_ring(vtr::lease ring) noexcept;
  // Gives tx's ring back when all of it is acknowledged (drop: whatever it holds). A writer
  // that waits for room keeps it: it would need one again at once.
  void give_send_ring() noexcept {
    if (tx.base == tx.end && !was_blocked)
      drop_send_ring();
  }
  void drop_send_ring() noexcept;
  // Gives rx's back when it holds no byte.
  void give_receive_ring() noexcept {
    if (!rx_ring.empty() && rx.have.empty()) {
      rx.mem = nullptr;
      rx_ring.reset();
    }
  }
};

} // namespace detail
} // namespace vtr::quic
