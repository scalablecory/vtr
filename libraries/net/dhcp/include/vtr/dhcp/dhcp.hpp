// DHCPv4 client (RFC 2131, options RFC 2132), generic over a datagram socket bound to port
// 68 and a timer service. The host (interface) is reached through the `dhcp_host` concept:
// it applies and removes the lease and probes the offered address for conflicts (RFC 5227
// as required by RFC 2131 section 2.2).
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dhcp {

enum class message_type : std::uint8_t {
  discover = 1,
  offer = 2,
  request = 3,
  decline = 4,
  ack = 5,
  nak = 6,
  release = 7,
  inform = 8
};

// A classless static route (option 121, RFC 3442): `prefix_length` leading bits of
// `destination`, reached through `router` (any(): on the link).
struct static_route {
  io::ipv4_address destination{};
  std::uint8_t prefix_length = 0;
  io::ipv4_address router{};
  friend bool operator==(const static_route&, const static_route&) = default;
};
// Routes kept from one option 121, the most specific; the others are dropped and counted
// (`message::routes_dropped`, `lease_info::routes_dropped`). The default route (prefix 0)
// is kept apart, as the lease's router, and does not count.
inline constexpr std::size_t max_static_routes = 4;

struct lease_info {
  io::ipv4_address address{};
  std::uint8_t prefix_length = 0;
  // Option 121's default route if it has one, else option 3's first router (RFC 3442: a
  // client that receives option 121 ignores option 3).
  io::ipv4_address router{};
  io::ipv4_address dns{};
  io::ipv4_address server{};
  std::uint16_t mtu = 0; // option 26, interface MTU; 0: not given
  std::uint8_t route_count = 0;
  std::uint16_t routes_dropped = 0; // option 121 routes past max_static_routes
  std::array<static_route, max_static_routes> routes{};
  time::duration lease_time{};
  time::duration t1{}, t2{};
  time::instant obtained{};
};

// --- codec ----------------------------------------------------------------------------------
inline constexpr std::size_t fixed_size = 236;
inline constexpr std::uint32_t magic_cookie = 0x63825363;
inline constexpr std::uint16_t server_port = 67, client_port = 68;
// The least time between two unanswered renewals (RFC 2131 4.4.5), and the least T1 taken
// from a server for a lease twice as long or longer.
inline constexpr time::duration least_renewal_wait = time::seconds(60);

struct message {
  std::uint8_t op = 0;
  std::uint32_t xid = 0;
  std::uint16_t flags = 0;
  io::ipv4_address ciaddr{}, yiaddr{}, siaddr{};
  io::mac_address chaddr{};
  std::optional<message_type> type;
  std::optional<io::ipv4_address> server_id, subnet_mask, router, dns, requested;
  std::optional<std::uint32_t> lease_seconds, t1_seconds, t2_seconds;
  std::optional<std::uint16_t> mtu; // option 26, at least 68 (RFC 2132 5.1)
  // Option 121 (RFC 3442), if present and well formed: its routes but the default, up to
  // max_static_routes, the most specific kept (the others counted in routes_dropped), and
  // the default route's router.
  bool has_static_routes = false;
  std::uint8_t route_count = 0;
  std::uint16_t routes_dropped = 0; // an option 121 over 255 bytes (RFC 3396) holds more
  std::array<static_route, max_static_routes> routes{};
  std::optional<io::ipv4_address> default_route;
};

inline std::uint8_t prefix_from_mask(io::ipv4_address m) noexcept {
  std::uint8_t n = 0;
  for (std::uint32_t v = m.value; v & 0x80000000u; v <<= 1)
    ++n;
  return n;
}

inline constexpr std::size_t sname_offset = 44, sname_size = 64;
inline constexpr std::size_t file_offset = 108, file_size = 128;

// Parses a BOOTREPLY. Option overload (52, RFC 2132 9.3) is honored: options continue in
// the `file` field (1), the `sname` field (2) or both (3), read in that order (RFC 2131
// 4.1). An option given in several instances, in one area or across them, is the
// concatenation of their values (RFC 3396). Defined, with the option readers it uses, in
// detail/dhcp_impl.hpp.
inline std::optional<message> parse(std::span<const std::byte> d) noexcept;

// The fields of a client message, for `build`.
struct request_fields {
  message_type type = message_type::discover;
  std::uint32_t xid = 0;
  io::mac_address mac{};
  io::ipv4_address ciaddr{};
  std::optional<io::ipv4_address> requested, server_id;
  const char* hostname = nullptr;
  // The BROADCAST flag (RFC 2131 4.1). The client leaves it clear (the stack accepts
  // unicast before it has an address) unless its host asks for it (`broadcast_host`).
  bool broadcast = false;
  std::uint16_t secs = 0;
};

// The longest message `build` writes: the fixed fields, the cookie, options 53, 61, 50,
// 54, 55 (8 codes), 57, 12 (a hostname cut to 63 octets) and the end option.
inline constexpr std::size_t max_request_size =
    fixed_size + 4 + (2 + 1) + (2 + 7) + (2 + 4) + (2 + 4) + (2 + 8) + (2 + 2) + (2 + 63) + 1;
static_assert(max_request_size >= 300); // the BOOTP minimum build pads to

// Builds a client message into `out`; returns its size. Returns 0 and writes nothing when
// `out` is shorter than max_request_size, whatever the fields.
inline std::size_t build(std::span<std::byte> out, const request_fields& f) noexcept;

// --- client ----------------------------------------------------------------------------------
template <class H>
concept dhcp_host = requires(H& h, const lease_info& l, io::ipv4_address a) {
  h.bind(l);
  h.unbind();
  h.probe(a);                             // one ARP probe of a series (RFC 5227 2.1.1)
  { h.conflict() } -> std::same_as<bool>; // anyone claimed `a` since the series began
  h.probe_done();                         // ends the series
};

// A host that may hold an address the stack accepts unicast for in place of the one it is
// offered (an IPv4 link-local address, decision 0112) declares `bool broadcast_replies()`:
// while it returns true the client sets the BROADCAST flag (RFC 2131 4.1) in what it
// sends, so the server's replies reach it. A host without it costs nothing.
template <class H>
concept broadcast_host = requires(H& h) {
  { h.broadcast_replies() } -> std::same_as<bool>;
};

// A socket that can name its source (`send_from`, as the native stack's). With one, each
// message with ciaddr 0 (DISCOVER, SELECTING's and INIT-REBOOT's REQUEST, DECLINE) leaves
// from 0.0.0.0 (RFC 2131 4.1), whatever address the interface holds: a link-local one, or
// the lease INIT-REBOOT confirms after the link returns. A server's host may drop one from
// a source it has no route to. A socket without it sends each message from its own address.
// The two sends are one type, so the client awaits either from one place.
template <class Socket>
concept unspecified_source = requires(Socket& socket, vtr::lease buffer, io::ipv4_endpoint to) {
  {
    socket.send_from(std::move(buffer), io::ipv4_address{}, to)
  } -> std::same_as<decltype(socket.send_to(std::move(buffer), to))>;
};

// What survives a restart: enough for INIT-REBOOT (RFC 2131 3.2), which asks the server to
// confirm the address. Lease times are not kept (the clock restarts).
struct stored_lease {
  io::ipv4_address address{};
  io::ipv4_address server{};
};

// Lease storage a composition may supply (the TAP build keeps it in a file). Without one
// (`no_lease_store`, the default) the client always starts in INIT and the code for loading
// and saving is not instantiated.
template <class S>
concept lease_store = requires(S& s, const stored_lease& l) {
  { s.load() } -> std::same_as<std::optional<stored_lease>>;
  s.save(l);
  s.clear();
};

struct no_lease_store {
  std::optional<stored_lease> load() noexcept { return std::nullopt; }
  void save(const stored_lease&) noexcept {}
  void clear() noexcept {}
};

struct config {
  // Keys the client's generator for transaction IDs (RFC 2131 4.1: "random") and
  // retransmission jitter. From the platform entropy source; no default, so a composition
  // that forgets it does not compile.
  random::key seed;
  const char* hostname = nullptr;
  // A random wait of up to this long before the first DISCOVER, so machines booted
  // together do not all ask at once (RFC 2131 4.4.1 asks for 1 to 10 s). Zero by default
  // for the boot-to-ready target; a deployment that boots many machines together sets it.
  time::duration initial_delay_max = time::duration::zero();
  time::duration initial_retransmit = time::seconds(4); // RFC 2131 4.1
  time::duration max_retransmit = time::seconds(64);
  unsigned request_attempts = 4;
  // Address conflict detection before using an offered address (RFC 5227 2.1.1 and its
  // constants): a random wait up to `probe_wait`, `probe_num` probes `probe_min` to
  // `probe_max` apart, then `announce_wait` for late answers.
  time::duration probe_wait = time::seconds(1);
  unsigned probe_num = 3;
  time::duration probe_min = time::seconds(1);
  time::duration probe_max = time::seconds(2);
  time::duration announce_wait = time::seconds(2);
  time::duration decline_wait = time::seconds(10); // RFC 2131 3.1.5
  // After `max_conflicts` conflicts, at most one attempt per `rate_limit_interval`
  // (RFC 5227 MAX_CONFLICTS, RATE_LIMIT_INTERVAL).
  unsigned max_conflicts = 10;
  time::duration rate_limit_interval = time::seconds(60);
  // Send DHCPRELEASE when stopped while holding a lease (RFC 2131 4.4.6), after the check of
  // an address that is not in use yet (client::run). When it cannot be sent, the lease stays
  // in the store.
  bool release_on_stop = true;
  // How long the address stays configured after the RELEASE is sent, so resolving the
  // server's link address (which needs our address) can finish.
  time::duration release_linger = time::milliseconds(100);
};

enum class state : std::uint8_t {
  init,
  selecting,
  requesting,
  probing,
  bound,
  renewing,
  rebinding,
  rebooting // INIT-REBOOT/REBOOTING: confirming a known address (RFC 2131 3.2)
};

// A host that follows the exchange declares
// `void state_changed(state from, state to, io::ipv4_address address) noexcept`: the client
// calls it at each change of its state (client::current()), after the change's own effect on
// the host (bind or unbind first), with the address the new state is about: the offered one
// while requesting, the lease's otherwise (unspecified in init, and while selecting before
// any lease). A log turns the changes into one operation per exchange (discover to bound,
// renew to bound, confirm to bound). A host without it costs nothing.
template <class H>
concept state_host = requires(H& h, io::ipv4_address a) { h.state_changed(state{}, state{}, a); };

// What the client waits on (decision 0244 amendment A4): a server's answer to the message
// it sent, until the retransmission is due (`offer` while selecting, `answer` to a REQUEST),
// or the conflict check's timer (RFC 5227 2.1: the next probe, or the announce wait's end).
struct wait {
  // What it waits on (above).
  enum class on : std::uint8_t { offer, answer, check_timer };
  on what = on::offer;
  time::instant until{}; // the deadline of the timer armed, on the client's Timers
};
// A host that shows what the client waits on declares `void waiting(const wait&) noexcept`
// and `void waited() noexcept`: `waiting` once a wait starts (each retransmission and each
// probe is a wait of its own), `waited` at each state change, which ends any wait (the host
// ignores one with none open). A host without them costs nothing.
template <class H>
concept wait_host = requires(H& h, const wait& w) {
  h.waiting(w);
  h.waited();
};

struct client_stats {
  std::uint64_t discovers = 0, requests = 0, offers = 0, acks = 0, naks = 0, declines = 0,
                renewals = 0, rebinds = 0, expirations = 0, ignored = 0, reboots = 0, releases = 0,
                link_changes = 0, addresses_lost = 0;
  std::uint64_t receive_no_buffer = 0; // a receive found the pool empty
  std::uint64_t receive_errors = 0;    // a receive failed (not by timeout or stop)
  std::uint64_t send_no_buffer = 0;    // a send found the pool empty
  std::uint64_t send_short_buffer = 0; // a pool buffer was shorter than max_request_size
  std::uint64_t send_errors = 0;       // the socket did not send a message
  // ACKs for this client that gave it no lease: no address a host may have, no server, a
  // lease time of 0, or another address than the one it asked to keep.
  std::uint64_t unusable_acks = 0;
};

// `Frames`: where the client's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the client.
//
// The member functions' bodies are in detail/dhcp_impl.hpp, included at the end.
template <io::datagram_socket Socket, io::timer_service Timers, dhcp_host Host,
          lease_store Store = no_lease_store, class Frames = vtr::alloc::default_pool>
class client {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  client(Socket& s, Timers& t, Host& h, io::mac_address mac, buffer_pool& pool, const config& c,
         Store store = {}, Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), host_(&h), mac_(mac), pool_(&pool), cfg_(c), rng_(c.seed),
        store_(std::move(store)), frames_(frames) {}

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const lease_info& lease() const noexcept { return lease_; }
  [[nodiscard]] const client_stats& stats() const noexcept { return stats_; }

  // The composition reports link state (carrier). Losing the link keeps the lease; getting
  // it back confirms the lease with INIT-REBOOT (RFC 2131 3.2: the client may have moved
  // to another network) or, without one, restarts discovery at once.
  void link_changed(bool up) noexcept;

  // The interface lost its address to another host (RFC 5227 2.4): the lease is dropped and
  // discovery starts again. The stack calls this through its address-lost hook.
  void address_lost() noexcept;

  // Forgets the address, stored copy included, and asks for any, as a new machine would: for
  // a machine that was carried to another network, whose server may say nothing to its old
  // address (link_changed then keeps it until the lease ends). Nothing is released: the
  // server that gave the address may be out of reach. The host's unbind comes from run(), so
  // without a running run() this does nothing.
  void start_over() noexcept;

  // The interface has another hardware address (an adapter was replaced). That is another
  // client to a server (RFC 2131 2: chaddr, option 61), so the lease, the old identity's, is
  // given up before this returns, stored copy included, and discovery starts at once. Not
  // INIT-REBOOT: a server without a record of the client stays silent (4.3.2). Nor is the old
  // address asked for: it is allocated until the old lease ends (4.3.1).
  void set_mac(io::mac_address mac) noexcept;

  // Runs the client until `stop` is canceled; then releases the lease (if configured) and
  // unconfigures the interface. A stop between a REQUEST and its answer first waits for the answer,
  // up to `initial_retransmit` from when the REQUEST was sent: an ACK would leave the address given
  // to a client that never learnt of it. A stop while a new address is checked for conflicts, or
  // that such a wait gave one, lets the check end first, 7 s at most with the default times: only
  // then may the address send its own RELEASE (RFC 5227 2.1), and without one the server would hold
  // it for the whole lease. With release_on_stop false, run() ends at once. What the constructor
  // was given stays alive until run() has ended.
  //
  // Throws: `out_of_space` (`no_space`) when the frame allocator refuses a frame, and what
  // the socket throws. The interface is unconfigured first; nothing is released.
  vtr::task<void> run(io::cancel_token stop);

private:
  void bind() noexcept {
    host_->bind(lease_);
    bound_ = true;
    refusals_ = 0;
    store_.save({lease_.address, lease_.server});
  }
  void unbind() noexcept {
    if (bound_)
      host_->unbind();
    bound_ = false;
  }
  void lose_lease() noexcept {
    unbind();
    store_.clear();
    lease_ = {};
    answer_until_ = {};
    set_state(state::init);
  }
  // Enters `s`, telling a state_host of a change (the header comment), with `address`: the
  // offered address while requesting, the lease's (or the one to ask for) otherwise.
  void set_state(state s, io::ipv4_address address) noexcept {
    const state from = state_;
    state_ = s;
    if constexpr (wait_host<Host>)
      if (from != s)
        host_->waited();
    if constexpr (state_host<Host>)
      if (from != s)
        host_->state_changed(from, s, address);
  }
  void set_state(state s) noexcept { set_state(s, lease_.address); }

  std::uint32_t next_xid() noexcept { return rng_.next32(); }
  time::duration backoff(unsigned attempt) noexcept;

  vtr::task<bool> send(const request_fields& f, io::ipv4_endpoint to);

  // Receives a reply matching xid, until `until`. nullopt on timeout or stop. A failure (no
  // buffer, a socket error) is not a timeout: the client waits out the attempt's time, so
  // its retransmissions keep their backoff instead of spinning on the failure.
  vtr::task<std::optional<message>> receive(std::uint32_t xid, time::instant until,
                                            io::cancel_token stop);

  // Every wait, a failure's included: until `until` or `stop` (io::pause_until).
  auto wait_out(time::instant until, io::cancel_token stop) noexcept {
    return io::pause_until(*timers_, until, stop);
  }

  bool take_lease(const message& m) noexcept;
  // Takes an ACK's lease, only for the address `wanted` unless that is any(), and counts the
  // ACK as taken or unusable.
  bool take_ack(const message& m, io::ipv4_address wanted = {}) noexcept;

  // Whether a stop has still to release an address that is not bound: one being checked, or
  // one that a server may be giving in its answer to the last REQUEST.
  [[nodiscard]] bool owes_release() const noexcept {
    return cfg_.release_on_stop &&
           (state_ == state::probing || (!bound_ && timers_->now() < answer_until_));
  }
  // A REQUEST was sent (or not, when `sent` is false).
  void expect_answer(bool sent, std::uint32_t xid) noexcept {
    if (!sent)
      return;
    answer_xid_ = xid;
    answer_until_ = request_sent_ + cfg_.initial_retransmit;
  }

  // The one frame block the state coroutines below take turns in (decision 0040).
  using state_frames = vtr::alloc::single_instance_over<Frames>;

  // The task of the state the client is in, not started. `stopping`: run() was stopped, and
  // owes a release.
  vtr::task<void> next_state(state_frames& frames, bool stopping, io::cancel_token stop);
  // However run() ends, by an exception too: the interface has no address of this client's.
  void end_run() noexcept;
  struct run_end { // calls it, in run()'s scope
    client* self;
    ~run_end() { self->end_run(); }
  };

  // INIT -> SELECTING -> REQUESTING; ends in PROBING (ACK) or back in INIT.
  vtr::task<void> do_init(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Probes the acknowledged address (RFC 5227 2.1.1); declines it on conflict. In another
  // state, after a stop, it first receives the answer to the last REQUEST: a refusal, or
  // silence until answer_until_, leaves nothing to probe or to release.
  vtr::task<void> do_probe(std::allocator_arg_t, state_frames&, io::cancel_token stop);
  time::duration random_between(time::duration lo, time::duration hi) noexcept;

  // INIT-REBOOT and REBOOTING (RFC 2131 3.2, 4.3.2): REQUEST the known address with no
  // server identifier and no ciaddr. ACK confirms it, NAK sends us to INIT. With no answer,
  // a lease that is still running (link return) is kept (3.2 allows it); one loaded from
  // storage, whose times are unknown, is not used, and DISCOVER asks for it.
  vtr::task<void> do_reboot(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // BOUND -> RENEWING -> REBINDING; returns in BOUND (renewed) or INIT (lost).
  vtr::task<void> do_bound(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  request_fields make_fields(message_type t, std::uint32_t xid) const noexcept {
    request_fields f{};
    f.type = t;
    f.xid = xid;
    f.mac = mac_;
    if constexpr (broadcast_host<Host>)
      f.broadcast = host_->broadcast_replies();
    return f;
  }

  std::uint16_t secs_since(time::instant start) const noexcept {
    const auto s = (timers_->now() - start).ns / 1'000'000'000;
    return static_cast<std::uint16_t>(s > 65535 ? 65535 : s);
  }

  Socket* sock_;
  Timers* timers_;
  Host* host_;
  io::mac_address mac_;
  buffer_pool* pool_;
  config cfg_;
  random::generator rng_;
  [[no_unique_address]] Store store_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  io::cancel_source* wake_ = nullptr; // the running phase's source, canceled on link return
  bool drop_lease_ = false; // for run(), once the phase has ended (address_lost, start_over)
  unsigned conflicts_ = 0;  // address conflicts so far (RFC 5227 MAX_CONFLICTS)
  unsigned refusals_ = 0;   // DHCPNAKs since an address was last bound
  // do_init's earliest start: the initial delay, or the wait after a conflict or a refusal.
  time::instant restart_at_{};
  bool running_ = false, bound_ = false, link_returned_ = false;
  state state_ = state::init;
  // The lease. Before one is taken, only the address of an earlier one: what to ask for.
  lease_info lease_{};
  time::instant request_sent_{};
  // The last REQUEST for a new or a known address: until when a stop waits for its answer
  // while none is bound (past or 0: it is not waited for), and its transaction.
  time::instant answer_until_{};
  std::uint32_t answer_xid_ = 0;
  client_stats stats_{};
};

} // namespace vtr::dhcp

#include <vtr/dhcp/detail/dhcp_impl.hpp> // IWYU pragma: export
