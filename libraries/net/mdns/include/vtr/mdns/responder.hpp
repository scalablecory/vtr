// mDNS responder (RFC 6762) for one host name's address records and, optionally, DNS-SD
// service instances (RFC 6763), generic over a datagram socket bound to port 5353 and a
// timer service (decision 0044). Over an IPv4 socket joined to 224.0.0.251 it owns the
// name's A record; over a dual-stack IPv6 socket joined to ff02::fb and 224.0.0.251 (as a
// mapped address) it also owns an AAAA record for each of the interface's usable IPv6
// addresses (up to max_ipv6_addresses). Probes the name after a random delay (8.1), defers
// on a lost simultaneous-probe tie-break (8.2), renames when a response defends the name
// (name-2, name-3, ...), announces, and answers multicast, QU and legacy unicast queries
// with known-answer suppression and multicast rate limiting. An answer for one address
// family carries the other's records as additional data (6.2). Queries for other types of
// our names get an NSEC record (6.1). A conflicting response after probing sends the names
// back to probing (9). Records leave caches with goodbye packets (TTL 0, 10.1) on stop,
// rename and loss of a family's addresses. The interface's addresses are read through
// callbacks, so they can change (DHCP, SLAAC) and the responder re-probes and re-announces.
//
// With `MaxServices` > 0, set_services() gives up to that many service instances: each has
// a shared PTR from its type (`_http._tcp.local`) to its instance name, a unique SRV (to
// the host name) and TXT under the instance name, and the first of each type a shared PTR
// from `_services._dns-sd._udp.local` to the type. SRV and TXT are probed and announced with
// the host's records; a conflict on an instance renames it `Name (2)`, `Name (3)`, ...
// while probing. Answers for PTR queries carry the SRV, TXT and address records as
// additional data, answers for SRV the address records (RFC 6763 12), and answers holding
// shared records wait 20-120 ms (RFC 6762 6).
//
// A bare section number in this file, such as "(8.2)", is RFC 6762's; RFC 6763 sections
// are always written with the RFC number.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/mdns/detail/split_writer.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/own_messages.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::mdns {

inline constexpr io::ipv4_address group = io::ipv4_address::from_octets(224, 0, 0, 251);
inline constexpr io::ipv6_address group6 =
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb);
inline constexpr std::uint16_t port = 5353;
inline constexpr std::uint16_t cache_flush = 0x8000, unicast_response = 0x8000;
inline constexpr std::size_t max_ipv6_addresses = 4; // AAAA records owned at once
// RFC 6762 10: the TTL of records that do not name a host (PTR and TXT), 75 minutes.
inline constexpr std::uint32_t service_ttl = 4500;

struct config {
  // Keys the responder's generator for the random initial probe delay (RFC 6762 8.1) and
  // response delays. From the platform entropy source; no default.
  random::key seed;
  const char* hostname = "vtr"; // without ".local"; valid_hostname() says which are taken
  std::uint32_t ttl = 120;      // RFC 6762 10: host address records (and SRV, which names one)
  time::duration probe_interval = time::milliseconds(250);
  time::duration max_initial_probe_delay = time::milliseconds(250); // RFC 6762 8.1
  unsigned probes = 3;
  time::duration announce_interval = time::seconds(1);
  unsigned announcements = 2;
  // The link's MTU in bytes, IP header included. What services need beyond one packet of it
  // goes out as several messages, never as fragments (RFC 6762 17).
  std::uint16_t mtu = 1500;
  // Wait after a rename before probing the new name. At least 1 s keeps renames under
  // RFC 6762 8.1's limit (15 conflicts in 10 s) without separate throttling.
  time::duration conflict_wait = time::seconds(1);
  time::duration tiebreak_wait = time::seconds(1); // RFC 6762 8.2
  // Whether an address is on the local subnet, called with the address function's context.
  // Messages sent to us by unicast are processed only from on-link sources (RFC 6762 5.5,
  // 11), and only on-link sources are answered by unicast. Null where the composition cannot
  // tell (kernel sockets): all sources count as on link.
  bool (*on_link)(void* ctx, io::ipv4_address a) noexcept = nullptr;
  // How often the address function is read while nothing else happens. Zero: never; the
  // composition then calls address_changed() whenever the address may have changed, and an
  // idle responder takes no timer wakeups.
  time::duration address_poll = time::seconds(1);
};

// The interface's IPv4 address (unspecified: none). May be null for an IPv6 responder.
using address_fn = io::ipv4_address (*)(void* ctx) noexcept;

// For a responder over an IPv6 (dual-stack) socket, called with the address context:
// `addresses` fills `out` with the interface's usable IPv6 addresses (not tentative or
// duplicate) and returns how many; `on_link` says whether a source that is neither
// link-local nor mapped IPv4 is on link (null: all are taken; link-local sources always
// are, mapped ones go to config::on_link).
struct ipv6_options {
  std::size_t (*addresses)(void* ctx, std::span<io::ipv6_address> out) noexcept = nullptr;
  bool (*on_link)(void* ctx, const io::ipv6_address& a) noexcept = nullptr;
};

// A DNS-SD service instance (RFC 6763). The strings and TXT data are borrowed: they must
// outlive the responder.
struct service {
  const char* instance = nullptr; // the instance label, UTF-8, may hold dots ("Living room")
  const char* type = nullptr;     // service and protocol labels, "_http._tcp"
  std::uint16_t port = 0;
  // TXT rdata: length-prefixed strings ("\x07path=/a"); empty: one empty string (RFC 6763 6.1).
  std::span<const std::byte> txt = {};
};

enum class state : std::uint8_t { waiting_address, probing, announcing, serving };

// Addresses of the host's records: the A record's (unspecified: none), then the AAAA
// records' in the order the responder writes them (sorted). The span is borrowed: valid
// during the call that passes it.
struct address_list {
  io::ipv4_address v4{};
  std::span<const io::ipv6_address> v6{};
  [[nodiscard]] std::size_t size() const noexcept { return (v4.is_any() ? 0 : 1) + v6.size(); }
  [[nodiscard]] bool empty() const noexcept { return size() == 0; }
};
// A change of the host's records: every address they hold now, and the addresses they
// gained and lost (a new IPv4 address is one gained and one lost).
struct address_change {
  address_list now, added, lost;
};

// What the responder waits on, for an observer with `waiting` (below).
struct wait {
  // The timer between a probe and the next step (config::probe_interval).
  enum class on : std::uint8_t { probe_timer };
  on what = on::probe_timer;
  time::instant until{}; // the step's deadline, on the responder's Timers
};

// Told of every state change, with the current hostname: the composition's boot milestones
// come from here rather than from polling. The default observer compiles away. An observer
// may also have `void addresses_changed(const address_change&, const char* hostname)
// noexcept`: after each change of the records' addresses, the whole set and what changed,
// before the state change it causes, so a log names why the responder probes and announces
// again. Without it nothing of that is compiled. Likewise an optional
// `void probe_sent(unsigned round, unsigned rounds, const char* hostname) noexcept`: after
// each probe of the hostname sent (round 1 to `rounds`, config::probes; a probe that could
// not be sent is not one, and is sent again). The same holds for `void
// heard(std::span<const std::byte> message, endpoint from) noexcept`, by which a browse_table
// (browse.hpp) shares the responder's socket: each query and each response from port 5353 that
// another host sent to the group. The bytes are valid during the call.
//
// An observer with the three functions below says that other programs of this computer use port
// 5353 too, a system's own responder for one, and that what we send comes back to us:
//   echo echo_of(std::span<const std::byte> message, endpoint from) noexcept
//       whether a message is our own (own_messages.hpp)
//   void sent(std::span<const std::byte> message) noexcept
//       before each message that goes out
//   bool is_own(const address_type& address) noexcept
//       whether this computer has the address on this link, also one beyond our records
// Then the others are heard as other machines are, no unicast answer is asked for or given to
// port 5353 of this computer (15.1: it may reach another program), and the host's name is
// shared by one rule: who answers for it is one, or they say the same. When another program of
// this computer gives the name other addresses of the computer than we do, or not all, we are
// its guest: our services stay, and point at the name, but it alone answers for the addresses.
// A guest asks whether it still does, and takes the name when nobody answers.
//
// Such an observer may also have `bool is_computers(const char* hostname) noexcept`: whether the
// computer itself has this name. Then the system's own responder has the first say. It may start
// in the same second, and may know fewer of the addresses than we do; it would take ours for a
// conflict, and rename the computer. So we begin as its guest: we say no address, not in a probe
// either, and ask who has the name. When nobody has answered after seven seconds we take it, and
// when the system's responder comes later we are its guest again.
//
// An observer with `unsigned agree(std::size_t which, unsigned renames) noexcept` keeps the
// names of several responders alike, one on each link of a computer (14): it is told how often
// this one has renamed the host (0) or service `which` - 1, and gives the highest count of all.
// A responder that is behind says goodbye and takes the later name. Whoever raises the count
// calls address_changed() on the others, so that they ask at once.
//
// An observer with `void look_for_sleep() noexcept` is called whenever the responder has waited,
// before it says anything. If the computer slept meanwhile it calls link_changed(true): then the
// name is asked for again (8), and a question that came first is not answered. It calls that too
// when the computer wakes and no message comes.
//
// An observer with `void waiting(const wait&) noexcept` and `void waited() noexcept` is told what
// the responder waits on (decision 0244 amendment A4): after each probe of the hostname (after its
// probe_sent), the probe interval's timer until the next probe or the announcement, with the
// deadline of that step (also when the probe's send fails: the step sends its round again); and
// `waited` as each step falls due, before it acts (also with no wait told: the observer ignores
// that). A state change ends a wait too.
struct no_observer {
  void state_changed(state, const char*) noexcept {}
};

struct responder_stats {
  std::uint64_t received = 0, queries = 0, answered_multicast = 0, answered_unicast = 0,
                legacy_unicast = 0, suppressed = 0, rate_limited = 0, probes = 0, announcements = 0,
                conflicts = 0, malformed = 0, tiebreaks_lost = 0, reprobes = 0, goodbyes = 0,
                nsec_answers = 0, ignored = 0, deferred = 0, refreshed = 0;
  std::uint64_t receive_errors = 0;  // receives that failed (not by deadline or stop)
  std::uint64_t no_buffer = 0;       // run() ended: no receive buffer (at start, or after a throw)
  std::uint64_t send_failures = 0;   // messages not sent: no free buffer, or the socket failed
  std::uint64_t service_renames = 0; // a service instance renamed after a conflict
};

namespace detail {
// The addresses the host's records hold: an IPv4 responder's, and a dual-stack one's (the
// IPv6 ones sorted, so that two sets compare equal when they hold the same addresses).
struct v4_addresses {
  io::ipv4_address v4{};
  [[nodiscard]] bool empty() const noexcept { return v4.is_any(); }
  bool operator==(const v4_addresses&) const = default;
};
struct dual_addresses {
  io::ipv4_address v4{};
  std::array<io::ipv6_address, max_ipv6_addresses> v6{};
  std::uint8_t n6 = 0;
  [[nodiscard]] bool empty() const noexcept { return v4.is_any() && n6 == 0; }
  bool operator==(const dual_addresses&) const = default;
};
struct no_ipv6_options {};

// Whether another program of this computer answers for the host's name, and when it is asked
// again. For an observer with `echo_of`.
struct guest_state {
  bool active = false;
  bool unanswered = false; // since it began as one: nobody has said yet that the name is theirs
  std::uint32_t ttl = 0;   // of the other's records in seconds; 0: not heard yet
  time::instant since{};   // when they were last heard
  int asks = 0;            // sent since then
  time::instant due{};     // of the next one; after the last, when the name is taken
};
struct no_guest_state {};

// Service records as a mask: four bits per service (PTR, SRV, TXT, and the enumeration
// PTR), and the instance names that get an NSEC. Empty without services.
struct service_plan {
  std::uint32_t recs = 0, extra = 0;
  std::uint8_t nsec = 0; // bit s: the NSEC of service s's instance name
  [[nodiscard]] bool empty() const noexcept { return recs == 0 && nsec == 0; }
};
struct no_service_plan {
  [[nodiscard]] static bool empty() noexcept { return true; }
};
// One service's names and state.
struct service_entry {
  const service* def = nullptr;
  char label[64]{}; // the instance label now (renamed after conflicts)
  unsigned renames = 0;
  dns::name type_name{};          // _http._tcp.local
  dns::name instance{};           // <label>._http._tcp.local
  dns::name announced_instance{}; // the name the announced records carry
  bool lists_type = false;        // first of its type: owns the enumeration PTR
};
template <std::size_t N>
struct service_table {
  std::array<service_entry, N> s{};
  std::size_t n = 0;
  dns::name enumeration{};        // _services._dns-sd._udp.local
  time::instant last[2][4 * N]{}; // the last multicast of each service record, per family
  bool running = false;           // set_services is refused while run() runs
};
struct no_services {};
} // namespace detail

// `Frames`: where the responder's coroutine frames come from, any allocator of the family
// (decision 0040), the default pool by default; a stateful one must outlive the responder.
// `MaxServices`: how many DNS-SD service instances it can advertise (0: none, and no code or
// storage for them).
//
// The member functions' bodies are in detail/responder_impl.hpp (setup, probing,
// announcing and the records written) and detail/responder_answer.hpp (a received message
// and its answer), included at the end.
template <io::datagram_socket Socket, io::timer_service Timers, class Observer = no_observer,
          class Frames = vtr::alloc::default_pool, std::size_t MaxServices = 0>
class responder {
  static_assert(vtr::frame_allocator_source<Frames>);
  static_assert(MaxServices <= 8, "four bits per service in a 32-bit mask");

public:
  using lives_on_network = void; // net::needs_network
  using endpoint = typename Socket::endpoint_type;
  using address_type = typename endpoint::address_type;
  static constexpr bool dual_stack = std::is_same_v<endpoint, io::ipv6_endpoint>;
  static constexpr bool with_services = MaxServices > 0;
  static_assert(dual_stack || std::is_same_v<endpoint, io::ipv4_endpoint>);
  // Whether the observer says that other programs of this computer use the port (no_observer).
  static constexpr bool shares_computer =
      requires(Observer& o, std::span<const std::byte> message, const endpoint& from) {
        { o.echo_of(message, from) } -> std::same_as<echo>;
      };

  // Over an IPv4 socket.
  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, void* ctx, const config& c,
            Observer obs = {}, Frames& frames = vtr::default_frames) noexcept
    requires(!dual_stack)
      : responder(s, t, pool, addr, {}, ctx, c, obs, frames, 0) {}
  // Over a dual-stack IPv6 socket: `addr` may be null (no IPv4 address, no A record).
  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, ipv6_options v6, void* ctx,
            const config& c, Observer obs = {}, Frames& frames = vtr::default_frames) noexcept
    requires(dual_stack)
      : responder(s, t, pool, addr, v6, ctx, c, obs, frames, 0) {}

  // The service instances to advertise, before run(). False (and none kept) if there are
  // more than MaxServices, a field is missing, a name does not fit (an instance label over
  // 63 bytes, a name over 255), message_size() is over message_room(), or run() runs.
  bool set_services(std::span<const service> list) noexcept
    requires(with_services);
  // The size of the largest message that cannot be divided: the probe for one name, which
  // proposes all of its records (8.2), the name at its longest after renames. A long TXT is
  // what makes one large. Everything else goes out as as many messages as it needs.
  [[nodiscard]] std::size_t message_size(std::span<const service> list) const noexcept
    requires(with_services)
  {
    return message_size(name_, list);
  }
  // The same for a responder that is not made yet, with its host's name, "coffee.local".
  [[nodiscard]] static std::size_t message_size(const dns::name& hostname,
                                                std::span<const service> list) noexcept
    requires(with_services);
  // What one message may hold: a packet of config::mtu, or the pool's buffer if that is less.
  [[nodiscard]] std::size_t message_room() const noexcept
    requires(with_services)
  {
    constexpr std::size_t headers = (dual_stack ? 40 : 20) + 8; // IPv6's or IPv4's, and UDP's
    return std::min<std::size_t>(pool_->buffer_size(), cfg_.mtu > headers ? cfg_.mtu - headers : 0);
  }
  // Service `i`'s instance label now (after renames), or null.
  [[nodiscard]] const char* instance_name(std::size_t i) const noexcept
    requires(with_services)
  {
    return i < svc_.n ? svc_.s[i].label : nullptr;
  }

  [[nodiscard]] const char* hostname() const noexcept { return label_; } // current, without .local
  [[nodiscard]] state current() const noexcept { return state_; }
  // Whether another program of this computer answers for the name's addresses (no_observer).
  [[nodiscard]] bool guest() const noexcept {
    if constexpr (shares_computer)
      return guest_.active;
    else
      return false;
  }
  // Whether it began as a guest, for the name is the computer's own, and nobody has answered for
  // the name yet. The observer's `state_changed` is called when somebody has.
  [[nodiscard]] bool awaits_holder() const noexcept {
    if constexpr (shares_computer)
      return guest_.active && guest_.unanswered;
    else
      return false;
  }
  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }
  [[nodiscard]] const responder_stats& stats() const noexcept { return stats_; }

  // The composition reports link state. On link return the name is probed and announced
  // again (RFC 6762 13: the host may now share a link with another owner of the name).
  void link_changed(bool up) noexcept {
    if (up) {
      relink_ = true;
      address_changed();
    }
  }
  // The address may have changed: the responder reads it at once instead of at its next
  // poll (config::address_poll).
  void address_changed() noexcept {
    if (wake_)
      wake_->request_cancel();
  }

  // Has the name until `stop`, then says goodbye for what it announced, if the host still has
  // an address to say it from: end this run before the address goes. One run at a time.
  // Run again after it has ended, it starts anew whatever the address: probes, announces and
  // says goodbye; a name (and an instance name) taken after a conflict stays the one it
  // tries. The counters go on. Returns at once for an invalid hostname and when no receive
  // buffer is to be had (no_buffer).
  //
  // Throws: `out_of_space` (`no_space`) when the frame allocator refuses a frame, and what
  // the socket throws, or the code of an io::legacy one, which refuses the TTL of 255 at the
  // start (11) included. No goodbye is said then; the responder may run again.
  vtr::task<void> run(io::cancel_token stop);

private:
  using address_set = std::conditional_t<dual_stack, detail::dual_addresses, detail::v4_addresses>;
  using v6_options = std::conditional_t<dual_stack, ipv6_options, detail::no_ipv6_options>;
  using svc_plan = std::conditional_t<with_services, detail::service_plan, detail::no_service_plan>;
  using svc_storage =
      std::conditional_t<with_services, detail::service_table<MaxServices>, detail::no_services>;
  using svc_mask = std::uint32_t;

  responder(Socket& s, Timers& t, buffer_pool& pool, address_fn addr, v6_options v6, void* ctx,
            const config& c, Observer obs, Frames& frames, int) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), addr_fn_(addr), addr_ctx_(ctx), cfg_(c), rng_(c.seed),
        observer_(obs), frames_(frames), v6_(v6) {
    set_label(0);
    if constexpr (with_services)
      svc_.enumeration.assign("_services._dns-sd._udp.local");
  }

  // What a message is written with: with services it may take more than one datagram.
  using message_writer = std::conditional_t<with_services, detail::split_writer, dns::writer>;

  // Everything we send, unicast replies included, leaves with IP TTL (hop limit) 255
  // (RFC 6762 11), so a receiver can tell it came from the local link. A socket without
  // per-socket TTL leaves it to its transport (multicast goes out with 255 on the native
  // stack). Throws what the socket throws, and the code that one of io::legacy returns.
  void set_hops() {
    if constexpr (requires { sock_->set_ttl(std::uint8_t{255}); }) {
      if constexpr (std::is_void_v<decltype(sock_->set_ttl(std::uint8_t{255}))>)
        sock_->set_ttl(std::uint8_t{255});
      else if (const auto set = sock_->set_ttl(std::uint8_t{255}); !set)
        io::raise_failure(set.error());
    } else if constexpr (requires { sock_->set_hop_limit(std::uint8_t{255}); }) {
      sock_->set_hop_limit(std::uint8_t{255});
    }
  }

  // The records of our name, as a mask: bit 0 the A record, bit 1 + i the AAAA record of
  // the set's i-th IPv6 address.
  using mask = std::uint8_t;
  static constexpr mask a_bit = 1, aaaa_bits = 0x1e;
  static constexpr unsigned families = dual_stack ? 2 : 1; // 0: IPv4 (mapped), 1: IPv6
  static constexpr unsigned kind_a = 0, kind_aaaa = 1, kind_nsec = dual_stack ? 2 : 1;
  static constexpr unsigned kinds = kind_nsec + 1; // rate-limited separately (RFC 6762 6)
  // Service records: bit 4s + k, k being one of these.
  static constexpr unsigned svc_ptr = 0, svc_srv = 1, svc_txt = 2, svc_enum = 3;
  static constexpr svc_mask svc_bit(std::size_t s, unsigned k) noexcept {
    return svc_mask{1} << (4 * s + k);
  }
  static constexpr svc_mask svc_shared = 0x99999999u; // PTR and enumeration PTR bits
  static constexpr svc_mask svc_ptrs = 0x11111111u, svc_srvs = 0x22222222u;

  static mask records_of(const address_set& s) noexcept {
    mask m = s.v4.is_any() ? 0 : a_bit;
    if constexpr (dual_stack)
      m |= static_cast<mask>(((1u << s.n6) - 1u) << 1);
    return m;
  }
  // The families in which the set has an address, as a mask (bit f: family f).
  static unsigned families_of(const address_set& s) noexcept {
    unsigned f = s.v4.is_any() ? 0u : 1u;
    if constexpr (dual_stack)
      f |= s.n6 != 0 ? 2u : 0u;
    return f;
  }
  static endpoint group_of(unsigned f) noexcept {
    if constexpr (dual_stack)
      return f == 0 ? endpoint{io::ipv6_address::mapped(group), port} : endpoint{group6, port};
    else
      return endpoint{group, port};
  }
  static unsigned family_of(const address_type& a) noexcept {
    if constexpr (dual_stack)
      return a.is_v4_mapped() ? 0u : 1u;
    else
      return 0u;
  }
  static bool is_group(const address_type& a) noexcept {
    if constexpr (dual_stack)
      return a == io::ipv6_address::mapped(group) || a == group6;
    else
      return a == group;
  }
  static constexpr std::size_t header_size = 12; // of a DNS message (RFC 1035 4.1.1)
  static std::size_t count_v6(const address_set& s) noexcept {
    if constexpr (dual_stack)
      return s.n6;
    else
      return 0;
  }
  static unsigned count(mask m) noexcept { return static_cast<unsigned>(std::popcount(m)); }

  // Every service record we have, and service `s`'s.
  svc_mask service_bits(std::size_t s) const noexcept;
  svc_mask all_services() const noexcept;
  std::size_t service_count() const noexcept {
    if constexpr (with_services)
      return svc_.n;
    else
      return 0;
  }

  address_set read_addresses() noexcept;
  // The announced records whose type has no record in `next`: those need a goodbye, the
  // rest are replaced by the cache-flush announcements of `next`.
  mask lost_types(const address_set& next) const noexcept;
  // Our own message: from port 5353 and one of our addresses.
  bool from_self(const endpoint& from) const noexcept;
  // Whether an asker is on our network. Another gets no unicast answer: the group hears it,
  // at the group's rate (11, last paragraph). A neighbour could otherwise name anybody as the
  // asker and have us send them many times what it sends.
  bool on_link(const address_type& a) const noexcept;
  // The index of our IPv6 address with these 16 bytes, or -1.
  int find6(const void* rdata, std::size_t size) const noexcept;
  // Our record matching a received one of our name (its bit), 0 for a type we do not own,
  // or nullopt for a type we own with data that is not ours (a conflict, RFC 6762 9).
  std::optional<mask> ours(const dns::reader::record& rr) const noexcept;

  void set_state(state s) noexcept {
    const bool changed = s != state_;
    state_ = s;
    if (changed)
      observer_.state_changed(s, label_);
  }
  // Starts probing from the first probe; when to send it: `wait` from now.
  time::instant probe_after(time::duration wait) noexcept {
    set_state(state::probing);
    step_ = 0;
    return timers_->now() + wait;
  }
  // A random 0-250 ms, so hosts that start together do not probe in lockstep (8.1).
  time::duration first_probe_delay() noexcept {
    return time::microseconds(rng_.between(0, cfg_.max_initial_probe_delay.count_us()));
  }
  // The link was away, or the computer slept: whether the names are still free is asked again (8,
  // 10.2). When to begin.
  time::instant ask_again() noexcept {
    ++stats_.reprobes;
    begin_host();
    return probe_after(first_probe_delay());
  }
  // An observer with `addresses_changed(change, hostname)` is told of each change of the
  // records' addresses, before the state change it causes.
  static constexpr bool observes_addresses = requires(Observer& o, const address_change& c) {
    o.addresses_changed(c, static_cast<const char*>(nullptr));
  };
  void report_addresses(const address_set& old, const address_set& now) noexcept;
  // An observer with `heard(message, from)` is given the messages of other hosts.
  static constexpr bool observes_messages = requires(
      Observer& o, std::span<const std::byte> message, endpoint from) { o.heard(message, from); };
  // Whether a message is for one who only asks: it went to the group (or the backend does not
  // say), and a response came from port 5353 (6).
  static bool is_for_querier(std::span<const std::byte> message, const endpoint& from,
                             const address_type& to) noexcept {
    return (to.is_any() || is_group(to)) && (!is_response(message) || from.port() == port);
  }
  static bool is_response(std::span<const std::byte> message) noexcept {
    return message.size() > 2 && (message[2] & std::byte{0x80}) != std::byte{0};
  }
  // An observer with `probe_sent(round, rounds, hostname)` is told of each probe sent.
  static constexpr bool observes_probes =
      requires(Observer& o) { o.probe_sent(0u, 0u, static_cast<const char*>(nullptr)); };
  // An observer with `waiting(wait)` and `waited()` is told what the responder waits on.
  static constexpr bool observes_waits = requires(Observer& o, const wait& w) {
    o.waiting(w);
    o.waited();
  };
  // For run() with observes_waits, after a step's send: a step that leaves the responder
  // probing was a probe (act), which waits for the next at `next`, whether its send went out
  // (after probe_sent) or failed (then the next step sends its round again).
  void tell_probe_wait(time::instant next) noexcept {
    if (state_ == state::probing && !guest())
      observer_.waiting({.what = wait::on::probe_timer, .until = next});
  }

  // label_ = hostname, or hostname-(n+1) after n conflicts; name_ = label_.local. With an
  // invalid hostname both stay empty, and run() refuses to start.
  void set_label(unsigned n) noexcept;

  // The instance name: the label as one label (dots and all), then the type name.
  static bool build_instance(detail::service_entry& e) noexcept;
  // `Name (2)`, `Name (3)`, ... (RFC 6763 13 style), the base cut to fit 63 bytes.
  static void rename_service(detail::service_entry& e) noexcept;

  // After a wait: whether the name is to be asked for before a message is taken, since the
  // observer knows that the computer slept meanwhile.
  bool awoke() noexcept {
    if constexpr (requires { observer_.look_for_sleep(); }) {
      observer_.look_for_sleep();
      return relink_;
    } else {
      return false;
    }
  }
  static constexpr bool agrees_names = requires(Observer& o) {
    { o.agree(std::size_t{0}, 0u) } -> std::same_as<unsigned>;
  };
  // The names of ours that another responder has renamed more often: the host's, which every
  // service's SRV names too, or the records of some services.
  struct moved_names {
    bool any = false;
    mask records = 0; // of the old names, announced ones: what the goodbye is for
    svc_mask services = 0;
  };
  moved_names names_moved() noexcept
    requires(agrees_names);
  // Takes the names that all agree on, and says when to probe for them. The goodbye for the old
  // ones has gone out.
  time::instant take_names(const moved_names& moved, time::instant next) noexcept
    requires(agrees_names);

  // Advances probing/announcing; returns when to act next.
  time::instant act(time::instant now) noexcept;

  // Writes the records of `m` from `s` under name `n`, A first, then AAAA in address order.
  static void write_records(message_writer& w, const dns::name& n, const address_set& s, mask m,
                            std::uint16_t cls, std::uint32_t ttl) noexcept;
  static std::span<const std::byte> as_rdata(const dns::name& n) noexcept {
    return {reinterpret_cast<const std::byte*>(n.bytes), n.size};
  }
  // The TXT rdata of a service: its own, or one empty string (RFC 6763 6.1).
  static std::span<const std::byte> txt_of(const service& d) noexcept {
    static constexpr std::byte empty[1] = {std::byte{0}};
    return d.txt.empty() ? std::span<const std::byte>(empty) : d.txt;
  }
  // SRV rdata (RFC 2782): priority 0, weight 0, the port, the host name.
  static std::size_t srv_rdata(std::byte* out, std::uint16_t p, const dns::name& host) noexcept;
  // Writes the service records of `m`. `old`: the announced names (for a goodbye). Unique
  // records (SRV, TXT) take the cache-flush bit when `flush`; `ttl_cap` limits every TTL.
  void write_services(message_writer& w, svc_mask m, bool flush, std::uint32_t ttl_cap,
                      bool old) const noexcept;

  // NSEC (RFC 6762 6.1, RFC 4034 4.1): next name is our own, and the type bitmap holds the
  // types we have: A (window 0, byte 0, bit 1) and AAAA (byte 3, bit 4).
  std::span<const std::byte> nsec_rdata() noexcept;
  // An instance name's NSEC: TXT (byte 2, bit 0) and SRV (byte 4, bit 1).
  std::span<const std::byte> service_nsec_rdata(const dns::name& inst) noexcept;

  // The one block for the frames of what run() awaits, which never overlap (decision 0040).
  using step_frames = vtr::alloc::single_instance_over<Frames>;
  // `step`, to be awaited: `co_await own_frame(handle(...))`. A task awaited at once would
  // have its frame placed in run()'s by Clang, one beside the other for every call, and leave
  // the shared block unused (coro's README, "Elision").
  template <class T>
  static vtr::task<T>&& own_frame(vtr::task<T>&& step) noexcept {
    return static_cast<vtr::task<T>&&>(step);
  }
  // However run() ends, by an exception too: nothing waits, and set_services() is open.
  struct run_end {
    responder* self;
    explicit run_end(responder& of) noexcept : self(&of) {
      if constexpr (with_services)
        of.svc_.running = true;
    }
    run_end(const run_end&) = delete;
    run_end& operator=(const run_end&) = delete;
    ~run_end() {
      self->wake_ = nullptr;
      if constexpr (with_services)
        self->svc_.running = false;
    }
  };

  // TTL 0 for the announced records in `gone` and `services`, so caches drop them within a
  // second (RFC 6762 10.1). No cache-flush bit: the goodbye is about our data only. Nothing
  // goes to a family in which we have no address any more: caches keep those records until
  // their TTL ends.
  vtr::task<void> goodbye(std::allocator_arg_t, step_frames&, mask gone, svc_mask services);

  // A probe or announcement that did not go out (no free buffer, a failing socket) is not
  // counted as sent: its step is taken back, so the next action sends it again. Without
  // this the responder could claim its name having sent no probe (RFC 6762 8.1).
  vtr::task<void> send_pending(std::allocator_arg_t, step_frames&);

  // The names from `first` on whose probe fits in one message: one past the last. Name 0 is
  // the host's, name 1 + s service s's.
  std::size_t probe_until(std::size_t first) const noexcept
    requires(with_services);
  // The size of a probe for the host's name alone, less the header, with a name of `host`
  // bytes, and what an instance's name adds.
  static constexpr std::size_t host_probe_size(std::size_t host, bool a, std::size_t n6) noexcept {
    return host + 4 + (a ? host + 14 : 0) + n6 * (host + 26);
  }
  static constexpr std::size_t service_probe_size(std::size_t instance, std::size_t host,
                                                  std::size_t txt) noexcept {
    return (instance + 4) + (instance + 16 + host) + (instance + 10 + txt); // question, SRV, TXT
  }

  // A function that writes a message, borrowed: it lives until the send has ended. Behind a
  // pointer, so that emit_to() is compiled once and not for each kind of message.
  struct filler {
    template <class Fill>
    explicit filler(Fill& fill) noexcept
        : context(&fill), write([](void* f, message_writer& w) { (*static_cast<Fill*>(f))(w); }) {}
    void* context;
    void (*write)(void*, message_writer&);
  };
  // Sends the message that `fill` writes. True if all of it went out.
  template <class Fill>
  vtr::task<bool> emit(endpoint to, Fill&& fill) {
    return emit_to(to, 0, filler(fill));
  }
  // To the group of every family in `fams`; true if every message went out.
  template <class Fill>
  vtr::task<bool> emit_groups(unsigned fams, Fill& fill) {
    return emit_to(endpoint{}, fams, filler(fill));
  }
  // One frame for either (a coroutine calling another would add one).
  vtr::task<bool> emit_to(endpoint to, unsigned fams, filler fill);

  enum class verdict : std::uint8_t { none, rename, rename_service, reprobe, defer, announce };
  // What run() does next after a verdict that changes no name; `next` is what it had planned.
  time::instant keep_names(verdict means, time::instant next) noexcept;
  // The host has other addresses than before, or none: starts with them. When to probe.
  time::instant begin_with(const address_set& a) noexcept;
  // Until when run() waits for a message: the next thing that is due.
  time::instant wake_time(time::instant next, time::instant now) const noexcept;

  // What an answer holds: host records (`recs`) with the host's NSEC and `extra` as
  // additional data, or the host's NSEC alone (`nsec`, when `recs` is empty); and the
  // service records, their additional records and instance NSECs.
  struct plan {
    mask recs = 0, extra = 0;
    bool nsec = false;
    [[no_unique_address]] svc_plan svc{};
    [[nodiscard]] bool empty() const noexcept { return recs == 0 && !nsec && svc.empty(); }
  };
  struct counts {
    std::uint16_t an, ar;
  };
  static counts answer_counts(const plan& p) noexcept;
  // Answer section: host records or the host's NSEC, service records, instance NSECs;
  // additional: the host's NSEC (with host records), the other host records, the service
  // records' companions. `flush`: the cache-flush bit on unique records; `ttl_cap` limits
  // every TTL (10 for legacy unicast).
  void write_answer(message_writer& w, const plan& p, bool flush, std::uint32_t ttl_cap) noexcept;

  // A record a rival proposes in its probe's authority section (RFC 6762 8.2), A or AAAA.
  struct proposed {
    std::uint16_t type = 0;
    std::uint8_t size = 0;
    std::byte data[16]{};
  };
  static constexpr std::size_t max_rival_records = 8;
  static bool proposed_less(const proposed& a, const proposed& b) noexcept {
    if (a.type != b.type)
      return a.type < b.type;
    const int c = std::memcmp(a.data, b.data, std::min(a.size, b.size));
    return c != 0 ? c < 0 : a.size < b.size;
  }
  // RFC 6762 8.2: both sides' records sorted by class, type and data, compared in turn; the
  // first difference decides, and a side with records left over wins. True if the rival's
  // data is the later (we lose and wait).
  bool rival_wins(std::span<proposed> rival) const noexcept;

  // An SRV record's rdata in uncompressed form (its target name expanded), into `out`; its
  // size, or 0 if it cannot be read.
  static std::size_t canonical_rdata(std::span<const std::byte> msg, const dns::reader::record& rr,
                                     std::byte* out, std::size_t room) noexcept;
  // Whether a received SRV or TXT under service `s`'s instance name holds our data.
  bool same_service_data(std::span<const std::byte> msg, const dns::reader::record& rr,
                         std::size_t s) const noexcept;
  // RFC 6762 8.2 for an instance name: our TXT and SRV against the rival's records of that
  // name, sorted by type and data. True if the rival wins.
  bool service_rival_wins(std::span<const std::byte> msg, std::size_t s,
                          std::span<const dns::reader::record> rival) const noexcept;

  // Whether a rival's probe (its `count` authority records from `at`) wins the tie-break
  // for any of our instance names.
  bool any_service_rival_wins(std::span<const std::byte> msg, std::size_t at,
                              unsigned count) const noexcept;

  // Processes one message and says what it means for our names.
  vtr::task<verdict> handle(std::allocator_arg_t, step_frames&, std::span<const std::byte> msg,
                            endpoint from, address_type to);

  // --- another responder on this computer (detail/responder_guest.hpp) ---------------------

  // What another program of this computer says of our host name: nothing, all of the addresses
  // that we have for it, others of this computer or not all, one of another machine, or that it
  // gives the name up.
  enum class holder : std::uint8_t { nobody, same, differs, stranger, leaves };
  struct holding {
    holder who = holder::nobody;
    std::uint32_t ttl = 0; // the shortest of its records
  };
  holding who_holds(std::span<const std::byte> msg) noexcept;
  // From port 5353 of this computer, and not our own message.
  bool from_here(const endpoint& from) noexcept {
    if constexpr (shares_computer)
      return from.port() == port && observer_.is_own(from.address());
    else
      return false;
  }
  static address_type address_in_record(const dns::reader::record& rr) noexcept {
    if constexpr (dual_stack) {
      if (rr.type == dns::type_aaaa) {
        io::ipv6_address six;
        std::memcpy(six.bytes.data(), rr.rdata.data(), six.bytes.size());
        return six;
      }
      return io::ipv6_address::mapped(io::ipv4_address{load_be32(rr.rdata.data())});
    } else {
      return io::ipv4_address{load_be32(rr.rdata.data())};
    }
  }
  // Whether a message is one that we sent; then it is dropped. One of another program of this
  // computer is judged first, and may make us its guest, or end that. `next`: run()'s.
  bool own_message(std::span<const std::byte> msg, const endpoint& from,
                   time::instant& next) noexcept;
  void judge_other(std::span<const std::byte> msg, time::instant& next) noexcept;
  // Whether a guest asks now. When it has asked in vain, it is one no longer.
  bool guest_asks(time::instant now, time::instant& next) noexcept;
  void leave_guest() noexcept {
    if constexpr (shares_computer)
      guest_.active = guest_.unanswered = false;
  }
  // The other's records were heard, and live for `ttl` seconds (0: it is still probing).
  void become_guest(std::uint32_t ttl) noexcept;
  [[nodiscard]] int last_ask() const noexcept { return guest_.ttl == 0 ? 2 : 4; }
  // An observer with `is_computers(hostname)` says whether the name is the computer's own.
  bool is_computers() noexcept {
    if constexpr (requires { observer_.is_computers(label_); })
      return observer_.is_computers(label_);
    else
      return false;
  }
  // The name is asked for anew: as a guest when it is the computer's own, else for ourselves.
  void begin_host() noexcept;
  void plan_ask() noexcept;
  vtr::task<void> ask_holder(std::allocator_arg_t, step_frames&);
  // The host's records that are ours to publish.
  mask host_records() const noexcept { return guest() ? mask{0} : records_of(address_); }

  // Our service record with the name and the data of a received one, whatever its TTL, or 0.
  svc_mask our_service(std::span<const std::byte> msg,
                       const dns::reader::record& rr) const noexcept;
  // Half the time that our records of a type live: a known answer with less does not count
  // (7.1), and another responder's record with less is corrected (6.6).
  [[nodiscard]] std::uint32_t half_life(std::uint16_t type) const noexcept {
    return (type == dns::type_ptr || type == dns::type_txt ? service_ttl : cfg_.ttl) / 2;
  }

  // The rate-limit kinds of the host part of an answer: its record types, or NSEC.
  static unsigned kinds_of(mask recs, bool nsec) noexcept {
    unsigned k = nsec && recs == 0 ? 1u << kind_nsec : 0u;
    k |= (recs & a_bit) ? 1u << kind_a : 0u;
    if constexpr (dual_stack)
      k |= (recs & aaaa_bits) ? 1u << kind_aaaa : 0u;
    return k;
  }
  void mark_multicast(unsigned fam, mask recs, bool nsec, const svc_plan& sp,
                      time::instant now) noexcept;
  // Every record of the answer was multicast on `fam` within a quarter of its TTL.
  [[nodiscard]] bool multicast_recently(unsigned fam, const plan& p,
                                        time::instant now) const noexcept;

  vtr::task<void> answer_multicast(time::instant now, unsigned fam, plan p, bool probe);

  // One planned answer (a truncated, multi-question or shared-record query); a second plan
  // merges into the first.
  struct deferred_answer {
    bool active = false;
    bool multicast = false; // else unicast to `to`
    std::uint8_t fams = 0;  // the families whose groups a multicast answer goes to
    plan p{};
    time::instant at{};
    endpoint to{};
    address_type querier{};
    bool one_querier = false; // the answer is for `querier` alone: its known answers apply
  };
  // `querier`: the host whose query planned the answer.
  void defer(time::instant at, unsigned fam, std::optional<endpoint> unicast_to, const plan& p,
             const address_type& querier) noexcept;
  vtr::task<void> send_deferred(std::allocator_arg_t, step_frames&, time::instant now);
  time::duration random_between(time::duration lo, time::duration hi) noexcept {
    return lo + time::microseconds(rng_.between(0, (hi - lo).count_us()));
  }

  enum class pending : std::uint8_t { none, probe, announce };

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  address_fn addr_fn_;
  void* addr_ctx_;
  config cfg_;
  random::generator rng_;
  char label_[64]{};
  dns::name name_{};
  unsigned rename_ = 0;
  address_set address_{};
  state state_ = state::waiting_address;
  [[no_unique_address]] Observer observer_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  [[no_unique_address]] v6_options v6_;
  io::cancel_source* wake_ = nullptr; // the current wait's source, for address_changed()
  unsigned step_ = 0;
  pending pending_ = pending::none;
  time::instant last_[families][kinds]{}; // the last multicast of each kind, per family
  time::instant last_multicast_{};        // of any record of ours, on either family
  time::instant last_qu_{}; // our last QU probe: unicast responses are taken until 2 s after
  deferred_answer deferred_{};
  std::byte nsec_bytes_[dns::max_name + 8]{};
  bool announced_ = false; // announced_name_/set_ may be in caches: goodbye due
  bool relink_ = false;    // link came back: probe and announce again
  // Announcements still to send because another responder shortened a record of ours; each
  // announcement that goes out, whatever its reason, takes one away.
  std::uint8_t announcements_owed_ = 0;
  std::uint8_t announced_fams_ = 0;
  dns::name announced_name_{};
  address_set announced_set_{};
  responder_stats stats_{};
  [[no_unique_address]] svc_storage svc_;
  svc_mask announced_services_ = 0;
  std::size_t conflict_service_ = 0;
  [[no_unique_address]] std::conditional_t<shares_computer, detail::guest_state,
                                           detail::no_guest_state> guest_;
};

} // namespace vtr::mdns

#include <vtr/mdns/detail/responder_answer.hpp> // IWYU pragma: export
#include <vtr/mdns/detail/responder_guest.hpp>  // IWYU pragma: export
#include <vtr/mdns/detail/responder_impl.hpp>   // IWYU pragma: export
