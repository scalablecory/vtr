// A stub resolver (RFC 1035 7, RFC 1123 6.1.3) with a cache (RFC 2181 8, RFC 2308 for negative
// answers): asks recursive servers for A and AAAA records over UDP, generic over a source of
// datagram sockets and a timer service. Each question takes a fresh socket (an ephemeral port the
// source draws at random: the socket source contract checks it) and a random ID, and an answer must
// come from the server's address and port and repeat the question (RFC 5452 4, 9.1 and 10). A
// server that has not replied and is asked next gets the same packet again, so an answer that comes
// late still counts. Given a source of TCP connections too, it asks again over TCP when an answer
// comes back truncated (RFC 7766 5). A lookup that failed is remembered for some seconds, and is
// not asked about again until they end (RFC 9520 3.2, decision 0236).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/detail/next_question.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/server_order.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::dns {

inline constexpr std::uint16_t server_port = 53;
inline constexpr std::uint16_t type_ns = 2, type_cname = 5, type_soa = 6;
inline constexpr std::uint16_t flag_rd = 0x0100, flag_tc = 0x0200, flag_ra = 0x0080;
inline constexpr std::size_t max_addresses = 4; // kept per answer; more are dropped
// The most CNAMEs followed in one answer. A server that looks names up itself has a bound of its
// own, and gives no answer to a longer chain; this one is to be no lower than theirs.
inline constexpr unsigned max_cname_chain = 16;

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
  std::uint8_t dropped = 0;                    // more than max_addresses
  std::uint32_t ttl = 0;                       // the least TTL of the chain and the answers
  std::optional<std::uint32_t> negative_ttl{}; // NXDOMAIN or no data: from the SOA (RFC 2308 5)
  bool recursion_available = false;            // RA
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
// (RFC 5452 9.1); or malformed: a record, or a CNAME's name, that does not fit. A whole
// answer that is of no use is told: after more than max_cname_chain CNAMEs, or a loop of
// them, `code` is server_failure. TTLs with the top bit set count as 0 (RFC 2181 8).
inline std::optional<response> parse_response(std::span<const std::byte> msg, std::uint16_t id,
                                              const name& q, std::uint16_t type) noexcept;

// --- the resolver ----------------------------------------------------------------------------
enum class status : std::uint8_t {
  ok,
  no_such_name,   // NXDOMAIN
  no_data,        // the name exists without records of the type
  server_failure, // every server failed (SERVFAIL, REFUSED, a truncated answer) or none answered
  timed_out,      // no usable answer in time: silence, or answers that were ignored
  no_servers,
  bad_name,     // not a valid host name, or a record type that is not type_a or type_aaaa
  no_resources, // no socket or buffer was free: said at once, no further server asked
  canceled,     // the lookup's token was canceled
  // A name under .local that no server is told (RFC 6762 22.1). `resolver` never says it, but
  // the ones made of it do: net::resolver and system_resolver.
  local_name,
};

// Words for it, for a display or a log.
[[nodiscard]] constexpr const char* describe(status code) noexcept {
  switch (code) {
  case status::ok:
    return "found";
  case status::no_such_name:
    return "there is no such name";
  case status::no_data:
    return "it has no address of this kind";
  case status::server_failure:
    return "the name servers could not say";
  case status::timed_out:
    return "no name server gave a usable answer in time";
  case status::no_servers:
    return "no name server is known";
  case status::bad_name:
    return "that is not a name";
  case status::no_resources:
    return "this machine has no socket or buffer free";
  case status::canceled:
    return "the lookup was given up";
  case status::local_name:
    break;
  }
  return "names under .local are asked for on the local network (mdns), not of a server";
}

// Which addresses of a name: the two record types that `resolve` takes, so that the codec's
// other ones do not compile there.
enum class family : std::uint8_t { ipv4, ipv6 };
[[nodiscard]] constexpr std::uint16_t record_type(family kind) noexcept {
  return kind == family::ipv4 ? type_a : type_aaaa;
}

struct result {
  status code = status::server_failure;
  std::array<std::array<std::byte, 16>, max_addresses> addresses{};
  std::uint8_t count = 0;
  std::uint16_t type = 0;
  // When the answer's TTL ends. For server_failure and timed_out: until when the resolver
  // gives this failure again without asking a server; the default when it does not keep it.
  time::instant expires{};
  bool from_cache = false; // no server was asked: a kept answer, or a remembered failure
  [[nodiscard]] io::ipv4_address v4(std::size_t i) const noexcept {
    return io::ipv4_address{load_be32(addresses[i].data())};
  }
  [[nodiscard]] io::ipv6_address v6(std::size_t i) const noexcept {
    io::ipv6_address a;
    std::memcpy(a.bytes.data(), addresses[i].data(), 16);
    return a;
  }
};
// Where io::within finds how a lookup ended.
constexpr status& outcome_of(result& found) noexcept { return found.code; }

// A source of fresh datagram sockets, each on an ephemeral port.
template <class S>
concept socket_source = requires(S& s) {
  typename S::socket_type;
  { s.open() } -> std::same_as<io::result<typename S::socket_type>>;
} && io::datagram_socket<typename S::socket_type>;

// In the place of sockets: connections that are kept, over which many questions go. Its
// `socket_type` is one question, made with the source, the server, the name and the type, and
// asked from then on (vtr/dns/kept_connections.hpp of dns-over-tls has one):
// - `again()`: it is asked again, for whatever that is worth on a connection;
// - `is_over()`: it has its `answer()`, or nobody will give one, and no wait can change that. Then
//   `ran_short()` says that this machine had no memory for it;
// - while a `waiting(question, source)` lives, `source` is canceled when it is over.
template <class S>
concept kept_connections_source =
    requires {
      typename S::socket_type;
      requires io::endpoint<typename S::socket_type::endpoint_type>;
    } && requires(typename S::socket_type& asked, const typename S::socket_type& made,
                  io::cancel_source& wake) {
      { asked.again() } noexcept;
      { made.is_over() } noexcept -> std::same_as<bool>;
      { made.answer() } noexcept -> std::same_as<const response*>;
      { made.ran_short() } noexcept -> std::same_as<bool>;
      typename S::socket_type::waiting;
    };

// How a resolver reaches its servers: either of the two.
template <class S>
concept question_source = socket_source<S> || kept_connections_source<S>;

// A source of TCP connections (RFC 7766), for an answer that came back truncated over UDP:
// `connect(server, token)` is awaitable and gives io::result<stream_type>, a byte stream to
// `server`, failures as values: a converted source goes through io::legacy_stream_source until
// the resolver converts (decision 0096): `net::` and `uring::legacy::tcp_stream_source`.
template <class S>
concept stream_source = requires(S& s, typename S::endpoint_type e, io::cancel_token t) {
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
  // How long a server gets in the first round over the servers; twice that in each later one.
  time::duration timeout = time::seconds(2);
  // How often a server is asked, 1 to max_attempts. With three, a network that loses one packet
  // in ten fails one lookup in some 150; with two, one in 28. A lone server that is dead costs
  // 10 s, not 6. One that said that it cannot say is asked again only when another was silent
  // since: at once it would say the same.
  unsigned attempts = 3;
  std::uint32_t max_ttl = 86400;         // answers cached at most this long (seconds)
  std::uint32_t max_negative_ttl = 3600; // and negative ones (RFC 2308 5: 1 to 3 hours)
  // How long a failed lookup is remembered (seconds), and what that grows to, doubling,
  // while the lookup goes on failing: 1 to longest_failure_ttl (RFC 9520 3.2). So is a "no" of a
  // server while one before it could not be asked (detail/next_question.hpp).
  std::uint32_t failure_ttl = 1;
  std::uint32_t max_failure_ttl = 30;

  // A server is asked a question at most three times over UDP, and as often over TCP
  // (RFC 9520 3.1).
  static constexpr unsigned max_attempts = 3;
  static constexpr std::uint32_t longest_failure_ttl = 300; // 5 minutes (RFC 9520 3.2)
};

// What a resolver refuses in its config, thrown as invalid_argument.
enum class config_error : std::uint8_t {
  timeout,     // not above zero
  attempts,    // not 1 to config::max_attempts
  failure_ttl, // not 1 <= failure_ttl <= max_failure_ttl <= config::longest_failure_ttl
};
inline constexpr vtr::error_domain config_error_domain{
    "dns config", [](std::uint16_t detail) noexcept {
      switch (static_cast<config_error>(detail)) {
      case config_error::timeout:
        return "dns::config::timeout is not above zero";
      case config_error::attempts:
        return "dns::config::attempts is not 1 to 3 (RFC 9520 3.1)";
      case config_error::failure_ttl:
        break;
      }
      return "dns::config's failure_ttl and max_failure_ttl are not 1 to 300 in order (RFC 9520 "
             "3.2)";
    }};
constexpr const vtr::error_domain& domain_of(config_error) noexcept { return config_error_domain; }
constexpr vtr::errc to_errc(config_error) noexcept { return vtr::errc::invalid_argument; }

// `failure_hits`: lookups answered by a remembered failure, no server asked; `negative_hits`: by a
// remembered "no such name" or "no address of this kind".
struct resolver_stats {
  std::uint64_t queries = 0, answers = 0, cache_hits = 0, negative_hits = 0, timeouts = 0,
                server_failures = 0, truncated = 0, ignored = 0, no_socket = 0, no_buffer = 0,
                evictions = 0, referrals = 0, failure_hits = 0;
};
// A resolver with TCP (`resolver::tcp_stats`): queries sent over TCP after a truncated
// answer (RFC 7766), and those that failed (refused, reset, timed out, closed early, a
// length under a header or past the buffer, an answer that does not match the query).
struct resolver_tcp_stats {
  std::uint64_t queries = 0, failures = 0, timeouts = 0, too_long = 0;
};

// What a lookup waits on (decision 0244 amendment A4): `server`'s answer to the query that
// left for it, until `until`, the deadline of the timer armed for that answer, when the next
// server is asked or the round ends.
template <class Endpoint>
struct lookup_wait {
  // What is awaited: a server's answer.
  enum class on : std::uint8_t { answer };
  on what;
  Endpoint server;
  time::instant until;
};
// A caller that follows what its lookup waits on (resolver::resolve's overload that takes
// one): `waiting` each time a query has left over UDP and its answer is awaited, `waited`
// when that wait is over (an answer, the deadline, a failure or `stop`). Both on the
// resolver's core. A lookup answered from the cache, or by an address given as text, tells
// none; neither is the retry over TCP of a truncated answer told.
template <class W, class Endpoint>
concept lookup_watch = requires(W& watch, const lookup_wait<Endpoint>& started) {
  { watch.waiting(started) } noexcept;
  { watch.waited() } noexcept;
};

namespace detail {
// `c`, if a resolver can work with it. Throws: invalid_argument (a config_error).
inline const config& checked(const config& c);
} // namespace detail

// `Slots`: cached answers and remembered failures (name and type); 0 keeps no answer, and one
// failure. `Frames`: where the resolver's coroutine frames come from (decision 0040). `Streams`: a
// stream_source for the TCP retry of a truncated answer (RFC 7766 5), or no_streams. `Order`:
// as_given, or silent_last, which asks a dead server after the others, or silent_last_renewed,
// which has look_before_each too (server_order.hpp). The member functions' bodies are in
// detail/resolver_impl.hpp, detail/in_turn_impl.hpp and, over connections that are kept,
// detail/over_connections_impl.hpp, included at the end.
template <question_source Sockets, io::timer_service Timers, std::size_t Slots = 8,
          class Frames = vtr::alloc::default_pool, class Streams = no_streams,
          class Order = as_given>
class resolver {
  static_assert(vtr::frame_allocator_source<Frames>);
  static constexpr bool has_tcp = !std::is_same_v<Streams, no_streams>;
  static_assert(!has_tcp || stream_source<Streams>);
  static constexpr bool has_order =
      std::is_same_v<Order, silent_last> || std::is_same_v<Order, silent_last_renewed>;
  static_assert(has_order || std::is_same_v<Order, as_given>);
  // Whether the source has questions of its own form, those with an OPT record: edns.hpp's
  // with_edns.
  static constexpr bool has_edns = requires { typename Sockets::questions; };

public:
  using lives_on_network = void; // net::needs_network
  using socket_type = typename Sockets::socket_type;
  using endpoint = typename socket_type::endpoint_type;
  static constexpr std::size_t max_servers = most_servers;
  // Whether a socket is a place on a port that other lookups' questions share: only over
  // detail/shared_ports.hpp, which machine_resolver has.
  static constexpr bool shares_ports = requires(socket_type& place) { place.may_receive(); };

  // The constraints name no member: GCC 14 deduces the class's arguments from a constructor
  // only when its constraints can be read from outside the class. Both throw:
  // invalid_argument (config_error) for a config outside its fields' ranges.
  resolver(Sockets& s, Timers& t, buffer_pool& pool, const config& c,
           Frames& frames = vtr::default_frames)
    requires std::is_same_v<Streams, no_streams>
      : sockets_(&s), timers_(&t), pool_(&pool), cfg_(detail::checked(c)), rng_(c.seed),
        frames_(frames) {}
  // With TCP: `streams` connects to the servers at the endpoints set_servers gives (its
  // endpoint_type is the sockets'). The pool's leases bound the answer taken over TCP.
  resolver(Sockets& s, Streams& streams, Timers& t, buffer_pool& pool, const config& c,
           Frames& frames = vtr::default_frames)
    requires(!std::is_same_v<Streams, no_streams>)
      : sockets_(&s), timers_(&t), pool_(&pool), cfg_(detail::checked(c)), rng_(c.seed),
        frames_(frames), streams_(&streams) {
    static_assert(std::is_same_v<typename Streams::endpoint_type, endpoint>);
  }

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const resolver_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const resolver_tcp_stats& tcp_stats() const noexcept
    requires has_tcp
  {
    return tcp_stats_;
  }
  // A secret for something beside the lookups, always the same one for a `purpose`: so its user
  // need not keep it. It says nothing of the numbers that the queries have.
  [[nodiscard]] random::key secret_for(std::uint64_t purpose) const noexcept {
    return random::derive(cfg_.seed, purpose);
  }

  // The recursive servers, asked in order (one named again and more than max_servers are
  // dropped). Port 0 means 53. Clears the cache: answers from other servers may differ. A silent
  // server that stays is still known to be silent.
  void set_servers(std::span<const endpoint> servers) noexcept;
  // `look(who)` is called before each question of a lookup, and may call set_servers: a lookup
  // whose servers are silent then asks one that the machine has heard of meanwhile, before it
  // asks the others again. `who` outlives this.
  void look_before_each(void (*look)(void* who) noexcept, void* who) noexcept
    requires std::is_same_v<Order, silent_last_renewed>
  {
    order_.look_before_each(look, who);
  }
  // Empties the cache, remembered failures too: for a host whose link or address is back. A
  // query under way still answers its own lookup, and its answer or failure is not kept: it
  // was asked for before. Which servers are silent is forgotten too.
  void flush() noexcept {
    empty_cache();
    if constexpr (has_order)
      order_.forget();
  }

  // Looks up `host`'s records of `type` (type_a or type_aaaa; bad_name for any other): from
  // the cache while its TTL runs, else from the servers. When every server has failed or
  // stayed silent, the same lookup gives that failure again (`from_cache`) for a time that
  // grows (config::failure_ttl), not when no query could leave. An address as text ("192.0.2.1",
  // "2001:db8::1") is its own answer for its type, `max_ttl` long, and no_data for the other;
  // no server is asked (RFC 1123 2.1).
  // `host` is read when the task runs: it must live until then.
  vtr::task<result> resolve(const char* host, std::uint16_t type, io::cancel_token stop = {}) {
    return lookup(host, type, stop, no_watch{});
  }
  // The same, `watch` told what the lookup waits on (lookup_watch); it must live until the
  // task ends. Only a lookup given a watch holds one in its frames.
  template <lookup_watch<endpoint> W>
  vtr::task<result> resolve(const char* host, std::uint16_t type, io::cancel_token stop, W& watch) {
    return lookup(host, type, stop, &watch);
  }
  // The same for a text of any kind, copied here: 256 bytes more in the lookup's frames.
  vtr::task<result> resolve(std::string_view host, family kind, io::cancel_token stop = {}) {
    return resolve_copy(host_text(host), record_type(kind), stop);
  }
  // At most `limit` long: `timed_out` then, and `canceled` when `stop` came first. Awaited at
  // once.
  auto resolve(std::string_view host, family kind, time::duration limit,
               io::cancel_token stop = {}) {
    return io::within(*timers_, limit, stop,
                      [&](io::cancel_token either) { return resolve(host, kind, either); });
  }

private:
  enum class outcome : std::uint8_t { answer, failure, timeout, no_resources };
  struct attempt {
    outcome kind = outcome::timeout;
    bool asked = false; // a query left for the server; set for a timeout alone
    result answer;
  };
  // A lookup's last question, until its server replies. Asked next, the same server gets the same
  // packet again, so its answer to the first one still counts when it comes late. Another server
  // gets a question of its own, from another port (RFC 5452 9.2).
  //
  // With EDNS a lookup's first question to a server has an OPT record, and no later one has:
  // whatever a server without EDNS does with it, the repetition is one that it knows. It goes
  // with the same ID from the same port, so an answer to either counts. A server that says it does
  // not know the record is asked again at once, by ask() itself.
  struct opt_record {
    bool wanted = false;   // the lookup's word for a new question, which ask() takes back then
    bool in_first = false; // this question's first packet has one
    bool is_new = false;   // that packet has not left
    bool in_last = false;  // it has, and none without the record
  };
  struct no_opt_record {};
  struct question {
    std::optional<socket_type> socket; // none: nothing is open. The rest belongs to it
    endpoint to{};
    time::instant first_sent{};
    std::uint32_t flushes = 0; // flushes_ then: the answer is kept only without a flush since
    std::uint16_t id = 0;
    [[no_unique_address]] std::conditional_t<has_edns, opt_record, no_opt_record> opt{};
  };

  vtr::task<result> resolve_copy(host_text host, std::uint16_t type, io::cancel_token stop) {
    co_return co_await resolve(host.c_str(), type, stop);
  }
  // The servers as one lookup saw them last, and what it knows of each: it knows this itself,
  // since `order_` may forget it or learn from another lookup meanwhile.
  struct asked_servers {
    // A server's "no such name" or "no address of this kind", when it is said_no.
    struct no_answer {
      time::instant expires{};
      std::uint32_t flushes = 0; // flushes_ at its question
      status code = status::no_such_name;
    };
    std::array<endpoint, max_servers> each{};
    std::array<detail::asked_server, max_servers> of{};
    std::array<no_answer, max_servers> no{};
    std::size_t count = 0;

    // Whether `now` are others. One that stays keeps what is known of it.
    bool take(std::span<const endpoint> now) noexcept {
      const auto had = std::span<const endpoint>(each).first(count);
      if (std::ranges::equal(had, now))
        return false;
      asked_servers next;
      next.count = now.size();
      for (std::size_t i = 0; i < now.size(); ++i) {
        next.each[i] = now[i];
        const auto old = static_cast<std::size_t>(std::ranges::find(had, now[i]) - had.begin());
        if (old < count) {
          next.of[i] = of[old];
          next.no[i] = no[old];
        }
      }
      *this = next;
      return true;
    }
    // The one at `at` was silent, so one that failed before may know more by now.
    void was_silent(std::size_t at) noexcept {
      for (detail::asked_server& server : of)
        if (server.last == detail::came::failure)
          server.last = detail::came::failure_before;
      of[at].last = detail::came::silence;
    }
    // The first in `order` that may still say something and was asked `so_often`; there is one.
    [[nodiscard]] std::size_t first_in(const silent_last::order& order, unsigned so_often,
                                       unsigned attempts) const noexcept {
      std::size_t i = 0;
      while (i + 1 < count && !(of[order[i]].times == so_often && of[order[i]].may_say(attempts)))
        ++i;
      return order[i];
    }
  };
  // Writes which of them are known as silent now.
  void look_who_is_silent(asked_servers& mine) const noexcept;

  // The watch of a lookup that follows nothing: empty, so its frames hold no pointer.
  struct no_watch {};
  // Whether `W` (no_watch, or a pointer to a lookup_watch) is told of the waits.
  template <class W>
  static constexpr bool watches = !std::is_same_v<W, no_watch>;
  // resolve's lookup, `watch` told of each wait for an answer.
  template <class W>
  vtr::task<result> lookup(const char* host, std::uint16_t type, io::cancel_token stop, W watch);
  // Where `server` is among the servers now; server_count_ when it is not.
  std::size_t place_of(const endpoint& server) const noexcept {
    const auto known = std::span(servers_).first(server_count_);
    return static_cast<std::size_t>(std::ranges::find(known, server) - known.begin());
  }

  // Whether a socket's or a stream's failure is this host's own shortage, which ends the
  // lookup at once (decision 0124 item 3); counted.
  bool ran_short(io::error failure) noexcept {
    if (failure == io::error::no_buffer_space)
      ++stats_.no_buffer;
    else if (failure == io::error::no_descriptors)
      ++stats_.no_socket;
    else
      return false;
    return true;
  }

  // Whether a query that could not be sent is sent again after `pause`. A network card that is
  // full has room again in a moment. And where a stack asks for so many hardware addresses that it
  // refuses the server's, host_unreachable, the next may be free in a moment too; but that is also
  // said of a server that can't be reached, whose stand-in is not to wait for long.
  static constexpr time::duration longest_pause = time::milliseconds(64);
  bool sends_again(io::error failure, time::duration pause) noexcept {
    return ran_short(failure) || (failure == io::error::host_unreachable && pause < longest_pause);
  }

  // What a server gets in the rounds after the first (RFC 1123 6.1.3.3 (5): a back-off with an
  // upper bound).
  [[nodiscard]] time::duration later_wait() const noexcept { return cfg_.timeout * 2; } // saturates

  // A socket and an ID for a new question to `server`, in `last`; false without a socket, counted.
  bool open_for(question& last, endpoint server, const name& q, std::uint16_t type);

  // One query to one server, answered or not within `wait`. `last` is the lookup's own; `watch`
  // is told of the wait for its answer once the query has left, and its caller of the wait's
  // end.
  template <class W>
  vtr::task<attempt> ask(question& last, endpoint server, const name& q, std::uint16_t type,
                         time::duration wait, io::cancel_token stop, W watch);
  // The same over kept connections (detail/over_connections_impl.hpp).
  template <class W>
  vtr::task<attempt> ask(question& last, endpoint server, const name& q, std::uint16_t type,
                         time::duration wait, io::cancel_token stop, W watch)
    requires kept_connections_source<Sockets>;

  // A question that is about to be asked again listens while it stands in line for that: until its
  // answer is here, `until`, or `wake`.
  vtr::task<void> listen_in_line(socket_type& place, time::instant until,
                                 io::linked_cancel_source& wake)
    requires shares_ports;
  // Whether another lookup has read its answer.
  static bool answer_is_here(const question& last) noexcept {
    if constexpr (shares_ports)
      return last.socket && last.socket->has_answer();
    else
      return false;
  }

  // The next packet of `last`. Always inline, so that a resolver without EDNS has the code that a
  // call of build_query has.
  [[gnu::always_inline]] static std::size_t write_question(std::span<std::byte> out, question& last,
                                                           const name& q,
                                                           std::uint16_t type) noexcept {
    if constexpr (has_edns) {
      last.opt.in_last = std::exchange(last.opt.is_new, false);
      if (last.opt.in_last)
        return Sockets::questions::build(out, last.id, q, type);
    }
    return build_query(out, last.id, q, type);
  }
  // What `message` answers to it. Nullopt also for a late word that its first packet was not
  // understood, when one without the record is out.
  [[gnu::always_inline]] static std::optional<response>
  read_answer(std::span<const std::byte> message, const question& last, const name& q,
              std::uint16_t type) noexcept {
    if constexpr (has_edns) {
      auto told = Sockets::questions::parse(message, last.id, q, type);
      if (told && last.opt.in_first && !last.opt.in_last &&
          Sockets::questions::not_understood(message, *told))
        told.reset();
      return told;
    } else {
      return parse_response(message, last.id, q, type);
    }
  }
  // Whether `answer`, which says `told`, is a server's word that it does not know the OPT record.
  // Then the buffer is back, and the next question has none, so this is so once for a server.
  static bool without_record_now(question& last, vtr::lease& answer, const response& told) noexcept
    requires has_edns
  {
    if (!last.opt.in_last || !Sockets::questions::not_understood(answer.bytes(), told))
      return false;
    last.opt.wanted = false;
    answer.reset();
    return true;
  }
  // What a response (not truncated) makes of the attempt.
  attempt judge(const response& r, std::uint16_t type, time::instant sent) noexcept;

  // The query again over TCP, after a truncated answer (RFC 7766): one connection to the
  // server for this one question, each message behind its two-byte length (RFC 1035
  // 4.2.2), closed after the answer. Bounded by `wait` from the connect to the answer's
  // last byte, and by the pool's lease: a longer answer, a length shorter than a header,
  // a refused, reset or early-closed connection, a truncated or mismatched answer all
  // fail the attempt (the next server is asked).
  vtr::task<attempt> ask_tcp(endpoint server, const name& q, std::uint16_t type,
                             time::duration wait, io::cancel_token stop)
    requires has_tcp;

  // A failed TCP exchange: a timeout when the deadline ended it (`src` canceled while
  // `stop` was not), else a failure of this server.
  outcome tcp_failed(io::linked_cancel_source& src, io::cancel_token stop) noexcept;

  result make_result(const response& r, std::uint16_t type, time::instant sent) const noexcept;

  struct entry {
    name q{};
    std::uint16_t type = 0; // 0: unused, and the rest means nothing
    // Seconds that a failure is remembered, or a "no" that is not sure since a server before the
    // one that said it could not be asked; 0 for an answer. An ended one stays until its slot is
    // needed: the next failure of the lookup is remembered for longer.
    std::uint16_t held = 0;
    // Of such a "no": the place of the server that said it. 0 for all else.
    std::uint8_t no_from = 0;
    result answer{};
    [[nodiscard]] bool used() const noexcept { return type != 0; }
  };

  // The entry of the question, ended or not; nullptr without one.
  entry* find(const name& q, std::uint16_t type) noexcept;
  // A slot for an answer or a failure that is not there yet: one unused or ended, else the
  // one that ends first. A failure takes a failure's before an answer's, so that lookups
  // that fail, whoever chose the names, push out one answer at most.
  entry& make_room(bool failure) noexcept;

  void empty_cache() noexcept {
    ++flushes_;
    for (auto& e : cache_)
      e.type = 0;
  }
  void store(const name& q, std::uint16_t type, const result& r) noexcept;
  static constexpr bool is_no(status code) noexcept {
    return code == status::no_such_name || code == status::no_data;
  }
  // Keeps the failure `r`, and sets how long in it (decision 0236 item 3); or a "no" of the server
  // at `place`, which is not sure, `until` its own end at most.
  void remember(const name& q, std::uint16_t type, result& r,
                time::instant until = time::instant::max(), std::uint8_t place = 0) noexcept;
  // `server` answers questions: what one after it denied in its place is asked for anew.
  void doubt_later_ones(const endpoint& server) noexcept;

  auto wait_out(time::instant until, io::cancel_token stop) noexcept {
    return io::pause_until(*timers_, until, stop);
  }

  Sockets* sockets_;
  Timers* timers_;
  buffer_pool* pool_;
  config cfg_;
  random::generator rng_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  std::array<endpoint, max_servers> servers_{};
  std::uint32_t server_count_ = 0;
  std::uint32_t flushes_ = 0; // counted by flush(): an answer asked for before one is not kept
  std::array<entry, Slots == 0 ? 1 : Slots> cache_{};
  resolver_stats stats_{};
  struct no_tcp {};
  struct no_tcp_stats {};
  [[no_unique_address]] std::conditional_t<has_tcp, Streams*, no_tcp> streams_{};
  [[no_unique_address]] std::conditional_t<has_tcp, resolver_tcp_stats, no_tcp_stats> tcp_stats_{};
  [[no_unique_address]] Order order_{}; // which servers were silent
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
  vtr::task<std::optional<located<endpoint>>> resolve(io::cancel_token stop);

private:
  Resolver* r_;
  const char* host_;
  std::uint16_t port_;
};

// Several endpoints and when the earliest answer that gave them ends.
struct located_set {
  std::size_t count = 0;
  time::instant expires{};
};

// A pool of servers given by one name (an NTP pool, ntp::pool): `resolve_all` looks up
// `host` and writes every address it gives (at most max_addresses per record type, and
// `out.size()`) with `port` into `out`: A records for IPv4 endpoints; AAAA then A, mapped,
// for IPv6 ones (a dual-stack socket reaches both). nullopt when no lookup gave an
// address (each failure is the resolver's status: no such name, a timeout, ...). A resolver that
// waits until an address can be connected to has `resolve_more` too, which does not: the A
// records are asked for with it when there are AAAA ones.
template <class Resolver>
class named_pool {
public:
  using endpoint = typename Resolver::endpoint;
  // `resolver` and `host` must outlive the pool.
  named_pool(Resolver& resolver, const char* host, std::uint16_t port) noexcept
      : r_(&resolver), host_(host), port_(port) {}
  vtr::task<std::optional<located_set>> resolve_all(std::span<endpoint> out, io::cancel_token stop);
  [[nodiscard]] const char* host() const noexcept { return host_; }

private:
  Resolver* r_;
  const char* host_;
  std::uint16_t port_;
};

} // namespace vtr::dns

#include <vtr/dns/detail/in_turn_impl.hpp>          // IWYU pragma: export
#include <vtr/dns/detail/over_connections_impl.hpp> // IWYU pragma: export
#include <vtr/dns/detail/resolver_impl.hpp>         // IWYU pragma: export
