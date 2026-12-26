// Simulated hosts running the native stack on a shared Ethernet segment, plus a driver that
// runs the executor, the world and every stack together: the network tests and the
// compositions' simulated twins. It needs the `simulation` component, which a consumer
// links itself.
#pragma once

#include <optional>
#include <tuple>
#include <type_traits>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/segmentation.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::net::testing {

// The address of the host added with `last_octet`: 10.0.0.`last_octet`.
inline io::ipv4_address addr(std::uint8_t last_octet) {
  return io::ipv4_address::from_octets(10, 0, 0, last_octet);
}

// A simulated NIC with transmit checksum offload and TCP segmentation offload in front of
// a simulator port: frames go out with their checksums completed, and a segmented frame
// as the pieces segment_tcp_frame cuts. Receiving is the port's.
class offload_port {
public:
  // `checksum_offload` false: a device that claims segmentation without checksum offload
  // (which segmentation needs: the stack must not use it).
  offload_port(sim::packet_port& port, std::uint32_t tso_max_frame,
               bool checksum_offload = true) noexcept
      : p_(&port), tso_max_(tso_max_frame), csum_(checksum_offload) {}
  auto receive(vtr::lease l, io::cancel_token token = {}) noexcept {
    return p_->receive(std::move(l), token);
  }
  // Throws: what the port's try_transmit throws (decision 0096).
  io::outcome<void> try_transmit(vtr::lease l) {
    if (csum_ && complete_checksum(l.bytes()))
      ++checksums_completed;
    return p_->try_transmit(std::move(l));
  }
  // The frame is taken whole; a piece the port has no room for is lost on the wire (the
  // device accepted the frame: TCP recovers it), as a NIC's would be.
  // Throws: invalid_argument for a frame over tso_max_frame or one that is not a TCP
  // segment to cut (segmentation_detail::find_layout), or a segment size of 0; the port's
  // failure (io_failure) once a piece met it.
  io::outcome<void> try_transmit_segmented(vtr::lease l, std::uint32_t segment_size) {
    segmentation_detail::layout layout;
    if (l.size() > tso_max_ || segment_size == 0 ||
        !segmentation_detail::find_layout(l.bytes(), layout))
      io::raise_packet_failure(io::error::invalid_argument);
    ++frames_segmented;
    if (!partial_checksum_ok(l.bytes())) { // a NIC would send garbage: count it, drop it
      ++bad_frames;
      return {};
    }
    largest_frame = std::max<std::size_t>(largest_frame, l.size());
    // segment_tcp_frame is noexcept: a piece's thrown failure is kept as its code and
    // raised once the frame is done (a test double's conversion boundary).
    std::optional<io::error> failed;
    const bool ok = segment_tcp_frame(l.bytes(), segment_size, scratch_, [&](auto piece) {
      vtr::lease x = pieces_.try_acquire();
      if (x.empty()) {
        ++pieces_lost;
        return;
      }
      std::memcpy(x.append(static_cast<std::uint32_t>(piece.size())).data(), piece.data(),
                  piece.size());
      ++pieces_sent;
      largest_piece = std::max<std::size_t>(largest_piece, piece.size());
      try {
        if (!p_->try_transmit(std::move(x)))
          ++pieces_lost;
      } catch (const vtr::failure& f) {
        failed = f.code();
      }
    });
    if (!ok)
      ++bad_frames;
    if (failed)
      io::raise_packet_failure(*failed);
    return {};
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return p_->mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    auto c = p_->capabilities();
    c.tx_checksum_offload = csum_;
    c.tso_max_frame = tso_max_;
    return c;
  }
  std::uint64_t frames_segmented = 0, pieces_sent = 0, pieces_lost = 0, bad_frames = 0,
                checksums_completed = 0;
  std::size_t largest_frame = 0, largest_piece = 0;

private:
  sim::packet_port* p_;
  std::uint32_t tso_max_;
  bool csum_;
  std::byte scratch_[2048]{};
  fixed_buffer_pool<2048, 4> pieces_;
};
static_assert(io::segmenting_packet_device<offload_port>);

// IPv6 among a stack's protocols, with TCP and IPv4 reassembly: the IPv6 tests' hosts.
inline constexpr stack_protocols with_ipv6{.ipv6 = true};

// The limits a simulated host's stack takes when its test names none: the defaults, and
// with IPv6 four addresses and four neighbor entries.
constexpr stack_limits sim_limits(stack_protocols protocols) noexcept {
  stack_limits limits;
  if (protocols.ipv6) {
    limits.ipv6_addresses = 4;
    limits.ipv6_neighbors = 4;
  }
  return limits;
}

// A host whose stack links the protocols `P` (IPv6 tests give it IPv6), with `limits`.
template <stack_protocols P = stack_protocols{}>
struct basic_sim_host {
  basic_sim_host(sim::ethernet_segment& seg, time::clock_ref clk, io::mac_address mac,
                 ip::interface_config ipc, std::uint64_t seed, std::uint32_t rx_buffer = 8192,
                 std::uint32_t tx_buffer = 8192, const tcp::config& tcp_cfg = {},
                 bool syn_cookies = true, void (*configure)(stack_config&) = nullptr,
                 const stack_limits& limits = sim_limits(P))
      : port(seg, mac), pages(seed * 7919 + mac.bytes[5]), tx(2048, page_ref(pages)),
        rx(2048, page_ref(pages)),
        tcp(config(mac, ipc, seed, rx_buffer, tx_buffer, tcp_cfg, syn_cookies, configure),
            page_ref(pages)),
        net(std::make_from_tuple<protocol_stack<P>>(stack_args(
            config(mac, ipc, seed, rx_buffer, tx_buffer, tcp_cfg, syn_cookies, configure), limits,
            mac, seed, clk))) {
    attach_device(net, port);
  }
  // The constructor's arguments: an IPv6 stack takes its stable secret too, drawn per host
  // from the seed and the MAC (the same host gets the same one in every run), and its
  // reassembly pool.
  auto stack_args(const stack_config& cfg, const stack_limits& limits, io::mac_address mac,
                  std::uint64_t seed, time::clock_ref clk) {
    if constexpr (P.ipv6) {
      random::seeded_source entropy(seed * 977 + mac.bytes[5] + 0x5eed);
      random::key k{0, 0};
      (void)random::make_key(entropy, k);
      return std::tuple<stack_config, stack_limits, ipv6_config, time::clock_ref, buffer_pool&,
                        tcp_pools>(
          cfg, limits, ipv6_config{.stable_secret = k, .reassembly = reasm}, clk, tx, tcp.pools());
    } else {
      return std::tuple<stack_config, stack_limits, time::clock_ref, buffer_pool&, tcp_pools>(
          cfg, limits, clk, tx, tcp.pools());
    }
  }
  // `configure`, when given, changes the configuration last (a test's own settings).
  static stack_config config(io::mac_address mac, ip::interface_config ipc, std::uint64_t seed,
                             std::uint32_t rx_buffer = 8192, std::uint32_t tx_buffer = 8192,
                             const tcp::config& tcp_cfg = {}, bool syn_cookies = true,
                             void (*configure)(stack_config&) = nullptr) {
    random::seeded_source entropy(seed * 131 + mac.bytes[5]); // per host
    random::key k{0, 0};
    (void)random::make_key(entropy, k);
    stack_config c{.secret = k};
    c.mac = mac;
    c.ip = ipc;
    c.tcp = tcp_cfg;
    c.tcp_rx_buffer = rx_buffer;
    c.tcp_tx_buffer = tx_buffer;
    c.syn_cookies = syn_cookies;
    if (configure)
      configure(c);
    return c;
  }
  // Puts an offload NIC (checksums, and segmentation of frames up to `tso_max_frame`
  // bytes, from `large` frames) between the stack and the port.
  void enable_offload(std::uint32_t tso_max_frame, buffer_pool& large,
                      bool checksum_offload = true) {
    nic.emplace(port, tso_max_frame, checksum_offload);
    attach_device(net, *nic);
    net.use_segmentation(large);
  }
  using page_ref = alloc::allocator_ref<sim::faulty_allocator<>>;
  sim::packet_port port;
  // The host's page source, as an image's pools take the system pages (decision 0113
  // item 11): refusing nothing until a test sets a refusal on it, then the frames' and the
  // connections' pools below are refused slabs (back-pressure: a receive buffer not posted,
  // a frame not sent, a SYN dropped). Its pages_held() is what those pools hold.
  sim::faulty_allocator<> pages;
  paged_buffer_pool<page_ref> tx, rx; // the stack's frames and the receive loop's buffers
  fixed_buffer_pool<2048, 4> reasm;   // an IPv6 stack's reassembly (ipv6_config::reassembly)
  // The connections' buffers (stack_config::tcp_rx_buffer and tcp_tx_buffer), from pages.
  tcp_buffer_pools<page_ref> tcp;
  std::optional<offload_port> nic; // after enable_offload
  protocol_stack<P> net;
  io::cancel_source stop;
  // Tells the network when this host's receive loop has ended.
  struct hook_t : detached_hook {
    basic_sim_host* host = nullptr;
  } loop_hook{};
  bool loop_running = false;
};
using sim_host = basic_sim_host<>;

// `P`: the protocols of every host's stack; `limits` its tables. (The executor's timers
// need no capacity: decision 0093.) `After`: what every host's receive loop calls after
// each frame its stack took (net::receive_loop's `after`): `input_hook`, a member a test
// may set at any time, or by default nothing, with no member and no call.
template <stack_protocols P = stack_protocols{}, class After = no_input_hook>
class basic_sim_network {
  // A receive loop's `after` over the network's hook, read at each call.
  struct calls_hook {
    After* hook;
    void operator()() const noexcept { (*hook)(); }
  };
  struct no_hook {};

public:
  using host_type = basic_sim_host<P>;
  explicit basic_sim_network(std::uint64_t seed = 1, sim::link_config link = {},
                             const stack_limits& host_limits = sim_limits(P))
      : w(seed), b(w), clock(w), seg(b, link), ex(time::clock_ref(clock)), limits(host_limits) {}
  basic_sim_network(const basic_sim_network&) = delete;
  ~basic_sim_network() {
    for (auto& h : hosts)
      h->stop.request_cancel();
    for (int i = 0; i < 1000 && running_loops() > 0; ++i) {
      w.wait(time::instant::max());
      for (auto& h : hosts)
        h->net.poll();
    }
    for (auto it = hosts.rbegin(); it != hosts.rend(); ++it)
      delete *it;
  }

  host_type& add_host(std::uint8_t last_octet, bool configured = true) {
    ip::interface_config ipc{};
    if (configured)
      ipc = {addr(last_octet), 24, {}};
    return add_host(last_octet, ipc);
  }
  // A host with MAC 02:00:00:00:00:`last_octet` and its own address, prefix and gateway.
  host_type& add_host(std::uint8_t last_octet, ip::interface_config ipc) {
    io::mac_address mac{{0x02, 0, 0, 0, 0, last_octet}};
    hosts.reserve(hosts.size() + 1); // so that the push below cannot leak the new host
    hosts.push_back(new host_type(seg, time::clock_ref(clock), mac, ipc, last_octet, tcp_rx_buffer,
                                  tcp_tx_buffer, tcp_config, syn_cookies, configure, limits));
    auto& h = *hosts.back();
    h.pages.page_limit = page_limit; // before the receive loop takes its first buffer
    h.loop_running = true;
    h.loop_hook.host = &h;
    h.loop_hook.on_done = [](detached_hook* hk) noexcept {
      static_cast<typename host_type::hook_t*>(hk)->host->loop_running = false;
    };
    if constexpr (std::is_same_v<After, no_input_hook>)
      start_detached(receive_loop(h.net, h.port, h.rx, h.stop.token()), &h.loop_hook);
    else
      start_detached(receive_loop(h.net, h.port, h.rx, h.stop.token(), calls_hook{&input_hook}),
                     &h.loop_hook);
    return h;
  }

  std::size_t running_loops() const {
    std::size_t n = 0;
    for (auto& h : hosts)
      n += h->loop_running ? 1 : 0;
    return n;
  }

  // One pass; false if nothing happened.
  bool pass() {
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(64) > 0;
    progress |= w.poll();
    for (auto& h : hosts)
      progress |= h->net.poll();
    return progress;
  }
  time::instant deadline() const {
    time::instant d = ex.next_timer();
    for (auto& h : hosts)
      d = std::min(d, h->net.next_deadline());
    return d;
  }
  // Runs until `done` or the virtual time limit; false on timeout or stall.
  template <class Done>
  bool run_until(Done&& done, time::duration limit = time::seconds(600)) {
    const time::instant end = w.now() + limit;
    while (!done()) {
      if (pass())
        continue;
      const time::instant d = deadline();
      if (d == time::instant::max() && w.pending_events() == 0)
        return false; // stall
      if (std::min(d, w.next_event()) > end)
        return false;
      w.wait(d);
    }
    return true;
  }
  // Runs `work` to its end, as run_until does. Throws: out_of_space (no_space) when there is
  // no memory to start it.
  bool run(task<void> work, time::duration limit = time::seconds(600)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    if (!start_detached(std::move(work), &hook))
      raise<out_of_space>(errc::no_space);
    return run_until([&] { return hook.done; }, limit);
  }

  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  sim::ethernet_segment seg;
  exec::executor ex;
  std::vector<host_type*> hosts; // owned: deleted, last first, by the destructor
  std::uint32_t tcp_rx_buffer = 8192, tcp_tx_buffer = 8192; // for hosts added after a change
  tcp::config tcp_config{};                                 // likewise
  bool syn_cookies = true;                                  // likewise
  void (*configure)(stack_config&) = nullptr; // likewise: any other setting, applied last
  stack_limits limits;                        // likewise: the stack's tables
  // Likewise: the page_limit of each new host's page source (basic_sim_host::pages), set
  // before its receive loop starts; 0 starts a host with no page to post a receive buffer.
  std::size_t page_limit = sim::faulty_allocator<>::unlimited;
  // With an `After`: what each host's receive loop calls after each frame (the class
  // comment); none otherwise.
  [[no_unique_address]] std::conditional_t<std::is_same_v<After, no_input_hook>, no_hook, After>
      input_hook{};
};
using sim_network = basic_sim_network<>;

// A network whose hosts' stacks have the limits `L`, built from a seed and a link alone (a
// test fixture that constructs its network so).
template <stack_protocols P, stack_limits L>
class limited_sim_network : public basic_sim_network<P> {
public:
  explicit limited_sim_network(std::uint64_t seed = 1, sim::link_config link = {})
      : basic_sim_network<P>(seed, link, L) {}
};

} // namespace vtr::net::testing
