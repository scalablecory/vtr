// The QUIC connection (RFC 9000, 9001, 9002), sans-I/O, for either role, over caller
// storage (decision 0063). No allocation; every limit is a storage size or a config value.
//
// Input: receive(datagram, from, local, now) processes one UDP datagram (its coalesced
// packets are decrypted in place, so the datagram's bytes are modified). on_timeout(now)
// runs the timers once next_timeout() has passed.
// Output: send(out, now) writes the next datagram to send (0 when there is nothing), with
// the path it goes on; the caller loops until it returns 0. Datagrams coalesce Initial,
// Handshake and 1-RTT packets.
// Streams: open_stream, write (io::write_option: none buffers until a full packet's worth
// is waiting, flush sends now, flush_and_shutdown_write sends now with FIN on the last
// STREAM frame), read, reset_stream, stop_sending. poll_event reports what changed.
// TLS: a tls_session (tls.hpp) the caller made; the connection drives it.
//
// Errors in what the peer sends close the connection with the transport error RFC 9000
// names (CONNECTION_CLOSE, then the closing state for three PTOs); the reason is in
// `close_reason()` (a `close_info`) and a `closed` event. Every drop of a packet is counted
// in `statistics()` (a `quic::stats`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/quic/frame.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>
#include <vtr/quic/ranges.hpp>
#include <vtr/quic/recovery.hpp>
#include <vtr/quic/tls.hpp>
#include <vtr/quic/transport_params.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::quic {

inline constexpr std::size_t max_frames_per_packet = 10; // retransmittable frames recorded
inline constexpr std::size_t max_local_cids = 8;         // IDs we issue that are live at once
inline constexpr std::size_t max_peer_cids = 8;          // the peer's IDs we hold
inline constexpr std::size_t max_pending_retires = 16;   // RETIRE_CONNECTION_ID owed
inline constexpr std::size_t received_ranges = 16;       // packet number ranges per space
inline constexpr std::size_t buffer_ranges = 8;          // byte ranges per stream direction

struct config {
  // Connection IDs, PATH_CHALLENGE data and the randomness of stateless resets. No
  // default: a composition that forgets it does not compile.
  random::entropy_ref entropy;
  // Keys stateless reset tokens (HMAC-SHA256 of the connection ID, RFC 9000 10.3.2). The
  // endpoint uses the same key, so it can reset connections it no longer holds. No default.
  std::span<const std::byte, 32> static_key;
  crypto::cpu_features cpu{};
  // Our connection IDs' length: 0 (a client only; it then cannot migrate) or 4 to 20.
  std::size_t local_cid_length = 8;
  // The largest datagram we send (also lowered to the peer's max_udp_payload_size).
  std::size_t max_datagram_size = 1200;
  // Advertised; the connection closes silently after min(ours, the peer's), at least
  // three PTOs (RFC 9000 10.1). Zero: none from our side.
  duration idle_timeout = time::seconds(30);
  // A handshake not complete this long after connect() or accept() ends silently
  // (close_info::handshake_timeout), so a peer that never answers, or stalls part way (a
  // spoofed client Initial among them), holds its storage this long, not the idle
  // timeout (review P11Q-2, P11Q-33). Zero: none (the idle timeout still applies).
  duration handshake_timeout = time::seconds(10);
  // The connection receive window (MAX_DATA), opened again as the application reads.
  std::uint64_t max_data = 1u << 20;
  // Streams the peer may have open at once; at most the storage's slots together.
  std::uint64_t max_streams_bidi = 8;
  std::uint64_t max_streams_uni = 4;
  std::uint8_t ack_delay_exponent = 3;
  duration max_ack_delay = time::milliseconds(25);
  // How many of the peer's connection IDs we hold (at most max_peer_cids).
  std::uint64_t active_connection_id_limit = 4;
  bool disable_active_migration = false;
  // NEW_CONNECTION_ID frames we send over the connection's life, replacements for IDs
  // the peer retires included; past it retired IDs are not replaced (counted).
  std::uint64_t cid_budget = 64;
  // Initiates a key update after this many packets under one key (0: only at the AEAD
  // confidentiality limit).
  std::uint64_t key_update_interval = 0;
  // AEAD limits (RFC 9001 6.6); 0 uses the suite's. Lower values are for tests.
  std::uint64_t confidentiality_limit = 0;
  std::uint64_t integrity_limit = 0;
};

struct stats {
  std::uint64_t datagrams_received = 0, datagrams_sent = 0, packets_received = 0, packets_sent = 0,
                bytes_received = 0, bytes_sent = 0;
  // Drops, by reason.
  std::uint64_t malformed = 0,   // header or Length past the datagram
      no_keys = 0,               // a level whose keys we do not have (yet, or any more)
      decrypt_failures = 0,      // AEAD authentication failed
      duplicates = 0,            // packet number already processed or below the floor
      wrong_cid = 0,             // a coalesced packet with another DCID, or an unknown one
      unsupported = 0,           // 0-RTT, other versions, late Version Negotiation or Retry
      short_initials = 0,        // server: client Initial datagrams under 1200 bytes
      amplification_blocked = 0, // sends held back by the 3x limit
      migration_refused = 0;     // packets from a new address we would not move to
  std::uint64_t lost_packets = 0, pto_count = 0, retransmitted_bytes = 0, spurious_ranges = 0;
  std::uint64_t key_updates = 0, cids_issued = 0, cid_budget_exhausted = 0, cid_reused = 0;
  std::uint64_t evicted_records = 0, // sent-packet records evicted as lost (ring full)
      range_overflows = 0;           // a range set was full (a received fragment dropped and its
                                     // packet left unacknowledged, or an acknowledged range resent)
  std::uint64_t persistent_congestions = 0; // RFC 9002 7.6: the window collapsed
  std::uint64_t paths_validated = 0, path_failures = 0, migrations = 0;
  std::uint64_t stateless_resets = 0;
};

enum class conn_state : std::uint8_t {
  idle,        // not started
  handshaking, // the TLS handshake is running
  established, // the handshake is complete (and, for a client, confirmed by HANDSHAKE_DONE)
  closing,     // we sent CONNECTION_CLOSE (10.2.1)
  draining,    // the peer closed, or a stateless reset arrived (10.2.2)
  closed,      // done: nothing more is sent or processed
};

// Why the connection ended.
struct close_info {
  bool local = true;                // we closed it (else the peer, a reset or the idle timer)
  bool app = false;                 // an application error code
  bool idle = false;                // the idle timeout
  bool handshake_timeout = false;   // config::handshake_timeout
  bool reset = false;               // a stateless reset
  bool version_negotiation = false; // the server speaks no version we do
  std::uint64_t code = 0;
  std::uint64_t frame = 0; // the frame type that failed (transport errors)
};

enum class event_kind : std::uint8_t {
  none,
  connected,     // handshake complete
  stream_opened, // the peer opened `stream`
  readable,      // `stream` has data or its end to read
  writable,      // `stream` has room again, or more credit
  stream_reset,  // the peer reset `stream` (code)
  stop_sending,  // the peer asked us to stop sending on `stream` (code); we reset it
  migrated,      // the active path changed
  closed,        // close_reason() says why
};

struct event {
  event_kind kind = event_kind::none;
  stream_id stream = 0;
  std::uint64_t code = 0;
};

enum class stream_error : std::uint8_t {
  unknown_stream,  // no such stream open
  wrong_direction, // reading a send-only stream or writing a receive-only one
  limit,           // no stream credit from the peer, or no free slot
  finished,        // a write after FIN
  reset,           // the stream was reset (by us or the peer)
  not_ready,       // the handshake is not complete
  connection_closed,
};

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
  void copy_out(std::uint64_t off, std::span<std::byte> dst) const noexcept;
  [[nodiscard]] bool has_lost() const noexcept { return !lost.empty(); }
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

  enum class insert_result : std::uint8_t { ok, beyond, no_room };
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

enum class send_state : std::uint8_t {
  none,
  ready,
  send,
  data_sent,
  data_recvd,
  reset_sent,
  reset_recvd
};
enum class recv_state : std::uint8_t {
  none,
  recv,
  size_known,
  data_recvd,
  data_read,
  reset_recvd,
  reset_read
};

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
  std::uint64_t reset_code = 0; // our RESET_STREAM
  std::uint64_t stop_code = 0;  // our STOP_SENDING
  std::uint64_t peer_code = 0;  // the peer's RESET_STREAM or STOP_SENDING
  bool max_data_pending = false, blocked_pending = false, reset_pending = false,
       stop_pending = false;
  std::uint64_t blocked_at = 0;
  // Events not yet polled.
  bool ev_opened = false, ev_readable = false, ev_writable = false, ev_reset = false,
       ev_stop = false;
  bool was_blocked = false; // a write found no room or credit: report writable later
};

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

struct sent_frame {
  std::uint64_t id = 0;     // stream ID, or a sequence number
  std::uint64_t offset = 0; // stream or CRYPTO offset
  std::uint16_t len = 0;
  frame_kind kind = frame_kind::crypto;
  bool fin = false;
};

struct sent_packet {
  std::uint64_t pn = 0;
  instant time{};
  std::uint32_t size = 0;
  std::uint64_t ack_largest = ~std::uint64_t{0}; // the largest we acknowledged in it
  bool live = false, ack_eliciting = false, in_flight = false;
  std::uint8_t nframes = 0;
  std::uint8_t path = 0;
  std::array<sent_frame, max_frames_per_packet> frames{};
};

} // namespace detail

// What a connection works in. connection_storage<> lays it out; a composition with other
// needs can build one by hand.
struct connection_memory {
  std::span<detail::stream_slot> streams;
  std::span<detail::sent_packet> sent[level_count];
  std::span<std::byte> crypto_tx[level_count];
  std::span<std::byte> crypto_rx[level_count];
};

// Streams: slots for streams of both sides at once (the peer's limits come out of the
// same slots). StreamBuffer: each stream's send ring and receive ring (the receive ring
// is the stream's flow-control window). CryptoBuffer: each level's CRYPTO rings (a
// certificate chain must fit the Handshake level). SentPackets: sent-packet records of
// the application space (Initial and Handshake get a quarter, at least 8).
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
  std::array<std::array<std::byte, CryptoBuffer>, level_count> ctx{}, crx{};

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
    for (std::size_t l = 0; l < level_count; ++l) {
      m.crypto_tx[l] = ctx[l];
      m.crypto_rx[l] = crx[l];
    }
    return m;
  }
};

// The stateless reset token of a connection ID (RFC 9000 10.3.2): HMAC-SHA256 under the
// static key, truncated. The connection and the endpoint derive the same one.
void stateless_reset_token(std::span<const std::byte, 32> key, std::span<const std::byte> cid,
                           std::span<std::byte, reset_token_size> out) noexcept;

// What the endpoint learned from a client's first Initial for the server's connection.
struct accept_info {
  std::span<const std::byte> dcid;  // the Initial's DCID (keys derive from it)
  std::span<const std::byte> scid;  // the client's SCID
  std::span<const std::byte> odcid; // the client's first DCID (before a Retry)
  bool retried = false;             // a Retry was answered: dcid is our Retry SCID
  bool address_validated = false;   // by a Retry token
};

class connection {
public:
  explicit connection(const connection_memory& mem) noexcept;
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;

  // Starts a client connection to `peer`: picks the connection IDs, makes the Initial
  // keys and has the TLS session write its ClientHello. False when the session fails at
  // once or the config is invalid.
  [[nodiscard]] bool connect(const config& cfg, tls_session& tls, const path_address& peer,
                             instant now) noexcept;
  // Starts a server connection for a client's first Initial (the endpoint has checked
  // it); then feed that datagram to receive().
  [[nodiscard]] bool accept(const config& cfg, tls_session& tls, const accept_info& info,
                            const path_address& peer, instant now) noexcept;
  // Back to idle (for reuse in an endpoint slot): wipes keys and state.
  void reset() noexcept;

  void receive(std::span<std::byte> datagram, const path_address& from, std::uint8_t local,
               instant now) noexcept;
  struct datagram {
    std::size_t size = 0;
    path_address to{};
    std::uint8_t local = 0;
  };
  [[nodiscard]] datagram send(std::span<std::byte> out, instant now) noexcept;
  [[nodiscard]] instant next_timeout() const noexcept;
  void on_timeout(instant now) noexcept;

  [[nodiscard]] bool poll_event(event& e) noexcept;

  [[nodiscard]] std::expected<stream_id, stream_error> open_stream(stream_kind k) noexcept;
  // Takes what fits of `data` (the send ring and the peer's credit decide; the bytes
  // stay ours until acknowledged). With flush_and_shutdown_write the FIN is set once all
  // of `data` is taken; a partial write does not shut down.
  [[nodiscard]] std::expected<std::size_t, stream_error>
  write(stream_id id, std::span<const std::byte> data,
        io::write_option opt = io::write_option::none) noexcept;
  // Reads in-order bytes; `fin` turns true when the end has been read. 0 bytes and no fin:
  // nothing yet.
  [[nodiscard]] std::expected<std::size_t, stream_error>
  read(stream_id id, std::span<std::byte> out, bool& fin) noexcept;
  [[nodiscard]] std::expected<void, stream_error> reset_stream(stream_id id,
                                                               std::uint64_t code) noexcept;
  [[nodiscard]] std::expected<void, stream_error> stop_sending(stream_id id,
                                                               std::uint64_t code) noexcept;
  // Bytes the stream can take now.
  [[nodiscard]] std::size_t writable(stream_id id) const noexcept;

  // Closes with an application error (CONNECTION_CLOSE 0x1d; before the handshake is
  // confirmed, 0x1c with APPLICATION_ERROR in Initial and Handshake packets, 10.2.3).
  void close(std::uint64_t app_code, std::span<const std::byte> reason = {}) noexcept;
  // Client: probes the path through local socket `local` (with a new connection ID) and
  // moves to it once validated (RFC 9000 9.2). False when migration is not allowed now.
  [[nodiscard]] bool migrate(std::uint8_t local) noexcept;
  // Starts a key update (RFC 9001 6). False when one is not allowed yet.
  [[nodiscard]] bool update_keys() noexcept;

  [[nodiscard]] conn_state state() const noexcept { return state_; }
  [[nodiscard]] bool handshake_confirmed() const noexcept { return confirmed_; }
  [[nodiscard]] const close_info& close_reason() const noexcept { return close_; }
  [[nodiscard]] const quic::stats& statistics() const noexcept { return stats_; }
  [[nodiscard]] role side() const noexcept { return role_; }
  [[nodiscard]] const rtt_estimator& rtt() const noexcept { return rtt_; }
  [[nodiscard]] const new_reno& congestion() const noexcept { return cc_; }
  [[nodiscard]] const transport_parameters& peer_parameters() const noexcept { return peer_tp_; }
  [[nodiscard]] bool key_phase() const noexcept { return write_phase_; }
  [[nodiscard]] path_address peer_address() const noexcept { return paths_[active_].addr; }
  [[nodiscard]] std::uint8_t local_path() const noexcept { return paths_[active_].local; }
  [[nodiscard]] bool address_validated() const noexcept { return paths_[active_].validated; }
  // Whether a datagram whose first packet carries `dcid` belongs here (the endpoint's
  // routing): one of our live connection IDs, or the client's Initial DCID.
  [[nodiscard]] bool owns_cid(std::span<const std::byte> dcid) const noexcept;
  [[nodiscard]] std::size_t local_cid_length() const noexcept { return cfg_.local_cid_length; }
  [[nodiscard]] std::span<const std::byte> original_dcid() const noexcept { return odcid_.bytes(); }

private:
  class sink final : public handshake_sink {
  public:
    explicit sink(connection& c) noexcept : c_(&c) {}
    bool write_handshake(level l, std::span<const std::byte> data) noexcept override;
    bool set_write_secret(level l, cipher_suite s,
                          std::span<const std::byte> secret) noexcept override;
    bool set_read_secret(level l, cipher_suite s,
                         std::span<const std::byte> secret) noexcept override;

  private:
    connection* c_;
  };

  struct local_cid {
    bool live = false;
    bool announce = false; // NEW_CONNECTION_ID owed
    std::uint64_t seq = 0;
    connection_id cid;
    std::array<std::byte, reset_token_size> token{};
  };
  struct peer_cid {
    bool live = false;
    bool used = false; // sent on some path (its token is then checked)
    std::uint64_t seq = 0;
    connection_id cid;
    bool has_token = false;
    std::array<std::byte, reset_token_size> token{};
  };
  struct path {
    bool live = false;
    path_address addr{};
    std::uint8_t local = 0;
    bool validated = false; // the peer's address is proven (lifts the 3x limit, 8.1)
    bool verified = false;  // path validation succeeded (8.2), or the handshake's path
    bool challenge_pending = false;
    bool challenge_outstanding = false;
    std::array<std::byte, 8> challenge{};
    instant challenge_deadline = instant::max();
    instant challenge_next = instant::max(); // when to send another PATH_CHALLENGE
    std::uint8_t challenges_sent = 0;
    bool response_pending = false;
    std::array<std::byte, 8> response{};
    std::uint64_t received = 0, sent = 0; // anti-amplification (8.1)
    std::size_t peer_cid = 0;             // index into peer_cids_
    connection_id dcid;                   // our ID the peer last sent to on this path (1-RTT)
  };
  // A RETIRE_CONNECTION_ID owed (queued) or in flight, kept until acknowledged (5.1.2).
  struct retirement {
    std::uint64_t seq = 0;
    bool queued = false;
  };
  struct space {
    std::span<detail::sent_packet> ring;
    std::size_t head = 0, count = 0; // ring entries in use (live or not)
    std::uint64_t next_pn = 0;
    std::uint64_t largest_sent = ~std::uint64_t{0};
    std::uint64_t largest_acked = ~std::uint64_t{0};
    instant last_ack_eliciting{};
    instant loss_time = instant::max();
    std::uint64_t ack_eliciting_in_flight = 0;
    // Receiving.
    range_set<received_ranges> received;
    std::uint64_t floor = 0; // packets below are treated as duplicates
    std::uint64_t largest_received = ~std::uint64_t{0};
    instant largest_received_time{};
    bool ack_pending = false;
    std::uint32_t unacked_eliciting = 0;
    instant ack_deadline = instant::max();
    bool probe = false; // a PTO probe is owed in this space
    bool discarded = false;
    // CRYPTO.
    detail::send_buffer ctx;
    detail::recv_buffer crx;
    packet_key read, write;
  };

  // Setup.
  bool start_common(const config& cfg, tls_session& tls, const path_address& peer,
                    instant now) noexcept;
  bool make_cid(connection_id& out) noexcept;
  void reset_token(std::span<const std::byte> cid,
                   std::span<std::byte, reset_token_size> out) const noexcept;
  bool encode_local_parameters() noexcept;
  bool issue_cid() noexcept;

  // Receiving.
  bool process_packet(std::span<std::byte> pkt, const header& h, std::size_t path_index,
                      instant now) noexcept;
  bool process_frames(level l, std::span<const std::byte> payload, std::size_t path_index,
                      std::span<const std::byte> dcid, bool& ack_eliciting,
                      bool& probing_only) noexcept;
  // An ACK frame; defined in send.cpp, beside the recovery it drives.
  bool on_ack(level l, const frame& f, instant now) noexcept;
  bool on_crypto(level l, const frame& f) noexcept;
  bool on_stream(const frame& f) noexcept;
  bool on_reset_stream(const frame& f) noexcept;
  bool on_stop_sending(const frame& f) noexcept;
  bool on_max_stream_data(const frame& f) noexcept;
  bool on_stream_data_blocked(const frame& f) noexcept;
  bool on_max_streams(const frame& f) noexcept;
  bool on_new_connection_id(const frame& f) noexcept;
  bool on_retire_connection_id(const frame& f, std::span<const std::byte> dcid) noexcept;
  // Owes a RETIRE_CONNECTION_ID for `seq` (once). False when retires_ is full.
  bool track_retire(std::uint64_t seq) noexcept;
  // Retires the peer's ID in slot `i` ourselves (not by Retire Prior To).
  bool retire_peer_cid(std::size_t i) noexcept;
  bool retire_owed() const noexcept;
  void on_retire_acked(std::uint64_t seq) noexcept;
  void on_retire_lost(std::uint64_t seq) noexcept;
  // Server: picks the peer ID new path `p` sends with, the peer having sent to our `dcid`
  // from a new address (9.5). Returns the unused ID it took, peer_cids_.size() when the
  // path keeps the active one (the peer kept its DCID: a NAT rebinding), or
  // peer_cids_.size() + 1 when only a reuse is possible (the path is refused).
  std::size_t choose_path_cid(std::size_t p, std::span<const std::byte> dcid) noexcept;
  void on_path_response(const frame& f, instant now) noexcept;
  bool on_handshake_done() noexcept;
  void on_close_frame(const frame& f, instant now) noexcept;
  bool after_tls() noexcept;
  bool apply_peer_parameters() noexcept;
  bool deliver_crypto(level l) noexcept;
  bool check_reset_token(std::span<const std::byte> datagram) const noexcept;
  void on_version_negotiation(const header& h) noexcept;
  void on_retry(std::span<const std::byte> pkt, const header& h) noexcept;
  std::size_t find_path(const path_address& a, std::uint8_t local) const noexcept;
  std::size_t add_path(const path_address& a, std::uint8_t local) noexcept;
  void maybe_migrate(std::size_t p, std::uint64_t pn, std::span<const std::byte> dcid,
                     instant now) noexcept;
  void start_validation(std::size_t p, instant now) noexcept;

  // Streams.
  detail::stream_slot* find_stream(stream_id id) noexcept;
  const detail::stream_slot* find_stream(stream_id id) const noexcept;
  // The stream a peer frame names: opens peer streams up to it; null with `err` set on an
  // error, null with no error for a stream already closed (the frame is ignored).
  detail::stream_slot* peer_stream(stream_id id, transport_error& err) noexcept;
  detail::stream_slot* new_slot(stream_id id) noexcept;
  void maybe_free(detail::stream_slot& s) noexcept;
  std::size_t free_slots() const noexcept;
  void on_app_read(detail::stream_slot& s, std::size_t n) noexcept;

  // Sending.
  struct builder;
  bool can_send_level(level l) const noexcept;
  bool wants(level l, std::size_t path_index, bool probe_path) const noexcept;
  bool has_eliciting(level l) const noexcept;
  bool ring_full(const space& s) const noexcept;
  bool may_send_new(const space& s) const noexcept;
  bool stream_sendable(const detail::stream_slot& s) const noexcept;
  std::size_t build_packet(level l, std::span<std::byte> out, std::size_t path_index,
                           std::size_t min_size, bool probe_path, instant now) noexcept;
  void add_frames(builder& b, level l, std::size_t path_index, bool probe_path) noexcept;
  void add_stream_frames(builder& b) noexcept;
  bool add_crypto(builder& b, level l) noexcept;
  void write_ack_frame(builder& b, level l, instant now) noexcept;
  void record(level l, const detail::sent_packet& rec, instant now) noexcept;
  std::uint64_t amp_budget(std::size_t path_index) const noexcept;

  // Recovery.
  void on_packet_acked(level l, detail::sent_packet& p) noexcept;
  void on_packet_lost(level l, detail::sent_packet& p) noexcept;
  void requeue(level l, const detail::sent_packet& p) noexcept;
  void detect_lost(level l, instant now) noexcept;
  void set_loss_timer(instant now) noexcept;
  void on_loss_timer(instant now) noexcept;
  bool peer_completed_address_validation() const noexcept;
  duration pto() const noexcept;
  void discard(level l) noexcept;
  void compact(space& s) noexcept;
  detail::sent_packet* slot_for_record(level l, instant now) noexcept;

  // Closing.
  void fail(transport_error e, std::uint64_t frame_type = 0) noexcept;
  void enter_draining(instant now) noexcept;
  void finish() noexcept;
  void restart_idle(instant now) noexcept;
  duration idle_period() const noexcept;
  std::uint64_t confidentiality_limit() const noexcept;
  std::uint64_t integrity_limit() const noexcept;

  // State.
  sink sink_;
  connection_memory mem_;
  config cfg_{random::entropy_ref(dummy_entropy_), dummy_key_};
  tls_session* tls_ = nullptr;
  role role_ = role::client;
  conn_state state_ = conn_state::idle;
  close_info close_{};
  quic::stats stats_{};
  bool confirmed_ = false;
  bool complete_ = false;
  bool connected_event_ = false, closed_event_ = false, migrated_event_ = false;
  bool peer_tp_applied_ = false;
  transport_parameters peer_tp_{};
  std::array<std::byte, 128> local_tp_{};
  std::size_t local_tp_len_ = 0;

  // Connection IDs.
  connection_id odcid_;        // the client's first DCID
  connection_id initial_dcid_; // the DCID of the client's Initial (after a Retry, ours)
  connection_id peer_initial_scid_;
  connection_id retry_scid_;
  bool retried_ = false;
  bool got_server_packet_ = false; // client: the first Initial fixed the server's SCID
  std::array<std::byte, 256> retry_token_{};
  std::size_t retry_token_len_ = 0;
  std::array<local_cid, max_local_cids> local_cids_{};
  std::uint64_t next_local_seq_ = 0;
  std::uint64_t cids_issued_ = 0;
  std::array<peer_cid, max_peer_cids> peer_cids_{};
  std::uint64_t peer_retire_prior_to_ = 0;
  // Sequence numbers at or above peer_retire_prior_to_ we retired ourselves (migration),
  // so a repeated NEW_CONNECTION_ID does not bring one back (review P11Q-20). When full
  // it covers more than it was given: a sequence in it is retired on arrival, never used.
  range_set<buffer_ranges> peer_retired_;
  std::array<retirement, max_pending_retires> retires_{};
  std::size_t retire_count_ = 0; // entries of retires_ in use (the first retire_count_)

  // Paths.
  std::array<path, 2> paths_{};
  std::size_t active_ = 0;
  std::uint64_t largest_nonprobing_ = 0;
  bool has_nonprobing_ = false;
  bool migrating_ = false; // client: moving to the other path once validated

  // Packet number spaces and keys.
  std::array<space, level_count> spaces_{};
  packet_key prev_read_, next_read_;
  bool read_phase_ = false, write_phase_ = false;
  std::uint64_t phase_first_pn_ = 0; // first PN received in the current read phase
  instant prev_read_expiry_ = instant::max();
  bool update_unacked_ = false;      // we updated and no ACK for the new phase yet
  std::uint64_t phase_start_pn_ = 0; // first PN we sent in the current write phase
  std::uint64_t packets_in_phase_ = 0;
  bool peer_update_unconfirmed_ = false; // the peer updated; we have not acked it yet
  std::uint64_t peer_update_pn_ = 0;
  std::uint64_t auth_failures_ = 0;
  bool sent_handshake_ = false; // client: first Handshake packet sent
  // A STREAM or CRYPTO fragment of the packet being processed did not fit its range set:
  // the packet is not acknowledged, so the peer sends the bytes again (review P11Q-1).
  bool dropped_fragment_ = false;

  // Recovery and congestion control.
  rtt_estimator rtt_{};
  new_reno cc_{};
  std::uint32_t pto_count_ = 0;
  instant loss_timer_ = instant::max();
  bool handshake_ack_received_ = false;
  bool cwnd_limited_ = false;      // a send held back by the window since the last ACK
  bool acked_app_limited_ = false; // the ACK being processed found the window unused
  bool discard_initial_after_ = false;

  // Flow control.
  std::uint64_t tx_max_data_ = 0; // the peer's MAX_DATA
  std::uint64_t tx_data_ = 0;     // stream bytes we sent (first transmissions)
  std::uint64_t rx_max_data_ = 0; // our advertised MAX_DATA
  std::uint64_t rx_data_ = 0;     // sum of the highest offsets received
  std::uint64_t rx_consumed_ = 0; // bytes the application read (and reset streams)
  bool max_data_pending_ = false, data_blocked_pending_ = false;
  std::uint64_t data_blocked_at_ = 0;
  // Stream counts.
  std::uint64_t peer_max_bidi_ = 0, peer_max_uni_ = 0;     // streams we may open (theirs)
  std::uint64_t local_max_bidi_ = 0, local_max_uni_ = 0;   // streams the peer may open (ours)
  std::uint64_t next_local_bidi_ = 0, next_local_uni_ = 0; // count opened by us
  std::uint64_t next_peer_bidi_ = 0, next_peer_uni_ = 0;   // count opened by the peer
  std::uint64_t peer_closed_bidi_ = 0, peer_closed_uni_ = 0;
  bool max_streams_bidi_pending_ = false, max_streams_uni_pending_ = false;
  bool streams_blocked_bidi_pending_ = false, streams_blocked_uni_pending_ = false;
  std::uint64_t streams_blocked_bidi_at_ = ~std::uint64_t{0},
                streams_blocked_uni_at_ = ~std::uint64_t{0};
  std::size_t rr_ = 0; // round-robin start among streams
  bool handshake_done_pending_ = false;

  // Timers and closing.
  instant handshake_deadline_ = instant::max();
  instant idle_deadline_ = instant::max();
  bool idle_restart_on_send_ = true;
  instant close_deadline_ = instant::max();
  bool close_pending_ = false;
  std::uint64_t close_responses_ = 0, close_trigger_ = 1;
  std::array<std::byte, 64> close_reason_{};
  std::size_t close_reason_len_ = 0;
  instant now_{};

  struct no_entropy {
    bool fill(std::span<std::byte>) noexcept { return false; }
  };
  static inline no_entropy dummy_entropy_{};
  static inline const std::array<std::byte, 32> dummy_key_{};
};

} // namespace vtr::quic
