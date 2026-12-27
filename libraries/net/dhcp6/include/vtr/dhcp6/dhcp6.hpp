// DHCPv6 client (RFC 8415), generic over a datagram socket with IPv6 endpoints bound to
// port 546 and a timer service (decision 0043). Two modes, chosen by the router
// advertisements' flags (RFC 4861 4.2) that the host reports: Managed, a stateful client
// for one non-temporary address (IA_NA); Other only, an information-request client for
// DNS servers. Without either flag the client waits.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dhcp6 {

enum class message_type : std::uint8_t {
  solicit = 1,
  advertise = 2,
  request = 3,
  confirm = 4,
  renew = 5,
  rebind = 6,
  reply = 7,
  release = 8,
  decline = 9,
  reconfigure = 10,
  information_request = 11
};

// Option codes (RFC 8415 21, RFC 3646 for DNS).
namespace option {
inline constexpr std::uint16_t client_id = 1, server_id = 2, ia_na = 3, ia_addr = 5, oro = 6,
                               preference = 7, elapsed_time = 8, status_code = 13,
                               rapid_commit = 14, dns_servers = 23, information_refresh_time = 32,
                               sol_max_rt = 82, inf_max_rt = 83;
} // namespace option

enum class status : std::uint16_t {
  success = 0,
  unspec_fail = 1,
  no_addrs_avail = 2,
  no_binding = 3,
  not_on_link = 4,
  use_multicast = 5
};

inline constexpr std::uint16_t client_port = 546, server_port = 547;
// All_DHCP_Relay_Agents_and_Servers (RFC 8415 7.1).
inline constexpr io::ipv6_address all_servers =
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 1, 2);
inline constexpr std::uint32_t infinity = 0xffffffffu;

// A DUID (RFC 8415 11): at most 128 octets after its 2-octet type.
inline constexpr std::size_t max_duid = 130;
struct duid {
  std::array<std::byte, max_duid> bytes{};
  std::uint8_t size = 0;
  [[nodiscard]] std::span<const std::byte> view() const noexcept { return {bytes.data(), size}; }
  [[nodiscard]] bool empty() const noexcept { return size == 0; }
  friend bool operator==(const duid& a, const duid& b) noexcept {
    return a.size == b.size && std::memcmp(a.bytes.data(), b.bytes.data(), a.size) == 0;
  }
  // DUID-LL (11.4): type 3, hardware type 1 (Ethernet), the link-layer address. For a
  // device whose link-layer address is permanent (RFC 8415 11.4 allows it in place of
  // DUID-LLT, which needs a clock that survives restarts).
  static duid from_mac(const io::mac_address& m) noexcept {
    duid d;
    store_be16(d.bytes.data(), 3);
    store_be16(d.bytes.data() + 2, 1);
    std::memcpy(d.bytes.data() + 4, m.bytes.data(), 6);
    d.size = 10;
    return d;
  }
};

inline constexpr std::size_t max_dns_servers = 3; // more are dropped

// --- codec ----------------------------------------------------------------------------------
struct message {
  message_type type{};
  std::uint32_t xid = 0; // 24 bits
  duid client_id{}, server_id{};
  std::uint8_t preference = 0;
  std::optional<status> status_code; // the message's own (not an IA's)
  // The IA_NA with the client's IAID, if any (the first; later ones are ignored).
  bool has_ia = false;
  std::uint32_t t1 = 0, t2 = 0;
  std::optional<status> ia_status;
  // Its first address with a nonzero valid lifetime no shorter than the preferred one
  // (RFC 8415 21.6) and no status other than Success, passing over those no host may be given:
  // unspecified, loopback, IPv4-mapped, multicast and link-local.
  bool has_address = false;
  io::ipv6_address address{};
  std::uint32_t preferred = 0, valid = 0;
  // An address of the IA given a valid lifetime of 0: the server takes it back.
  bool address_withdrawn = false;
  io::ipv6_address withdrawn{};
  std::array<io::ipv6_address, max_dns_servers> dns{};
  std::uint8_t dns_count = 0;
  std::optional<std::uint32_t> refresh_time, sol_max_rt, inf_max_rt;
  bool rapid_commit = false;
};

// Parses a server message (Advertise, Reply, Reconfigure). The IA_NA kept is the first
// with `iaid`. nullopt if malformed: shorter than its header, an option cut short, a
// relay message, or a client message type. Defined, with the option walkers it uses, in
// detail/dhcp6_impl.hpp.
inline std::optional<message> parse(std::span<const std::byte> d, std::uint32_t iaid) noexcept;

// A client message. `server`: the Server Identifier, if one is sent. `ia`: an IA_NA with
// `iaid`, holding `address` unless it is unspecified (lifetimes 0: RFC 8415 18.2 lets the
// server choose them).
struct request_fields {
  message_type type{};
  std::uint32_t xid = 0;
  const duid* client = nullptr;
  const duid* server = nullptr;
  std::uint16_t elapsed_cs = 0; // centiseconds, saturated at 0xffff (21.9)
  bool ia = false;
  std::uint32_t iaid = 0;
  io::ipv6_address address{};
};

// The largest message build() writes.
inline constexpr std::size_t max_request_size =
    4 + 4 + max_duid + 4 + max_duid + 4 + 2 + 4 + 8 + 4 + 12 + 4 + 24;

// Builds a client message into `out` (at least max_request_size bytes); returns its size.
inline std::size_t build(std::span<std::byte> out, const request_fields& f) noexcept;

// --- client ----------------------------------------------------------------------------------
struct lease {
  io::ipv6_address address{};
  std::uint32_t preferred = 0, valid = 0, t1 = 0, t2 = 0; // seconds; `infinity`: forever
  time::instant obtained{};                               // when its Request was sent
  duid server{};
  static time::instant after(time::instant from, std::uint32_t secs) noexcept {
    return secs == infinity ? time::instant::max() : from + time::seconds(secs);
  }
  [[nodiscard]] time::instant preferred_until() const noexcept {
    return after(obtained, preferred);
  }
  [[nodiscard]] time::instant valid_until() const noexcept { return after(obtained, valid); }
};

struct other_config {
  std::array<io::ipv6_address, max_dns_servers> dns{};
  std::uint8_t dns_count = 0;
};

// What the client asks of the interface. bind() returns nothing: a host that did not take a
// new address (its table is full) says so by calling it a duplicate at once, before DAD can
// have ended. The client then gives the address back with a Release. A duplicate found later
// is DAD's, and is declined, which tells the server that another host uses the address.
template <class H>
concept dhcp6_host =
    requires(H& h, const lease& l, const io::ipv6_address& a, const other_config& o) {
      { h.managed() } -> std::same_as<bool>; // the last RA's M flag
      { h.other() } -> std::same_as<bool>;   // and its O flag
      h.bind(l);                             // adds the address (again on renewal: new lifetimes)
      h.unbind(l);                           // removes it
      { h.tentative(a) } -> std::same_as<bool>; // DAD has not finished with `a` yet
      { h.duplicate(a) } -> std::same_as<bool>; // `a` is in use, or the host has no place for it
      h.configure(o);                           // DNS servers, from either mode
    };

struct config {
  // Keys the generator for transaction IDs and retransmission jitter (RFC 8415 15). From
  // the platform entropy source; no default, so a composition that forgets it does not
  // compile.
  random::key seed;
  std::uint32_t iaid = 1; // the same across restarts (RFC 8415 12.1)
  // How long after binding the address DAD's verdict is first read (RFC 8415 18.2.10.1
  // needs DAD before use: one solicitation and RetransTimer, 1 s, by default); while the
  // host still has it tentative (a longer RetransTimer, more transmissions), it is read
  // again every `dad_poll`.
  time::duration dad_wait = time::seconds(2);
  time::duration dad_poll = time::milliseconds(250);
  // Transmissions at most `rate_limit` per `rate_window` (RFC 8415 14.1, a token bucket,
  // its suggested 20 in 20 s); more are not sent (counted in rate_limited).
  unsigned rate_limit = 20;
  time::duration rate_window = time::seconds(20);
  // After a Decline (DAD found the address in use) or a failed Request, the wait before
  // soliciting again (as DHCPv4's 10 s, RFC 2131 3.1.5).
  time::duration failure_wait = time::seconds(10);
  bool release_on_stop = true; // RFC 8415 18.2.7
  // How long at most a stopped run() sends the Release (or the Decline that it was busy with)
  // again and waits for the Reply. The default is over the longest that RFC 8415's four
  // transmissions take (18.5 s). A program that must end sooner sets it lower, and a server
  // that hears none of what was sent by then keeps the address until its valid lifetime ends;
  // under 0.9 s, one message goes out and none is repeated. At 0 none is sent.
  time::duration release_limit = time::seconds(20);
};

enum class state : std::uint8_t {
  idle,        // no Managed or Other flag
  information, // Information-request, then waiting out the refresh time
  soliciting,
  requesting,
  checking, // waiting for DAD's verdict on the leased address
  bound,
  renewing,
  rebinding,
  confirming, // the link returned (RFC 8415 18.2.12)
  returning   // giving an address back: the Release or Decline, until its Reply
};

// Each message type counts its exchanges, but `releases` the Releases sent, repeated ones too.
struct client_stats {
  std::uint64_t solicits = 0, advertises = 0, requests = 0, replies = 0, renews = 0, rebinds = 0,
                confirms = 0, releases = 0, declines = 0, information_requests = 0, expirations = 0,
                ignored = 0, no_binding = 0, withdrawn = 0, link_changes = 0;
  std::uint64_t receive_no_buffer = 0, receive_errors = 0;
  std::uint64_t rate_limited = 0;      // transmissions over config::rate_limit, not sent
  std::uint64_t send_no_buffer = 0;    // a send found the pool empty
  std::uint64_t send_short_buffer = 0; // a pool buffer was shorter than max_request_size
  std::uint64_t send_errors = 0;       // the socket did not send a message
  // Advertises (counted in `ignored` too) and Replies to a Request without an address that
  // the client can use.
  std::uint64_t no_addresses = 0;
  std::uint64_t address_refused = 0; // the host did not take a leased address (dhcp6_host)
};

// `Frames`: where the client's coroutine frames come from (decision 0040), the default
// pool by default.
//
// The member functions' bodies are in detail/dhcp6_impl.hpp, included at the end.
template <io::datagram_socket Socket, io::timer_service Timers, dhcp6_host Host,
          class Frames = vtr::alloc::default_pool>
class client {
  static_assert(vtr::frame_allocator_source<Frames>);
  static_assert(std::is_same_v<typename Socket::endpoint_type, io::ipv6_endpoint>);

public:
  client(Socket& s, Timers& t, Host& h, io::mac_address mac, buffer_pool& pool, const config& c,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), host_(&h), duid_(duid::from_mac(mac)), pool_(&pool), cfg_(c),
        rng_(c.seed), frames_(frames) {}

  [[nodiscard]] state current() const noexcept { return state_; }
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  // The lease while bound(); otherwise it may name an address that was only offered.
  [[nodiscard]] const lease& current_lease() const noexcept { return lease_; }
  [[nodiscard]] bool bound() const noexcept { return bound_; }
  [[nodiscard]] const other_config& configuration() const noexcept { return other_; }
  [[nodiscard]] const client_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const duid& client_duid() const noexcept { return duid_; }
  // For a client that was made before its machine had a hardware address, with the zero one: the
  // DUID is made of `mac` now. Later calls change nothing, for a DUID stays when the hardware does
  // not (RFC 8415 11). Before the first message that somebody hears.
  void first_mac(io::mac_address mac) noexcept {
    if (duid_ == duid::from_mac({}))
      duid_ = duid::from_mac(mac);
  }

  // The router advertisements' flags changed (net::report_router_flags): an idle or
  // information-only client looks at them again; a bound one keeps its lease, and one that
  // gives an address back goes on with that.
  void mode_changed() noexcept {
    if (running_ && !bound_ && !owed_ && wake_)
      wake_->request_cancel();
  }

  // The composition reports link state. On return a bound client confirms its address
  // (RFC 8415 18.2.12) and an information-only one asks again. One that was giving an address
  // back solicits instead: the server it was talking to may be on the link it left.
  void link_changed(bool up) noexcept;

  // Removes the address and asks for one, or for the name servers, as a new client would: for
  // a machine that was carried to another network, whose server may say nothing to its old
  // address (link_changed then keeps it until its lifetime ends). Nothing is released: the
  // server that gave the address may be out of reach. The host's unbind comes from run(), so
  // without a running run() this does nothing.
  void start_over() noexcept;

  // Runs the client until `stop` is canceled; then removes the address, and releases it (if
  // configured): the Release goes out up to four times, until the server's Reply. With a server
  // that answers, run() ends one round trip after the stop. Without one it ends 12 to 18.5 s
  // after, which config::release_limit shortens; a second stop does not. A stop between a
  // Request and its Reply first waits for the Reply, up to 1 s (REQ_TIMEOUT) from when the
  // Request was sent: else a server could have given an address that nobody releases. A Decline
  // that the stop interrupts is begun anew. With release_on_stop false, run() ends at once.
  //
  // Throws: `out_of_space` (`no_space`) when the frame allocator refuses a frame, and what
  // the socket throws. The address is removed first; nothing is released.
  vtr::task<void> run(io::cancel_token stop);

private:
  using state_frames = vtr::alloc::single_instance_over<Frames>;

  // Retransmission parameters (RFC 8415 15, the constants of 7.6).
  struct retrans {
    time::duration irt, mrt;
    unsigned mrc = 0;                         // transmissions; 0: no limit
    time::instant end = time::instant::max(); // MRD as an instant
    bool collect = false; // Solicit: gather Advertises for the first RT (18.2.1)
  };

  std::uint32_t next_xid() noexcept { return rng_.next32() & 0xffffffu; }
  // RT scaled by 1 + RAND, RAND uniform in [-0.1, 0.1]; in (0, 0.1] when `positive`
  // (the first Solicit's RT must exceed IRT, 18.2.1).
  time::duration jitter(time::duration rt, bool positive = false) noexcept {
    const std::int64_t r = rng_.between(std::int64_t{positive ? 1 : -100}, 100);
    return time::duration{rt.ns + rt.ns / 1000 * r};
  }
  time::duration random_below(time::duration d) noexcept {
    return time::microseconds(rng_.between(0, d.ns / 1000));
  }

  request_fields fields(message_type t, std::uint32_t xid) const noexcept {
    request_fields f;
    f.type = t;
    f.xid = xid;
    f.client = &duid_;
    f.iaid = cfg_.iaid;
    return f;
  }

  // RFC 8415 14.1's token bucket: `rate_limit` tokens, refilled over `rate_window`; a
  // transmission takes one. It starts full.
  bool take_token() noexcept;

  // Whether the socket sent it; each way it was not is counted.
  vtr::task<bool> send(const request_fields& f);

  // Takes the address off the interface, which RFC 8415 wants before the first Release (18.2.7)
  // or Decline (18.2.8). lease_ names it, and its server, until give_back() is done.
  void owe(message_type how) noexcept {
    if (bound_)
      host_->unbind(lease_);
    bound_ = false;
    owed_ = how;
  }

  // What one exchange waits for, and whether it came. A `message` is some 400 bytes, so an
  // exchange has one, in the frame of the state that reads it.
  struct exchange {
    message_type sent, want;
    std::uint32_t xid;
    message* out;            // gets the answer; null when only its arrival matters
    bool collecting = false; // a Solicit's first RT: the best Advertise, not the first
    bool answered = false;   // *out is an answer
  };

  // Receives for `x` until it is answered, `until` or `stop`. A failure waits out the time,
  // as dhcp::client does.
  vtr::task<void> receive(exchange& x, time::instant until, io::cancel_token stop);

  // One datagram: whether it ends the exchange. Kept out of receive, whose frame would hold
  // the parsed message.
  [[gnu::noinline]] bool hear(std::span<const std::byte> datagram, exchange& x) noexcept;

  // Every wait, a failure's included: until `until` or `stop` (io::pause_until).
  auto wait_out(time::instant until, io::cancel_token stop) noexcept {
    return io::pause_until(*timers_, until, stop);
  }

  // One exchange (RFC 8415 15): `f` sent and retransmitted per `r` until a message of type
  // `want` answers it, which goes into `out` (null: only whether one came). For a Solicit,
  // the best Advertise of the first RT, or else the first after it (18.2.1); an Advertise
  // without an address is ignored (16.3). False without an answer. Each state below awaits
  // it from one place, or Clang would put a copy of its frame in the state's for each.
  vtr::task<bool> transact(request_fields f, message_type want, retrans r, message* out,
                           io::cancel_token stop);

  void unbind() noexcept {
    if (bound_)
      host_->unbind(lease_);
    bound_ = false;
    owed_.reset();
    lease_ = {};
  }

  // Takes the Reply's address, which it must have, as the lease (T1 and T2 0: 0.5 and 0.8
  // of the preferred lifetime, RFC 8415 21.4's recommendation).
  // One copy: Clang would inline it into both callers, 600 bytes more in an image.
  [[gnu::noinline]] void take_lease(const message& m, time::instant sent) noexcept;
  void take_other(const message& m) noexcept;

  // The task of the state the client is in, not started. `stopping`: run() was stopped, and a
  // Request is open.
  vtr::task<void> next_state(state_frames& frames, bool stopping, io::cancel_token stop);
  // However run() ends, by an exception too: the interface has no address of this client's.
  void end_run() noexcept;
  struct run_end { // calls it, in run()'s scope
    client* self;
    ~run_end() { self->end_run(); }
  };

  // After a stop: the Reply to the last Request. An address that it gave, and that the host
  // does not have, is then in lease_, and a Release owed; the host is not given it.
  vtr::task<void> late_reply(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // The Release or Decline that is owed for lease_'s address, until its Reply; then, unless
  // run() was stopped, the failure wait. After a stop release_limit bounds it.
  vtr::task<void> give_back(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Neither flag: until the flags change.
  vtr::task<void> do_idle(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Solicit: the chosen server and its address go into lease_, for do_request.
  vtr::task<void> do_acquire(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Request (18.2.2: REQ_TIMEOUT 1 s, REQ_MAX_RT 30 s, REQ_MAX_RC 10) for the address in
  // lease_ from the server in it: the one an Advertise offered, or, while bound, the one
  // whose binding the server lost (NoBinding). Gives the Reply's address to the host. A
  // failure is waited out, then the client solicits, or goes on with what is bound.
  vtr::task<void> do_request(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Waits for DAD's verdict on a new address (18.2.10.1); a Decline is owed if it is in use.
  vtr::task<void> do_check(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Renew at T1, Rebind at T2, the address removed at the end of its valid lifetime.
  vtr::task<void> do_bound(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // What a Reply to a Renew or Rebind makes of the lease: renewed, to be requested again
  // (NoBinding to a Renew), or gone.
  void take_refresh(const message& m, bool renew, time::instant sent) noexcept;

  // The link came back (18.2.12): Confirm (CNF_MAX_DELAY 1 s, CNF_TIMEOUT 1 s, CNF_MAX_RT
  // 4 s, CNF_MAX_RD 10 s). NotOnLink removes the address; no answer keeps it (18.2.3).
  vtr::task<void> do_confirm(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  // Information-request (18.2.6: INF_MAX_DELAY 1 s, INF_TIMEOUT 1 s, INF_MAX_RT), then the
  // refresh time (21.23: 86400 s by default, at least 600 s).
  vtr::task<void> do_information(std::allocator_arg_t, state_frames&, io::cancel_token stop);

  Socket* sock_;
  Timers* timers_;
  Host* host_;
  duid duid_;
  buffer_pool* pool_;
  config cfg_;
  random::generator rng_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  io::cancel_source* wake_ = nullptr;
  time::duration sol_max_rt_ = time::seconds(3600), inf_max_rt_ = time::seconds(3600);
  bool running_ = false, link_returned_ = false;
  bool drop_lease_ = false; // for run(), once the phase has ended (start_over)
  bool bound_ = false;      // the host has lease_'s address
  bool checked_ = false;    // and DAD's verdict on it was good; read only while bound_
  bool bucket_started_ = false;
  // A Release or a Decline: lease_ is its server's to take back, and not bound (owe).
  std::optional<message_type> owed_;
  std::int64_t bucket_ns_ = 0; // the token bucket's content (take_token)
  time::instant bucket_at_{};
  state state_ = state::idle;
  // The last Request: its transaction, and until when a stop waits for its Reply (past or 0:
  // none is open).
  std::uint32_t request_xid_ = 0;
  time::instant reply_until_{};
  lease lease_{}; // while requesting unbound, only the offered address and its server
  other_config other_{};
  client_stats stats_{};
};

} // namespace vtr::dhcp6

#include <vtr/dhcp6/detail/dhcp6_impl.hpp> // IWYU pragma: export
