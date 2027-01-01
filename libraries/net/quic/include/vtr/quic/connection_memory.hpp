// What a QUIC connection works in, which its composition gives it: `connection_memory`, and
// two ways to lay one out.
//
// - `connection_storage`: everything in one object, there from the start. A connection never
//   lacks memory, and an idle one holds as much as a busy one.
// - `lean_connection_storage`: the streams' and the sent packets' records alone. The rest is
//   taken from two pools (`connection_pools`) when it is needed and goes back when it is
//   not, so an idle connection holds neither a stream's ring nor anything of its handshake:
//     - `rings`: a buffer for each direction of a stream while bytes lie in it (those sent
//       until they are acknowledged, those received until they are read), and for the 1-RTT
//       CRYPTO bytes (tickets) and the read key before a key update (three PTOs). The
//       buffers' size is each stream's flow-control window. After a write that took
//       less than it was given the stream keeps its buffer until event_kind::writable was
//       polled, so what has begun to send does not lack one half-way.
//     - `handshakes`: one buffer of handshake_memory() bytes from connect() or accept()
//       until the handshake is confirmed.
//   A few bytes on a one-way stream that this side opened lie in a small ring of the
//   connection's own, and so do more of them, in pieces, when the pool is dry.
//   A connection whose state is `closed` holds nothing: bytes that were not read by then are
//   gone, and read() gives none. (They can still be read while it is closing or draining.)
//   A dry pool is answered at once: accept() and connect() are false; a write is
//   `stream_error::no_memory`; of a packet that brings bytes for which there is no ring,
//   these bytes are left out and the rest counts. It is not acknowledged, so the peer sends
//   it again (stats::no_memory). Bytes behind a gap leave the pool's last ring to others.
//   While there are rings nobody has to give one up. When one is missing, the connection
//   whose ring has gone longest without progress gives way, if that is config::ring_timeout
//   or more: it is closed with INTERNAL_ERROR, and its rings go back at once, with the bytes
//   that were not read. Progress is a byte in order received, read or acknowledged.
//
// The two pools are the place for a limit over all connections together: a peer's byte on a
// stream holds a whole buffer, and the number of connections alone does not bound how many.
// paged_buffer_pool over alloc::limited holds a program to so many bytes; over alloc::pages,
// the memory there is decides.
//
// Lifetimes: the buffer pools outlive the connection_pools over them, those outlive each
// lean_connection_storage, and a storage of either kind outlives its connection.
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
#include <vtr/time/timer_queue.hpp>

namespace vtr::quic {

class connection;
class larger_datagrams;

inline constexpr std::size_t max_frames_per_packet = 10; // retransmittable frames recorded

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

// The record of a packet in flight.
struct sent_packet {
  std::uint64_t pn = 0;
  instant time{};
  std::uint32_t size = 0;
  std::uint64_t ack_largest = ~std::uint64_t{0}; // the largest we acknowledged in it
  bool live = false, ack_eliciting = false, in_flight = false;
  std::uint8_t nframes = 0;
  std::uint32_t epoch = 0; // connection::epoch_ when it was sent
  std::array<sent_frame, max_frames_per_packet> frames{};
};

// An ACK-only packet's number and send time, kept so that an ACK naming it as its largest
// gives an RTT sample (RFC 9002 5.1); it holds nothing to resend.
struct ack_only_packet {
  std::uint64_t pn = 0;
  instant time{};
};

// The keys of the Initial and Handshake levels, in this order.
struct early_keys {
  std::array<packet_key, 2> read, write;
};

// What the first two levels need, at the start of a buffer of the `handshakes` pool; their
// four CRYPTO rings share the rest of it.
struct handshake_block {
  static constexpr std::size_t packets = 16; // as many as a flight has, for each level
  early_keys keys;
  std::array<std::array<sent_packet, packets>, 2> sent{};
  std::array<std::array<ack_only_packet, packets>, 2> ack_only{};
};

// A connection over a connection_pools, armed while it has a ring of the pools. `when`: not
// later than the time at which one of them has gone without progress for config::ring_timeout.
struct ring_holder : time::timer_node {
  connection* of = nullptr;
  std::span<instant> moved; // each stream's last progress, in the order of the slots
  instant crypto_moved{};   // and that of the 1-RTT CRYPTO bytes
  std::uint32_t rings = 0;  // it has now, for its streams and the 1-RTT CRYPTO bytes
  bool untimed = false;     // one in `moved` is max: it was just now, whenever that is
};

// What a connection does over a connection_pools (connection.hpp says it at each function). It
// calls them through its pools alone, so a program without any links none of them.
struct pooled_calls {
  void (connection::*begin)() noexcept;
  bool (connection::*take_handshake)() noexcept;
  void (connection::*give_handshake)() noexcept;
  bool (connection::*take_receive_ring)(bool, recv_buffer&, vtr::lease&) noexcept;
  bool (connection::*take_write_ring)(stream_slot&, std::size_t) noexcept;
  void (connection::*give_rings)(stream_slot&, ring_end) noexcept;
  void (connection::*grow)(stream_slot&) noexcept;
  bool (connection::*take_ticket_ring)() noexcept;
  void (connection::*give_ticket_ring)() noexcept;
  void (connection::*give_crypto_ring)() noexcept;
  void (connection::*count_rings)(int) noexcept;
  void (connection::*ring_moved)(const stream_slot*, instant) noexcept;
  void (connection::*time_rings)(instant) noexcept;
  void (connection::*keep_key)() noexcept;
  void (connection::*drop_key)() noexcept;
  void (connection::*settle)() noexcept;
};

} // namespace detail

// The buffers that connections share (this header's comment), and who gives way when there is
// no ring. For the connections of one core. Those of several endpoints may share one: the peer
// of one that gave way then hears of it at the next turn of its own endpoint.
class connection_pools {
public:
  // `rings` has buffers of 64 bytes to 1 GiB, `handshakes` of handshake_memory() for CRYPTO
  // rings of 1024 bytes or more.
  connection_pools(buffer_pool& rings, buffer_pool& handshakes) noexcept;
  connection_pools(const connection_pools&) = delete;
  connection_pools& operator=(const connection_pools&) = delete;

  // The connections that were closed since another one lacked a ring.
  [[nodiscard]] std::uint64_t gave_way() const noexcept { return gave_way_; }

private:
  friend class connection;

  // A ring for `asks`, or an empty lease. `leave_one`: not the last one that is free.
  vtr::lease ring(detail::ring_holder& asks, instant now, bool leave_one) noexcept;
  vtr::lease free_ring(bool leave_one) noexcept;
  // Closes the connection whose rings have waited longest, if that is long enough and it is
  // not `asks` itself: alone it takes from nobody, and others that ask will find it.
  bool make_room(const detail::ring_holder& asks) noexcept;

  const detail::pooled_calls& calls_;
  buffer_pool& rings_;
  buffer_pool& handshakes_;
  time::timer_queue<detail::ring_holder> holders_; // those that hold a ring, and no other
  instant now_{};                                  // the latest that a connection has told
  std::uint64_t gave_way_ = 0;
};

// The size of a `handshakes` pool's buffers for CRYPTO rings of `crypto_buffer` bytes each: a
// certificate chain must fit one.
[[nodiscard]] constexpr std::size_t handshake_memory(std::size_t crypto_buffer) noexcept {
  return sizeof(detail::handshake_block) + 4 * crypto_buffer;
}

// What a connection works in (this header's comment). A composition with other needs than
// the two storages below can build one by hand.
struct connection_memory {
  std::span<detail::stream_slot> streams;
  std::span<detail::sent_packet> sent[level_count];
  // The newest ACK-only packets sent while an ack-eliciting one was in flight, per level
  // (empty: none kept, and an ACK whose largest is ACK-only gives no RTT sample).
  std::span<detail::ack_only_packet> ack_only[level_count];
  std::span<std::byte> crypto_tx[level_count];
  std::span<std::byte> crypto_rx[level_count];
  detail::early_keys* keys = nullptr;
  packet_key* previous_key = nullptr; // the 1-RTT read key before a key update
  // Both or neither. With them the connection takes from the pools what is not above: the
  // streams have no rings, and only `streams` and the last level's records are set.
  connection_pools* pools = nullptr;
  detail::ring_holder* holder = nullptr;     // whose `moved` is as long as `streams`
  std::span<detail::small_ring> small_rings; // only with pools (lean_connection_storage)
  // Datagrams as large as the path takes (larger_datagrams.hpp), one for this connection. Null:
  // they stay at config::max_datagram_size.
  larger_datagrams* larger = nullptr;
};

// Streams: slots for streams of both sides at once (the peer's limits come out of the
// same slots). StreamBuffer: each stream's send ring and receive ring (the receive ring
// is the stream's flow-control window). CryptoBuffer: each level's CRYPTO rings (a
// certificate chain must fit the Handshake level). SentPackets: sent-packet records of
// the application space (Initial and Handshake get a quarter, at least 8), and as many
// ACK-only packets' send times.
template <std::size_t Streams = 16, std::size_t StreamBuffer = 16384,
          std::size_t CryptoBuffer = 8192, std::size_t SentPackets = 128>
struct connection_storage {
  static_assert(Streams > 0 && StreamBuffer >= 64 && CryptoBuffer >= 1024 && SentPackets >= 8);
  static_assert(StreamBuffer <= (1u << 30) && CryptoBuffer <= (1u << 30));
  static constexpr std::size_t small_sent = SentPackets / 4 < 8 ? 8 : SentPackets / 4;

  std::array<detail::stream_slot, Streams> streams{};
  std::array<std::array<std::byte, StreamBuffer>, Streams> tx{}, rx{};
  std::array<detail::sent_packet, small_sent> sent_initial{}, sent_handshake{};
  std::array<detail::sent_packet, SentPackets> sent_app{};
  std::array<detail::ack_only_packet, small_sent> ack_only_initial{}, ack_only_handshake{};
  std::array<detail::ack_only_packet, SentPackets> ack_only_app{};
  std::array<std::array<std::byte, CryptoBuffer>, level_count> ctx{}, crx{};
  detail::early_keys keys{};
  packet_key previous_key{};

  connection_memory memory() noexcept {
    for (std::size_t i = 0; i < Streams; ++i) {
      streams[i].tx.reset(tx[i].data(), StreamBuffer);
      streams[i].rx.reset(rx[i].data(), StreamBuffer);
    }
    connection_memory m;
    m.streams = streams;
    m.sent[0] = sent_initial;
    m.sent[1] = sent_handshake;
    m.sent[2] = sent_app;
    m.ack_only[0] = ack_only_initial;
    m.ack_only[1] = ack_only_handshake;
    m.ack_only[2] = ack_only_app;
    for (std::size_t l = 0; l < level_count; ++l) {
      m.crypto_tx[l] = ctx[l];
      m.crypto_rx[l] = crx[l];
    }
    m.keys = &keys;
    m.previous_key = &previous_key;
    return m;
  }
};

// What a connection holds always when the rest is taken on demand (this header's comment).
// Streams and SentPackets as in connection_storage. SmallRings: this many of the one-way
// streams that this side opens can send at the same time without a ring of the pool, in
// pieces of detail::small_ring::size. HTTP/3's three are streams without which it closes
// the connection.
template <std::size_t Streams = 16, std::size_t SentPackets = 128, std::size_t SmallRings = 3>
struct lean_connection_storage {
  static_assert(Streams > 0 && SentPackets >= 8);

  std::array<detail::stream_slot, Streams> streams{};
  std::array<detail::sent_packet, SentPackets> sent{};
  std::array<detail::ack_only_packet, SentPackets> ack_only{};
  std::array<instant, Streams> moved{};
  detail::ring_holder holder{};
  std::array<detail::small_ring, SmallRings> small_rings{};

  connection_memory memory(connection_pools& pools) noexcept {
    connection_memory m;
    m.streams = streams;
    m.sent[2] = sent;
    m.ack_only[2] = ack_only;
    holder.moved = moved;
    m.pools = &pools;
    m.holder = &holder;
    m.small_rings = small_rings;
    return m;
  }
};

} // namespace vtr::quic
