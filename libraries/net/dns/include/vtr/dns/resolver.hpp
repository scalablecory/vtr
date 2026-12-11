// A stub resolver (RFC 1035 7, RFC 1123 6.1.3) with a cache (RFC 2181 8, RFC 2308 for
// negative answers): asks recursive servers for A and AAAA records over UDP, generic over
// a source of datagram sockets and a timer service. Each query takes a fresh socket (an
// ephemeral port the source draws at random: the socket source contract checks it) and a
// random ID, and an answer must come from the server's address and port and repeat the
// question (RFC 5452 4, 9.1 and 10). Given a source of TCP connections too, it asks again
// over TCP when an answer comes back truncated (RFC 7766 5).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dns {

inline constexpr std::uint16_t server_port = 53;
inline constexpr std::uint16_t type_ns = 2, type_cname = 5, type_soa = 6;
inline constexpr std::uint16_t flag_rd = 0x0100, flag_tc = 0x0200, flag_ra = 0x0080;
inline constexpr std::size_t max_addresses = 4; // kept per answer; more are dropped
inline constexpr unsigned max_cname_chain = 8;

enum class rcode : std::uint8_t {
  no_error = 0,
  format_error = 1,
  server_failure = 2,
  name_error = 3,
  not_implemented = 4,
  refused = 5
};

// Builds a recursive query (RD set) for `q` of `type`; returns its size (0 if `out` is too
// small).
inline std::size_t build_query(std::span<std::byte> out, std::uint16_t id, const name& q,
                               std::uint16_t type) noexcept {
  writer w(out);
  w.write_header({id, flag_rd, 1, 0, 0, 0});
  w.write_question(q, type, class_in);
  return w.ok() ? w.size() : 0;
}

// What a response says about the question.
struct response {
  rcode code = rcode::no_error;
  bool truncated = false;
  // Addresses of the question's type for the name at the end of its CNAME chain.
  std::array<std::array<std::byte, 16>, max_addresses> addresses{};
  std::uint8_t count = 0;
  std::uint8_t dropped = 0;                  // more than max_addresses
  std::uint32_t ttl = 0;                     // the least TTL of the chain and the answers
  std::optional<std::uint32_t> negative_ttl; // NXDOMAIN or no data: from the SOA (RFC 2308 5)
  bool recursion_available = false;          // RA
  // No addresses, no SOA and NS records in the authority section: a referral to other
  // servers, not an answer (RFC 2308 2.2).
  bool referral = false;
};

namespace detail {
inline std::size_t address_size(std::uint16_t type) noexcept {
  return type == type_a ? 4 : type == type_aaaa ? 16 : 0;
}
// A name in an RDATA (a CNAME's target), read with the whole message for compression.
inline bool rdata_name(std::span<const std::byte> msg, std::span<const std::byte> rdata,
                       name& out) noexcept {
  reader r(msg);
  // The reader reads at its own position; place it at the RDATA's offset.
  const auto off = static_cast<std::size_t>(rdata.data() - msg.data());
  r.seek(off);
  return r.read_name(out) && r.offset() <= off + rdata.size();
}
} // namespace detail

// Parses the response to query (`id`, `q`, `type`). nullopt if it is not one: not a
// response, another ID or opcode, or a question section that does not repeat the query
// (RFC 5452 9.1); or malformed. TTLs with the top bit set count as 0 (RFC 2181 8).
inline std::optional<response> parse_response(std::span<const std::byte> msg, std::uint16_t id,
                                              const name& q, std::uint16_t type) noexcept {
  reader r(msg);
  const auto h = r.read_header();
  if (!h || !h->is_response() || h->id != id || h->opcode() != 0 || h->qdcount != 1)
    return std::nullopt;
  reader::question qq;
  if (!r.read_question(qq) || !equal(qq.qname, q) || qq.type != type || qq.qclass != class_in)
    return std::nullopt;
  response out;
  out.code = static_cast<rcode>(h->flags & 0xf);
  out.truncated = (h->flags & flag_tc) != 0;
  out.recursion_available = (h->flags & flag_ra) != 0;
  if (out.truncated)
    return out; // the rest may be cut short; the caller does not use it
  const std::size_t want = detail::address_size(type);
  name target = q;
  std::uint32_t ttl = 0xffffffffu;
  const auto clamp = [](std::uint32_t t) { return t & 0x80000000u ? 0u : t; };
  // Answers: follow the CNAME chain from the question's name (RFC 1034 3.6.2), records
  // in any order; at most max_cname_chain links.
  const std::size_t answers_at = r.offset();
  for (unsigned hop = 0; hop <= max_cname_chain; ++hop) {
    reader a(msg);
    a.seek(answers_at);
    bool moved = false;
    for (unsigned i = 0; i < h->ancount; ++i) {
      reader::record rec;
      if (!a.read_record(rec))
        return std::nullopt;
      if (rec.rclass != class_in || !equal(rec.rname, target))
        continue;
      if (rec.type == type_cname && !moved) {
        name next;
        if (!detail::rdata_name(msg, rec.rdata, next))
          return std::nullopt;
        ttl = std::min(ttl, clamp(rec.ttl));
        target = next;
        moved = true;
      }
    }
    if (!moved)
      break;
    if (hop == max_cname_chain)
      return std::nullopt; // a longer chain, or a loop
  }
  reader a(msg);
  a.seek(answers_at);
  for (unsigned i = 0; i < h->ancount; ++i) {
    reader::record rec;
    if (!a.read_record(rec))
      return std::nullopt;
    if (rec.type != type || rec.rclass != class_in || !equal(rec.rname, target) ||
        rec.rdata.size() != want)
      continue;
    ttl = std::min(ttl, clamp(rec.ttl));
    if (out.count < max_addresses)
      std::memcpy(out.addresses[out.count++].data(), rec.rdata.data(), want);
    else
      ++out.dropped;
  }
  out.ttl = out.count ? ttl : 0;
  // A negative answer's TTL: the SOA's in the authority section, at most its MINIMUM. NS
  // records there without an SOA make it a referral (RFC 2308 2.2).
  if (out.count == 0 && (out.code == rcode::name_error || out.code == rcode::no_error)) {
    bool ns = false;
    for (unsigned i = 0; i < h->nscount; ++i) {
      reader::record rec;
      if (!a.read_record(rec))
        return std::nullopt;
      ns |= rec.type == type_ns;
      if (rec.type != type_soa || rec.rdata.size() < 22 || out.negative_ttl)
        continue;
      // MINIMUM is the last field, after two names and four 32-bit values.
      const std::uint32_t minimum = load_be32(rec.rdata.data() + rec.rdata.size() - 4);
      out.negative_ttl = std::min(clamp(rec.ttl), clamp(minimum));
    }
    out.referral = ns && !out.negative_ttl && out.code == rcode::no_error;
  }
  return out;
}

// --- the resolver ----------------------------------------------------------------------------
enum class status : std::uint8_t {
  ok,
  no_such_name,   // NXDOMAIN
  no_data,        // the name exists without records of the type
  server_failure, // every server failed (SERVFAIL, REFUSED, a truncated answer) or none answered
  timed_out,      // no server answered in time
  no_servers,
  bad_name,     // not a valid host name
  no_resources, // no socket, buffer or timer for the query
  canceled,     // the lookup's token was canceled
};

struct result {
  status code = status::server_failure;
  std::array<std::array<std::byte, 16>, max_addresses> addresses{};
  std::uint8_t count = 0;
  std::uint16_t type = 0;
  time::instant expires{}; // when the answer's TTL ends
  bool from_cache = false;
  [[nodiscard]] io::ipv4_address v4(std::size_t i) const noexcept {
    return io::ipv4_address{load_be32(addresses[i].data())};
  }
  [[nodiscard]] io::ipv6_address v6(std::size_t i) const noexcept {
    io::ipv6_address a;
    std::memcpy(a.bytes.data(), addresses[i].data(), 16);
    return a;
  }
};

// A source of fresh datagram sockets, each on an ephemeral port.
template <class S>
concept socket_source = requires(S& s) {
  typename S::socket_type;
  { s.open() } -> std::same_as<io::result<typename S::socket_type>>;
} && io::datagram_socket<typename S::socket_type>;

// A source of TCP connections (RFC 7766), for an answer that came back truncated over UDP:
// `connect(server, token)` is awaitable and gives io::result<stream_type>, a byte stream to
// `server` (the native stack's `net::tcp_stream_source`, io_uring's
// `uring::tcp_stream_source`; the stream source contract checks both).
template <class S>
concept stream_source =
    requires(S& s, typename S::endpoint_type e, io::cancel_token t) {
      typename S::stream_type;
      requires io::endpoint<typename S::endpoint_type>;
      s.connect(e, t);
    } && io::byte_stream<typename S::stream_type>;

// No TCP: a truncated answer counts as a server failure and the next server is asked. The
// default, so a resolver without TCP has none of its code or fields.
struct no_streams {};

struct config {
  // Keys the generator of query IDs (RFC 5452 9.2: unpredictable). From the platform
  // entropy source; no default, so a composition that forgets it does not compile.
  random::key seed;
  time::duration timeout = time::seconds(2); // the first round's wait per server; doubles
  unsigned attempts = 2;                     // rounds over the servers (RFC 1536 1)
  std::uint32_t max_ttl = 86400;             // answers cached at most this long (seconds)
  std::uint32_t max_negative_ttl = 3600;     // and negative ones (RFC 2308 5: 1 to 3 hours)
};

struct resolver_stats {
  std::uint64_t queries = 0, answers = 0, cache_hits = 0, negative_hits = 0, timeouts = 0,
                server_failures = 0, truncated = 0, ignored = 0, no_socket = 0, no_buffer = 0,
                evictions = 0, timer_failures = 0, referrals = 0;
};
// A resolver with TCP (`resolver::tcp_stats`): queries sent over TCP after a truncated
// answer (RFC 7766), and those that failed (refused, reset, timed out, closed early, a
// length under a header or past the buffer, an answer that does not match the query).
struct resolver_tcp_stats {
  std::uint64_t queries = 0, failures = 0, timeouts = 0, too_long = 0;
};

// `Slots`: cached answers (name and type); 0 keeps none. `Frames`: where the resolver's
// coroutine frames come from (decision 0040). `Streams`: a stream_source for the TCP
// retry of a truncated answer (RFC 7766 5), or no_streams.
template <socket_source Sockets, io::timer_service Timers, std::size_t Slots = 8,
          class Frames = vtr::alloc::default_pool, class Streams = no_streams>
class resolver {
  static_assert(vtr::frame_allocator_source<Frames>);
  static constexpr bool has_tcp = !std::is_same_v<Streams, no_streams>;
  static_assert(!has_tcp || stream_source<Streams>);

public:
  using socket_type = typename Sockets::socket_type;
  using endpoint = typename socket_type::endpoint_type;
  static constexpr std::size_t max_servers = 3;

  resolver(Sockets& s, Timers& t, buffer_pool& pool, const config& c,
           Frames& frames = vtr::default_frames) noexcept
    requires(!has_tcp)
      : sockets_(&s), timers_(&t), pool_(&pool), cfg_(c), rng_(c.seed), frames_(frames) {}
  // With TCP: `streams` connects to the servers at the endpoints set_servers gives (its
  // endpoint_type is the sockets'). The pool's leases bound the answer taken over TCP.
  resolver(Sockets& s, Streams& streams, Timers& t, buffer_pool& pool, const config& c,
           Frames& frames = vtr::default_frames) noexcept
    requires has_tcp
      : sockets_(&s), timers_(&t), pool_(&pool), cfg_(c), rng_(c.seed), frames_(frames),
        streams_(&streams) {
    static_assert(std::is_same_v<typename Streams::endpoint_type, endpoint>);
  }

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const resolver_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const resolver_tcp_stats& tcp_stats() const noexcept
    requires has_tcp
  {
    return tcp_stats_;
  }

  // The recursive servers, asked in order (more than max_servers are dropped). Port 0
  // means 53. Clears the cache: answers from other servers may differ.
  void set_servers(std::span<const endpoint> servers) noexcept {
    server_count_ = 0;
    for (const auto& e : servers) {
      if (server_count_ == max_servers)
        break;
      servers_[server_count_++] = e.port() == 0 ? endpoint{e.address(), server_port} : e;
    }
    flush();
  }
  void flush() noexcept {
    for (auto& e : cache_)
      e = {};
  }

  // Looks up `host`'s records of `type` (type_a or type_aaaa): from the cache while its
  // TTL runs, else from the servers.
  vtr::task<result> resolve(const char* host, std::uint16_t type, io::cancel_token stop = {}) {
    result out;
    out.type = type;
    name q;
    if (!host || !q.assign(host) || detail::address_size(type) == 0) {
      out.code = status::bad_name;
      co_return out;
    }
    if (auto* e = lookup(q, type)) {
      out = e->answer;
      out.from_cache = true;
      ++(out.code == status::ok ? stats_.cache_hits : stats_.negative_hits);
      co_return out;
    }
    if (server_count_ == 0) {
      out.code = status::no_servers;
      co_return out;
    }
    ++stats_.queries;
    bool any_failure = false, no_resources = false;
    time::duration wait = cfg_.timeout;
    for (unsigned round = 0; round < cfg_.attempts && !stop.requested(); ++round) {
      for (std::size_t i = 0; i < server_count_ && !stop.requested(); ++i) {
        auto r = co_await ask(servers_[i], q, type, wait, stop);
        if (r.kind == outcome::answer) {
          store(q, type, r.answer);
          co_return r.answer;
        }
        any_failure |= r.kind == outcome::failure;
        no_resources |= r.kind == outcome::no_resources;
      }
      wait = time::duration{wait.ns * 2};
    }
    out.code = stop.requested() ? status::canceled
               : any_failure    ? status::server_failure
               : no_resources   ? status::no_resources
                                : status::timed_out;
    co_return out;
  }

private:
  enum class outcome : std::uint8_t { answer, failure, timeout, no_resources };
  struct attempt {
    outcome kind = outcome::timeout;
    result answer;
  };

  // One query to one server, answered or not within `wait`.
  vtr::task<attempt> ask(endpoint server, const name& q, std::uint16_t type, time::duration wait,
                         io::cancel_token stop) {
    attempt a;
    auto sock = sockets_->open();
    if (!sock) {
      ++stats_.no_socket;
      a.kind = outcome::no_resources;
      co_await wait_out(timers_->now() + wait, stop); // a failure is not a spin
      co_return a;
    }
    const auto id = static_cast<std::uint16_t>(rng_.next32());
    vtr::lease l = pool_->try_acquire();
    if (l.empty()) {
      ++stats_.no_buffer;
      a.kind = outcome::no_resources;
      co_await wait_out(timers_->now() + wait, stop);
      co_return a;
    }
    const std::size_t n = build_query(l.spare(), id, q, type);
    if (n == 0) {
      a.kind = outcome::failure;
      co_return a;
    }
    l.commit(static_cast<std::uint32_t>(n));
    const time::instant sent = timers_->now();
    const time::instant until = sent + wait;
    (void)co_await sock->send_to(std::move(l), server, stop);
    while (!stop.requested() && timers_->now() < until) {
      io::linked_cancel_source src(stop);
      typename Timers::deadline dl(*timers_, src.source(), until);
      if (!dl.active()) { // nothing would end the wait: fail the attempt instead
        ++stats_.timer_failures;
        a.kind = outcome::no_resources;
        co_return a;
      }
      vtr::lease rl = pool_->try_acquire();
      if (rl.empty()) {
        ++stats_.no_buffer;
        a.kind = outcome::no_resources;
        co_await wait_out(until, stop);
        co_return a;
      }
      auto c = co_await sock->receive_from(std::move(rl), src.token());
      if (!c.status) {
        if (c.status.error() != io::error::canceled) // a socket error: wait the attempt out
          co_await wait_out(until, stop);
        break;
      }
      // From the server we asked, at its port (RFC 5452 9.1).
      if (!(c.status->source == server)) {
        ++stats_.ignored;
        continue;
      }
      auto r = parse_response(c.buffer.bytes(), id, q, type);
      if (!r) {
        ++stats_.ignored;
        continue;
      }
      if (r->truncated) {
        ++stats_.truncated;
        if constexpr (has_tcp) { // the same question over TCP (RFC 7766 5, RFC 1123 6.1.3.2)
          a = co_await ask_tcp(server, q, type, wait, stop);
          co_return a;
        }
        a.kind = outcome::failure; // without TCP: another server may answer in full
        co_return a;
      }
      co_return judge(*r, type, sent);
    }
    ++stats_.timeouts;
    co_return a;
  }

  // What a response (not truncated) makes of the attempt.
  attempt judge(const response& r, std::uint16_t type, time::instant sent) noexcept {
    attempt a;
    a.kind = outcome::failure;
    if (r.code != rcode::no_error && r.code != rcode::name_error) {
      ++stats_.server_failures;
      return a;
    }
    // No addresses and no SOA, with NS records (a referral) or from a server that does not
    // recurse (RA clear: a lame or authoritative-only server): no answer to cache, and the
    // next server may have one (RFC 2308 2.2, RFC 1034 5.3.3).
    if (r.code == rcode::no_error && r.count == 0 && !r.negative_ttl &&
        (r.referral || !r.recursion_available)) {
      ++stats_.referrals;
      return a;
    }
    ++stats_.answers;
    a.kind = outcome::answer;
    a.answer = make_result(r, type, sent);
    return a;
  }

  // The query again over TCP, after a truncated answer (RFC 7766): one connection to the
  // server for this one question, each message behind its two-byte length (RFC 1035
  // 4.2.2), closed after the answer. Bounded by `wait` from the connect to the answer's
  // last byte, and by the pool's lease: a longer answer, a length shorter than a header,
  // a refused, reset or early-closed connection, a truncated or mismatched answer all
  // fail the attempt (the next server is asked).
  vtr::task<attempt> ask_tcp(endpoint server, const name& q, std::uint16_t type,
                             time::duration wait, io::cancel_token stop)
    requires has_tcp
  {
    attempt a;
    a.kind = outcome::failure;
    ++tcp_stats_.queries;
    io::linked_cancel_source src(stop);
    typename Timers::deadline dl(*timers_, src.source(), timers_->now() + wait);
    if (!dl.active()) {
      ++stats_.timer_failures;
      a.kind = outcome::no_resources;
      co_return a;
    }
    vtr::lease l = pool_->try_acquire();
    if (l.empty()) {
      ++stats_.no_buffer;
      a.kind = outcome::no_resources;
      co_return a;
    }
    const auto id = static_cast<std::uint16_t>(rng_.next32());
    const std::size_t n = l.tailroom() > 2 ? build_query(l.spare().subspan(2), id, q, type) : 0;
    if (n == 0) {
      ++tcp_stats_.failures;
      co_return a;
    }
    store_be16(l.spare().data(), static_cast<std::uint16_t>(n));
    l.commit(static_cast<std::uint32_t>(n + 2));
    const time::instant sent = timers_->now();
    auto conn = co_await streams_->connect(server, src.token());
    if (!conn) {
      a.kind = tcp_failed(src, stop);
      co_return a;
    }
    auto&& f = coroutine_frame_allocator();
    auto w = co_await io::write_all(std::allocator_arg, f, *conn, std::move(l), src.token(),
                                    io::write_option::flush);
    if (!w.status) {
      a.kind = tcp_failed(src, stop);
      co_return a;
    }
    // The answer: its length, then that many bytes, into the same lease.
    l = std::move(w.buffer);
    l.clear();
    std::size_t want = 2;
    bool have_length = false;
    while (l.size() < want) {
      auto c = co_await conn->read(std::move(l), src.token());
      l = std::move(c.buffer);
      if (!c.status || *c.status == 0) { // an error, a timeout, or the end of the stream
        a.kind = tcp_failed(src, stop);
        co_return a;
      }
      if (!have_length && l.size() >= 2) {
        have_length = true;
        const std::size_t len = load_be16(l.bytes().data());
        if (len < 12) { // shorter than a header: not a DNS message
          a.kind = tcp_failed(src, stop);
          co_return a;
        }
        if (len + 2 > l.capacity()) { // past what this lease can hold
          ++tcp_stats_.too_long;
          a.kind = tcp_failed(src, stop);
          co_return a;
        }
        want = len + 2;
      }
    }
    auto r = parse_response(l.bytes().subspan(2, want - 2), id, q, type);
    if (!r || r->truncated) { // not the answer to this query, or truncated over TCP too
      ++tcp_stats_.failures;
      co_return a;
    }
    co_return judge(*r, type, sent);
  }

  // A failed TCP exchange: a timeout when the deadline ended it (`src` canceled while
  // `stop` was not), else a failure of this server.
  outcome tcp_failed(io::linked_cancel_source& src, io::cancel_token stop) noexcept {
    ++tcp_stats_.failures;
    if (src.token().requested() && !stop.requested()) {
      ++tcp_stats_.timeouts;
      return outcome::timeout;
    }
    return outcome::failure;
  }

  result make_result(const response& r, std::uint16_t type, time::instant sent) const noexcept {
    result out;
    out.type = type;
    std::uint32_t ttl;
    if (r.count > 0) {
      out.code = status::ok;
      out.count = r.count;
      out.addresses = r.addresses;
      ttl = std::min(r.ttl, cfg_.max_ttl);
    } else {
      out.code = r.code == rcode::name_error ? status::no_such_name : status::no_data;
      ttl = std::min(r.negative_ttl.value_or(0), cfg_.max_negative_ttl); // no SOA: not cached
    }
    // TTLs count from when the query went out (RFC 1035 7.3 caches by the time received;
    // the earlier instant never overstays).
    out.expires = sent + time::seconds(ttl);
    return out;
  }

  struct entry {
    name q{};
    std::uint16_t type = 0;
    result answer{};
    [[nodiscard]] bool used() const noexcept { return type != 0; }
  };

  entry* lookup(const name& q, std::uint16_t type) noexcept {
    const time::instant now = timers_->now();
    for (auto& e : cache_) {
      if (!e.used() || e.type != type || !equal(e.q, q))
        continue;
      if (now < e.answer.expires)
        return &e;
      e = {}; // expired
    }
    return nullptr;
  }

  void store(const name& q, std::uint16_t type, const result& r) noexcept {
    if constexpr (Slots > 0) {
      const time::instant now = timers_->now();
      if (!(now < r.expires))
        return; // TTL 0: used once, not kept (RFC 1035 3.2.1)
      entry* slot = nullptr;
      for (auto& e : cache_)
        if (!e.used() || !(now < e.answer.expires) || (e.type == type && equal(e.q, q))) {
          slot = &e;
          break;
        }
      if (!slot) { // the entry that ends first gives way
        slot = &cache_[0];
        for (auto& e : cache_)
          if (e.answer.expires < slot->answer.expires)
            slot = &e;
        ++stats_.evictions;
      }
      slot->q = q;
      slot->type = type;
      slot->answer = r;
    }
  }

  vtr::task<void> wait_out(time::instant until, io::cancel_token stop) {
    if (!co_await io::pause_until(*timers_, until, stop))
      ++stats_.timer_failures;
  }

  Sockets* sockets_;
  Timers* timers_;
  buffer_pool* pool_;
  config cfg_;
  random::generator rng_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  std::array<endpoint, max_servers> servers_{};
  std::size_t server_count_ = 0;
  std::array<entry, Slots> cache_{};
  resolver_stats stats_{};
  struct no_tcp {};
  struct no_tcp_stats {};
  [[no_unique_address]] std::conditional_t<has_tcp, Streams*, no_tcp> streams_{};
  [[no_unique_address]] std::conditional_t<has_tcp, resolver_tcp_stats, no_tcp_stats>
      tcp_stats_{};
};

// An endpoint and when the answer that gave its address ends.
template <class E>
struct located {
  E server{};
  time::instant expires{};
};

// A service given by name (an NTP server, ntp::client::run_named): `resolve` looks up `host`
// (A for IPv4 endpoints; AAAA for IPv6 ones, then A, mapped, if the name has no AAAA
// records) and gives the first address with `port`.
template <class Resolver>
class named_endpoint {
public:
  using endpoint = typename Resolver::endpoint;
  named_endpoint(Resolver& r, const char* host, std::uint16_t port) noexcept
      : r_(&r), host_(host), port_(port) {}
  vtr::task<std::optional<located<endpoint>>> resolve(io::cancel_token stop) {
    constexpr bool v6 = std::is_same_v<endpoint, io::ipv6_endpoint>;
    auto a = co_await r_->resolve(host_, v6 ? type_aaaa : type_a, stop);
    if constexpr (v6) {
      // A name with only IPv4 addresses: the dual-stack socket reaches one at its mapped
      // address.
      if (a.code == status::no_data) {
        a = co_await r_->resolve(host_, type_a, stop);
        if (a.code != status::ok || a.count == 0)
          co_return std::nullopt;
        co_return located<endpoint>{{io::ipv6_address::mapped(a.v4(0)), port_}, a.expires};
      }
    }
    if (a.code != status::ok || a.count == 0)
      co_return std::nullopt;
    if constexpr (v6)
      co_return located<endpoint>{{a.v6(0), port_}, a.expires};
    else
      co_return located<endpoint>{{a.v4(0), port_}, a.expires};
  }

private:
  Resolver* r_;
  const char* host_;
  std::uint16_t port_;
};

} // namespace vtr::dns
