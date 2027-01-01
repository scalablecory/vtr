// The server side of a UDP port (RFC 9000 5.2, 6, 8.1, 10.3): routes datagrams to
// connections by Destination Connection ID, starts a connection for a client's first
// Initial, and answers what no connection owns: Version Negotiation for versions we do not
// speak, Retry (when address validation by token is required), an Initial with
// CONNECTION_REFUSED for a client it refuses (5.2.2), and stateless resets for
// short-header packets of connections we do not hold, rate limited and always smaller than
// the packet that caused them. A short header no connection ID routes is first offered to
// the connection at its source address, so a server sees its client's stateless reset
// (10.3.1). Sans-I/O; the connections live in the caller's slots.
//
// A connection that closed keeps its slot through its closing or draining period (three
// PTOs, 10.2). When a client finds no slot free, the endpoint moves the one whose period
// began first into a closed_connection record, which goes on answering for it (10.2.1:
// its connection IDs and its CONNECTION_CLOSE are all it needs), and gives the slot to
// the client. One whose client never proved its address gets no such period when somebody
// needs its slot: the datagrams of a stranger who forges addresses would hold it, for three
// PTOs each.
//
// Nothing here looks at every connection for one datagram, client or timer: a hash index
// has each ID and reset token (detail/id_table.hpp, keyed with a secret that comes from the
// static key), each slot is on one list by its connection's state, and what is due is a
// timer queue. The connections keep all three up to date themselves (detail/seat.hpp), so a
// connection in a slot may be used directly. The index takes its memory from the default
// pool as connections come: 16 to 32 bytes for each ID while it grows, and up to 64 after
// most have gone. With none left, a client is refused, or has fewer spare IDs until there is
// some again.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/intrusive.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/detail/id_table.hpp>
#include <vtr/quic/detail/seat.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/timer_queue.hpp>

namespace vtr::quic {

class endpoint;

// A connection that gave way to another client: null without. A handshake's client may think that
// it is connected, so it has to be told: with the first `size` bytes of the buffer, a
// CONNECTION_CLOSE (CONNECTION_REFUSED), sent to `to`. 0: it had ended already, or no more may be
// sent to an unproven address (8.1).
struct gave_way {
  connection* conn = nullptr; // free now
  std::size_t size = 0;
  path_address to{};
};

// Makes the TLS session for the connection in `slot` (a fresh one each time the slot is
// reused). Null: there is none for it now, so a client that has not proved its address is
// asked to (a Retry), and one that has takes the place of one that has not (`make_room`), or is
// refused.
struct tls_factory {
  void* ctx;
  tls_session* (*make)(void* ctx, std::size_t slot) noexcept;
  // Optional: the session made last for `slot` is used no more, once for each made: when its
  // handshake is complete, or when the connection or the endpoint ends before. Never called
  // from inside the session. Null: a session is to stay until the next make for its slot.
  void (*done)(void* ctx, std::size_t slot) noexcept = nullptr;
  // Optional, for a factory with a limit: after `make` gave none to a client that has proven its
  // address, ends as many of the unproven() as the next one needs; endpoint::make_room does it
  // and says what is returned. Null: as with 0 there.
  std::optional<gave_way> (*make_room)(void* ctx, endpoint& of, instant now,
                                       std::span<std::byte> farewell) noexcept = nullptr;
};

struct endpoint_config {
  // The connections' config; its entropy and static_key also serve the endpoint (Retry
  // tokens and connection IDs, stateless reset tokens).
  config connection;
  tls_factory tls;
  bool require_retry = false; // validate every client address with a Retry first (8.1.2)
  // Without require_retry, a client Initial without a token gets a Retry when at most
  // this many slots are free (0: when none is), so a spoofed source address cannot take
  // the last slots; a client with a valid token may then take the slot of a handshake
  // whose address was never validated. The same without a count when there is a slot and no
  // memory for one more handshake: the tls_factory gives no session, or the connection's
  // connection_pools no buffer.
  std::size_t retry_reserve = 0;
  duration token_lifetime = time::seconds(10);
  // Stateless resets: at most this many per reset_window.
  std::uint32_t resets_per_window = 16;
  duration reset_window = time::milliseconds(100);
};

struct endpoint_stats {
  std::uint64_t datagrams = 0, routed = 0, accepted = 0, version_negotiations = 0, retries = 0,
                stateless_resets = 0;
  std::uint64_t dropped = 0, // unparsable, or a long header for no connection
      refused = 0,           // no slot or no memory for a validated client's handshake, or no
                             // client is taken (take_clients): answered with CONNECTION_REFUSED
      short_initials = 0,    // Initials under 1200 bytes, or first DCIDs under 8 bytes
      invalid_tokens = 0,    // a Retry token that failed its check or expired
      resets_limited = 0,    // stateless resets not sent (rate, or packet too small)
      evicted = 0,           // unproven() ones that gave their slot to another client
      put_off = 0,           // validated clients not answered, since those handshakes are younger
                             // than endpoint::unproven_for, or the answer told one of them that it
                             // gave way, which was not enough: they send their Initial again
      retired = 0,        // closing or draining connections moved to a record (closed_connection)
      closed_replies = 0; // datagrams a record answered with its CONNECTION_CLOSE
};

// The bytes a record keeps of a closing connection's CONNECTION_CLOSE datagram: one
// packet per level with keys (at most three), each a header, the frame with a reason of up
// to the connection's 64 bytes, and the tag.
inline constexpr std::size_t closed_datagram_capacity = 512;

// What the endpoint keeps of a connection in the closing or draining state once its slot
// went to a new client (RFC 9000 10.2.1, 10.2.2): the connection IDs that name it, its
// peer, the end of the period, and in the closing state the datagram that answers what
// arrives, sent again unchanged (10.2.1 allows the same packet) at most once per doubling
// of the datagrams received, only to the peer's address, and never past three times the
// bytes received (the keys are gone, so what arrives cannot be authenticated). A draining
// record sends nothing. The caller's storage, which stays where it is; the endpoint makes
// each anew and writes every field.
struct closed_connection : time::timer_node { // in the endpoint's queue, by `until`
  std::array<connection_id, max_local_cids + 1> cids{};
  std::uint8_t cid_count = 0;
  path_address peer{};
  instant until{};        // the closing or draining period's end; free from then on
  std::uint16_t size = 0; // bytes of `datagram`; 0 when draining
  std::uint32_t arrived = 0, answered = 0; // datagrams received, the next to answer
  std::uint64_t received = 0, sent = 0;    // bytes received from the peer, bytes sent
  std::array<std::byte, closed_datagram_capacity> datagram{};
};

class endpoint final : detail::seat_owner {
public:
  // How long a handshake keeps its slot from a client that has proven its address. An honest
  // client proves its own with its second datagram, a round trip after the first; before that
  // it looks like a forged one, and may think that it is connected already. Shorter than the
  // second after which a client sends its Initial again (RFC 9002 6.2.2).
  static constexpr duration unproven_for = time::milliseconds(500);

  // `slots`: the connections, one at least, which exist by now and are only this endpoint's
  // from here on. They may end before it or after it.
  // `closed`: storage for the records of closing and draining connections. Empty, such a
  // connection holds its slot until its period ends, and a client that finds no slot free
  // is refused. They are this endpoint's alone until it ends: another one that takes over its
  // connections needs records of its own.
  endpoint(const endpoint_config& cfg, std::span<connection* const> slots,
           std::span<closed_connection> closed = {}) noexcept;
  endpoint(const endpoint&) = delete;
  endpoint& operator=(const endpoint&) = delete;
  ~endpoint();

  struct outcome {
    connection* conn = nullptr; // the connection the datagram went to (or was started)
    std::size_t reply = 0;      // bytes in `reply` to send, back to the sender or to `evicted`
    bool accepted = false;      // conn is new
    // Set (host_len is not 0) when the reply is for another client, whose handshake ended so
    // that this one has a slot: it may think that it is connected. When several had to end
    // (tls_factory::make_room), it is for the last of them.
    path_address evicted{};
  };
  // Handles one datagram from `from`. A reply (Version Negotiation, Retry, stateless
  // reset, or the CONNECTION_CLOSE with CONNECTION_REFUSED of a client refused when no
  // slot is free or the TLS factory refuses) is written into `reply` (at least 1200 bytes;
  // a smaller span gets none). A short-header datagram no connection ID routes is first
  // offered to the connection whose peer has its address, which takes it as a stateless
  // reset when its last 16 bytes are a token that peer gave (10.3.1).
  outcome receive(std::span<std::byte> datagram, const path_address& from, instant now,
                  std::span<std::byte> reply) noexcept;

  // Tells the endpoint the largest UDP payload its receive buffers hold whole (`octets`):
  // connections accepted after advertise it as max_udp_payload_size (RFC 9000 18.2) when it
  // is under the configured config::max_udp_payload_size or none is configured, at most
  // 65527 and never below config::max_datagram_size. quic::driver::serve calls it with its
  // datagram pool's buffer size, so a server run by a driver advertises what it receives.
  void limit_receive(std::size_t octets) noexcept;

  [[nodiscard]] const endpoint_stats& statistics() const noexcept { return stats_; }
  [[nodiscard]] std::span<connection* const> slots() const noexcept { return slots_; }
  // The place of `which`, one of an endpoint's connections, among its slots.
  [[nodiscard]] static std::size_t slot_of(const connection& which) noexcept {
    return which.seat_.number;
  }
  // For quic::driver only, which writes seat::sending there.
  [[nodiscard]] static detail::seat& seat_of(connection& which) noexcept { return which.seat_; }
  // How many connections there are: neither idle nor closed, so with those whose handshake
  // goes on and those in their closing period.
  [[nodiscard]] std::size_t in_use() const noexcept {
    return count(place::unvalidated) + count(place::open) + count(place::closing);
  }
  // Those of them that have not ended: their handshake goes on, or they are established. What the
  // others still owe their clients is a CONNECTION_CLOSE, which goes in their next turn.
  [[nodiscard]] std::size_t live() const noexcept { return live_; }
  // Whether new clients are taken (they are at first). When not, each is refused
  // (CONNECTION_REFUSED) without a slot: for a server that ends.
  void take_clients(bool on) noexcept { takes_clients_ = on; }
  // Those that end by themselves soon, in their closing or draining period, but for unproven().
  [[nodiscard]] std::size_t closing() const noexcept { return count(place::closing); }
  // Those whose client has not proven its address: handshakes, honest ones for a round trip and
  // forged ones, and what was closed before the proof, until its period ends or its slot is
  // needed.
  [[nodiscard]] std::size_t unproven() const noexcept { return count(place::unvalidated); }
  [[nodiscard]] std::size_t free_slots() const noexcept { return count(place::free); }

  // For a server that has memory for whoever comes: slots that come and go while it serves.
  // Each may be called from tls_factory::make, whose own connection is among the free ones.
  //
  // The slots from now on: the same connections at the same places, and null where there is
  // none (yet, or any more).
  void use_slots(std::span<connection* const> slots) noexcept { slots_ = slots; }
  // The connection at slots()[at], new there and idle, is the endpoint's from here on.
  void add_slot(std::size_t at) noexcept;
  // The connection that has been free for the longest, which is not the endpoint's any more: the
  // caller puts null at its place (slot_of, which it still knows) and may end it. Null when none
  // is.
  connection* take_slot() noexcept;
  // Ends one of the unproven(), for who needs its place outside this endpoint (stats: evicted):
  // one that is closed already, else the oldest handshake. `farewell`: 1200 bytes or more.
  gave_way drop_unproven(instant now, std::span<std::byte> farewell) noexcept;
  // For tls_factory::make_room: ends `least` of the unproven(), or nobody, and returns the last.
  // 0: the limit is not reached and it is memory that is missing, of which one handshake that
  // ends has enough. One without a `conn`: they are too young (unproven_for). Nullopt: there are
  // fewer, so that no number of them helps.
  std::optional<gave_way> make_room(std::size_t least, instant now,
                                    std::span<std::byte> farewell) noexcept;
  // Closes one of its connections in the words of a server that takes no new one
  // (CONNECTION_REFUSED), as if this end had never had it.
  static void refuse(connection& conn) noexcept;
  // endpoint_config::require_retry from now on.
  void require_retry(bool on) noexcept { cfg_.require_retry = on; }

  // Whose turn it is, for a driver (quic::driver): a turn lets the application act, runs the
  // connection's timer and sends what it has. A connection is asked for by ready() or by its
  // timer; settle(), after its turn, sets that timer. All but ready_all() cost the same for
  // any number of connections, or its logarithm.
  // Has the connection a turn soon; one that is not this endpoint's, idle or closed has none.
  void ready(connection& which) noexcept;
  void ready_all() noexcept;
  // The same, and before all others: for the connection of a datagram that has just come.
  void ready_first(connection& which) noexcept;
  // Takes out the next; null without. The one of ready_first(), then by turns one whose timer
  // is due and one that is ready, in their order, while there are both: so each of them waits
  // for at most one of the other kind for each that is before it. `due_only` leaves the ready
  // ones where they are, but for one whose timer is due.
  [[nodiscard]] connection* next_turn(instant now, bool due_only = false) noexcept;
  void settle(connection& which) noexcept;
  // Whether any has a turn coming, those of after_round() too.
  [[nodiscard]] bool any_ready() const noexcept { return !ready_.empty() || only_gathering(); }
  // The connection waits for what the ready tasks write: it stands beside the line until they have
  // run once (round_over). Its own datagram or timer gives it a turn before that, ready() none.
  void after_round(connection& which) noexcept;
  void round_over() noexcept {
    while (!after_round_.empty())
      ready_.push_back(*after_round_.pop_front());
  }
  // Nobody is ready but those.
  [[nodiscard]] bool only_gathering() const noexcept {
    return ready_.empty() && !after_round_.empty();
  }
  // When the first timer that settle() set is due.
  [[nodiscard]] instant next_timeout() const noexcept { return timers_.next(); }

  // Whether the index, the lists and the timers say what the connections do. For tests: it
  // walks over everything. `settled`: also that each connection has its turn coming.
  [[nodiscard]] bool consistent(bool settled = false) const noexcept;

  // Retry tokens (exposed for tests): bound to the client's address, its original DCID and
  // our Retry SCID, valid for token_lifetime.
  [[nodiscard]] std::size_t make_token(const path_address& client, std::span<const std::byte> odcid,
                                       std::span<const std::byte> scid, instant now,
                                       std::span<std::byte> out) const noexcept;
  // On success, `odcid` receives the original DCID the token carries.
  [[nodiscard]] bool check_token(std::span<const std::byte> token, const path_address& client,
                                 std::span<const std::byte> scid, instant now,
                                 connection_id& odcid) const noexcept;

private:
  std::size_t stateless_reset(std::span<const std::byte> d, std::span<const std::byte> dcid,
                              instant now, std::span<std::byte> reply) noexcept;
  // The answer to a client Initial `h` the endpoint refuses (RFC 9000 5.2.2): an Initial
  // with CONNECTION_CLOSE (CONNECTION_REFUSED), written into `reply`; its size, 0 when it
  // does not fit.
  std::size_t refusal(const header& h, std::span<std::byte> reply) const noexcept;
  using place = detail::seat::place;
  using place_list = intrusive_list<detail::seat, detail::place_hook>;
  using ready_list = intrusive_list<detail::seat, detail::ready_hook>;

  // The connections' side (detail/seat.hpp).
  answer add_name(detail::seat& of, detail::name_kind kind,
                  std::span<const std::byte> name) noexcept override;
  void remove_name(detail::seat& of, detail::name_kind kind,
                   std::span<const std::byte> name) noexcept override;
  void state_changed(detail::seat& of) noexcept override;
  void wants_turn(detail::seat& of) noexcept override { ready(*of.of); }
  void leave(detail::seat& of) noexcept override;
  // Tells the factory that the connection's session has done its part, once for each (if it
  // wants to know); the connection forgets it.
  void end_session(detail::seat& of) noexcept;
  // Neither ready nor timed: it has nothing left to do.
  void no_turn(detail::seat& of) noexcept;
  // Whether a turn of this connection has a use.
  [[nodiscard]] bool may_turn(const detail::seat& of) const noexcept {
    return of.owner == this && of.in != place::free;
  }
  // Takes the ID out of the records that had it, whose periods are over: a client that comes
  // again and again with one ID would leave an equal entry of the index in each.
  void forget_records_of(std::uint32_t hashed, std::span<const std::byte> id) noexcept;

  [[nodiscard]] std::uint32_t hash(detail::name_kind kind,
                                   std::span<const std::byte> name) const noexcept;
  // What a number in the index stands for: a slot, or a record of a closed connection.
  static constexpr std::uint32_t record_bit = std::uint32_t{1} << 31;
  static std::uint32_t slot_number(std::uint32_t slot) noexcept { return slot + 1; }
  static std::uint32_t record_number(std::size_t record) noexcept {
    return record_bit | static_cast<std::uint32_t>(record);
  }
  // Who has the ID: a number of the index, or 0. A record whose period is over has none.
  [[nodiscard]] std::uint32_t whose(std::span<const std::byte> id, instant now) const noexcept;
  // The connection whose client lost its state and says so with this datagram (10.3.1), or null.
  [[nodiscard]] connection* reset_by(std::span<const std::byte> datagram,
                                     const path_address& from) const noexcept;
  // The place of `c`, which has the place `now`.
  static place place_for(const connection& c, place now) noexcept;
  [[nodiscard]] static bool is_live(const connection& c) noexcept;
  void set_live(detail::seat& of, bool live) noexcept;
  place_list& list(place p) noexcept { return places_[static_cast<std::size_t>(p) - 1]; }
  std::size_t& count(place p) noexcept { return counts_[static_cast<std::size_t>(p) - 1]; }
  [[nodiscard]] std::size_t count(place p) const noexcept {
    return counts_[static_cast<std::size_t>(p) - 1];
  }
  // A free slot, or one that is made free for this client; null when there is none.
  gave_way slot_for(bool address_validated, instant now, std::span<std::byte> farewell) noexcept;
  // drop_unproven() of a handshake that began at `latest` or before; with instant::min() only of
  // one that is closed already.
  gave_way end_unproven(instant latest, instant now, std::span<std::byte> farewell) noexcept;
  // The same for want of memory: those that closed have little, and one handshake as much as the
  // next, so it ends the closed ones and one handshake, if that is old enough. Returns the last.
  gave_way end_for_memory(instant now, std::span<std::byte> farewell) noexcept;
  // Whether end_unproven may end `c`, one of the unproven().
  [[nodiscard]] bool gives_way(const connection& c, instant latest) const noexcept;
  // The part of receive for a client's first Initial.
  outcome start(std::span<std::byte> d, const header& h, const path_address& from, instant now,
                std::span<std::byte> reply) noexcept;
  // The Retry that asks this client to prove its address, into `reply`; its size, 0 without.
  std::size_t retry(const header& h, const path_address& from, instant now,
                    std::span<std::byte> reply) noexcept;
  // no_memory: there is no session or no memory for a handshake. no: anything else is missing.
  enum class begun : std::uint8_t { yes, no_memory, no };
  // Begins a connection in `c`, whatever that was before. Unless it did, `c` is free.
  begun begin(connection& c, const accept_info& info, const path_address& from,
              instant now) noexcept;

  // What the record answers a datagram of `size` bytes from `from` with, into `reply`.
  std::size_t answer_closed(closed_connection& k, std::size_t size, const path_address& from,
                            std::span<std::byte> reply) noexcept;
  // Moves the connection that has been closing or draining for the longest into a free record
  // and returns it, idle; null when there is none or no record is free.
  connection* retire_closing(instant now) noexcept;

  endpoint_config cfg_;
  std::span<connection* const> slots_;
  std::span<closed_connection> closed_; // the records (see the constructor)
  random::key secret_;                  // the index's
  detail::id_table index_;
  // Every connection is on one of these: free ones (the last one freed is first, its memory
  // still in the cache), those with an address nobody proved (closed ones first, then the
  // handshakes, oldest first), other live ones, closing and draining (oldest first).
  std::array<place_list, 4> places_;
  std::array<std::size_t, 4> counts_{}; // connections on each
  std::size_t live_ = 0;                // those with seat::live
  ready_list ready_;
  ready_list after_round_; // a connection is in one of the two at most
  bool takes_clients_ = true;
  bool first_ = false;                     // the next ready one goes before a due one (ready_first)
  bool due_next_ = false;                  // the last turn was a ready one's: a due one is next
  time::timer_queue<detail::seat> timers_; // set by settle()
  time::timer_queue<closed_connection> record_ends_; // every record; what is over is free
  endpoint_stats stats_{};
  instant window_start_{};
  std::uint32_t window_resets_ = 0;
};

} // namespace vtr::quic
