// The QUIC connection (RFC 9000, 9001, 9002), sans-I/O, for either role, over caller
// memory (decision 0063; connection_memory.hpp: its rings from the start, or from pools as they
// are needed). The record of a stream, and of a packet in flight, is taken when there is one.
//
// Input: receive(datagram, from, local, now) processes one UDP datagram (its coalesced
// packets are decrypted in place, so the datagram's bytes are modified). on_timeout(now)
// runs the timers once next_timeout() has passed.
// Output: send(out, now) writes the next datagram to send (0 when there is nothing), with
// the path it goes on; the caller loops until it returns 0. Datagrams coalesce Initial,
// Handshake and 1-RTT packets.
// Streams: open_stream, write (io::write_mode: io::more buffers until a full packet's worth
// is waiting, io::write and io::flush send at the connection's next turn, io::end puts the
// FIN on the last STREAM frame), read, reset_stream, stop_sending. poll_event reports what
// changed.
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
#include <vtr/buffer/lease.hpp>
#include <vtr/core/id_tree.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/connection_memory.hpp> // IWYU pragma: export
#include <vtr/quic/connection_user.hpp>   // IWYU pragma: export
#include <vtr/quic/detail/seat.hpp>
#include <vtr/quic/frame.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>
#include <vtr/quic/ranges.hpp>
#include <vtr/quic/recovery.hpp>
#include <vtr/quic/tls.hpp>
#include <vtr/quic/transport_params.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::quic {

inline constexpr std::size_t max_local_cids = 8;       // IDs we issue that are live at once
inline constexpr std::size_t max_peer_cids = 8;        // the peer's IDs we hold
inline constexpr std::size_t max_pending_retires = 16; // RETIRE_CONNECTION_ID owed
inline constexpr std::size_t received_ranges = 16;     // packet number ranges per space
// A server's early resends of its handshake flight per connection (RFC 9002 6.2.3's "for a
// limited number of times"): a client that lost it repeats its Initial at each PTO.
inline constexpr std::uint8_t max_handshake_speedups = 3;
// config::max_streams_bidi without a limit, and how many streams a peer may open then before it
// hears of more: so many, or as many as it has used and open when these are more.
inline constexpr std::uint64_t no_stream_limit = ~std::uint64_t{0};
inline constexpr std::uint64_t streams_ahead = 100;

struct config {
  // Connection IDs, PATH_CHALLENGE data and the randomness of stateless resets. No
  // default: a composition that forgets it does not compile.
  random::entropy_ref entropy;
  // Keys stateless reset tokens (HMAC-SHA256 of the connection ID, RFC 9000 10.3.2). The
  // endpoint uses the same key, so it can reset connections it no longer holds. No default.
  // Read as long as the connection or endpoint lives.
  std::span<const std::byte, 32> static_key;
  crypto::cpu_features cpu{};
  // Our connection IDs' length: 0 (a client with a socket for itself alone) or 4 to 20.
  std::size_t local_cid_length = 8;
  // The largest datagram we send (also lowered to the peer's max_udp_payload_size).
  std::size_t max_datagram_size = 1200;
  // The largest UDP payload we accept, advertised as max_udp_payload_size (RFC 9000 18.2):
  // what the receive buffers hold whole, max_datagram_size to 65527 (0: max_datagram_size).
  // A peer sends no datagram past it, and probes up to it for its own sends (DPLPMTUD). A
  // server endpoint quic::driver runs lowers it, or sets it when 0, to the driver's
  // datagram buffers (endpoint::limit_receive); a client sets it itself.
  std::size_t max_udp_payload_size = 0;
  // Advertised; the connection closes silently after min(ours, the peer's), at least
  // three PTOs (RFC 9000 10.1). Zero: none from our side.
  duration idle_timeout = time::seconds(30);
  // A handshake not complete this long after connect() or accept() ends silently
  // (close_info::handshake_timeout), so a peer that never answers, or stalls part way (a
  // spoofed client Initial among them), holds its storage this long, not the idle
  // timeout. Zero: none (the idle timeout still applies).
  duration handshake_timeout = time::seconds(10);
  // The connection receive window (MAX_DATA), opened again as the application reads.
  std::uint64_t max_data = 1u << 20;
  // Streams the peer may have open at once. Over connection_memory::pools both may be
  // no_stream_limit; over a storage's rings they are at most these together, and no limit on the
  // first means half of them.
  std::uint64_t max_streams_bidi = no_stream_limit;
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
  // Larger send rings, lent to the streams that have sent a whole ring of the storage's size,
  // had it acknowledged and have more to send: a stream has at most its ring on its way in a
  // round trip. Its buffers' size is the largest ring. A stream gives its ring back when it
  // ends, and one whose storage has no ring of its own (connection_memory::pools) whenever all
  // of it is acknowledged; a pool at its limit leaves it the smaller one. Null: every stream keeps
  // that. Must outlive the connection's storage.
  buffer_pool* send_rings = nullptr;
};

struct stats {
  std::uint64_t datagrams_received = 0, datagrams_sent = 0, packets_received = 0, packets_sent = 0,
                bytes_received = 0, bytes_sent = 0;
  std::uint64_t stream_frames = 0; // sent: until it grows, no stream has less to send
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
  std::uint64_t range_overflows = 0; // a range set was full (a received fragment dropped and its
                                     // packet left unacknowledged, or an acknowledged range resent)
  // Handshakes refused at the limit of connection_memory::pools' handshakes, and IDs of ours that
  // the endpoint did not keep.
  std::uint64_t no_memory = 0;
  std::uint64_t persistent_congestions = 0; // RFC 9002 7.6: the window collapsed
  // ACKs that RFC 9002 5.1 takes an RTT sample from whose largest acknowledged was an
  // ACK-only packet no longer kept (more were sent after it than detail::ack_only_times
  // holds): no sample taken.
  std::uint64_t missed_rtt_samples = 0;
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
  stream_opened, // the peer opened `stream`, and a frame has named it
  readable,      // `stream` has data or its end to read
  writable,      // `stream` has room again, or more credit
  stream_reset,  // the peer reset `stream` (code)
  stop_sending,  // the peer asked us to stop sending on `stream` (code); we reset it
  acknowledged,  // with tell_acknowledged(): more of `stream`, or its end, has arrived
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
  limit,           // no stream credit from the peer, or no free rings of the storage
  finished,        // a write after FIN
  reset,           // the stream was reset (by us or the peer)
  not_ready,       // the handshake is not complete
  connection_closed,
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
  // What `mem` points at must outlive the connection, which wipes its keys there.
  explicit connection(const connection_memory& mem) noexcept;
  connection(const connection&) = delete;
  connection& operator=(const connection&) = delete;
  // An endpoint that has it lets it go; either may end first.
  ~connection();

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
    bool asks = false; // it is a probe of the path's size (larger_datagrams), with nothing else
  };
  [[nodiscard]] datagram send(std::span<std::byte> out, instant now) noexcept;
  [[nodiscard]] instant next_timeout() const noexcept;
  void on_timeout(instant now) noexcept;
  [[nodiscard]] bool poll_event(event& e) noexcept;

  [[nodiscard]] std::expected<stream_id, stream_error> open_stream(stream_kind k) noexcept;
  // Takes what fits of `data` into the send ring (the bytes stay ours until acknowledged). The end
  // of what a full ring cut short waits for a full packet while ACKs are due that bring room, until
  // the writable event. With io::end the FIN is set once all of `data` is taken.
  [[nodiscard]] std::expected<std::size_t, stream_error>
  write(stream_id id, std::span<const std::byte> data, io::write_mode mode = io::write) noexcept;
  // For who writes for all streams: io::more's bytes go along in any packet, or in one they fill.
  // holds(): some wait for release_held(), no window; that is true if, `now` false, a tail stays.
  void share_packets() noexcept { shares_ = true; }
  [[nodiscard]] bool holds() const noexcept;
  bool release_held(bool now = true) noexcept;
  // Reads in-order bytes; `fin` turns true when the end has been read. 0 bytes and no fin:
  // nothing yet.
  [[nodiscard]] std::expected<std::size_t, stream_error>
  read(stream_id id, std::span<std::byte> out, bool& fin) noexcept;
  [[nodiscard]] std::expected<void, stream_error> reset_stream(stream_id id,
                                                               std::uint64_t code) noexcept;
  // The caller wants no more of the stream: the peer is asked to stop, and what had arrived
  // whole is dropped. Else what still arrives is the caller's to read: the stream ends by that.
  [[nodiscard]] std::expected<void, stream_error> stop_sending(stream_id id,
                                                               std::uint64_t code) noexcept;
  // Bytes the stream can take now.
  [[nodiscard]] std::size_t writable(stream_id id) const noexcept;
  // Whether the stream's sending part has nothing more to put in a packet: its FIN went into
  // one, all its data before it (Data Sent or Data Recvd, RFC 9000 3.1), or it was reset
  // (Reset Sent or Reset Recvd), or the stream is gone (an id this connection holds no
  // stream for, as one released after its end). False while data or its FIN waits to be
  // packed, and for a stream that has no FIN yet.
  [[nodiscard]] bool send_ended(stream_id id) const noexcept;
  // Whether the peer has acknowledged the end of the stream's sending part, which no loss
  // can undo (RFC 9000 3.1): Data Recvd (every octet and the FIN acknowledged) or Reset
  // Recvd (the RESET_STREAM acknowledged), or the stream is gone (an id this connection
  // holds no stream for: one freed, only ever from those states, or never opened). False
  // while an octet or the FIN waits to be sent, is in flight or was declared lost, and for
  // a stream that has no FIN yet, the peer's that is open for a higher one alone (3.2) too.
  // Unlike `send_ended`, true only after acknowledgement.
  [[nodiscard]] bool send_acknowledged(stream_id id) const noexcept;
  // Octets written on the stream that the peer has not acknowledged: not sent yet, in
  // flight or declared lost. 0 for a stream that is reset or gone. For a stream that never
  // ends (an HTTP/3 control stream), 0 says that everything written so far has arrived.
  [[nodiscard]] std::uint64_t unacknowledged(stream_id id) const noexcept;
  // event_kind::acknowledged from here on, for who would else ask that of each stream each time.
  void tell_acknowledged() noexcept { tells_acknowledged_ = true; }
  // The application works for the peer's stream `id`, from `works` to the same with false: if the
  // stream ends before that, the peer may still not open another one for it (4.6).
  void works_for(stream_id id, bool works) noexcept;
  // Those of them that have not been in a packet yet (lost ones, which go again, have been), and
  // one more while the stream's FIN waits to go, a lost one too.
  [[nodiscard]] std::uint64_t unsent(stream_id id) const noexcept;
  // Whether the peer has acknowledged every octet and FIN written on every stream of `kind`
  // this connection holds, either side's (a reset stream's are not asked about):
  // unacknowledged() of each is 0, and a FIN written is acknowledged. A stream opened (by the
  // peer, or implicitly by a later one of its type) on which nothing was written asks nothing.
  [[nodiscard]] bool streams_acknowledged(stream_kind kind) const noexcept;
  // Three times the current probe timeout: the closing and draining periods' length (RFC
  // 9000 10.2), and a measure of how long a peer takes to answer what it was just sent.
  [[nodiscard]] duration closing_period() const noexcept { return pto() * 3; }

  // Closes with an application error (CONNECTION_CLOSE 0x1d; before the handshake is
  // confirmed, 0x1c with APPLICATION_ERROR in Initial and Handshake packets, 10.2.3). The
  // closing period starts at the next send or on_timeout; next_timeout() is due until then.
  void close(std::uint64_t app_code, std::span<const std::byte> reason = {}) noexcept;
  // Client: probes the path through local socket `local` (with a new connection ID) and
  // moves to it once validated (RFC 9000 9.2). False when migration is not allowed now.
  [[nodiscard]] bool migrate(std::uint8_t local) noexcept;
  // Starts a key update (RFC 9001 6). False when one is not allowed yet.
  [[nodiscard]] bool update_keys() noexcept;
  // Sends a PING in the next 1-RTT packet, past the congestion window: a keep-alive (RFC
  // 9000 10.1.2). The peer's acknowledgement restarts our idle timer and the PING restarts
  // the peer's, so an application that calls it from its own timer, more often than the
  // idle period, keeps a quiet connection open. False (and nothing sent) unless the
  // connection is established.
  bool ping() noexcept;
  // The idle timeout in force: the smaller of ours and the peer's, and at least three PTOs
  // (10.1); duration::max() when neither has one.
  [[nodiscard]] duration idle_period() const noexcept;

  // Who uses the connection, or null. Its user sets it and clears it before its own end; the
  // connection clears it at reset() and in its destructor, and tells the user then
  // (connection_user::connection_gone). A close alone clears nothing: that is an event.
  void set_user(connection_user* user) noexcept { user_ = user; }
  [[nodiscard]] connection_user* user() const noexcept { return user_; }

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
  // For the endpoint's routing: `dcid` is one of our live IDs, or the client's Initial DCID.
  [[nodiscard]] bool owns_cid(std::span<const std::byte> dcid) const noexcept;
  [[nodiscard]] std::size_t local_cid_length() const noexcept { return cfg_.local_cid_length; }
  [[nodiscard]] std::span<const std::byte> original_dcid() const noexcept { return odcid_.bytes(); }

  // For endpoint only, which keeps a closing or draining connection in a record when it
  // gives the slot to a new one (RFC 9000 10.2.1): every connection ID owns_cid() accepts,
  // into `out` (max_local_cids + 1 hold them all); returns the count written.
  [[nodiscard]] std::size_t routing_cids(std::span<connection_id> out) const noexcept;
  // For endpoint only: in the closing state, the datagram that answers what arrives (the
  // CONNECTION_CLOSE in every level with keys, as send() builds it, within the path's
  // amplification budget), written into `out`; its size. 0 in any other state.
  [[nodiscard]] std::size_t closing_datagram(std::span<std::byte> out, instant now) noexcept;
  // For a driver only: the socket had no room for the last datagram of send(). A CONNECTION_CLOSE
  // is owed again; what else was in it is lost, and goes again when that is found.
  void datagram_held() noexcept { close_pending_ = state_ == conn_state::closing; }

private:
  friend class endpoint;         // its seats, and since when its handshake goes on
  friend class connection_pools; // over_pools
  friend class larger_datagrams; // our part of its search

  // Conventions of the private members below: a `bool` handler of peer input returns false
  // when the packet is to be dropped or the connection has failed (fail() was called and
  // the state is closing); the caller stops processing that packet. `level l` names a
  // packet number space (RFC 9000 12.3); `p` or `path_index` an index into paths_.
  // Section numbers are RFC 9000's unless another RFC is named.

  // The TLS session's view of the connection: CRYPTO data to send and the secrets of each
  // level as the handshake produces them (RFC 9001 4.1).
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

  // A connection ID we issued (5.1), with its stateless reset token.
  struct local_cid {
    bool live = false;
    bool announce = false; // NEW_CONNECTION_ID owed
    bool named = false;    // the endpoint finds us by it (make_named_cid)
    std::uint64_t seq = 0;
    connection_id cid;
    std::array<std::byte, reset_token_size> token{};
  };
  // A connection ID the peer issued, which we send to.
  struct peer_cid {
    bool live = false;
    bool used = false; // sent on some path (its token is then checked)
    std::uint64_t seq = 0;
    connection_id cid;
    bool has_token = false;
    bool named = false;   // the endpoint finds us by the token (name_token)
    bool unnamed = false; // it was told of the token and refused: no memory, or too many alike
    std::array<std::byte, reset_token_size> token{};
  };
  // One network path: the peer's address and our local socket (9). Three at
  // most: the active one, the last proven one while that is unproven (the way back, 9.3.2),
  // and one of which a packet has just come.
  struct path {
    bool live = false;
    path_address addr{};
    std::uint8_t local = 0;
    bool validated = false;             // the peer's address is proven (lifts the 3x limit, 8.1)
    bool verified = false;              // path validation succeeded (8.2), or the handshake's path
    bool challenge_pending = false;     // a PATH_CHALLENGE is owed (sent by the next packet)
    bool challenge_outstanding = false; // one was sent and no matching response yet
    // Active, and no answer came in time to a later one: gone once it is left, unless the peer
    // acknowledges what was sent there after that (on_ack).
    bool doubtful = false;
    bool probed = false; // inactive, and the peer sent a PATH_CHALLENGE there: it may come back
    std::uint32_t challenged = 0; // PATH_CHALLENGEs of this validation, all with other data
    // The data of the last of them, from the entropy source (8.2.1): of number n at n modulo
    // the size. An answer to any of these counts.
    std::array<std::array<std::byte, 8>, 4> challenges{};
    instant challenge_began{}; // when the first of them was made; once doubtful, since when
    instant challenge_deadline = instant::max(); // validation fails at this time
    instant challenge_next = instant::max();     // when to send another PATH_CHALLENGE
    duration challenge_wait{};                   // from the last one to that; doubles
    instant inactive_since{};                    // when it was last left, else first seen
    bool response_pending = false;               // a PATH_RESPONSE is owed, echoing `response`
    std::array<std::byte, 8> response{};
    std::uint64_t received = 0, sent = 0; // anti-amplification (8.1)
    // Index into peer_cids_; its size: the peer retired it and there is no other yet, which
    // the active path never has.
    std::size_t peer_cid = 0;
    connection_id dcid; // our ID the peer last sent to on this path
  };
  // A RETIRE_CONNECTION_ID owed (queued) or in flight, kept until acknowledged (5.1.2).
  struct retirement {
    std::uint64_t seq = 0;
    bool queued = false;
  };
  // A packet number space (12.3) with its keys and CRYPTO streams. All-ones in a
  // `largest_*` field means none yet.
  struct space {
    // Sending: the packets in flight.
    detail::sent_packet *oldest = nullptr, *newest = nullptr;
    bool newest_acked =
        false; // one sent after `newest` was acknowledged: the next one's after_acked
    std::uint64_t next_pn = 0;
    std::uint64_t largest_sent = ~std::uint64_t{0};
    std::uint64_t largest_acked = ~std::uint64_t{0};
    instant last_ack_eliciting{};       // when the last ack-eliciting packet was sent
    instant loss_time = instant::max(); // time-threshold loss deadline (RFC 9002 6.1.2)
    std::uint64_t ack_eliciting_in_flight = 0;
    // ACK-only packets' send times, while something ack-eliciting is in flight; those up to each
    // new largest acknowledged go. No other can give a sample. Null: none.
    detail::ack_only_times* ack_only = nullptr;
    // Receiving.
    range_set<received_ranges> received; // packet numbers to acknowledge
    std::uint64_t floor = 0;             // packets below are treated as duplicates
    std::uint64_t largest_received = ~std::uint64_t{0};
    instant largest_received_time{};
    bool ack_pending = false;              // an ACK is owed now
    std::uint32_t unacked_eliciting = 0;   // ack-eliciting packets since our last ACK
    instant ack_deadline = instant::max(); // a delayed ACK is owed by then (13.2.1)
    bool probe = false;                    // a PTO probe is owed in this space
    bool discarded = false;                // its keys are gone (RFC 9001 4.9); nothing more is sent
    // CRYPTO.
    detail::send_buffer ctx; // handshake bytes to send at this level
    detail::recv_buffer crx; // handshake bytes received, reassembled for the TLS session
    // Its keys: app_read_ and app_write_, or those of connection_memory::keys or of the
    // handshake's buffer. Null once that buffer went back, and then `discarded`.
    packet_key* read = nullptr;
    packet_key* write = nullptr;
  };

  // Setup.
  // What connect() and accept() share: checks the state (idle) and the config, keeps the
  // session, and sets up the first path and the first local ID. False when the state or
  // the config is refused or the entropy source fails.
  bool start_common(const config& cfg, tls_session& tls, const path_address& peer,
                    instant now) noexcept;
  // A new local connection ID of cfg_.local_cid_length random bytes; false when the
  // entropy source fails.
  bool make_cid(connection_id& out) noexcept;
  // make_cid for one of ours, which the endpoint, if there is one, then finds us by: also
  // false when it has no memory for one more, or everything drawn is somebody's already.
  bool make_named_cid(local_cid& c) noexcept;
  // Tells the endpoint of the client's first DCID, or that it is over. False without memory.
  bool name_first_id(bool on) noexcept;
  // Tells the endpoint of the peer's token once we have used its ID, and when the ID goes.
  // To be called after each change of `c`'s live and used.
  void name_token(peer_cid& c) noexcept;
  // Takes back every name that the endpoint was told, before they are forgotten.
  void remove_names() noexcept;
  void enter(conn_state s) noexcept; // the one place that writes state_
  // For endpoint: its seat `number` is ours, whatever we have lived through before.
  void sit_down(detail::seat_owner& in, std::uint32_t number) noexcept;
  void stand_up() noexcept; // no endpoint has us any more
  // Whether the TLS session has nothing left to do: a server's when its handshake is
  // complete, anyone's when the connection is closed. The endpoint then lets it go.
  [[nodiscard]] bool session_over() const noexcept {
    return (role_ == role::server && complete_) || state_ == conn_state::closed;
  }
  // The stateless reset token of `cid`, derived from the config's static key (10.3.2).
  void reset_token(std::span<const std::byte> cid,
                   std::span<std::byte, reset_token_size> out) const noexcept;
  // Our transport parameters (18) into local_tp_, for the TLS session; false when they do
  // not fit.
  bool encode_local_parameters() noexcept;
  // Issues one more local ID (announced by NEW_CONNECTION_ID) when the peer's
  // active_connection_id_limit, max_local_cids and cfg_.cid_budget allow; false when none
  // was issued.
  bool issue_cid() noexcept;

  // Receiving.
  // One packet of a datagram (its header parsed), arrived on path `path_index`: removes
  // header and packet protection, processes its frames and records it for
  // acknowledgement. True when it was processed.
  bool process_packet(std::span<std::byte> pkt, const header& h, std::size_t path_index,
                      instant now) noexcept;
  // The second half of process_packet, once `payload` is packet `pn`'s, seen for the first
  // time and there is memory for all of it. `next_phase`: it came under the next read key.
  bool process_payload(level at, std::span<const std::byte> payload, const header& h,
                       std::size_t path_index, std::uint64_t pn, bool next_phase,
                       instant now) noexcept;
  // The next read key becomes the current one, with packet `pn` (RFC 9001 6). False when the
  // peer may not have updated yet, which fails the connection.
  bool next_read_phase(std::uint64_t pn, instant now) noexcept;

  // Memory on demand (connection_memory.hpp). Without pools each of these does nothing or what
  // the storage's own memory asks for.
  // The handshake's buffer, laid out for the first two levels. False when there is none.
  bool take_handshake_memory() noexcept {
    return mem_.pools == nullptr || block_ != nullptr || (this->*pooled().take_handshake)();
  }
  void give_handshake_memory() noexcept {
    if (block_ != nullptr)
      (this->*pooled().give_handshake)();
  }
  // The ring that the new bytes of a STREAM or CRYPTO frame need, taken into `hold` when `rx`
  // has none.
  void ring_for(const frame& f, detail::recv_buffer& rx, vtr::lease& hold) noexcept {
    if (rx.mem == nullptr && mem_.pools != nullptr && !f.data.empty() &&
        f.offset + f.data.size() > rx.read)
      (this->*pooled().take_receive_ring)(rx, hold);
  }
  // What became of a frame's bytes: false when there was no ring for them after all, which
  // fails the connection. Bytes for which there was no room make the packet count as lost.
  bool kept(detail::recv_buffer::insert_result r) noexcept;
  // CRYPTO bytes of ours were acknowledged: their ring goes back once all of them are.
  void ticket_acked() noexcept {
    if (!crypto_tx_.empty())
      (this->*pooled().give_ticket_ring)();
  }
  // The read key of the phase before goes where late packets find it, or is wiped.
  void keep_previous_key() noexcept;
  void drop_previous_key() noexcept;
  // After a datagram or a timer: gives back what the state has no more use for.
  void settle_memory() noexcept {
    if (mem_.pools != nullptr)
      (this->*pooled().settle)();
  }

  // What only a connection over pools does (on_demand.cpp), reached through this table alone.
  static const detail::pooled_calls over_pools;
  [[nodiscard]] const detail::pooled_calls& pooled() const noexcept { return mem_.pools->calls_; }
  void begin_over_pools() noexcept; // of the constructor
  bool take_handshake_block() noexcept;
  void give_handshake_block() noexcept;
  void take_receive_ring(detail::recv_buffer& rx, vtr::lease& hold) noexcept;
  void give_crypto_ring() noexcept; // the 1-RTT CRYPTO bytes', once TLS has read them
  // The ring of the 1-RTT CRYPTO we send (session tickets).
  void take_ticket_ring() noexcept;
  void give_ticket_ring() noexcept;
  // A ring for `bytes` to send on `s`, which has none: for a few, on a stream that only we send
  // on, a small one.
  void take_write_ring(detail::stream_slot& s, std::size_t bytes) noexcept;
  void settle_rings() noexcept;
  // Every frame of a plaintext payload; sets ack_eliciting, and probing_only when every
  // frame is a probing frame (9.1).
  bool process_frames(level l, std::span<const std::byte> payload, std::size_t path_index,
                      std::span<const std::byte> dcid, bool& ack_eliciting,
                      bool& probing_only) noexcept;
  // An ACK frame; defined in send.cpp, beside the recovery it drives.
  bool on_ack(level l, const frame& f, instant now) noexcept;
  // The frame handlers, one per type (19): each checks the frame against the stream's or
  // the connection's state and fails the connection with the error 19 names.
  bool on_crypto(level l, const frame& f) noexcept;
  bool on_stream(const frame& f) noexcept;
  bool on_reset_stream(const frame& f) noexcept;
  bool on_stop_sending(const frame& f) noexcept;
  bool on_max_stream_data(const frame& f) noexcept;
  bool on_stream_data_blocked(const frame& f) noexcept;
  bool on_max_streams(const frame& f) noexcept;
  bool on_new_connection_id(const frame& f) noexcept;
  // `dcid` is the ID the carrying packet was sent to, which the frame may not retire.
  bool on_retire_connection_id(const frame& f, std::span<const std::byte> dcid) noexcept;
  // Owes a RETIRE_CONNECTION_ID for `seq` (once). False when retires_ is full.
  bool track_retire(std::uint64_t seq) noexcept;
  // Retires the peer's ID in slot `i` ourselves (not by Retire Prior To).
  bool retire_peer_cid(std::size_t i) noexcept;
  // Retires each of the peer's IDs that was used and that no path has any more (5.1.2), so that
  // the peer gives new ones: with none left its next move could not be followed. Called when a
  // path is given up, never for the ID that packets go to, so no RETIRE_CONNECTION_ID names
  // its own packet's (19.16).
  void retire_unused_ids() noexcept;
  // Gives path `p` an unused ID of the peer's. False when there is none.
  bool take_peer_cid(std::size_t p) noexcept;
  // Whether a RETIRE_CONNECTION_ID is queued to send.
  bool retire_owed() const noexcept;
  // A RETIRE_CONNECTION_ID for `seq` was acknowledged (its entry goes) or lost (queued
  // again).
  void on_retire_acked(std::uint64_t seq) noexcept;
  void on_retire_lost(std::uint64_t seq) noexcept;
  // Server: picks the peer ID new path `p` sends with, the peer having sent to our `dcid`
  // from a new address (9.5). Returns the unused ID it took, peer_cids_.size() when the
  // path keeps the active one (the peer kept its DCID, a NAT rebinding, or its ID is empty),
  // or peer_cids_.size() + 1 when only a reuse is possible (the path is refused).
  std::size_t choose_path_cid(std::size_t p, std::span<const std::byte> dcid) noexcept;
  // A PATH_RESPONSE: validates the path whose outstanding challenge it echoes; for a
  // migrating client, moves to that path, retires the old peer ID and resets congestion
  // control and the RTT estimate (9.4).
  void on_path_response(const frame& f, instant now) noexcept;
  // HANDSHAKE_DONE confirms a client's handshake (RFC 9001 4.1.2); from a client it is a
  // protocol violation.
  bool on_handshake_done() noexcept;
  // A CONNECTION_CLOSE from the peer: records it and enters draining (10.2.2).
  void on_close_frame(const frame& f, instant now) noexcept;
  // After the TLS session consumed CRYPTO data: applies the peer's transport parameters
  // once they arrive, and on completion moves to established (the server also confirms
  // and drops its Handshake keys) and issues spare connection IDs.
  bool after_tls() noexcept;
  // Checks and applies the peer's transport parameters (7.4, 18.2); fails the connection
  // on an invalid or inconsistent one.
  bool apply_peer_parameters() noexcept;
  // Feeds the contiguous CRYPTO bytes of level `l` to the TLS session, then after_tls().
  bool deliver_crypto(level l) noexcept;
  // Whether `datagram` ends in the stateless reset token of a peer ID we have used
  // (10.3.1).
  bool check_reset_token(std::span<const std::byte> datagram) const noexcept;
  // Client: a Version Negotiation or Retry packet, accepted only under 6.2 and 17.2.5.2's
  // conditions (else counted in stats.unsupported and dropped).
  void on_version_negotiation(const header& h) noexcept;
  void on_retry(std::span<const std::byte> pkt, const header& h) noexcept;
  // The index of the live path with this address and local socket; paths_.size() if none.
  std::size_t find_path(const path_address& a, std::uint8_t local) const noexcept;
  // The index for a new path: a free one, else that of the inactive path that is worth the
  // least: an unproven one before a proven one, then the one that was left first.
  std::size_t spare_path() const noexcept;
  // Puts a new path to `a` in place of path `p`, sharing the active path's peer ID until one
  // is chosen.
  void add_path(std::size_t p, const path_address& a, std::uint8_t local) noexcept;
  // A datagram of `bytes` that authenticated came on path `p`: it counts for the 3x limit
  // (8.1). While a challenge is unanswered there, somebody is, so the next one is due a PTO
  // after the last, or a quarter of the validation's time so far: the last ones always go back
  // over half of it, so that an answer which takes longer than the PTO finds its challenge.
  // From an address without an ID (`p` is paths_.size()): asks for one by spare_an_id.
  void heard_from(std::size_t p, std::size_t bytes) noexcept;
  // The active path is proven, or the peer came to a new one and there was no ID. When fewer of the
  // peer's IDs are unused than inactive paths have one of their own, and none is on its way, gives
  // up the one of these that was left first, with its ID. So of four IDs one or more is always
  // there for the next move; a peer that gives two has to answer a RETIRE_CONNECTION_ID before.
  // A path that the peer probes is spared, unless it is `needed` for a further one: the peer
  // would hear of the retirement only on the path that it is leaving.
  void spare_an_id(bool needed) noexcept;
  // Server: a non-probing packet `pn` arrived on path `p`. When it is the highest so far
  // and `p` is not the active path, `p` becomes active (9.3) and, unverified, is validated;
  // the path left is challenged (9.3.3), or given up when it is doubtful, and measures_follow.
  // paths_.size(): it came from an address for which there is no ID, and moves nothing.
  void maybe_migrate(std::size_t p, std::uint64_t pn, instant now) noexcept;
  // Path `p` is active in the place of `old`. On another host congestion control and the RTT
  // estimate begin again (9.4), or are those that kept_ has from an address of that host.
  void measures_follow(std::size_t old, std::size_t p) noexcept;
  // Both begin again, and what was sent so far counts in neither.
  void measure_anew() noexcept;
  // The congestion control that a sent packet counts in: the active path's or kept_'s. Null
  // for a packet sent to a host that both have left.
  new_reno* window_of(const detail::sent_packet& packet) noexcept;
  // Marks path `p` unverified, then challenges it.
  void start_validation(std::size_t p, instant now) noexcept;
  // Owes a PATH_CHALLENGE on path `p` with fresh random data and arms its deadline,
  // leaving `verified` as it is; on an entropy failure counts a path failure. Nothing while
  // one is unanswered: that validation goes on to its own end.
  void challenge(std::size_t p, instant now) noexcept;
  // Draws the data of the next PATH_CHALLENGE on `pa` and owes it. False, and a path failure
  // counted, when the entropy source fails.
  bool owe_challenge(path& pa) noexcept;
  // The peer is back on `pa`, whose validation goes on: owes one more PATH_CHALLENGE, for what
  // came allows a datagram, and leaves the deadline. The four remembered still go back over
  // two fifths of the time so far, however often the peer comes back.
  void challenge_again(path& pa, instant now) noexcept;

  // Streams.
  // The stream a peer frame names, opened by it if it was not; lower ones have a record once a
  // frame names them too (passed_). Null with `err` set on an error, null with no error for a
  // stream already closed (the frame is ignored).
  detail::stream_slot* peer_stream(stream_id id, transport_error& err) noexcept;
  std::uint64_t peer_streams(bool uni) const noexcept; // the peer's that have a record
  // Those of them that cost the peer nothing any more, which brings it no credit.
  std::uint64_t idle_streams(bool uni) const noexcept;
  // A record for stream `id`, with rings of the storage where there is one (there are some free).
  detail::stream_slot& new_stream(stream_id id) noexcept;
  void drop_stream(detail::stream_slot& s) noexcept; // and its end, from every list
  void drop_records() noexcept;                      // of every stream and every packet in flight
  // How many streams the peer may have opened since the start (4.6). It is told by the next
  // packet that it acknowledges anyway (after a second by any), or by one of its own: with less
  // than half of them left to open, when blocked, or after ten seconds.
  std::uint64_t streams_allowed(bool uni) const noexcept;
  std::uint64_t streams_ahead_of(bool uni) const noexcept;
  void owe_streams(bool uni) noexcept;
  void on_streams_blocked(const frame& f) noexcept;
  // After each change of `s` (shared_packets.cpp): it joins and leaves the lists below, so that
  // nobody walks over all streams for the few that have something to say or to send.
  void touch(detail::stream_slot& s) noexcept;
  // The same where that may have been its end: with both halves in a terminal state (3.1, 3.2)
  // its record goes back, and `s` is no more.
  void settle(detail::stream_slot& s) noexcept;
  using waiting_list = intrusive_list<detail::stream_slot, detail::data_hook>;
  waiting_list& waiting(detail::data_turn turn) noexcept {
    return data_[static_cast<std::size_t>(turn)];
  }
  const waiting_list& waiting(detail::data_turn turn) const noexcept {
    return data_[static_cast<std::size_t>(turn)];
  }
  detail::data_turn turn_of(const detail::stream_slot& s) const noexcept;
  void note_blocked() noexcept; // owes a DATA_BLOCKED, once per limit (4.1)
  // The application read `n` bytes of `s`: counts them toward MAX_DATA and reopens the
  // stream's window (MAX_STREAM_DATA) once half of it is used.
  void on_app_read(detail::stream_slot& s, std::size_t n) noexcept;

  // Sending (send.cpp).
  struct builder;
  // Whether level `l` has write keys and is not discarded (1-RTT also needs the handshake
  // complete).
  bool can_send_level(level l) const noexcept;
  // Whether a packet at level `l` on path `path_index` has anything to carry; with
  // probe_path, only path validation frames count.
  bool wants(level l, std::size_t path_index, bool probe_path) const noexcept;
  // Whether a PATH_CHALLENGE or PATH_RESPONSE owed on `pa` may go now.
  bool path_frames_go(const path& pa, bool probe_path) const noexcept;
  // Whether level `l` has ack-eliciting data or frames waiting.
  bool has_eliciting(level l) const noexcept;
  // Whether new ack-eliciting data may go: a probe is owed, or the congestion window has room.
  bool may_send_new(const space& s) const noexcept;
  std::uint64_t credit() const noexcept; // what the peer's MAX_DATA has left
  // Bytes that fill a packet with the headers around them.
  std::size_t worth_a_packet() const noexcept { return cfg_.max_datagram_size - 64; }
  bool held_fills_packet() const noexcept; // what io::more holds (shared_packets.cpp)
  bool tail_waits(const detail::stream_slot& s) const noexcept; // of a cut write (there too)
  // Writes one protected packet of level `l` into `out` (padded to min_size), records it,
  // and returns its size; 0 when nothing is sent.
  std::size_t build_packet(level l, std::span<std::byte> out, std::size_t path_index,
                           std::size_t min_size, bool probe_path, instant now) noexcept;
  // The frames of one packet, in priority order: the close (when closing, nothing else),
  // ACK, path frames, then (unless probing a path or held by the window) control frames,
  // CRYPTO and stream data.
  void add_frames(builder& b, level l, std::size_t path_index, bool probe_path) noexcept;
  // The streams' frames, in turn: who got its part goes behind the others.
  void add_stream_frames(builder& b) noexcept;
  // All that one stream has for the packet; `firsts`: of its data only the first lost bytes.
  void add_stream(builder& b, detail::stream_slot& s, bool firsts) noexcept;
  void add_max_streams(builder& b, bool uni) noexcept;
  // CRYPTO frames of level `l`, lost bytes first; true when any was added.
  bool add_crypto(builder& b, level l) noexcept;
  // An ACK frame of level `l`'s received ranges (19.3); clears the ACK owed.
  void write_ack_frame(builder& b, level l, instant now) noexcept;
  // Puts the record of a sent packet, ours from here on, at the end of level `l`'s list and counts
  // it in flight.
  void record(level l, detail::sent_packet& rec, instant now) noexcept;
  void forget(space& s, detail::sent_packet& rec) noexcept; // gives it back
  void forget_sent(space& s) noexcept;                      // all of them, and ack_only
  static void forget_ack_only(space& s) noexcept;
  // Bytes path `path_index` may still send under the 3x anti-amplification limit (8.1);
  // all-ones when unlimited.
  std::uint64_t amp_budget(std::size_t path_index) const noexcept;

  // Recovery (RFC 9002; send.cpp).
  // The frames of an acknowledged packet are done; of a lost one, sent again (requeue). Its record
  // is no more.
  void on_packet_acked(level l, detail::sent_packet& p) noexcept;
  void on_packet_lost(level l, detail::sent_packet& p) noexcept;
  // Marks the frames of `p` to be sent again; with `firsts` its streams' first bytes, not its own.
  void requeue(level l, const detail::sent_packet& p, bool firsts = false) noexcept;
  bool requeue_of(detail::stream_slot& s, const detail::sent_frame& f, bool firsts) noexcept;
  // Packet and time threshold loss detection over level `l`'s records (RFC 9002 6.1).
  void detect_lost(level l, instant now) noexcept;
  // Arms loss_timer_: the earliest loss time, else the PTO (RFC 9002 6.2).
  void set_loss_timer(instant now) noexcept;
  // loss_timer_ expired: declares losses, or sends PTO probes.
  void on_loss_timer(instant now) noexcept;
  // Server, on a client Initial whose CRYPTO data we already have (RFC 9002 6.2.3): our
  // Initial was likely lost, so every unacknowledged Initial and Handshake packet is sent
  // again now rather than at the PTO, at most max_handshake_speedups times a connection
  // and within the 3x limit.
  void speed_up_handshake() noexcept;
  // RFC 9002 6.2.2.1: the server, or a client with a Handshake ACK or a confirmed handshake.
  bool peer_completed_address_validation() const noexcept;
  // The probe timeout: the RTT estimator's base plus the peer's max_ack_delay.
  duration pto() const noexcept;
  // Drops a level's keys and its records (RFC 9001 4.9), taking them out of flight.
  void discard(level which) noexcept;
  // Keeps an ACK-only packet's send time in `s`'s ack_only while something ack-eliciting is in
  // flight (RFC 9002 5.1).
  static void note_ack_only(space& s, std::uint64_t pn, instant time) noexcept;
  // Drops `s`'s ACK-only entries up to `pn` (none below an acknowledged largest can give
  // a sample); true, with `out_time` its send time, when `pn` was one of them.
  static bool take_ack_only(space& s, std::uint64_t pn, instant& out_time) noexcept;

  // Closing.
  // A connection error: enters closing and owes a CONNECTION_CLOSE with `e` (10.2); a
  // no-op once closing, draining, closed or idle.
  void fail(transport_error e, std::uint64_t frame_type = 0) noexcept;
  // Enters draining for three PTOs (10.2.2), with the closed event raised.
  void enter_draining(instant now) noexcept;
  // Closing after close(): its three PTOs start at `now`, the driver's first turn after.
  void start_closing_period(instant now) noexcept;
  // Closed: wipes every key.
  void finish() noexcept;
  void restart_idle(instant now) noexcept;
  // The AEAD limits of RFC 9001 6.6 for the suite in use, or the config's override.
  std::uint64_t confidentiality_limit() const noexcept;
  std::uint64_t integrity_limit() const noexcept;

  // State.
  detail::seat seat_{*this};        // in the endpoint that has us; it writes it
  connection_user* user_ = nullptr; // set_user
  sink sink_;
  connection_memory mem_; // the caller's storage (constructor)
  // Placeholders until start_common copies the caller's config (an entropy source that
  // always fails, a zero key).
  config cfg_{random::entropy_ref(dummy_entropy_), dummy_key_};
  tls_session* tls_ = nullptr; // the caller's session from connect() or accept()
  role role_ = role::client;
  conn_state state_ = conn_state::idle;
  close_info close_{};
  quic::stats stats_{};
  bool confirmed_ = false; // the handshake is confirmed (RFC 9001 4.1.2)
  bool complete_ = false;  // the TLS handshake completed (after_tls)
  // Events owed to poll_event, each cleared when reported.
  bool connected_event_ = false, closed_event_ = false, migrated_event_ = false;
  bool peer_tp_applied_ = false; // peer_tp_ is checked and in force
  transport_parameters peer_tp_{};
  std::array<std::byte, 128> local_tp_{}; // our encoded transport parameters
  std::size_t local_tp_len_ = 0;

  // Connection IDs.
  connection_id odcid_;             // the client's first DCID
  connection_id initial_dcid_;      // the DCID of the client's Initial (after a Retry, ours)
  bool initial_named_ = false;      // the endpoint finds us by it: until the confirmation
  connection_id peer_initial_scid_; // the peer's SCID from its first packet
  connection_id retry_scid_;        // the SCID of the Retry, when there was one
  bool retried_ = false;            // a Retry was sent (server) or accepted (client)
  bool got_server_packet_ = false;  // client: the first Initial fixed the server's SCID
  std::array<std::byte, 256> retry_token_{}; // client: the Retry's token, sent in Initials
  std::size_t retry_token_len_ = 0;
  std::array<local_cid, max_local_cids> local_cids_{};
  std::uint64_t next_local_seq_ = 0; // the sequence number of our next connection ID
  std::uint64_t cids_issued_ = 0;    // counted against cfg_.cid_budget
  bool cids_owed_ = false; // no memory for a spare one: tried again with the next datagram
  std::array<peer_cid, max_peer_cids> peer_cids_{};
  std::uint64_t peer_retire_prior_to_ = 0; // the largest Retire Prior To received
  // Sequence numbers at or above peer_retire_prior_to_ we retired ourselves (migration),
  // so a repeated NEW_CONNECTION_ID does not bring one back. When full
  // it covers more than it was given: a sequence in it is retired on arrival, never used.
  range_set<buffer_ranges> peer_retired_;
  std::array<retirement, max_pending_retires> retires_{};
  std::size_t retire_count_ = 0; // entries of retires_ in use (the first retire_count_)

  // Paths.
  std::array<path, 3> paths_{};
  std::size_t active_ = 0; // the path packets are sent on
  // The largest packet number of a non-probing packet received (9.3), once there is one.
  std::uint64_t largest_nonprobing_ = 0;
  bool has_nonprobing_ = false;
  bool migrating_ = false; // client: moving to the other path once validated

  // Packet number spaces and keys.
  std::array<space, level_count> spaces_{};
  // Key update (RFC 9001 6): the 1-RTT read keys of the previous and the next phase.
  packet_key app_read_, app_write_, next_read_;
  // connection_memory's, or over pools a record of its own; null: none.
  packet_key* prev_read_ = nullptr;
  bool read_phase_ = false, write_phase_ = false; // the key phase bits in use
  std::uint64_t phase_first_pn_ = 0;              // first PN received in the current read phase
  instant prev_read_expiry_ = instant::max();     // prev_read_ is dropped then (3 PTO)
  bool update_unacked_ = false;          // a phase began (ours or the peer's): no ACK in it yet
  std::uint64_t phase_start_pn_ = 0;     // first PN we sent in the current write phase
  std::uint64_t packets_in_phase_ = 0;   // sent with the current write key (the limit)
  bool peer_update_unconfirmed_ = false; // the peer updated; we have not acked it yet
  std::uint64_t peer_update_pn_ = 0;     // the first packet in the peer's new phase
  std::uint64_t auth_failures_ = 0;      // packets that failed authentication (the limit)
  // Client: first Handshake packet built; discard_initial_after_ then drops Initial once
  // the datagram is sent (4.9.1).
  bool sent_handshake_ = false;
  // A STREAM or CRYPTO fragment of the packet being processed did not fit its range set:
  // the packet is not acknowledged, so the peer sends the bytes again.
  bool dropped_fragment_ = false;

  // Memory on demand (on_demand.cpp); all empty without connection_memory::pools.
  detail::handshake_block* block_ = nullptr; // at the start of handshake_
  vtr::lease handshake_;                     // until both early levels are discarded
  vtr::lease crypto_tx_, crypto_rx_;         // the 1-RTT CRYPTO rings, while bytes lie in them
  conn_state settled_ = conn_state::idle;    // the last end for which settle_rings went over all

  // Recovery and congestion control.
  rtt_estimator rtt_{};
  new_reno cc_{};
  // Another number each time that the two begin again, noted in what is sent. 0 at first.
  std::uint32_t epoch_ = 0, last_epoch_ = 0; // the present one; the largest given out
  std::uint64_t epoch_from_ = 0;             // 1-RTT packets below it give no RTT sample (9.4)
  // What was measured on the way to the last proven host, while the active path is on another
  // whose address is not proven: a copy of one packet, sent from elsewhere, costs neither the
  // window nor the RTT (9.3.2).
  struct kept_measures {
    bool live = false;
    std::uint32_t epoch = 0;
    path_address addr{};
    rtt_estimator rtt{};
    new_reno cc{};
  } kept_;
  std::uint32_t pto_count_ = 0;         // PTOs in a row, the backoff exponent (RFC 9002 6.2.1)
  instant loss_timer_ = instant::max(); // set_loss_timer's deadline
  bool handshake_ack_received_ = false; // client: an ACK of a Handshake packet arrived
  bool cwnd_limited_ = false;           // a send held back by the window since the last ACK
  bool acked_app_limited_ = false;      // the ACK being processed found the window unused
  bool discard_initial_after_ = false;  // see sent_handshake_
  // Server: early resends of the handshake flight so far (speed_up_handshake), at most
  // max_handshake_speedups.
  std::uint8_t handshake_speedups_ = 0;

  // The open streams, each in the lists that touch() says: with an event to poll; with a frame,
  // lost bytes or a FIN to send; with new bytes, by its data_turn and by its hold.
  id_tree<detail::stream_slot, stream_id, 2> streams_;
  intrusive_list<detail::stream_slot, detail::event_hook> events_;
  intrusive_list<detail::stream_slot, detail::owed_hook> owed_;
  std::array<waiting_list, detail::data_turns> data_;
  std::array<intrusive_list<detail::stream_slot, detail::hold_hook>, detail::holds> held_;
  // Those of each kind (bidi, uni) with something written that is not acknowledged.
  std::array<std::int64_t, 2> unsettled_{};
  // The peer's bidi streams that we reset, until it acknowledges that, and those (bidi, uni) that
  // have ended but for works_for.
  std::uint64_t reset_unacknowledged_ = 0;
  std::array<std::uint64_t, 2> outlived_{};
  std::uint32_t stream_window_ = 0;            // each stream's receive ring
  detail::stream_rings* free_rings_ = nullptr; // of a storage, and how many
  std::size_t free_ring_count_ = 0;

  // Flow control.
  std::uint64_t tx_max_data_ = 0; // the peer's MAX_DATA
  std::uint64_t tx_data_ = 0;     // stream bytes we sent (first transmissions)
  std::uint64_t rx_max_data_ = 0; // our advertised MAX_DATA
  std::uint64_t rx_data_ = 0;     // sum of the highest offsets received
  std::uint64_t rx_consumed_ = 0; // bytes the application read (and reset streams)
  // MAX_DATA and DATA_BLOCKED owed; the latter at the limit data_blocked_at_ (sent once
  // per limit).
  bool max_data_pending_ = false, data_blocked_pending_ = false;
  std::uint64_t data_blocked_at_ = 0;
  // Stream counts.
  std::uint64_t peer_max_bidi_ = 0, peer_max_uni_ = 0;       // streams we may open (theirs)
  std::uint64_t local_max_bidi_ = 0, local_max_uni_ = 0;     // streams the peer may open (told)
  std::uint64_t next_local_bidi_ = 0, next_local_uni_ = 0;   // count opened by us
  std::uint64_t next_peer_bidi_ = 0, next_peer_uni_ = 0;     // count opened by the peer
  std::uint64_t peer_closed_bidi_ = 0, peer_closed_uni_ = 0; // peer streams ended (settle)
  // The peer's (bidi, uni) below next_peer_*_ that no frame has named yet: none of a peer that uses
  // them in order, and no more than it has credit.
  std::array<id_tree<detail::passed_stream, stream_id, 2>, 2> passed_;
  // MAX_STREAMS and STREAMS_BLOCKED owed; the latter at the limit in *_at_ (all ones: none
  // sent yet), once per limit.
  bool max_streams_bidi_pending_ = false, max_streams_uni_pending_ = false;
  bool peer_blocked_bidi_ = false, peer_blocked_uni_ = false; // it said so at local_max_*_
  instant credit_since_ = instant::max(); // a stream ended that the peer was not told of; max: none
  bool streams_blocked_bidi_pending_ = false, streams_blocked_uni_pending_ = false;
  std::uint64_t streams_blocked_bidi_at_ = ~std::uint64_t{0},
                streams_blocked_uni_at_ = ~std::uint64_t{0};
  bool shares_ = false, handshake_done_pending_ = false; // share_packets; server: it is owed
  bool tells_acknowledged_ = false;                      // tell_acknowledged

  // Timers and closing.
  instant handshake_deadline_ = instant::max(); // config::handshake_timeout from start
  instant idle_deadline_ = instant::max();
  // The next ack-eliciting packet sent restarts the idle timer; set on each packet
  // received, cleared by that send (10.1).
  bool idle_restart_on_send_ = true;
  instant close_deadline_ = instant::max(); // the end of closing or draining (3 PTO)
  bool close_pending_ = false;              // a CONNECTION_CLOSE is owed
  // Closing: CONNECTION_CLOSE is sent again when the datagrams received reach the
  // trigger, which then doubles (10.2.1).
  std::uint64_t close_responses_ = 0, close_trigger_ = 1;
  std::array<std::byte, 64> close_reason_{}; // close()'s reason, truncated to fit
  std::size_t close_reason_len_ = 0;
  instant now_{}; // the time of the latest call that passed one in

  struct no_entropy {
    bool fill(std::span<std::byte>) noexcept { return false; }
  };
  static inline no_entropy dummy_entropy_{};
  static inline const std::array<std::byte, 32> dummy_key_{};
};

} // namespace vtr::quic
