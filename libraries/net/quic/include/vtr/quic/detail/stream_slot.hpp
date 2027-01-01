// What a QUIC connection keeps for each stream: the bytes to send and those received, each in
// a ring, the states of both directions (RFC 9000 3) and what is owed to the peer and to the
// application. The connection's CRYPTO streams have the two rings alone. Part of
// connection.hpp; the bodies are in src/buffers.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/ranges.hpp>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

inline constexpr std::size_t buffer_ranges = 8; // byte ranges per stream direction

namespace detail {

// Bytes we send on one stream (or one CRYPTO level), kept until acknowledged.
struct send_buffer {
  std::byte* mem = nullptr;
  std::uint32_t cap = 0;
  std::uint64_t base = 0;         // everything below is acknowledged and freed
  std::uint64_t end = 0;          // written by the application
  std::uint64_t next = 0;         // the first byte never sent
  range_set<buffer_ranges> acked; // above base
  range_set<buffer_ranges> lost;  // to send again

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

// What happened to a stream, after which it may need its rings of a pool no more.
enum class ring_end : std::uint8_t {
  acknowledged, // bytes that we sent, perhaps all that there are
  send_over,    // nothing of what was written is sent again
  read,         // received bytes, perhaps all that there are
  stream_over   // both directions
};

// A ring of a connection's own for a few bytes to send (connection_memory::small_rings).
struct small_ring {
  static constexpr std::size_t size = 256;
  std::array<std::byte, size> bytes{};
  bool taken = false; // a stream's `lent` is this one

  // This ring, which comes back when the lease ends.
  [[nodiscard]] vtr::lease take() noexcept {
    taken = true;
    return vtr::lease::lend(bytes, *this);
  }
  void give_back() noexcept { taken = false; }
};

// One stream that is open, or room for one.
struct stream_slot {
  bool used = false;
  stream_id id = 0;
  send_state tx_state = send_state::none;
  recv_state rx_state = recv_state::none;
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
       ev_stop = false;
  bool was_blocked = false; // a write found no room or credit: report writable later
  bool cut = false;   // the last write did, and its writer has not heard of room since (tail_waits)
  bool large = false; // `lent` is one of config::send_rings
  bool small = false; // `lent` is one of connection_memory::small_rings; never both
  // Of the bytes from tx.next on, those up to the end of the last write that was taken whole and
  // is to go (any level but io::more).
  std::uint32_t promised = 0;
  // The ring from a pool that `tx` works in, and the storage's, which waits meanwhile. Both
  // empty while tx has the storage's. A slot without rings of its own (rings on demand,
  // connection_memory.hpp) never has an own_ring: with nothing lent, tx.mem is null and
  // tx.cap the size of a ring to come. The same for rx and rx_ring.
  vtr::lease lent;
  std::span<std::byte> own_ring;
  vtr::lease rx_ring;

  // The octets that wait only because they were written with io::more: neither the stream's window
  // nor the connection's `credit` holds them back.
  [[nodiscard]] std::uint64_t held(std::uint64_t credit) const noexcept {
    if (!used || tx_state != send_state::send || flush || fin)
      return 0;
    const std::uint64_t end = std::min(tx.end, tx_limit);
    return tx.next < end ? std::min(end - tx.next, credit) : 0;
  }
  // The rings that it has of pools that connections share.
  [[nodiscard]] unsigned shared_rings() const noexcept {
    return (rx_ring.empty() ? 0u : 1u) + (lent.empty() || small ? 0u : 1u);
  }

  // Takes a ring of `rings` if this one is what holds the stream back: a ring's worth was
  // acknowledged, and less than `packet` bytes wait to be sent.
  void grow(buffer_pool& rings, std::size_t packet) noexcept;
  // Gives a lent ring back. What `tx` held is gone.
  void shrink() noexcept;
  // A fresh slot over the storage's rings.
  void clear() noexcept;

  // The rest is for rings on demand, and does nothing in a slot with rings of its own.
  // A ring for tx, which has none: false when `ring` is empty.
  bool take_send_ring(vtr::lease ring) noexcept;
  // Gives tx's ring back when all of it is acknowledged (drop: whatever it holds). A writer
  // that waits for room keeps it: it would need one again at once, and might not get it.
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
