// What a QUIC connection works in, which its composition gives it: `connection_memory`. The
// record of each open stream, and that of each packet on its way, is the connection's own doing:
// it comes from alloc::default_pool when the stream opens or the packet goes, and goes back when
// both halves have ended or the packet is acknowledged or lost. So there is no number of either
// to choose, and an idle connection holds none. What is left are the rings that the bytes lie in:
//
// - `connection_pools::memory()`: taken from two pools when they are needed, and back when they
//   are not, so an idle connection holds neither a stream's ring nor anything of its handshake:
//     - `rings`: a buffer for each direction of a stream while bytes lie in it (those sent
//       until they are acknowledged, those received until they are read), and for the 1-RTT
//       CRYPTO bytes (tickets). The buffers' size is each stream's flow-control window. After a
//       write that took less than it was given the stream keeps its buffer until
//       event_kind::writable was polled.
//     - `handshakes`: one buffer of handshake_memory() bytes from connect() or accept()
//       until the handshake is confirmed.
//   A few bytes on a one-way stream that this side opened lie in a small ring from
//   alloc::default_pool. A connection whose state is `closed` holds no ring: bytes that were
//   not read by then are gone, and read() gives none. (They can still be read while it is
//   closing or draining.)
// - `connection_storage`: everything in one object, there from the start, for who has one
//   connection with few streams (a client, a microcontroller). It has rings for so many streams
//   at once, and an idle connection holds as much as a busy one.
//
// Memory that runs out ends the program (decision 0295), a pool of rings with a limit of its own
// too. Only `handshakes` may have a limit (alloc::limited): once it is reached, accept() and
// connect() are false. What bounds the rest is the number of connections and config's
// max_streams_bidi, max_streams_uni and max_data: a peer's byte on a stream that is not read, or
// lies behind a gap, holds a whole ring, and a packet's record is 300 bytes while it is on its way.
//
// Lifetimes: the buffer pools outlive the connection_pools over them, and those, or the
// storage, outlive each connection over them.
//
// Secrets: the handshake's buffer is wiped when it goes back. A ring is not: a connection
// that gets one reads from it only what it has written there itself.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/detail/stream_slot.hpp> // IWYU pragma: export
#include <vtr/quic/protection.hpp>
#include <vtr/quic/recovery.hpp>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

class connection;
class larger_datagrams;
struct connection_memory;

inline constexpr std::size_t max_frames_per_packet = 10; // retransmittable frames recorded
// The record of a stream that is open, without its rings.
inline constexpr std::size_t stream_bytes = sizeof(detail::stream_slot);

namespace detail {

// What a frame of a sent packet carried, for when the packet is acknowledged or lost.
enum class frame_kind : std::uint8_t {
  crypto,
  stream,
  reset_stream,
  stop_sending,
  max_data,
  max_stream_data,
  max_streams_bidi,
  max_streams_uni,
  data_blocked,
  stream_data_blocked,
  streams_blocked_bidi,
  streams_blocked_uni,
  new_connection_id,
  retire_connection_id,
  handshake_done,
};

// One such frame.
struct sent_frame {
  std::uint64_t id = 0;     // stream ID, or a sequence number
  std::uint64_t offset = 0; // stream or CRYPTO offset
  std::uint16_t len = 0;
  frame_kind kind = frame_kind::crypto;
  bool fin = false;
};

// The record of a packet in flight, in its space's list while it is neither acknowledged nor lost.
struct sent_packet {
  sent_packet *older = nullptr, *newer = nullptr;
  std::uint64_t pn = 0;
  instant time{};
  std::uint64_t ack_largest = ~std::uint64_t{0}; // the largest we acknowledged in it
  std::uint32_t size = 0;
  std::uint32_t epoch = 0; // connection::epoch_ when it was sent
  bool ack_eliciting = false, in_flight = false;
  bool after_acked = false; // one that was acknowledged lay between it and `older`
  std::uint8_t nframes = 0;
  std::array<sent_frame, max_frames_per_packet> frames{};
};

// When the newest ACK-only packets went, kept so that an ACK naming one as its largest gives an
// RTT sample (RFC 9002 5.1); they hold nothing to resend. In packet-number order from `first` on;
// a full ring drops its oldest.
struct ack_only_times {
  static constexpr std::size_t most = 64;
  struct packet {
    std::uint64_t pn = 0;
    instant time{};
  };
  std::array<packet, most> sent{};
  std::size_t first = 0, count = 0;
};

// The keys of the Initial and Handshake levels, in this order.
struct early_keys {
  std::array<packet_key, 2> read, write;
};

// What the first two levels need, at the start of a buffer of the `handshakes` pool; their
// four CRYPTO rings share the rest of it.
struct handshake_block {
  early_keys keys;
};

// What a connection does over a connection_pools (connection.hpp says it at each function). It
// calls them through its pools alone, so a program without any links none of them.
struct pooled_calls {
  void (connection::*begin)() noexcept;
  bool (connection::*take_handshake)() noexcept;
  void (connection::*give_handshake)() noexcept;
  void (connection::*take_receive_ring)(recv_buffer&, vtr::lease&) noexcept;
  void (connection::*take_write_ring)(stream_slot&, std::size_t) noexcept;
  void (connection::*take_ticket_ring)() noexcept;
  void (connection::*give_ticket_ring)() noexcept;
  void (connection::*give_crypto_ring)() noexcept;
  void (connection::*settle)() noexcept;
};

} // namespace detail

// The buffers that connections share (this header's comment). For the connections of one core.
class connection_pools {
public:
  // `rings` has buffers of 64 bytes to 1 GiB, `handshakes` of handshake_memory() for CRYPTO
  // rings of 1024 bytes or more.
  connection_pools(buffer_pool& rings, buffer_pool& handshakes) noexcept;
  connection_pools(const connection_pools&) = delete;
  connection_pools& operator=(const connection_pools&) = delete;

  // For a connection that takes its memory from here. `larger`: see connection_memory::larger.
  [[nodiscard]] connection_memory memory(larger_datagrams* larger = nullptr) noexcept;

private:
  friend class connection;

  // A ring. Without memory for one the program ends.
  vtr::lease ring() noexcept;

  const detail::pooled_calls& calls_;
  buffer_pool& rings_;
  buffer_pool& handshakes_;
};

// The size of a `handshakes` pool's buffers for CRYPTO rings of `crypto_buffer` bytes each: a
// certificate chain must fit one.
[[nodiscard]] constexpr std::size_t handshake_memory(std::size_t crypto_buffer) noexcept {
  return sizeof(detail::handshake_block) + 4 * crypto_buffer;
}

// What a connection works in (this header's comment). Either `pools`, or all that is above it: a
// composition with other needs than connection_storage's can lay that out by hand.
struct connection_memory {
  std::span<detail::stream_rings> rings; // for so many streams at once, both sides' together
  std::span<std::byte> crypto_tx[level_count];
  std::span<std::byte> crypto_rx[level_count];
  detail::early_keys* keys = nullptr;
  packet_key* previous_key = nullptr; // the 1-RTT read key before a key update
  connection_pools* pools = nullptr;
  // Datagrams as large as the path takes (larger_datagrams.hpp), one for this connection. Null:
  // they stay at config::max_datagram_size.
  larger_datagrams* larger = nullptr;
};

inline connection_memory connection_pools::memory(larger_datagrams* larger) noexcept {
  connection_memory all;
  all.pools = this;
  all.larger = larger;
  return all;
}

// Streams: rings for streams of both sides at once (the peer's limits come out of the same
// number). StreamBuffer: each stream's send ring and receive ring (the receive ring is the
// stream's flow-control window). CryptoBuffer: each level's CRYPTO rings (a certificate chain
// must fit the Handshake level).
template <std::size_t Streams = 16, std::size_t StreamBuffer = 16384,
          std::size_t CryptoBuffer = 8192>
struct connection_storage {
  static_assert(Streams > 0 && StreamBuffer >= 64 && CryptoBuffer >= 1024);
  static_assert(StreamBuffer <= (1u << 30) && CryptoBuffer <= (1u << 30));

  std::array<detail::stream_rings, Streams> rings{};
  std::array<std::array<std::byte, StreamBuffer>, Streams> tx{}, rx{};
  std::array<std::array<std::byte, CryptoBuffer>, level_count> ctx{}, crx{};
  detail::early_keys keys{};
  packet_key previous_key{};

  connection_memory memory() noexcept {
    for (std::size_t i = 0; i < Streams; ++i) {
      rings[i].tx = tx[i];
      rings[i].rx = rx[i];
    }
    connection_memory m;
    m.rings = rings;
    for (std::size_t l = 0; l < level_count; ++l) {
      m.crypto_tx[l] = ctx[l];
      m.crypto_rx[l] = crx[l];
    }
    m.keys = &keys;
    m.previous_key = &previous_key;
    return m;
  }
};

} // namespace vtr::quic
