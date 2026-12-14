// The native IPv4 and IPv6 stack for one interface (decisions 0019, 0043): Ethernet/ARP,
// IPv4 with ICMP echo and IGMP, IPv6 with neighbor discovery and MLD when the stack_limits
// give it addresses, UDP and TCP sockets over both that satisfy the async-io datagram_socket,
// stream_listener and byte_stream concepts, so consumers cannot tell them from io_uring
// sockets.
//
// The stack is an io::event_source with no dependency on the executor: socket operations
// suspend on intrusive waiters, protocol processing (which runs inside device completions)
// only queues wakeups, and poll() resumes them and services timers. next_deadline() tells
// the run loop when poll() must run again. Frames enter through input() (see
// receive_loop() in device.hpp) and leave through the transmit function the composition
// root attaches (attach_device() there).
#pragma once

#include <array>
#include <bit>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/ip/reassembly.hpp>
#include <vtr/net/detail/ipv6_tables.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

class stack;

inline constexpr std::uint32_t default_tcp_buffer = 16 * 1024;

struct stack_config {
  // The stack's secret, from the platform entropy source. It keys TCP initial sequence
  // numbers (RFC 6528), ephemeral port selection (RFC 6056 algorithm 3), table hashing, SYN
  // cookies, IPv6 flow labels (RFC 6437) and the generator of randomized protocol delays,
  // each under its own derived subkey. random::key has no default: leaving this out of a
  // designated initializer does not compile.
  random::key secret;
  io::mac_address mac{};
  ip::interface_config ip{}; // may start unconfigured (DHCP)
  tcp::config tcp{};
  std::uint32_t tcp_rx_buffer = default_tcp_buffer;
  std::uint32_t tcp_tx_buffer = default_tcp_buffer;
  bool verify_checksums = true;
  // IP header fields of what the stack sends (RFC 1122 3.2.1.7: the TTL is configurable;
  // RFC 9293 MUST-48: the application chooses the Diffserv field, passed unchanged).
  // Multicast and IGMP go out with TTL 1 (RFC 1112 6.1, RFC 2236 2) unless the socket
  // sets its own (mDNS sets 255, RFC 6762 11).
  std::uint8_t ttl = 64;
  std::uint8_t tos = 0; // DSCP and ECN bits of TCP and UDP datagrams
  // ICMP errors we generate (port and protocol unreachable, reassembly time exceeded) are
  // limited by a token bucket (decision 0022).
  unsigned icmp_errors_per_second = 10;
  unsigned icmp_error_burst = 10;
  // The next four bytes sit in what was padding before `neighbors` (8-byte aligned): the
  // configuration is no larger for them (P9R-6; netstack_test "the configuration's small
  // fields sit in padding" checks it on 64-bit targets).
  // SYN cookies (RFC 4987 3.6): a SYN that finds no free connection slot is answered
  // without state instead of evicting the oldest half-open connection; the ACK that
  // returns a valid cookie (within two minutes) takes a slot then. Off: eviction alone
  // (decision 0022).
  bool syn_cookies = true;
  // Neighbor solicitations duplicate address detection sends for each IPv6 address
  // (DupAddrDetectTransmits, RFC 4862 5.1); 0 turns detection off: an address is usable as
  // soon as it is added.
  std::uint8_t ipv6_dad_transmits = 1;
  // Per-core stacks sharing one address (net/steering.hpp): this stack is share
  // `flow_share` of `flow_shares` and takes only ephemeral ports p with
  // p % flow_shares == flow_share, so the replies to what it opens are steered back to it.
  // One share (the default): every ephemeral port.
  std::uint8_t flow_share = 0, flow_shares = 1;
  // Neighbor (ARP) cache: how long an entry is reachable, the request interval and how
  // many requests before giving up (RFC 1122 2.3.2.1: the timeout is configurable).
  ethernet::neighbor_cache<16>::config neighbors{};
  // Challenge ACKs (RFC 5961) across all connections: at most this many per window.
  unsigned challenge_acks_per_window = 10;
  time::duration challenge_ack_window = time::seconds(1);
  // Fragments of one datagram must all arrive within this time (decision 0022).
  time::duration reassembly_timeout = time::seconds(30);
  // How long a connection the application has closed may take to deliver its data and FIN
  // (decision 0065): past it, the application's ABORT (RFC 9293 3.10.5), carried out when
  // a full table needs the slot. max(): none (decision 0064's silent peers only).
  time::duration tcp_orphan_drain_limit = time::duration::max();
};

struct stack_stats {
  std::uint64_t tso_frames = 0; // of tx_frames, those the device cut (segmentation offload)
  std::uint64_t rx_frames = 0, tx_frames = 0, rx_dropped = 0, tx_dropped = 0, bad_ip = 0,
                bad_tcp = 0, bad_udp = 0, fragments_dropped = 0, arp_requests = 0, arp_replies = 0,
                arp_pending_dropped = 0, icmp_echo = 0, udp_queue_drops = 0, tcp_resets_sent = 0,
                tcp_syn_dropped = 0, no_buffer = 0;
  // TCP output held back for want of a frame or of device room (local backpressure: the
  // segment stays with the connection and is sent at the retry), and segments the device
  // refused that went back to their connection.
  std::uint64_t tcp_output_blocked = 0, tcp_segments_refused = 0;
  std::uint64_t device_errors = 0; // receive failures waited out (device_backoff())
  // Path MTU discovery: estimates lowered by ICMP "fragmentation needed" or by TCP
  // black-hole detection, ICMP that would have lowered one below 576 (clamped), and
  // estimates aged out (the interface MTU is tried again).
  std::uint64_t path_mtu_lowered = 0, path_mtu_black_holes = 0, path_mtu_clamped = 0,
                path_mtu_expired = 0;
  // IPv4 options and reassembly.
  std::uint64_t bad_options = 0, source_routed_dropped = 0, fragments_received = 0, reassembled = 0,
                reassembly_timeouts = 0, reassembly_overlaps = 0, reassembly_evictions = 0;
  // Datagrams sent in fragments, their fragments, and those lost for want of a frame.
  std::uint64_t datagrams_fragmented = 0, fragments_sent = 0, fragmentation_failures = 0;
  // Static routes given past the table's size (set_routes).
  std::uint64_t routes_dropped = 0;
  // ICMP.
  std::uint64_t icmp_errors_sent = 0, icmp_errors_rate_limited = 0, icmp_errors_received = 0,
                icmp_errors_ignored = 0, udp_no_port = 0, unknown_protocol = 0;
  // TCP SYN backlog evictions (decision 0022), closed connections whose peer stopped
  // acknowledging reset for a new one on a full table (decision 0064), and challenge ACK
  // throttling (RFC 5961 7).
  std::uint64_t tcp_syn_evicted = 0, tcp_orphans_reset = 0, challenge_acks_suppressed = 0;
  // SYN cookies sent, and ACKs that returned a valid one (a connection made from it).
  std::uint64_t tcp_syn_cookies_sent = 0, tcp_syn_cookies_accepted = 0;
  // IGMP and ARP address defense (RFC 5227 2.4).
  std::uint64_t igmp_reports = 0, igmp_leaves = 0, address_defended = 0, address_conflicts = 0;
  // TCP, summed over every connection (closed ones and those in use when read).
  std::uint64_t tcp_segments_in = 0, tcp_segments_out = 0, tcp_retransmissions = 0,
                tcp_rto_expiries = 0, tcp_fast_retransmits = 0, tcp_out_of_order = 0,
                tcp_ranges_dropped = 0, // out-of-order data forgotten (a range set was full)
      tcp_bad_segments = 0, tcp_keepalive_probes = 0,
                tcp_direct_bytes = 0; // received straight into a waiting reader's lease
  // Connection slots released, and of those: timed out (retransmission or keep-alive),
  // reset or refused by the peer, aborted by us. The rest closed in order (orphans dropped
  // after FIN-WAIT-2 and SYN backlog evictions among them).
  std::uint64_t tcp_closed = 0, tcp_timed_out = 0, tcp_reset_by_peer = 0, tcp_aborted = 0;
};

// The last ICMP error a UDP socket received (RFC 1122 4.1.3.3).
struct udp_error {
  std::uint8_t type = 0, code = 0;
  io::ipv4_endpoint destination{}; // where the offending datagram went
  io::ipv4_address reporter{};
  std::uint16_t mtu = 0; // fragmentation needed: the path MTU to `destination` now
};

// An ICMP error about a datagram a udp6_socket sent: ICMPv6 (`icmp6`), or ICMPv4 for one it
// sent to a mapped address (the address then mapped). `mtu` is the path MTU to
// `destination` after a Packet Too Big (or fragmentation needed).
struct udp6_error {
  std::uint8_t type = 0, code = 0;
  bool icmp6 = true;
  io::ipv6_endpoint destination{};
  io::ipv6_address reporter{};
  std::uint16_t mtu = 0;
};

// The Managed and Other flags of the last router advertisement (`seen`: one came).
struct router_flags6 {
  bool seen = false, managed = false, other = false;
};

struct wake_hook : list_hook {};

// The reply to an echo request (stack::ping).
struct echo_reply {
  io::ipv6_address source{}; // who answered (an IPv4 address mapped)
  std::uint16_t identifier = 0, sequence = 0;
  std::size_t size = 0;   // data bytes, now the lease's region
  bool truncated = false; // the reply carried more than the lease had room for
  time::duration rtt{};   // from the request's send to the reply's arrival
};

// A suspended socket operation.
struct wait_node : wake_hook, io::cancel_registration {
  [[nodiscard]] bool in_wake_list() const noexcept {
    return static_cast<const wake_hook&>(*this).linked();
  }
  std::coroutine_handle<> handle{};
  wait_node** registered = nullptr; // the slot field pointing at this node
  stack* owner = nullptr;
  bool canceled = false;
};

// Table sizes of a stack, chosen by the composition (`sized_stack<limits>`): the tables
// are arrays in the sized_stack, so a composition pays for the slots it asks for. A zero
// leaves that table out (no listeners in a client, no reassembly). Zero connections,
// reassembly slots or groups also leave out that protocol's code: the stack reaches TCP,
// reassembly and IGMP only through hooks the sized_stack picks at compile time, so a
// composition without them links none of their code (with section GC, as every vtr
// build links: footprint-gated by `netstack_udp_only`).
struct stack_limits {
  std::size_t connections = 32; // TCP connection slots (at most 16384); 0: no TCP
  std::size_t listeners = 8;    // TCP listening ports
  std::size_t udp_sockets = 16;
  std::size_t arp_pending = 16; // frames waiting for address resolution
  std::size_t reassembly = 4;   // IPv4 datagrams being reassembled at once; 0: none
  std::size_t path_mtus = 8;    // destinations with a path MTU estimate (RFC 1191)
  std::size_t groups = 4;       // multicast groups joined at once; 0: no IGMP
  std::size_t routes = 4;       // static routes besides the gateway (DHCP option 121)
  // IPv6 (decision 0043): interface addresses, the link-local one among them; 0: no IPv6
  // (none of its tables or code). Neighbor cache entries, and IPv6 groups the application
  // may join at once (join_group6 refuses more); the addresses' solicited-node groups have
  // entries of their own.
  std::size_t ipv6_addresses = 0;
  std::size_t ipv6_neighbors = 8;
  std::size_t ipv6_groups = 4;
  // IPv6 packets being reassembled at once (leases from ipv6_config::reassembly, which
  // serves IPv4 too); at least 1 with IPv6 (RFC 8200 5: a node MUST reassemble).
  std::size_t ipv6_reassembly = 2;
  // The default router list, the on-link prefix list (RFC 4861 5.1; more are counted in
  // `prefixes_ignored`) and the destination cache entries kept: path MTU estimates and
  // redirects (the oldest is evicted, counted in `destinations_evicted`).
  std::size_t ipv6_routers = 2;
  std::size_t ipv6_prefixes = 4;
  std::size_t ipv6_destinations = 8;
};

// IPv6's own configuration (decision 0043), given to the constructor of a sized_stack whose
// limits ask for IPv6, and only to that one.
struct ipv6_config {
  // RFC 7217 5's secret_key: keys the stable interface identifiers, so the link-local and
  // SLAAC addresses are the same after a restart only if this is. Generate it once from the
  // platform entropy source and keep it (RFC 7217 5: set at installation, not per boot); it
  // is not the per-boot stack_config::secret. random::key has no default: leaving it out of
  // a designated initializer does not compile.
  random::key stable_secret;
  // Reassembly (RFC 8200 5: a node MUST accept a 1500-octet packet after reassembly): its
  // leases hold the packets being put together, each at least 1548 bytes (1500 and room
  // for the headers; checked at construction), and serve IPv4's reassembly too
  // (stack::enable_reassembly). A reference: an IPv6 stack without one does not compile.
  buffer_pool& reassembly;
};
// The smallest reassembly lease an IPv6 stack takes: 1500 octets reassembled (RFC 8200 5).
inline constexpr std::uint32_t ipv6_min_reassembly_lease = 1548;

namespace detail {
inline constexpr std::size_t udp_queue = 8;
inline constexpr std::size_t accept_backlog = 8;
// How long a path MTU estimate lasts before the interface MTU is tried again (RFC 1191
// 6.3: about 10 minutes).
inline constexpr time::duration path_mtu_age = time::seconds(600);
// How soon blocked TCP output (no frame, device queue full) is tried again: after 1 ms,
// then twice as long after each retry that is blocked again, up to 64 ms, so a shortage
// that lasts costs about 16 scans a second rather than 1,000. Output that flows resets it.
inline constexpr time::duration tx_retry_delay = time::milliseconds(1);
inline constexpr time::duration tx_retry_max_delay = time::milliseconds(64);
// A failing device's receive is retried after 1 ms, doubling to 1 s (device_backoff()).
inline constexpr time::duration rx_retry_delay = time::milliseconds(1);
inline constexpr time::duration rx_retry_max_delay = time::seconds(1);
// An empty receive pool is retried after 1 ms, doubling to 64 ms (receive_loop).
inline constexpr time::duration rx_pool_max_delay = time::milliseconds(64);

struct handle_id {
  std::uint16_t index = 0xffff;
  std::uint16_t generation = 0;
  [[nodiscard]] bool valid() const noexcept { return index != 0xffff; }
};
} // namespace detail

class tcp_stream;
class tcp_listener;
class udp_socket;

// --- TCP stream: values and throws are concepts.hpp's byte_stream's (README, Errors) ---------
class tcp_stream {
public:
  using endpoint_type = io::ipv4_endpoint;
  tcp_stream() noexcept = default;
  tcp_stream(tcp_stream&& o) noexcept
      : s_(std::exchange(o.s_, nullptr)), id_(std::exchange(o.id_, {})) {}
  tcp_stream& operator=(tcp_stream&& o) noexcept; // closes this one first
  ~tcp_stream() { close(); }

  class read_awaiter;
  class write_awaiter;
  read_awaiter read(vtr::lease l, io::cancel_token t = {}) noexcept;
  // The option (decision 0027) applies when the write takes its whole region: flush sends
  // what Nagle's algorithm would hold; flush_and_shutdown_write queues the FIN before the
  // data goes out, so it rides on the last segment when the window has room. Writes after
  // a shutdown (either form) throw state_conflict (closed).
  write_awaiter write(vtr::lease l, io::cancel_token t = {},
                      io::write_option o = io::write_option::none) noexcept;
  // Sends the lease without copying it into the send ring; it is released once the peer
  // acknowledged its bytes (io::owned_write_stream). At most tcp::send_buffer::max_ranges
  // leases (and copied-write ranges) are outstanding per connection; beyond that it waits.
  write_awaiter write_owned(vtr::lease l, io::cancel_token t = {},
                            io::write_option o = io::write_option::none) noexcept;
  // io::gather_write_stream: the table's unsent ranges are copied into the send ring in
  // order, as far as it has room (a partial write, as write() makes); the option as for
  // write(), once all of them are taken.
  write_awaiter write_gather(vtr::lease l, io::cancel_token t = {},
                             io::write_option o = io::write_option::none) noexcept;
  void shutdown_write(); // Throws: state_conflict (closed) on a closed stream.
  // close(): orderly if all received data was read, otherwise abortive (RST); it finishes
  // in the background. abort() (io::abortable_stream): a reset whatever was read (RFC 9293
  // 3.10.5), unsent data dropped; counted in stack_stats::tcp_aborted.
  void close() noexcept;
  void abort() noexcept;
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
  [[nodiscard]] bool valid() const noexcept { return s_ != nullptr; }
  // Per-connection options (RFC 1122 4.2.3.4, 4.2.3.2, 4.2.3.6): Nagle off, delayed ACK
  // off, keep-alive on. Defaults come from stack_config::tcp.
  void set_nodelay(bool on) noexcept;
  void set_quickack(bool on) noexcept;
  void set_keepalive(bool on) noexcept;
  // IP TTL of this connection's segments (1 to 255); 0 goes back to stack_config::ttl.
  void set_ttl(std::uint8_t ttl) noexcept;
  // Marks everything written so far as urgent (RFC 9293 3.8.5; sent with URG).
  void mark_urgent() noexcept;
  // Readable bytes before the peer's urgent mark, if urgent data is pending.
  [[nodiscard]] std::optional<std::size_t> urgent_offset() const noexcept;

private:
  friend class stack;
  friend class tcp_listener;
  friend class tcp6_stream;
  tcp_stream(stack* s, detail::handle_id id) noexcept : s_(s), id_(id) {}
  stack* s_ = nullptr;
  detail::handle_id id_{};
};

class tcp_stream::read_awaiter {
public:
  read_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t) noexcept
      : s_(s), id_(id), l_(std::move(l)), t_(t) {}
  read_awaiter(const read_awaiter&) = delete;
  ~read_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  io::completion<std::size_t> await_resume();

private:
  stack* s_;
  detail::handle_id id_;
  vtr::lease l_;
  io::cancel_token t_;
  wait_node w_{};
  bool sink_offered_ = false; // the connection may write into l_'s spare region
};

class tcp_stream::write_awaiter {
public:
  write_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t, bool owned,
                io::write_option o, bool gather = false) noexcept
      : s_(s), id_(id), l_(std::move(l)), t_(t), owned_(owned), gather_(gather), opt_(o) {}
  write_awaiter(const write_awaiter&) = delete;
  ~write_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  io::completion<std::size_t> await_resume();

private:
  friend class stack;
  stack* s_;
  detail::handle_id id_;
  vtr::lease l_;
  io::cancel_token t_;
  wait_node w_{};
  bool owned_;
  bool gather_; // l_ holds an io::gather table
  io::write_option opt_;
  // The stack wrote `written_` bytes for this waiter when room appeared (a handoff: a
  // write arriving between the wakeup and the resumption cannot take the room).
  bool done_ = false;
  std::size_t written_ = 0;
};

inline tcp_stream::read_awaiter tcp_stream::read(vtr::lease l, io::cancel_token t) noexcept {
  return {s_, id_, std::move(l), t};
}
inline tcp_stream::write_awaiter tcp_stream::write(vtr::lease l, io::cancel_token t,
                                                   io::write_option o) noexcept {
  return {s_, id_, std::move(l), t, false, o};
}
inline tcp_stream::write_awaiter tcp_stream::write_owned(vtr::lease l, io::cancel_token t,
                                                         io::write_option o) noexcept {
  return {s_, id_, std::move(l), t, true, o};
}
inline tcp_stream::write_awaiter tcp_stream::write_gather(vtr::lease l, io::cancel_token t,
                                                          io::write_option o) noexcept {
  return {s_, id_, std::move(l), t, false, o, true};
}
static_assert(io::owned_write_stream<tcp_stream>);
static_assert(io::gather_write_stream<tcp_stream> && io::abortable_stream<tcp_stream>);

// --- TCP listener -----------------------------------------------------------------------------
class tcp_listener {
public:
  using stream_type = tcp_stream;
  using endpoint_type = io::ipv4_endpoint;
  tcp_listener() noexcept = default;
  tcp_listener(tcp_listener&& o) noexcept : s_(std::exchange(o.s_, nullptr)), index_(o.index_) {}
  tcp_listener& operator=(tcp_listener&& o) noexcept {
    if (this != &o) {
      close();
      s_ = std::exchange(o.s_, nullptr);
      index_ = o.index_;
    }
    return *this;
  }
  ~tcp_listener() { close(); }

  class accept_awaiter {
  public:
    accept_awaiter(stack* s, std::uint16_t index, io::cancel_token t) noexcept
        : s_(s), index_(index), t_(t) {}
    accept_awaiter(const accept_awaiter&) = delete;
    ~accept_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::outcome<tcp_stream> await_resume(); // values: io::is_accept_outcome's

  private:
    io::outcome<tcp_stream> accepted() noexcept; // every code
    stack* s_;
    std::uint16_t index_;
    io::cancel_token t_;
    wait_node w_{};
  };
  accept_awaiter accept(io::cancel_token t = {}) noexcept { return {s_, index_, t}; }
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  void close() noexcept;

private:
  friend class stack;
  friend class tcp6_listener;
  tcp_listener(stack* s, std::uint16_t index) noexcept : s_(s), index_(index) {}
  stack* s_ = nullptr;
  std::uint16_t index_ = 0;
};
static_assert(io::stream_listener<tcp_listener>);

// --- UDP ----------------------------------------------------------------------------------------
class udp_socket {
public:
  using endpoint_type = io::ipv4_endpoint;
  udp_socket() noexcept = default;
  udp_socket(udp_socket&& o) noexcept : s_(std::exchange(o.s_, nullptr)), id_(o.id_) {}
  udp_socket& operator=(udp_socket&& o) noexcept {
    if (this != &o) {
      close();
      s_ = std::exchange(o.s_, nullptr);
      id_ = o.id_;
    }
    return *this;
  }
  ~udp_socket() { close(); }

  class receive_awaiter {
  public:
    receive_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t) noexcept
        : s_(s), id_(id), l_(std::move(l)), t_(t) {}
    receive_awaiter(const receive_awaiter&) = delete;
    ~receive_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<io::datagram_info<>> await_resume() noexcept;

  private:
    stack* s_;
    detail::handle_id id_;
    vtr::lease l_;
    io::cancel_token t_;
    wait_node w_{};
  };
  // Sending never waits: the datagram is built and queued (or dropped) immediately.
  struct send_awaiter {
    io::completion<std::size_t> result;
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::completion<std::size_t> await_resume() noexcept { return std::move(result); }
  };

  receive_awaiter receive_from(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {s_, id_, std::move(l), t};
  }
  send_awaiter send_to(vtr::lease l, io::ipv4_endpoint to, io::cancel_token t = {}) noexcept;
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  // A datagram larger than the path MTU (the interface MTU for broadcast and multicast)
  // goes in fragments with DF clear, up to the IPv4 limit (65507 bytes of data); one that
  // fits goes whole with DF set (path MTU discovery, RFC 1191). With `on`, a larger one is
  // refused with message_too_long instead (the application sizes its datagrams by
  // `take_error()`'s MTU).
  void set_dont_fragment(bool on) noexcept;
  // The peer of a socket from `stack::udp_connect`; any() for one from `udp_bind`.
  [[nodiscard]] io::ipv4_endpoint remote_endpoint() const noexcept;
  // The last ICMP error reported for a datagram this socket sent, if any; clears it.
  std::optional<udp_error> take_error() noexcept;
  // IP TTL of what this socket sends (1 to 255), unicast and multicast alike; 0 goes back
  // to the defaults (stack_config::ttl for unicast and broadcast, 1 for multicast).
  void set_ttl(std::uint8_t ttl) noexcept;
  void close() noexcept;

private:
  friend class stack;
  friend class udp6_socket;
  udp_socket(stack* s, detail::handle_id id) noexcept : s_(s), id_(id) {}
  stack* s_ = nullptr;
  detail::handle_id id_{};
};
static_assert(io::datagram_socket<udp_socket>);

// A dual-stack UDP socket (decision 0043; `stack::udp6_bind`): IPv6 datagrams and IPv4 ones
// on its port, the IPv4 ones reported with mapped addresses (::ffff:a.b.c.d). Sending to a
// mapped address goes over IPv4. Binding a port takes it from both families: a udp_socket
// and a udp6_socket cannot share one. An IPv6 datagram larger than the path MTU goes in
// fragments (RFC 8200 4.5).
class udp6_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  udp6_socket() noexcept = default;

  class receive_awaiter {
  public:
    receive_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t) noexcept
        : s_(s), id_(id), l_(std::move(l)), t_(t) {}
    receive_awaiter(const receive_awaiter&) = delete;
    ~receive_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<io::datagram_info<io::ipv6_endpoint>> await_resume() noexcept;

  private:
    stack* s_;
    detail::handle_id id_;
    vtr::lease l_;
    io::cancel_token t_;
    wait_node w_{};
  };
  receive_awaiter receive_from(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {v4_.s_, v4_.id_, std::move(l), t};
  }
  udp_socket::send_awaiter send_to(vtr::lease l, io::ipv6_endpoint to,
                                   io::cancel_token t = {}) noexcept;
  // The unspecified address (the socket takes every address of the interface) and the port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  // Hop limit (IPv6) and TTL (IPv4) of what it sends; 0: the defaults (the router's hop
  // limit, 1 for multicast).
  void set_hop_limit(std::uint8_t hops) noexcept { v4_.set_ttl(hops); }
  // On: a datagram larger than the path MTU is refused with message_too_long rather than
  // sent in fragments (IPV6_DONTFRAG; DF over IPv4).
  void set_dont_fragment(bool on) noexcept { v4_.set_dont_fragment(on); }
  // The last ICMP error about a datagram this socket sent, once (as udp_socket::take_error).
  std::optional<udp6_error> take_error() noexcept;
  void close() noexcept { v4_.close(); }
  [[nodiscard]] bool valid() const noexcept { return v4_.s_ != nullptr; }

private:
  friend class stack;
  explicit udp6_socket(udp_socket s) noexcept : v4_(std::move(s)) {}
  udp_socket v4_;
};
static_assert(io::datagram_socket<udp6_socket>);

// --- TCP over IPv6 (decision 0043) ------------------------------------------------------------
// A connection seen with IPv6 endpoints: an IPv6 one, or an IPv4 one (from a tcp6_listener
// or tcp6_connect to a mapped address) reported with mapped addresses. Everything but the
// endpoints is the tcp_stream's.
class tcp6_stream {
public:
  using endpoint_type = io::ipv6_endpoint;
  using read_awaiter = tcp_stream::read_awaiter;
  using write_awaiter = tcp_stream::write_awaiter;
  tcp6_stream() noexcept = default;

  read_awaiter read(vtr::lease l, io::cancel_token t = {}) noexcept {
    return s_.read(std::move(l), t);
  }
  write_awaiter write(vtr::lease l, io::cancel_token t = {},
                      io::write_option o = io::write_option::none) noexcept {
    return s_.write(std::move(l), t, o);
  }
  write_awaiter write_owned(vtr::lease l, io::cancel_token t = {},
                            io::write_option o = io::write_option::none) noexcept {
    return s_.write_owned(std::move(l), t, o);
  }
  write_awaiter write_gather(vtr::lease l, io::cancel_token t = {},
                             io::write_option o = io::write_option::none) noexcept {
    return s_.write_gather(std::move(l), t, o);
  }
  void shutdown_write() { s_.shutdown_write(); }
  void close() noexcept { s_.close(); }
  void abort() noexcept { s_.abort(); } // as tcp_stream::abort
  [[nodiscard]] endpoint_type peer_endpoint() const noexcept;
  [[nodiscard]] endpoint_type local_endpoint() const noexcept;
  [[nodiscard]] bool valid() const noexcept { return s_.valid(); }
  void set_nodelay(bool on) noexcept { s_.set_nodelay(on); }
  void set_quickack(bool on) noexcept { s_.set_quickack(on); }
  void set_keepalive(bool on) noexcept { s_.set_keepalive(on); }
  // Hop limit (TTL over IPv4) of its segments; 0: the default.
  void set_hop_limit(std::uint8_t hops) noexcept { s_.set_ttl(hops); }
  void mark_urgent() noexcept { s_.mark_urgent(); }
  [[nodiscard]] std::optional<std::size_t> urgent_offset() const noexcept {
    return s_.urgent_offset();
  }
  // The same connection as a tcp_stream (IPv4 endpoints, any() for an IPv6 one).
  [[nodiscard]] const tcp_stream& v4() const noexcept { return s_; }

private:
  friend class stack;
  friend class tcp6_listener;
  explicit tcp6_stream(tcp_stream s) noexcept : s_(std::move(s)) {}
  tcp_stream s_;
};
static_assert(io::owned_write_stream<tcp6_stream>);
static_assert(io::gather_write_stream<tcp6_stream> && io::abortable_stream<tcp6_stream>);

// A dual-stack listener (`stack::tcp6_listen`): IPv6 connections and IPv4 ones on its port
// (the latter seen with mapped addresses). The port is taken from both families.
class tcp6_listener {
public:
  using stream_type = tcp6_stream;
  using endpoint_type = io::ipv6_endpoint;
  tcp6_listener() noexcept = default;

  class accept_awaiter {
  public:
    accept_awaiter(stack* s, std::uint16_t index, io::cancel_token t) noexcept : a_(s, index, t) {}
    bool await_ready() noexcept { return a_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return a_.await_suspend(h); }
    io::outcome<tcp6_stream> await_resume() {
      auto r = a_.await_resume();
      if (!r)
        return std::unexpected(r.error());
      return tcp6_stream(std::move(*r));
    }

  private:
    tcp_listener::accept_awaiter a_;
  };
  accept_awaiter accept(io::cancel_token t = {}) noexcept { return {l_.s_, l_.index_, t}; }
  // The unspecified address and the port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    const auto e = l_.local_endpoint();
    return e.port() ? io::ipv6_endpoint{io::ipv6_address{}, e.port()} : io::ipv6_endpoint{};
  }
  void close() noexcept { l_.close(); }

private:
  friend class stack;
  explicit tcp6_listener(tcp_listener l) noexcept : l_(std::move(l)) {}
  tcp_listener l_;
};
static_assert(io::stream_listener<tcp6_listener>);

// --- the stack ----------------------------------------------------------------------------------
class stack {
public:
  // Transmits one frame (the lease's active region), taking ownership. `segment_size`, not
  // 0 only for a device with segmentation offload (capabilities().tso_max_frame): the
  // frame is a TCP segment to cut into segments of that many payload bytes
  // (io::segmenting_packet_device).
  using transmit_fn = io::result<void> (*)(void* ctx, vtr::lease frame,
                                           std::uint32_t segment_size) noexcept;

  // A stack is constructed as a sized_stack<limits>, which holds its tables; code that
  // uses one takes `stack&`.
  template <stack_limits L>
  struct storage;
  stack(const stack&) = delete;
  ~stack();
  static constexpr std::size_t tcp_memory_needed(std::size_t connections, std::uint32_t rx,
                                                 std::uint32_t tx) noexcept {
    return connections * (std::size_t{rx} + tx);
  }
  [[nodiscard]] stack_limits limits() const noexcept;

  void attach(transmit_fn fn, void* ctx, io::packet_capabilities caps) noexcept;
  // TCP segmentation offload (TSO): with a device that has it (tso_max_frame, and transmit
  // checksum offload, which it needs), TCP data goes in frames from `large` (each at least
  // a full frame; up to tso_max_frame bytes of it used) holding several segments' worth,
  // which the device cuts. Only when the next hop's link address is known, and only one
  // connection's output at a time; a pool with no frame free means ordinary frames. Call
  // before or after attach; `large` outlives the stack's use of it.
  void use_segmentation(buffer_pool& large) noexcept { tso_pool_ = &large; }
  // One received frame.
  // `l4_checksum_ok`: the device vouches for this frame's TCP/UDP checksum (virtio
  // DATA_VALID, or NEEDS_CSUM for a frame from the same host whose checksum was never
  // computed); the IPv4 header checksum is still verified.
  void input(vtr::lease frame, bool l4_checksum_ok = false) noexcept;

  // event_source
  bool poll() noexcept;
  [[nodiscard]] time::instant next_deadline() const noexcept;

  // Interface addressing. Configuring sends a gratuitous ARP announcement.
  void configure(const ip::interface_config& c) noexcept;
  [[nodiscard]] const ip::interface_config& interface() const noexcept { return cfg_.ip; }
  // Static routes (DHCP option 121) in place of the previous ones: an off-link destination
  // goes by the longest matching prefix, else to the interface's gateway. Keeps up to
  // `stack_limits::routes`; returns how many it kept (the rest are in `routes_dropped`).
  std::size_t set_routes(std::span<const ip::route> r) noexcept;
  [[nodiscard]] std::span<const ip::route> static_routes() const noexcept {
    return routes_.first(route_count_);
  }
  // The neighbor to send to for `dst` (itself on the link, a route's router, the gateway),
  // or any() with no route.
  [[nodiscard]] io::ipv4_address next_hop(io::ipv4_address dst) const noexcept;
  // The interface MTU (DHCP option 26): at most the device's, at least 68 (RFC 791, RFC 2132
  // 5.1: a link may be that small; larger datagrams are fragmented to it); 0 restores the
  // device's. Connections take the new size at once.
  void set_interface_mtu(std::uint16_t mtu) noexcept;
  [[nodiscard]] std::uint16_t interface_mtu() const noexcept { return caps_.mtu; }
  [[nodiscard]] io::mac_address mac() const noexcept { return cfg_.mac; }
  // This stack's share of the ephemeral ports (stack_config::flow_share, flow_shares).
  [[nodiscard]] std::uint8_t flow_share() const noexcept { return cfg_.flow_share; }
  [[nodiscard]] std::uint8_t flow_shares() const noexcept { return cfg_.flow_shares; }
  // Accept and report membership of a multicast group (IGMPv2, RFC 2236): an unsolicited
  // report now and one repeat, delayed random responses to queries, suppression when
  // another member reports first.
  bool join_group(io::ipv4_address g) noexcept;
  // The path MTU to `dst` (RFC 1191): the current estimate, or the interface MTU.
  [[nodiscard]] std::uint16_t path_mtu(io::ipv4_address dst) const noexcept;
  // Leaves a group: stops accepting it and sends a Leave to 224.0.0.2 if we were the last
  // host to report it (no Leave while an IGMPv1 querier is present).
  void leave_group(io::ipv4_address g) noexcept;
  // RFC 5227 address probe: sends an ARP probe for `a`. probe_conflict() reports whether
  // another host claimed `a` (or probed for it) since the first probe of the series;
  // a series ends with end_probe() or a probe for another address.
  void probe_address(io::ipv4_address a) noexcept;
  void end_probe() noexcept;
  [[nodiscard]] bool probe_conflict() const noexcept { return probe_conflict_; }
  // RFC 5227 2.4 ongoing defense of the configured address: the first conflicting ARP is
  // answered by one announcement (policy b); a second within 10 s means the address is
  // lost. The stack then resets its TCP connections, stops using the address (it is
  // unconfigured) and calls the hook, for the configuring agent (DHCP) to start again.
  // address_lost() turns true and stays true until the next configure().
  [[nodiscard]] bool address_lost() const noexcept { return address_lost_; }
  void set_address_lost_hook(void (*fn)(void* ctx) noexcept, void* ctx) noexcept {
    lost_hook_ = fn;
    lost_ctx_ = ctx;
  }

  // IPv6 (decision 0043), for a stack whose limits give it IPv6 addresses; without, these
  // do nothing and report nothing. Once a device is attached the stack forms a link-local
  // address (an RFC 7217 identifier), checks it with DAD, solicits routers, and forms an
  // address for each autonomous prefix they advertise (SLAAC, RFC 4862).
  [[nodiscard]] bool has_ipv6() const noexcept { return hooks_->v6_tables != nullptr; }
  [[nodiscard]] std::span<const v6::address_slot> ipv6_addresses() noexcept;
  // A static address whose prefix is on the link; it is used once DAD passes. False
  // without IPv6 or a free slot.
  bool add_ipv6_address(const io::ipv6_address& a, std::uint8_t prefix_length = 64) noexcept;
  // The link-local address once DAD passed; any() before (or without IPv6).
  [[nodiscard]] io::ipv6_address ipv6_link_local() noexcept;
  // The source for `dst` (RFC 6724 5 for one interface: the same address, then matching
  // scope, then preferred over deprecated); any() when there is none.
  [[nodiscard]] io::ipv6_address ipv6_source_for(const io::ipv6_address& dst) noexcept;
  // Whether `a` is on the link: link-local, in an on-link prefix (RFC 4861 6.3.4) or one of
  // our static addresses' prefixes, or redirected to itself. False without IPv6.
  [[nodiscard]] bool ipv6_on_link(const io::ipv6_address& a) noexcept;
  // Listen to an IPv6 multicast group, reporting it with MLDv2 (RFC 3810); counted, so
  // joins and leaves pair up.
  bool join_group6(const io::ipv6_address& g) noexcept;
  void leave_group6(const io::ipv6_address& g) noexcept;
  [[nodiscard]] const v6::stats* ipv6_stats() noexcept;
  [[nodiscard]] std::span<const v6::neighbor> ipv6_neighbors() noexcept;
  [[nodiscard]] std::span<const v6::router> ipv6_routers() noexcept;
  // From router advertisements: Cur Hop Limit, the link MTU, the solicitation timers.
  [[nodiscard]] std::uint8_t ipv6_hop_limit() noexcept;
  // BaseReachableTime, ReachableTime (drawn from it) and RetransTimer, in ms (RFC 4861 6.3.2);
  // zeros without IPv6.
  struct nd_times {
    std::uint32_t base_reachable_ms = 0, reachable_ms = 0, retrans_ms = 0;
  };
  [[nodiscard]] nd_times ipv6_nd_times() noexcept;
  [[nodiscard]] std::uint16_t ipv6_link_mtu() noexcept;
  // The path MTU estimate to `dst` (RFC 8201); 0 without IPv6.
  [[nodiscard]] std::uint16_t ipv6_path_mtu(const io::ipv6_address& dst) noexcept;
  // An address with lifetimes (a DHCPv6 lease, RFC 8415 18.2.10.1): added tentative, DAD
  // checking it, or, if it is already ours, its lifetimes updated. False without IPv6, for a
  // link-local, multicast or unspecified address, an address SLAAC made or DAD refused, or
  // a full table.
  bool set_ipv6_address(const io::ipv6_address& a, std::uint8_t prefix_length,
                        time::instant preferred_until, time::instant valid_until) noexcept;
  // Removes an address added by add_ipv6_address or set_ipv6_address (not the link-local).
  bool remove_ipv6_address(const io::ipv6_address& a) noexcept;
  // The slot of address `a` (its state: tentative, duplicate, ...), or null.
  [[nodiscard]] const v6::address_slot* find_ipv6_address(const io::ipv6_address& a) noexcept;
  // What the last router advertisement said about DHCPv6 (RFC 4861 4.2): zero without one.
  [[nodiscard]] router_flags6 ipv6_router_flags() noexcept;
  // Called (from the stack's input) when the first router advertisement comes and whenever
  // its Managed or Other flag changes; for the DHCPv6 client (net::report_router_flags).
  void set_router_flags_hook(void (*fn)(void* ctx) noexcept, void* ctx) noexcept;

  // Enables IPv4 reassembly into leases from `pool`; each lease bounds the largest datagram
  // (capacity minus 20 header bytes). Without it, fragments are dropped and counted.
  void enable_reassembly(buffer_pool& pool) noexcept { reasm_pool_ = &pool; }

  // Sockets. A UDP socket on `port` (0: an ephemeral one, RFC 6056) takes datagrams from
  // every source; one connected to `peer` takes only those from its address and port, and
  // ahead of an unconnected socket on the same port, so sockets may share a port with
  // different peers (a resolver's queries to several servers, a client beside a server).
  // ICMP errors go to the socket whose datagram they quote. address_in_use: the port (and
  // peer) taken; for port 0, no ephemeral port free.
  io::result<udp_socket> udp_bind(std::uint16_t port) noexcept;
  // A dual-stack socket on `port` (0: an ephemeral one); unsupported without IPv6.
  io::result<udp6_socket> udp6_bind(std::uint16_t port) noexcept;
  io::result<udp_socket> udp_connect(io::ipv4_endpoint peer, std::uint16_t port = 0) noexcept;
  // Throws: state_conflict (address_in_use), out_of_space with every listener slot taken.
  tcp_listener tcp_listen(std::uint16_t port);
  class connect_awaiter;
  connect_awaiter tcp_connect(io::ipv4_endpoint to, io::cancel_token t = {}) noexcept;
  // TCP over IPv6 (decision 0043): a dual-stack listener (invalid_argument (unsupported)
  // without IPv6); a connection to an IPv6 address, or over IPv4 to a mapped one.
  tcp6_listener tcp6_listen(std::uint16_t port);
  class connect6_awaiter;
  connect6_awaiter tcp6_connect(io::ipv6_endpoint to, io::cancel_token t = {}) noexcept;

  // Echo requests (RFC 1122 3.2.2.6 and RFC 4443 4.1, both SHOULD: an application interface
  // for them). Sends an Echo Request to `to` (ICMPv6 to an IPv6 address; ICMP to an IPv4
  // one, given mapped or as is) with `identifier`, `sequence` and the lease's active region
  // as its data, and waits for the reply that matches it: the same identifier and sequence,
  // from `to` (any source when `to` is multicast or broadcast; the first reply then). The
  // reply's data replaces the lease's region (`truncated` when it had no room for all),
  // and `rtt` is the time from the request's send to the reply's arrival on the stack's
  // clock. No reply ends only with the token: canceled (a deadline gives the timeout).
  // Errors before sending: unsupported (IPv6 on a stack without it), address_unavailable
  // (no source address), network_unreachable (no route), message_too_long (over 65535
  // bytes), no_buffer_space (no frame). Requests that do not fit the path MTU go in
  // fragments. Several may wait at once; a reply that matches none is dropped.
  class ping_awaiter;
  ping_awaiter ping(io::ipv6_address to, std::uint16_t identifier, std::uint16_t sequence,
                    vtr::lease data, io::cancel_token t = {}) noexcept;
  ping_awaiter ping(io::ipv4_address to, std::uint16_t identifier, std::uint16_t sequence,
                    vtr::lease data, io::cancel_token t = {}) noexcept;

  // Resumes the caller at the next poll() (used to retry after buffer exhaustion).
  struct tick_awaiter {
    stack* s;
    wait_node w{};
    explicit tick_awaiter(stack* st) noexcept : s(st) {}
    tick_awaiter(const tick_awaiter&) = delete;
    ~tick_awaiter() { unregister_waiter(w); }
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      w.handle = h;
      s->wake_list_.push_back(w);
    }
    void await_resume() const noexcept {}
  };
  tick_awaiter next_poll() noexcept { return tick_awaiter(this); }

  // Resumes the caller after a delay, on the stack's own clock, for the device's receive
  // loop, so neither a failing device nor an empty receive pool is spun on. After a device
  // error (counted in `device_errors`) the delay is 1 ms, doubling on each error up to 1 s
  // and back to 1 ms once a frame arrives (input()); for an empty pool it is the caller's
  // `delay`. One waiter at a time (the stack serves one interface).
  struct backoff_awaiter {
    stack* s;
    time::duration delay; // zero: a device error
    wait_node w{};
    backoff_awaiter(stack* st, time::duration d) noexcept : s(st), delay(d) {}
    backoff_awaiter(const backoff_awaiter&) = delete;
    ~backoff_awaiter() { s->end_device_backoff(w); }
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      w.handle = h;
      s->start_device_backoff(w, delay);
    }
    void await_resume() const noexcept {}
  };
  backoff_awaiter device_backoff() noexcept { return {this, time::duration::zero()}; }
  backoff_awaiter rx_pool_backoff(time::duration delay) noexcept { return {this, delay}; }

  // Folds in counters kept elsewhere (the challenge ACK limiter, live connections).
  [[nodiscard]] const stack_stats& stats() const noexcept;
  [[nodiscard]] time::instant now() const noexcept { return clock_.now(); }
  [[nodiscard]] std::size_t connections_in_use() const noexcept;
  // Pings waiting for their replies (a diagnostic: a finished ping is no longer counted).
  [[nodiscard]] std::size_t pings_waiting() const noexcept;
  // Calls fn(const tcp::connection&, local, remote) for every connection slot in use
  // (diagnostics and telemetry; does not change anything).
  template <class F>
  void for_each_connection(F&& fn) const {
    for (const auto& c : conns_)
      if (c.in_use)
        fn(c.c, c.local, c.remote);
  }
  // Diagnostics for tests.
  [[nodiscard]] const tcp::connection* connection_for(const tcp_stream& s) const noexcept;
  [[nodiscard]] tcp::seq isn_for(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept {
    return make_isn(local, remote);
  }
  [[nodiscard]] std::uint16_t next_ephemeral_port(io::ipv4_endpoint to) noexcept {
    return ephemeral_port(to);
  }
  // The flow label this stack gives an IPv6 flow (0 without IPv6).
  [[nodiscard]] std::uint32_t ipv6_flow_label(const io::ipv6_address& src,
                                              const io::ipv6_address& dst, std::uint8_t protocol,
                                              std::uint16_t sport, std::uint16_t dport) noexcept {
    return has_ipv6() ? flow_label6(src, dst, protocol, sport, dport) : 0;
  }

private:
  friend class tcp_stream;
  friend class tcp_listener;
  friend class udp_socket;
  friend class udp6_socket;
  friend class tcp6_stream;
  friend class tcp6_listener;

  struct conn_slot {
    tcp::connection c;
    io::ipv4_endpoint local{}, remote{};
    std::uint16_t generation = 0;
    std::int16_t listener = -1;
    time::instant opened{}; // when taken (SYN eviction order); once closed, when closed
    time::instant timer_at = time::instant::max(); // its key in the timer heap
    std::int16_t heap_pos = -1;                    // index in timer_heap_, -1 if not there
    bool indexed = false;                          // in the 4-tuple index
    bool in_use = false;
    bool attached = false;       // an application handle refers to it
    bool queued = false;         // in a listener's accept backlog
    bool connecting = false;     // a connect_awaiter still refers to it
    bool output_blocked = false; // has output waiting for a frame or device room
    std::uint8_t ttl = 0;        // tcp_stream::set_ttl; 0: stack_config::ttl
    // An IPv6 connection: its addresses are in the IPv6 tables' `conns`, `local` and
    // `remote` hold only the ports; it is in the 4-tuple index under a hash of its IPv6
    // four-tuple (padding: no cost).
    bool v6 = false;
    std::uint16_t index_home = 0; // its home bucket in the 4-tuple index (padding)
    wait_node* reader = nullptr;
    wait_node* writer = nullptr;
    tcp_stream::write_awaiter* write_op = nullptr; // the waiting writer, valid while `writer`
    bool writer_owned = false; // the writer waits for a send range, not ring space
    // Leases lent to the send buffer, indexed by token.
    vtr::lease lent[tcp::send_buffer::max_ranges];
    wait_node* connector = nullptr;
  };
  struct listener_slot {
    std::uint16_t port = 0;
    bool in_use = false;
    bool v6 = false; // a tcp6_listener's: takes IPv6 SYNs too (padding)
    std::uint16_t backlog[detail::accept_backlog]{};
    std::uint8_t head = 0, count = 0;
    wait_node* acceptor = nullptr;
  };
  struct datagram {
    vtr::lease frame; // active region is the payload
    io::ipv4_endpoint source{};
    io::ipv4_address destination{};
    // An IPv6 datagram: its addresses are in the headroom just before the payload (in
    // padding: no cost).
    bool v6 = false;
  };
  struct udp_slot {
    io::ipv4_endpoint peer{}; // udp_connect: the only source taken (any(): every source)
    std::uint16_t port = 0;
    std::uint16_t generation = 0;
    bool in_use = false;
    std::uint8_t ttl = 0;       // udp_socket::set_ttl; 0: the defaults (in padding: no cost)
    bool dont_fragment = false; // udp_socket::set_dont_fragment (in padding too)
    bool v6 = false;            // a udp6_socket's: takes IPv6 datagrams too (padding)
    datagram queue[detail::udp_queue]{};
    std::uint8_t head = 0, count = 0;
    wait_node* reader = nullptr;
    udp_error error{};
    bool has_error = false;
  };
  struct reasm_slot {
    vtr::lease buf; // 20-byte IPv4 header, then the payload being reassembled
    io::ipv4_address source{}, destination{};
    std::uint16_t id = 0;
    std::uint8_t protocol = 0;
    time::instant deadline = time::instant::max();
    ip::fragment_tracker tracker{};
  };
  struct group_slot {
    io::ipv4_address group{};
    time::instant report_at = time::instant::max(); // pending (delayed or repeat) report
    bool last_reporter = false;
  };
  struct pending_frame {
    vtr::lease frame; // complete Ethernet frame missing only the destination MAC
    io::ipv4_address next_hop{};
  };
  struct path_mtu_entry {
    io::ipv4_address dst{};
    std::uint16_t mtu = 0; // 0: unused
    time::instant expires = time::instant::max();
  };
  // The tables, in storage the sized_stack owns.
  struct tables {
    std::span<conn_slot> conns;
    std::span<std::int16_t> conn_index;  // a power of two, at least twice conns
    std::span<std::uint16_t> timer_heap; // as many as conns
    std::span<std::uint16_t> due;        // as many as conns (scratch for service_timers)
    std::span<listener_slot> listeners;
    std::span<udp_slot> udps;
    std::span<pending_frame> pending;
    std::span<reasm_slot> reasm;
    std::span<path_mtu_entry> path_mtus;
    std::span<group_slot> groups;
    std::span<ip::route> routes;
  };
  // The optional protocols. The core calls them only through this table; a null entry
  // means the protocol is left out (TCP segments then draw ICMP protocol unreachable,
  // fragments are dropped and counted, IGMP is ignored as an unknown protocol).
  struct protocol_hooks {
    void (*tcp_input)(stack&, const ip::parsed&) noexcept = nullptr;
    void (*tcp_timers)(stack&, time::instant) noexcept = nullptr;
    void (*tcp_retry_output)(stack&) noexcept = nullptr;
    void (*tcp_abort_all)(stack&) noexcept = nullptr;
    // True when the error concerned a connection (handled or counted as ignored).
    bool (*tcp_icmp_error)(stack&, const ip::icmp::error_info&, io::error, bool hard,
                           bool frag_needed, std::uint16_t reported) noexcept = nullptr;
    void (*tcp_path_mtu)(stack&, io::ipv4_address) noexcept = nullptr;
    void (*tcp_stats)(const stack&, stack_stats&) noexcept = nullptr; // live connections
    void (*reasm_input)(stack&, const ip::parsed&) noexcept = nullptr;
    void (*reasm_expire)(stack&, time::instant) noexcept = nullptr;
    void (*igmp_input)(stack&, const ip::parsed&) noexcept = nullptr;
    void (*igmp_service)(stack&, time::instant) noexcept = nullptr;
    // IPv6: its tables (in the sized_stack), a frame of ethertype 0x86dd, its timers and
    // their next deadline, and the start once a device is attached.
    v6::view (*v6_tables)(stack&) noexcept = nullptr;
    void (*v6_input)(stack&, vtr::lease&, std::span<const std::byte>, bool) noexcept = nullptr;
    void (*v6_service)(stack&, time::instant) noexcept = nullptr;
    time::instant (*v6_deadline)(stack&) noexcept = nullptr;
    void (*v6_start)(stack&) noexcept = nullptr;
    // TCP over IPv6: a segment, and a connection's output.
    void (*v6_tcp_input)(stack&, const ip::v6::parsed&,
                         std::span<const std::byte>) noexcept = nullptr;
    void (*v6_tcp_flush)(stack&, conn_slot&) noexcept = nullptr;
    bool (*v6_tcp_icmp_error)(stack&, const ip::icmp6::error_info&) noexcept = nullptr;
    void (*v6_tcp_path_mtu)(stack&, const io::ipv6_address*) noexcept = nullptr;
    // An address is no longer ours: the connections using it end (RFC 4862 5.5.4).
    void (*v6_tcp_address_removed)(stack&, const io::ipv6_address&) noexcept = nullptr;
    // A connection's advice to IPv6 (service_connections): its path may be broken (R1), or
    // it suspects a black hole (`black_hole`).
    void (*v6_tcp_path_advice)(stack&, conn_slot&, bool black_hole,
                               time::instant) noexcept = nullptr;
    void (*v6_fragment)(stack&, const ip::v6::parsed&, const ip::v6::chain&) noexcept = nullptr;
    void (*v6_reasm_expire)(stack&, time::instant) noexcept = nullptr;
  };

protected:
  // `tcp_memory` must hold tcp_memory_needed(connections, tcp_rx_buffer, tcp_tx_buffer)
  // bytes; `tx_pool` supplies transmit frames (at least 1514 bytes each).
  stack(const stack_config& cfg, time::clock_ref clock, buffer_pool& tx_pool,
        std::span<std::byte> tcp_memory, const tables& t, const protocol_hooks& hooks) noexcept;
  // The hooks for a stack sized by `L`: only the protocols it has slots for.
  template <stack_limits L>
  static const protocol_hooks& hooks_for() noexcept;

public:
  class connect_awaiter {
  public:
    connect_awaiter(stack* s, io::ipv4_endpoint to, io::cancel_token t) noexcept
        : s_(s), to_(to), t_(t) {}
    connect_awaiter(const connect_awaiter&) = delete;
    ~connect_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    // Values: canceled, no_buffer_space (no free connection slot or port). Throws:
    // connection_failure (refused, timed out, unreachable), invalid_argument (the address).
    io::outcome<tcp_stream> await_resume();

  private:
    stack* s_;
    io::ipv4_endpoint to_;
    io::cancel_token t_;
    detail::handle_id id_{};
    io::error early_{};
    bool started_ = false;
    wait_node w_{};
  };
  // tcp6_connect: to an IPv6 address, or over IPv4 to a mapped one.
  class connect6_awaiter {
  public:
    connect6_awaiter(stack* s, io::ipv6_endpoint to, io::cancel_token t) noexcept
        : s_(s), to_(to), t_(t), v4_(s, to.is_v4() ? to.v4() : io::ipv4_endpoint{}, t) {}
    connect6_awaiter(const connect6_awaiter&) = delete;
    ~connect6_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::outcome<tcp6_stream> await_resume(); // as connect_awaiter's

  private:
    stack* s_;
    io::ipv6_endpoint to_;
    io::cancel_token t_;
    connect_awaiter v4_;
    detail::handle_id id_{};
    io::error early_{};
    bool started_ = false;
    wait_node w_{};
  };
  // stack::ping: sends in await_ready, then waits in the stack's list of echo waiters
  // until the reply comes (deliver_echo) or the token is canceled.
  class ping_awaiter {
  public:
    ping_awaiter(stack* s, io::ipv6_address to, std::uint16_t id, std::uint16_t seq, vtr::lease l,
                 io::cancel_token t) noexcept
        : s_(s), to_(to), t_(t), l_(std::move(l)), id_(id), seq_(seq) {}
    ping_awaiter(const ping_awaiter&) = delete;
    ~ping_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<echo_reply> await_resume() noexcept;

  private:
    friend class stack;
    stack* s_;
    io::ipv6_address to_;
    io::cancel_token t_;
    vtr::lease l_;
    std::uint16_t id_, seq_;
    bool done_ = false;
    io::error error_{}; // when not done_ and failed before waiting
    bool failed_ = false;
    time::instant sent_{};
    echo_reply reply_{};
    wait_node w_{};
    wait_node* slot_ = nullptr; // points at w_ while it waits
    // The stack's waiters, singly linked from stack::echo_waiters_ (few wait at once), and
    // the reply input, held here so that the stack names deliver_echo only through a ping.
    ping_awaiter* next_ = nullptr;
    bool listed_ = false;
    void (*input_)(stack&, const io::ipv6_address&, std::span<const std::byte>) noexcept = nullptr;
    void unlist() noexcept;
  };

private:
  // An echo reply for the waiting ping_awaiters. `from` is mapped for ICMP; `msg` the
  // whole message.
  static void deliver_echo(stack& s, const io::ipv6_address& from,
                           std::span<const std::byte> msg) noexcept;
  io::error send_echo(const io::ipv6_address& to, std::uint16_t id, std::uint16_t seq,
                      std::span<const std::byte> data) noexcept;
  void echo_input(const io::ipv6_address& from, std::span<const std::byte> msg) noexcept {
    if (echo_waiters_)
      echo_waiters_->input_(*this, from, msg);
  }
  // The pings waiting for replies: the one field a composition that never pings pays for.
  ping_awaiter* echo_waiters_ = nullptr;

  // wakeups
  void wake(wait_node*& slot_field) noexcept;
  bool register_waiter(wait_node& w, wait_node*& field, std::coroutine_handle<> h,
                       io::cancel_token t) noexcept;
  static void unregister_waiter(wait_node& w) noexcept;
  static void on_cancel(io::cancel_registration* r) noexcept;

  // frames
  vtr::lease new_frame() noexcept;
  // False only when the device refused the frame (its queue is full). `segment_size`: see
  // transmit_fn.
  bool send_frame(vtr::lease f, std::uint32_t segment_size = 0) noexcept;
  // f: IPv4 packet with 14-byte headroom. False only when the device refused it; a frame
  // parked for address resolution, or dropped for want of a route, counts as handed on.
  // A frame for segmentation (`segment_size`) is never parked: refused instead.
  bool send_ipv4(vtr::lease f, io::ipv4_address dst, std::uint32_t segment_size = 0) noexcept;
  // A frame for TCP output of up to `burst` payload bytes (set to 0 when the frame is an
  // ordinary one): a large one (use_segmentation) when `segmentable`, else new_frame().
  // `headers`: the bytes before the payload (Ethernet, IP, the largest TCP header).
  vtr::lease new_tcp_frame(bool segmentable, std::size_t headers, std::uint32_t& burst) noexcept;
  void block_output(conn_slot& c, time::instant now) noexcept;
  void retry_blocked_output() noexcept;
  vtr::lease begin_ipv4(std::size_t payload) noexcept; // lease positioned at the IP payload
  void lose_address() noexcept;
  // `ecn`, for TCP (RFC 3168): the ECN field, in place of the configured TOS's.
  void finish_ipv4(vtr::lease& f, std::uint8_t proto, io::ipv4_address src, io::ipv4_address dst,
                   std::uint8_t ttl, std::uint8_t ecn = 0) noexcept;
  // A datagram whose payload is `head` then `body`, larger than `mtu`, in fragments (RFC
  // 791 3.2; DF clear, one ID, offsets in 8-byte units). False if a frame was missing or
  // refused: the datagram is then lost (the receiver's reassembly times out).
  bool send_ipv4_fragments(std::uint8_t proto, io::ipv4_address dst, std::uint8_t ttl,
                           std::uint8_t tos, std::span<const std::byte> head,
                           std::span<const std::byte> body, std::uint16_t mtu) noexcept;
  void send_arp(ethernet::arp_op op, io::mac_address dst_mac, io::ipv4_address sender_ip,
                io::mac_address target_mac, io::ipv4_address target_ip) noexcept;
  void flush_pending(io::ipv4_address ip, std::optional<io::mac_address> mac) noexcept;
  // Drops parked frames whose resolution was evicted from the full neighbor cache (they
  // would otherwise hold their buffers forever).
  void drop_orphaned_pending() noexcept;

  void on_arp(std::span<const std::byte> p) noexcept;
  void on_ipv4(vtr::lease& frame, std::span<const std::byte> p, bool l2_multicast) noexcept;
  void deliver(vtr::lease& frame, const ip::parsed& pk) noexcept;
  void on_fragment(const ip::parsed& pk) noexcept;
  void expire_reassembly(time::instant now) noexcept;
  // Path MTU: lower the estimate for `dst` (and every connection to it); age estimates.
  void lower_path_mtu(io::ipv4_address dst, std::uint16_t mtu, time::instant now) noexcept;
  void apply_path_mtu(io::ipv4_address dst) noexcept;
  void expire_path_mtus(time::instant now) noexcept;
  void on_icmp(const ip::parsed& pk) noexcept;
  void on_icmp_error(const ip::icmp::error_info& e) noexcept;
  void on_igmp(const ip::parsed& pk) noexcept;
  void on_udp(vtr::lease& frame, const ip::parsed& pk) noexcept;
  void on_tcp(const ip::parsed& pk) noexcept;
  void send_reset(const ip::parsed& pk, const tcp::segment& s) noexcept;
  // ICMP error about the datagram `pk` (its header precedes pk.payload in memory: a frame
  // or a reassembly lease), rate limited; checks the RFC 1122 3.2.2 rules itself.
  void send_icmp_error(std::uint8_t type, std::uint8_t code, const ip::parsed& pk) noexcept;
  bool icmp_token(time::instant now) noexcept;
  void send_igmp(std::uint8_t type, io::ipv4_address group, io::ipv4_address dst) noexcept;
  void service_groups(time::instant now) noexcept;

  // TCP
  // A connection slot set up for `peer`: the second overload with tcp_config_for(peer)
  // (window scaling offered only to on-link peers), and the interface MTU as its link limit.
  std::optional<std::uint16_t> alloc_conn(bool for_syn, io::ipv4_address peer,
                                          bool evict = true) noexcept;
  // A slot for a new connection with `tc` (stack_tcp.cpp): a free one, a reclaimed closed
  // one, or the oldest half-open one evicted. `for_syn`: none while connections are
  // draining. `evict` false: no half-open connection is evicted (a SYN cookie answers
  // instead).
  std::optional<std::uint16_t> alloc_conn(bool for_syn, const tcp::config& tc,
                                          bool evict = true) noexcept;
  // TCP over IPv6 (stack_tcp6.cpp), reached through the hooks below.
  void on_tcp6(const ip::v6::parsed& pk, std::span<const std::byte> seg) noexcept;
  void flush_conn6(conn_slot& c) noexcept;
  // The connection on a four-tuple; a finished one (still held by its handle or the accept
  // backlog) only if `finished_too`, as find_conn.
  conn_slot* find_conn6(const io::ipv6_address& local, std::uint16_t lport,
                        const io::ipv6_address& remote, std::uint16_t rport,
                        bool finished_too = false) noexcept;
  void send_reset6(const ip::v6::parsed& pk, const tcp::segment& s) noexcept;
  tcp::config tcp_config_for6(const io::ipv6_address& peer) noexcept;
  // RFC 6528's F over the IPv6 four-tuple: the ISN offset in the low half, the timestamp
  // offset in the high half (as make_isn and make_ts_offset for IPv4).
  std::uint64_t isn_hash6(const io::ipv6_address& local, std::uint16_t lport,
                          const io::ipv6_address& remote, std::uint16_t rport) noexcept;
  // The 4-tuple index's home bucket for an IPv6 four-tuple (keyed as index_hash).
  std::size_t index_hash6(const io::ipv6_address& local, std::uint16_t lport,
                          const io::ipv6_address& remote, std::uint16_t rport) const noexcept;
  // Sets up slot `idx` as an IPv6 connection between the two endpoints, indexed.
  conn_slot& setup_conn6(std::uint16_t idx, const io::ipv6_address& local, std::uint16_t lport,
                         const io::ipv6_address& remote, std::uint16_t rport) noexcept;
  // SYN cookies over IPv6 (RFC 4987 3.6), as send_cookie and accept_cookie: the MAC is
  // over the IPv6 four-tuple.
  tcp::seq make_cookie6(const io::ipv6_address& local, std::uint16_t lport,
                        const io::ipv6_address& remote, std::uint16_t rport, tcp::seq client_isn,
                        std::uint8_t mss_index, std::uint32_t period) noexcept;
  void send_cookie6(const ip::v6::parsed& pk, const tcp::segment& syn) noexcept;
  bool accept_cookie6(const ip::v6::parsed& pk, const tcp::segment& ack, std::size_t li,
                      time::instant now) noexcept;
  static void hook_v6_tcp_input(stack& s, const ip::v6::parsed& pk,
                                std::span<const std::byte> seg) noexcept;
  static void hook_v6_tcp_flush(stack& s, conn_slot& c) noexcept;
  static bool hook_v6_tcp_icmp_error(stack& s, const ip::icmp6::error_info& e) noexcept;
  static void hook_v6_tcp_path_mtu(stack& s, const io::ipv6_address* dst) noexcept;
  static void hook_v6_tcp_address_removed(stack& s, const io::ipv6_address& a) noexcept;
  static void hook_v6_tcp_path_advice(stack& s, conn_slot& c, bool black_hole,
                                      time::instant now) noexcept;
  // ICMPv6 errors received (RFC 4443 2.4 (d), 3): Packet Too Big into the path MTU cache,
  // the rest to the transport whose packet they quote.
  void on_icmp6_error(const ip::icmp6::error_info& e) noexcept;
  // The path MTU estimate to `dst` (RFC 8201): the link MTU unless a Packet Too Big lowered
  // it. lower: never under the IPv6 minimum, never raised; it ages out.
  std::uint16_t v6_path_mtu(const io::ipv6_address& dst) noexcept;
  void v6_lower_path_mtu(const io::ipv6_address& dst, std::uint32_t mtu,
                         time::instant now) noexcept;
  // Tells the TCP connections to `dst` (every IPv6 one when null) their path MTU now.
  void v6_apply_path_mtu(const io::ipv6_address* dst) noexcept;
  // Reassembly (RFC 8200 4.5, RFC 5722, RFC 7112; stack_reasm6.cpp), through the hooks.
  static void hook_v6_fragment(stack& s, const ip::v6::parsed& pk, const ip::v6::chain& c) noexcept;
  static void hook_v6_reasm_expire(stack& s, time::instant now) noexcept;
  void v6_on_fragment(const ip::v6::parsed& pk, const ip::v6::chain& c) noexcept;
  void v6_expire_reassembly(time::instant now) noexcept;
  // What on_ipv6 does with an accepted packet's upper layer; `reassembled`: it came in
  // fragments (no neighbor discovery then, RFC 6980 5).
  void v6_dispatch(vtr::lease& frame, const ip::v6::parsed& pk, const ip::v6::chain& c,
                   bool reassembled) noexcept;
  v6::destination& v6_destination(const io::ipv6_address& dst) noexcept;
  // The UDP socket for a datagram to `port` from `remote`: the one connected to it, else
  // an unconnected one.
  udp_slot* find_udp(std::uint16_t port, io::ipv4_endpoint remote) noexcept;
  udp_slot* find_udp6(std::uint16_t port) noexcept;
  void on_udp6(vtr::lease& frame, const ip::v6::parsed& pk,
               std::span<const std::byte> seg) noexcept;
  // ICMPv6 errors (RFC 4443 2.4), under the IPv4 token bucket's limits: not for errors,
  // multicast destinations (save Packet Too Big and the option parameter problem) or
  // unspecified, multicast or anycast sources. `pointer`: the parameter problem's.
  void send_icmp6_error(std::uint8_t type, std::uint8_t code, std::uint32_t pointer,
                        const ip::v6::parsed& pk, bool even_multicast = false) noexcept;
  // The TCP configuration of a connection to `peer` (alloc_conn).
  tcp::config tcp_config_for(io::ipv4_address peer) const noexcept;
  // SYN cookies (RFC 4987 3.6): the cookie for a SYN (`client_isn`, MSS index) now, and
  // the MSS index of a returned one if it is valid (made in this or the previous of the
  // 64-second periods it counts).
  tcp::seq make_cookie(io::ipv4_endpoint local, io::ipv4_endpoint remote, tcp::seq client_isn,
                       std::uint8_t mss_index) noexcept;
  tcp::seq make_cookie_at(io::ipv4_endpoint local, io::ipv4_endpoint remote, tcp::seq client_isn,
                          std::uint8_t mss_index, std::uint32_t period) noexcept;
  std::optional<std::uint8_t> check_cookie(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                                           tcp::seq client_isn, tcp::seq cookie) noexcept;
  void send_cookie(const ip::parsed& pk, const tcp::segment& syn, io::ipv4_endpoint local,
                   io::ipv4_endpoint remote) noexcept;
  // A listener's ACK with no connection that returns a valid cookie: the connection is
  // made. False if the cookie is not valid or no slot is free.
  bool accept_cookie(const tcp::segment& ack, std::size_t li, io::ipv4_endpoint local,
                     io::ipv4_endpoint remote, time::instant now) noexcept;
  conn_slot* conn(detail::handle_id id) noexcept;
  void flush_conn(conn_slot& c) noexcept;
  void after_change(conn_slot& c) noexcept;
  // Writes `l` (copied, or lent if `owned`) with room for it; returns the bytes taken.
  std::size_t write_now(conn_slot& c, vtr::lease& l, bool owned, io::write_option o,
                        bool gather = false) noexcept;
  void release_conn(conn_slot& c) noexcept;
  // Queues connections of listener `li` that completed their handshake while its backlog
  // was full (called when accept() makes room).
  void refill_backlog(std::size_t li) noexcept;
  void detach_conn(detail::handle_id id, bool abortive = false) noexcept;
  tcp::seq make_isn(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept;
  std::uint32_t make_ts_offset(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept;
  // RFC 6056 algorithm 3: a keyed hash of the destination picks where the search starts, a
  // counter moves it on. `to` is any() for UDP binds without a peer.
  std::uint16_t ephemeral_port(io::ipv4_endpoint to) noexcept;
  // An ephemeral port of another stack's share (flow_shares > 1): a socket there may hold
  // it, so a datagram for it that reached this stack draws no port unreachable.
  [[nodiscard]] bool other_share(std::uint16_t port) const noexcept;
  void service_timers(time::instant now) noexcept;
  void service_connections(time::instant now) noexcept; // due TCP timers
  void recompute_deadline() noexcept;                   // exact, by scanning every timer source
  // Lowers next_deadline_ to `t` (O(1)); a deadline that is canceled later only causes an
  // early service_timers(), which recomputes.
  void note_deadline(time::instant t) noexcept {
    if (t < next_deadline_)
      next_deadline_ = t;
  }
  // Connection lookup by 4-tuple through an open-addressing index keyed with SipHash (a
  // secret key, so remote peers cannot aim collisions), and connection timers in a binary
  // heap: per-packet and per-poll work does not grow with the slot count.
  std::size_t index_hash(io::ipv4_endpoint local, io::ipv4_endpoint remote) const noexcept;
  void index_insert(conn_slot& c) noexcept;
  // Into the index from bucket `home` (an IPv6 connection's, from index_hash6). The slot
  // keeps it, so removal needs no hash of either family.
  void index_insert_at(conn_slot& c, std::size_t home) noexcept;
  void index_erase(conn_slot& c) noexcept;
  // The live connection for the 4-tuple (or, with `finished_too`, any indexed one).
  conn_slot* find_conn(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                       bool finished_too = false) noexcept;
  void schedule(conn_slot& c) noexcept; // re-keys c in the timer heap from its deadline
  void set_timer(conn_slot& c, time::instant t) noexcept; // max() removes it
  void heap_swap(std::size_t a, std::size_t b) noexcept;
  void heap_up(std::size_t i) noexcept;
  void heap_down(std::size_t i) noexcept;

  udp_slot* udp(detail::handle_id id) noexcept;
  bool accepts(io::ipv4_address dst, bool l2_multicast) const noexcept;

  // The hook entries, named only by hooks_for() for the protocols selected. Most are in
  // stack.cpp; hook_tcp_icmp_error and hook_tcp_path_mtu in stack_protocols.cpp,
  // hook_tcp_stats in stack_tcp.cpp, and the IPv6 ones in stack_ipv6.cpp, stack_tcp6.cpp
  // and stack_reasm6.cpp.
  static void hook_tcp_input(stack& s, const ip::parsed& pk) noexcept;
  static void hook_tcp_timers(stack& s, time::instant now) noexcept;
  static void hook_tcp_retry_output(stack& s) noexcept;
  static void hook_tcp_abort_all(stack& s) noexcept;
  static bool hook_tcp_icmp_error(stack& s, const ip::icmp::error_info& e, io::error err, bool hard,
                                  bool frag_needed, std::uint16_t reported) noexcept;
  static void hook_tcp_path_mtu(stack& s, io::ipv4_address dst) noexcept;
  static void hook_tcp_stats(const stack& s, stack_stats& out) noexcept;
  static void hook_reasm_input(stack& s, const ip::parsed& pk) noexcept;
  static void hook_reasm_expire(stack& s, time::instant now) noexcept;
  static void hook_igmp_input(stack& s, const ip::parsed& pk) noexcept;
  static void hook_igmp_service(stack& s, time::instant now) noexcept;
  template <stack_limits L>
  static v6::view hook_v6_tables(stack& s) noexcept;
  static void hook_v6_input(stack& s, vtr::lease& frame, std::span<const std::byte> p,
                            bool l2_multicast) noexcept;
  static void hook_v6_service(stack& s, time::instant now) noexcept;
  static time::instant hook_v6_deadline(stack& s) noexcept;
  static void hook_v6_start(stack& s) noexcept;

  // IPv6 (stack_ipv6.cpp), reached only through the hooks above or after checking them.
  [[nodiscard]] v6::view v6v() noexcept { return hooks_->v6_tables(*this); }
  void v6_start() noexcept;
  void on_ipv6(vtr::lease& frame, std::span<const std::byte> p, bool l2_multicast) noexcept;
  // `router_alert`: the packet carried a hop-by-hop Router Alert option (MLD queries need it).
  void on_icmp6(const ip::v6::parsed& pk, std::span<const std::byte> msg,
                bool router_alert) noexcept;
  void on_ns(const ip::v6::header& h, std::span<const std::byte> msg) noexcept;
  void on_na(const ip::v6::header& h, std::span<const std::byte> msg) noexcept;
  void on_ra(const ip::v6::header& h, std::span<const std::byte> msg) noexcept;
  // One of an advertisement's prefixes (RFC 4861 6.3.4, RFC 4862 5.5.3).
  void v6_on_prefix(const ip::icmp6::nd::prefix_info& pi, time::instant now,
                    bool multicast_ra) noexcept;
  void on_redirect(const ip::v6::header& h, std::span<const std::byte> msg) noexcept;
  void on_mld_query(const ip::v6::header& h, std::span<const std::byte> msg) noexcept;
  void on_mld_v1_report(const ip::v6::header& h, std::span<const std::byte> msg) noexcept;
  void v6_service(time::instant now) noexcept;
  time::instant v6_deadline() noexcept;
  bool v6_accepts(const io::ipv6_address& dst, bool for_nd) noexcept;
  v6::address_slot* v6_find_address(const io::ipv6_address& a) noexcept;
  // Adds an address in the tentative state and starts DAD; false when the table is full,
  // or its solicited-node group finds no entry.
  bool v6_add_address(const io::ipv6_address& a, std::uint8_t prefix_length, bool autoconf,
                      time::instant preferred_until, time::instant valid_until,
                      bool delay_first) noexcept;
  // The same for the address of `prefix` (/64) with the RFC 7217 identifier of `counter`.
  bool v6_add_stable(const io::ipv6_address& prefix, std::uint8_t counter, bool autoconf,
                     time::instant preferred_until, time::instant valid_until,
                     bool delay_first) noexcept;
  // DAD found `a` in use (RFC 4862 5.4.5): a duplicate, or the next identifier (RFC 7217 6).
  void v6_dad_failed(v6::address_slot& a) noexcept;
  void v6_remove_address(v6::address_slot& a) noexcept;
  io::ipv6_address v6_interface_id(const io::ipv6_address& prefix, std::uint8_t& counter) noexcept;
  // A lease positioned at the IPv6 payload (Ethernet and IPv6 headers before it).
  vtr::lease begin_ipv6(std::size_t payload) noexcept;
  void finish_ipv6(vtr::lease& f, std::uint8_t next_header, const io::ipv6_address& src,
                   const io::ipv6_address& dst, std::uint8_t hop_limit,
                   std::uint8_t traffic_class = 0, std::uint32_t flow_label = 0) noexcept;
  // f: an IPv6 packet with Ethernet headroom. False only when the device refused it.
  // `direct`: the link-layer destination, bypassing next-hop selection (a neighbor
  // advertisement goes back to its solicitation's source, RFC 4861 7.2.4).
  // `segment_size`: as send_ipv4's (never parked: refused when the hop is unresolved).
  bool send_ipv6(vtr::lease f, const io::ipv6_address& dst, const io::mac_address* direct = nullptr,
                 std::uint32_t segment_size = 0) noexcept;
  // A packet whose upper layer (`next_header`) is `head` then `body`, larger than `mtu`, in
  // fragments (RFC 8200 4.5: a fragment header in each, offsets in 8-byte units, one
  // unpredictable identification). False if a frame was missing or refused.
  bool send_ipv6_fragments(std::uint8_t next_header, const io::ipv6_address& src,
                           const io::ipv6_address& dst, std::uint8_t hop_limit,
                           std::span<const std::byte> head, std::span<const std::byte> body,
                           std::uint16_t mtu, std::uint32_t flow_label = 0) noexcept;
  // The flow label of the flow (src, dst, protocol, ports) (RFC 6437 3, appendix A): a keyed
  // hash of the 5-tuple under a subkey of stack_config::secret, 20 bits, never 0 (0 is an
  // unlabelled packet). The same for every packet of the flow; unpredictable without the
  // secret. Ports are 0 for a protocol without them (ICMPv6 echo: the identifier).
  std::uint32_t flow_label6(const io::ipv6_address& src, const io::ipv6_address& dst,
                            std::uint8_t protocol, std::uint16_t sport,
                            std::uint16_t dport) noexcept;
  // An ICMPv6 message `msg` (its checksum zero) from `src` to `dst`, sealed and sent.
  bool send_icmp6(std::span<const std::byte> msg, const io::ipv6_address& src,
                  const io::ipv6_address& dst, std::uint8_t hop_limit, bool router_alert = false,
                  const io::mac_address* direct = nullptr) noexcept;
  void send_ns(const io::ipv6_address& target, const io::ipv6_address& dst, bool dad) noexcept;
  // The source address for a solicitation resolving `hop`: that of a packet waiting for it
  // when it is still ours and usable (RFC 4861 7.2.2), else by source address selection.
  io::ipv6_address v6_solicit_source(const io::ipv6_address& hop) noexcept;
  v6::pending_frame* v6_pending_slot(const io::ipv6_address& hop) noexcept;
  void send_rs() noexcept;
  void v6_flush_pending(const io::ipv6_address& ip, const io::mac_address* mac) noexcept;
  v6::neighbor* v6_neighbor(const io::ipv6_address& ip) noexcept;
  v6::neighbor& v6_new_neighbor(const io::ipv6_address& ip, time::instant now) noexcept;
  // A new entry for `hop`, incomplete (RFC 4861 7.2.2); the caller sends the solicitation.
  void v6_start_resolution(const io::ipv6_address& hop, time::instant now) noexcept;
  // The first hop for `dst`: itself on the link, a router, or any() for none.
  io::ipv6_address v6_next_hop(const io::ipv6_address& dst) noexcept;
  void v6_router_failed(const io::ipv6_address& ip) noexcept; // round robin moves past it
  // `ip` is no longer a next hop: out of the router list if `router`, and redirects to it
  // forgotten.
  void v6_next_hop_gone(const io::ipv6_address& ip, bool router) noexcept;
  // An upper layer's word on the next hop to `dst`: reachable (forward progress), or
  // suspect (repeated timeouts: probed now).
  void v6_reachability_hint(const io::ipv6_address& dst, bool reachable,
                            time::instant now) noexcept;
  // `report_at`: when the first unsolicited report goes (max: now). The group's entry, or
  // null when none is free (or its count is full).
  v6::group* v6_join(const io::ipv6_address& g,
                     time::instant report_at = time::instant::max()) noexcept;
  void v6_leave(const io::ipv6_address& g) noexcept;
  void v6_send_reports(time::instant now) noexcept;
  void v6_report(std::span<const io::ipv6_address> groups, std::uint8_t record_type) noexcept;
  // An MLDv2 report of one IS_IN record: `group` with the recorded queried sources.
  void v6_report_sources(const io::ipv6_address& group) noexcept;
  // Enter (true) or leave MLDv1 compatibility mode, cancelling pending reports (8.2.1).
  void v6_mld_mode(bool v1) noexcept;
  void v6_randomize_reachable() noexcept;

  stack_config cfg_;
  const protocol_hooks* hooks_;
  // Subkeys of cfg_.secret, one per purpose; the ISN key's hash also gives the timestamp
  // offset (its other half), and SYN cookies have their own (review P9R-17).
  random::key isn_key_, port_key_, index_key_, cookie_key_;
  time::clock_ref clock_;
  buffer_pool* pool_;
  buffer_pool* tso_pool_ = nullptr; // large frames for segmentation offload
  transmit_fn transmit_ = nullptr;
  void* transmit_ctx_ = nullptr;
  io::packet_capabilities caps_{};
  bool rx_l4_ok_ = false; // the frame being processed came with a device-checked checksum
  ethernet::neighbor_cache<16> arp_;
  static constexpr unsigned tcp_r1 = 3; // retransmissions before negative advice
  std::span<pending_frame> pending_;
  std::span<conn_slot> conns_;
  std::span<std::int16_t> conn_index_; // slot numbers, -1 empty; set in the constructor
  std::span<std::uint16_t> timer_heap_;
  std::span<std::uint16_t> due_;
  std::uint16_t heap_size_ = 0;
  std::span<listener_slot> listeners_;
  std::span<udp_slot> udps_;
  std::span<group_slot> groups_;
  time::instant igmpv1_querier_until_{};
  random::generator rng_;
  tcp::challenge_limiter challenge_{};
  buffer_pool* reasm_pool_ = nullptr;
  std::span<reasm_slot> reasm_;
  // ICMP error token bucket, in tokens scaled by 1000 for sub-token refill.
  std::uint64_t icmp_tokens_ = 0;
  time::instant icmp_refill_{};
  time::instant last_defense_{};
  bool defended_once_ = false;
  bool address_lost_ = false;
  time::instant announce_at_ = time::instant::max(); // the second announcement (RFC 5227 2.3)
  void (*lost_hook_)(void*) noexcept = nullptr;
  void* lost_ctx_ = nullptr;
  intrusive_list<wait_node, wake_hook> wake_list_;
  std::span<std::byte> tcp_memory_;
  time::instant next_deadline_ = time::instant::max();
  // While set, TCP output waits for this retry instead of taking segments it may not be
  // able to send (no frame, or the device queue full).
  time::instant tx_retry_at_ = time::instant::max();
  time::duration tx_retry_backoff_ = detail::tx_retry_delay; // the next retry's delay
  time::instant rx_retry_at_ = time::instant::max();
  time::duration rx_retry_backoff_ = detail::rx_retry_delay;
  wait_node* rx_retry_waiter_ = nullptr;
  void start_device_backoff(wait_node& w, time::duration delay) noexcept;
  void end_device_backoff(wait_node& w) noexcept;
  std::span<path_mtu_entry> path_mtus_;
  std::span<ip::route> routes_;
  std::uint16_t route_count_ = 0;
  std::uint16_t device_mtu_ = 1500; // the attached device's, before set_interface_mtu
  std::uint16_t ip_id_ = 1;
  std::uint16_t port_counter_ = 0;
  io::ipv4_address probing_{};
  bool probe_conflict_ = false;
  mutable stack_stats stats_{}; // mutable: stats() folds in counters kept elsewhere
  stack_stats closed_tcp_{};    // TCP counters of released connections
};
static_assert(io::event_source<stack>);

template <stack_limits L>
struct stack::storage {
  static_assert(L.connections <= 16384, "slot numbers are 16-bit");
  static_assert(L.listeners < 0x7fff && L.udp_sockets < 0xffff);
  static constexpr std::size_t index_size = L.connections ? std::bit_ceil(2 * L.connections) : 0;
  std::array<conn_slot, L.connections> conns{};
  std::array<std::int16_t, index_size> conn_index{};
  std::array<std::uint16_t, L.connections> timer_heap{};
  std::array<std::uint16_t, L.connections> due{};
  std::array<listener_slot, L.listeners> listeners{};
  std::array<udp_slot, L.udp_sockets> udps{};
  std::array<pending_frame, L.arp_pending> pending{};
  std::array<reasm_slot, L.reassembly> reasm{};
  std::array<path_mtu_entry, L.path_mtus> path_mtus{};
  std::array<group_slot, L.groups> groups{};
  std::array<ip::route, L.routes> routes{};
  [[no_unique_address]] std::conditional_t<
      (L.ipv6_addresses > 0),
      v6::storage<v6::sizes{L.ipv6_addresses, L.ipv6_neighbors, L.ipv6_groups, L.connections,
                            L.udp_sockets, L.ipv6_reassembly, L.ipv6_routers, L.ipv6_prefixes,
                            L.ipv6_destinations}>,
      v6::no_storage> v6{};
  tables view() noexcept {
    return {conns,   conn_index, timer_heap, due,    listeners, udps,
            pending, reasm,      path_mtus,  groups, routes};
  }
};

template <stack_limits L>
const stack::protocol_hooks& stack::hooks_for() noexcept {
  static constexpr protocol_hooks h = [] {
    protocol_hooks p{};
    if constexpr (L.connections > 0) {
      p.tcp_input = &hook_tcp_input;
      p.tcp_timers = &hook_tcp_timers;
      p.tcp_retry_output = &hook_tcp_retry_output;
      p.tcp_abort_all = &hook_tcp_abort_all;
      p.tcp_icmp_error = &hook_tcp_icmp_error;
      p.tcp_path_mtu = &hook_tcp_path_mtu;
      p.tcp_stats = &hook_tcp_stats;
    }
    if constexpr (L.reassembly > 0) {
      p.reasm_input = &hook_reasm_input;
      p.reasm_expire = &hook_reasm_expire;
    }
    if constexpr (L.groups > 0) {
      p.igmp_input = &hook_igmp_input;
      p.igmp_service = &hook_igmp_service;
    }
    if constexpr (L.ipv6_addresses > 0) {
      static_assert(L.ipv6_neighbors > 0 && L.ipv6_addresses <= 16 && L.ipv6_groups <= 64);
      static_assert(L.ipv6_routers > 0 && L.ipv6_routers <= 255 && L.ipv6_prefixes > 0 &&
                    L.ipv6_destinations > 0);
      // RFC 8200 5: an IPv6 node MUST reassemble (1500 octets at least; ipv6_config).
      static_assert(L.ipv6_reassembly > 0, "an IPv6 stack reassembles (RFC 8200 5)");
      p.v6_tables = &hook_v6_tables<L>;
      p.v6_input = &hook_v6_input;
      p.v6_service = &hook_v6_service;
      p.v6_deadline = &hook_v6_deadline;
      p.v6_start = &hook_v6_start;
      if constexpr (L.connections > 0) {
        p.v6_tcp_input = &hook_v6_tcp_input;
        p.v6_tcp_flush = &hook_v6_tcp_flush;
        p.v6_tcp_icmp_error = &hook_v6_tcp_icmp_error;
        p.v6_tcp_path_mtu = &hook_v6_tcp_path_mtu;
        p.v6_tcp_address_removed = &hook_v6_tcp_address_removed;
        p.v6_tcp_path_advice = &hook_v6_tcp_path_advice;
      }
      if constexpr (L.ipv6_reassembly > 0) {
        p.v6_fragment = &hook_v6_fragment;
        p.v6_reasm_expire = &hook_v6_reasm_expire;
      }
    }
    return p;
  }();
  return h;
}

// A stack with its tables, sized by `L`. Construct this; pass it on as `stack&`.
template <stack_limits L = stack_limits{}>
class sized_stack : private stack::storage<L>, public stack {
public:
  static constexpr stack_limits limits_v = L;
  // `tcp_memory` must hold tcp_memory_needed(cfg) bytes.
  sized_stack(const stack_config& cfg, time::clock_ref clock, buffer_pool& tx_pool,
              std::span<std::byte> tcp_memory) noexcept
    requires(L.ipv6_addresses == 0)
      : stack::storage<L>{},
        stack(cfg, clock, tx_pool, tcp_memory, this->view(), stack::hooks_for<L>()) {}
  // A stack with IPv6 takes its IPv6 configuration too (the stable secret and the
  // reassembly pool have no default).
  sized_stack(const stack_config& cfg, const ipv6_config& v6cfg, time::clock_ref clock,
              buffer_pool& tx_pool, std::span<std::byte> tcp_memory) noexcept
    requires(L.ipv6_addresses > 0)
      : stack::storage<L>{},
        stack(cfg, clock, tx_pool, tcp_memory, this->view(), stack::hooks_for<L>()) {
    VTR_ASSERT(v6cfg.reassembly.buffer_size() >= ipv6_min_reassembly_lease);
    this->v6.s.iid_key = v6cfg.stable_secret;
    enable_reassembly(v6cfg.reassembly);
  }
  static constexpr std::size_t tcp_memory_needed(std::uint32_t rx = default_tcp_buffer,
                                                 std::uint32_t tx = default_tcp_buffer) noexcept {
    return stack::tcp_memory_needed(L.connections, rx, tx);
  }
  static constexpr std::size_t tcp_memory_needed(const stack_config& c) noexcept {
    return tcp_memory_needed(c.tcp_rx_buffer, c.tcp_tx_buffer);
  }

private:
  friend class stack; // hook_v6_tables reaches the storage
};

template <stack_limits L>
v6::view stack::hook_v6_tables(stack& s) noexcept {
  return static_cast<stack::storage<L>&>(static_cast<sized_stack<L>&>(s)).v6.get();
}

} // namespace vtr::net
