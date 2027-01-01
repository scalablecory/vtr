// The SNTP server (RFC 4330, RFC 5905 7): answers client requests with rate limiting and
// kiss-o'-death. `responder` is the sans-I/O core (the rate table and the replies);
// `server` runs it on any io::datagram_socket bound to port 123, with any
// io::timer_service and a clock that also reports its own status.
#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ntp {

// What the server's clock says of itself, for its replies (RFC 5905 7.3).
struct server_status {
  bool synchronized = false; // false: replies say leap 3, stratum 16
  std::uint8_t stratum = 1;
  std::int8_t precision = -20; // log2 seconds: about a microsecond
  duration root_delay{}, root_dispersion{};
  std::uint32_t reference_id = 0;
  instant reference{}; // when the clock was last set or corrected (0: never)
};

template <class C>
concept server_clock = tai_clock<C> && requires(C& c) {
  { c.status() } -> std::convertible_to<server_status>;
};

struct server_config {
  // Keys the hash of client addresses into the rate table, so clients cannot aim
  // collisions at each other. From the platform entropy source; no default.
  random::key seed;
  // Each client: on average one reply per `min_interval`, bursts of `burst` (RFC 5905 9.2's
  // rate management; RFC 8633 3.4 asks servers to limit and kiss).
  time::duration min_interval = time::seconds(2);
  unsigned burst = 8;
  // Over its limit, a client gets one RATE kiss per `kiss_interval`; other requests are
  // dropped (so the server cannot be used to amplify).
  time::duration kiss_interval = time::seconds(10);

  // Refuses a min_interval that is not positive (no rate limit), a burst of 0, a burst
  // whose tolerance (min_interval x (burst - 1)) overflows, and a negative kiss_interval.
  // A responder with an invalid config answers nothing (each request counted dropped).
  [[nodiscard]] constexpr bool valid() const noexcept {
    return min_interval > time::duration{} && burst > 0 &&
           min_interval.ns <= std::numeric_limits<std::int64_t>::max() / burst &&
           kiss_interval >= time::duration{};
  }
};

struct server_stats {
  std::uint64_t requests = 0, replies = 0, kisses = 0, limited = 0;
  std::uint64_t dropped = 0;     // not a client request, malformed, or over the limit
  std::uint64_t evictions = 0;   // a client's rate slot taken by another's
  std::uint64_t interleaved = 0; // replies in interleaved mode (an Interleaved responder)
  std::uint64_t no_time = 0;     // our clock before 1972: no reply
  std::uint64_t no_buffer = 0, socket_errors = 0;
};

// The server's sans-I/O core: requests in, replies out, with the rate table. `Clients`
// slots, direct-mapped by a keyed hash of the address: a client whose slot another takes
// starts afresh (counted in `evictions`).
//
// `Interleaved` (draft-ietf-ntp-interleaved-modes, RFC 9769 2): each slot also keeps the
// receive timestamp of the client's last request and the transmit timestamp of the reply
// to it as the caller reports it after the reply left (`transmitted`). A request whose
// origin is that receive timestamp, and whose receive and transmit timestamps differ, is
// answered in interleaved mode: origin = the request's receive timestamp, transmit = the
// saved transmit time of the previous reply. Each saved pair answers one request (the
// next request replaces it). Every other request is answered in basic mode. Without it a
// slot has no such fields.
template <io::endpoint Endpoint, server_clock Clock, std::size_t Clients = 64,
          bool Interleaved = false>
class responder {
  static_assert(Clients > 0 && std::has_single_bit(Clients), "a power of two");

public:
  using endpoint = Endpoint;

  responder(Clock& c, const leap_table& leaps, const server_config& cfg,
            server_stats& stats) noexcept
      : clock_(&c), leaps_(&leaps), cfg_(&cfg), stats_(&stats) {}

  // The reply to datagram `in` from `from`, received at `received` and answered at `now`
  // (TAI), into `out`: its size, or 0 for no reply (not a client request, over the client's
  // limit with its kiss spent, or no UTC to give).
  std::size_t respond(std::span<const std::byte> in, const endpoint& from, instant received,
                      instant now, std::span<std::byte> out) noexcept {
    ++stats_->requests;
    if (!cfg_->valid()) {
      ++stats_->dropped;
      return 0;
    }
    const auto rq = decode(in);
    // Only client requests (mode 3), versions 1 to 4, from a real port. Never a reply to a
    // reply: two servers must not answer each other forever.
    if (!rq || rq->mode != static_cast<std::uint8_t>(mode::client) || rq->version < 1 ||
        rq->version > 4 || from.port() == 0 || group_source(from.address())) {
      ++stats_->dropped;
      return 0;
    }
    const auto t2 = to_timestamp(received, *leaps_);
    const auto t3 = to_timestamp(now, *leaps_);
    if (!t2 || !t3) {
      ++stats_->no_time;
      return 0;
    }
    packet r;
    r.version = rq->version;
    r.mode = static_cast<std::uint8_t>(mode::server);
    r.poll = rq->poll;
    r.origin = rq->transmit;
    r.receive = *t2;
    switch (admit(from.address(), now)) {
    case admission::reply:
      break;
    case admission::kiss: // RFC 5905 7.4: stratum 0, the code in the reference ID
      ++stats_->kisses;
      r.leap = 3;
      r.stratum = 0;
      r.reference_id = rate_code;
      r.receive = {};
      r.transmit = r.origin; // no time is given
      return encode(r, out);
    case admission::drop:
      return 0;
    }
    if constexpr (Interleaved) {
      slot& s = slots_[index(from.address())];
      xleave_state& x = s.x;
      const bool interleaved =
          !rq->origin.zero() && rq->receive != rq->transmit && x.have_tx && rq->origin == x.rx;
      if (interleaved) {
        r.origin = rq->receive;
        r.transmit = x.tx;
        ++stats_->interleaved;
      }
      // This request's receive time; its reply's transmit time comes with transmitted().
      x.rx = *t2;
      x.have_tx = false;
      x.pending = true;
      if (interleaved)
        return finish(r, now, out);
    }
    r.transmit = *t3;
    // A basic reply's transmit must differ from its receive in interleaved mode: an RFC
    // 5905 client in basic mode echoes T3 as its next origin, and a T3 equal to the
    // saved T2 (the clock read twice in one tick) would read as an interleaved request,
    // whose reply that client discards as bogus. One unit (2^-32 s) later is within
    // any clock's precision.
    if constexpr (Interleaved)
      if (r.transmit == r.receive)
        r.transmit = timestamp::from_raw(r.transmit.raw() + 1);
    return finish(r, now, out);
  }

  // Interleaved: the reply just sent to `to` left at `when` (a driver or NIC timestamp,
  // or the clock read after the send completed). Without Interleaved it does nothing.
  void transmitted(const endpoint& to, instant when) noexcept {
    if constexpr (Interleaved) {
      slot& s = slots_[index(to.address())];
      if (!s.used || !(s.address == to.address()) || !s.x.pending)
        return;
      const auto t = to_timestamp(when, *leaps_);
      if (!t)
        return;
      s.x.tx = *t;
      s.x.have_tx = true;
      s.x.pending = false;
    } else {
      (void)to;
      (void)when;
    }
  }

  [[nodiscard]] Clock& clock() const noexcept { return *clock_; }

private:
  // Fills in what the clock says of itself at `now` and encodes the reply `r`, whose
  // timestamps but the reference are set.
  std::size_t finish(packet& r, instant now, std::span<std::byte> out) noexcept {
    const server_status st = clock_->status();
    if (st.synchronized) {
      const int pending = leaps_->pending_at(now);
      r.leap = pending > 0 ? 1 : pending < 0 ? 2 : 0;
      r.stratum = st.stratum;
    } else {
      r.leap = 3;
      r.stratum = 16;
    }
    r.precision = st.precision;
    r.root_delay = to_short(st.root_delay);
    r.root_dispersion = to_short(st.root_dispersion);
    r.reference_id = st.reference_id;
    if (st.reference != instant{})
      r.reference = to_timestamp(st.reference, *leaps_).value_or(timestamp{});
    ++stats_->replies;
    return encode(r, out);
  }

  enum class admission : std::uint8_t { reply, kiss, drop };
  struct xleave_state {
    timestamp rx{}, tx{};
    bool have_tx = false, pending = false;
  };
  struct no_state {};
  struct slot {
    typename endpoint::address_type address{};
    bool used = false;
    instant tat{};       // GCRA theoretical arrival time
    instant last_kiss{}; // valid when kissed
    bool kissed = false;
    [[no_unique_address]] std::conditional_t<Interleaved, xleave_state, no_state> x{};
  };

  // A source no request can come from: a broadcast or multicast address (spoofed, to make
  // the reply reach many hosts). Address types without these predicates have neither.
  static bool group_source(const typename endpoint::address_type& a) noexcept {
    if constexpr (requires { a.is_multicast(); })
      if (a.is_multicast())
        return true;
    if constexpr (requires { a.is_broadcast(); })
      if (a.is_broadcast())
        return true;
    return false;
  }

  // GCRA: a request conforms when it comes no earlier than `burst - 1` intervals before
  // the theoretical arrival time; each conforming one moves that on by an interval.
  admission admit(const typename endpoint::address_type& a, instant now) noexcept {
    slot& s = slots_[index(a)];
    if (!s.used || !(s.address == a)) {
      if (s.used)
        ++stats_->evictions;
      s = slot{a, true, now, {}, false, {}};
    }
    const duration interval = duration::nanoseconds(cfg_->min_interval.ns);
    const auto burst = static_cast<std::int64_t>(cfg_->burst > 0 ? cfg_->burst - 1 : 0);
    const duration tolerance = duration::nanoseconds(cfg_->min_interval.ns * burst);
    // The clock stepped backwards: the slot's times are in a future no request can reach
    // (a conforming request never leaves `tat` more than tolerance + interval ahead), and
    // would silence the client until the clock caught up. The slot starts afresh.
    if (s.tat - now > tolerance + interval || (s.kissed && s.last_kiss > now)) {
      s.tat = now;
      s.kissed = false;
    }
    if (s.tat < now)
      s.tat = now;
    if (s.tat - now <= tolerance) {
      s.tat = s.tat + interval;
      return admission::reply;
    }
    ++stats_->limited;
    if (!s.kissed || now - s.last_kiss >= duration::nanoseconds(cfg_->kiss_interval.ns)) {
      s.kissed = true;
      s.last_kiss = now;
      return admission::kiss;
    }
    ++stats_->dropped;
    return admission::drop;
  }
  std::size_t index(const typename endpoint::address_type& a) const noexcept {
    return static_cast<std::size_t>(
               random::siphash24(cfg_->seed, std::as_bytes(std::span(&a, 1)))) &
           (Clients - 1);
  }

  Clock* clock_;
  const leap_table* leaps_;
  const server_config* cfg_;
  server_stats* stats_;
  std::array<slot, Clients> slots_{};
};

// The server: a responder on a datagram socket. `Frames`: where its coroutine frames come
// from, any allocator of the family (decision 0040), the default pool by default; a
// stateful one must outlive the server. `Interleaved`: the responder's; the transmit time
// it saves is the clock read once the send has completed.
template <io::datagram_socket Socket, io::timer_service Timers, server_clock Clock,
          std::size_t Clients = 64, class Frames = vtr::alloc::default_pool,
          bool Interleaved = false>
class server {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using lives_on_network = void; // net::needs_network
  using endpoint = typename Socket::endpoint_type;

  server(Socket& s, Timers& t, Clock& c, const leap_table& leaps, buffer_pool& pool,
         const server_config& cfg, server_stats& stats,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), cfg_(&cfg), stats_(&stats),
        core_(c, leaps, cfg, stats), frames_(frames) {}

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  responder<endpoint, Clock, Clients, Interleaved>& core() noexcept { return core_; }

  // Answers requests until stopped. A failed receive or send waits (1 ms, doubling to 1 s)
  // instead of retrying at once; an answer for which the network card has no room is lost, and
  // counted in `socket_errors`.
  vtr::task<void> run(io::cancel_token stop) {
    time::duration backoff = time::milliseconds(1);
    while (!stop.requested()) {
      vtr::lease in = pool_->try_acquire();
      if (in.empty()) {
        ++stats_->no_buffer;
        co_await back_off(backoff, stop);
        continue;
      }
      auto c = co_await sock_->receive_from(std::move(in), stop);
      if (!c.status) {
        if (c.status.error() != io::error::canceled) {
          ++stats_->socket_errors;
          co_await back_off(backoff, stop);
        }
        continue;
      }
      const instant received = core_.clock().tai_now();
      // The request is copied out, then the reply is written in its buffer.
      std::array<std::byte, packet_size> rq{};
      const std::size_t n = c.buffer.size() < packet_size ? c.buffer.size() : packet_size;
      for (std::size_t i = 0; i < n; ++i)
        rq[i] = c.buffer.bytes()[i];
      vtr::lease out = std::move(c.buffer);
      out.clear(out.headroom());
      const std::size_t len = core_.respond(std::span(rq.data(), n), c.status->source, received,
                                            core_.clock().tai_now(), out.spare());
      if (len == 0)
        continue;
      out.commit(static_cast<std::uint32_t>(len));
      const endpoint to = c.status->source;
      auto s = co_await sock_->send_to(std::move(out), to);
      if (!s.status) {
        ++stats_->socket_errors;
        // No pause when the network card had no room, or this one client can't be reached: a
        // request that came in it would be given the time of its end. That is no spin, for the next
        // step waits for a request.
        if (s.status.error() != io::error::no_buffer_space &&
            s.status.error() != io::error::host_unreachable)
          co_await back_off(backoff, stop);
        continue;
      }
      if constexpr (Interleaved)
        core_.transmitted(to, core_.clock().tai_now());
      backoff = time::milliseconds(1);
    }
  }

private:
  // The wait after a failure, `d` doubled for the next (up to 1 s).
  auto back_off(time::duration& d, io::cancel_token stop) noexcept {
    const time::instant until = timers_->now() + d;
    d = d * 2 > time::seconds(1) ? time::seconds(1) : d * 2;
    return io::pause_until(*timers_, until, stop);
  }

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  const server_config* cfg_;
  server_stats* stats_;
  responder<endpoint, Clock, Clients, Interleaved> core_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
};

} // namespace vtr::ntp
