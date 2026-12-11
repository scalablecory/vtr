// virtio-net driver (VIRTIO 1.2 section 5.1), generic over a transport and a DMA mapper,
// with one queue pair by default or up to MaxPairs (VIRTIO_NET_F_MQ, one pair per core,
// decision 0037).
//
// Each queue pair is a net_queue: it satisfies io::packet_device and is an
// io::event_source (poll() reclaims transmitted buffers and completes the waiting
// receive). Interrupts only need to wake the core; the run loop then polls. With one pair
// (the default), net_device itself offers the same interface, forwarding to its queue.
// With more, each net_queue belongs to one core: queue(i) is used only there, its receive
// buffers come from that core's pool (start()), and nothing in it is shared, so it needs
// no atomics. The device-level calls (init, link_changed, shutdown) are core 0's.
//
// Buffers: a transmit chain is a 12-byte virtio_net_hdr from the driver's DMA area and the
// frame lease, so frames need no headroom. With VIRTIO_F_INDIRECT_DESC the two descriptors
// are an indirect table in the driver's DMA area and the chain takes one ring slot, so a
// queue of n descriptors holds n frames in flight (n / 2 without). A receive buffer is one
// descriptor with VIRTIO_NET_F_MRG_RXBUF: the device writes the header at the start of the
// buffer, then the frame, so the ring holds n buffers (capacity >= 1526); without it, two
// (a header from the DMA area, then the buffer: n / 2 buffers of capacity >= 1514).
// Receive buffers are posted from a pool; receive(lease) completes with a filled buffer
// (its active region the Ethernet frame, the header stripped) and posts the caller's
// (empty) lease in its place, so receiving is zero-copy and the ring stays full (a caller
// lease too small to post is filled by copying instead). A packet the device spread over
// several mergeable buffers (num_buffers > 1) is copied into the caller's lease, and every
// buffer it used is posted again.
//
// Lifetime: the driver owns every posted lease until the device returns it in the used
// ring, or until shutdown(), which resets the device (stopping DMA) before releasing them.
// Used entries naming a slot that is not in flight are counted and ignored.
//
// Negotiated when offered and enabled in net_config (each has a software path kept):
// VIRTIO_F_RING_EVENT_IDX (notification and interrupt suppression by ring index),
// VIRTIO_NET_F_CSUM (IPv4 TCP/UDP frames go out with NEEDS_CSUM; the stack then writes
// only the pseudo-header sum, see capabilities()), VIRTIO_NET_F_GUEST_CSUM (received
// frames marked DATA_VALID or NEEDS_CSUM skip the stack's L4 check, see rx_checksum_ok()),
// VIRTIO_NET_F_STATUS (link state through link_changed(), with an optional config-change
// interrupt vector), VIRTIO_NET_F_MRG_RXBUF and VIRTIO_F_INDIRECT_DESC (above; receive
// chains without MRG_RXBUF stay two direct descriptors: see the README), VIRTIO_NET_F_HOST_TSO4
// and HOST_TSO6 together, with CSUM (try_transmit_segmented). With MaxPairs > 1 only:
// VIRTIO_NET_F_CTRL_VQ and VIRTIO_NET_F_MQ (the pair count is set once at init through the control
// queue; without MQ, one pair).
#pragma once

#include <atomic>
#include <bit>
#include <coroutine>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio {

inline constexpr std::uint32_t net_hdr_size = 12;
inline constexpr std::uint32_t max_frame = 1514;
inline constexpr std::uint16_t max_queue = 256;
inline constexpr unsigned config_read_attempts = 100; // reads of the MAC before giving up
// Reads of the control queue's used index before a command is given up (QEMU answers
// within microseconds; a device that never answers fails init instead of hanging it).
inline constexpr unsigned control_poll_attempts = 10'000'000;

struct net_config {
  std::uint16_t queue_size = 256; // per queue, power of two, <= max_queue
  // MSI-X entry for receive interrupts; with several pairs, pair i takes rx_vector + i.
  std::uint16_t rx_vector = 0;
  // Transmit completions are reclaimed by polling; with several pairs, tx_vector + i.
  std::uint16_t tx_vector = no_vector;
  std::uint16_t config_vector = no_vector; // MSI-X entry for link-state changes
  // The most queue pairs to use (0: as many as the device and MaxPairs allow). Give the
  // number of cores that will start them: a pair the device enables gets flows from the
  // host, and one no core starts has no receive buffers, so its flows are lost (review
  // P9D-1).
  std::uint16_t max_pairs = 0;
  bool event_idx = true;                  // negotiate VIRTIO_F_RING_EVENT_IDX if offered
  bool checksum_offload = true;            // negotiate CSUM and GUEST_CSUM if offered
  bool mergeable_rx = true;                // negotiate MRG_RXBUF if offered
  bool indirect_desc = true;               // negotiate INDIRECT_DESC if offered
  // Negotiate HOST_TSO4 and HOST_TSO6 when both are offered, with CSUM (VIRTIO 1.2
  // 5.1.3.1): capabilities() then gives tso_max_frame, and try_transmit_segmented sends
  // a TCP frame of several segments that the device cuts.
  bool segmentation_offload = true;
};

// The largest frame try_transmit_segmented takes: an Ethernet header and an IP packet of
// 65,535 bytes (what the IP length field can say).
inline constexpr std::uint32_t max_segmented_frame = 14 + 65535;

// Per queue pair. The device-level counters (link_changes, needs_reset, control_rejected)
// are kept in pair 0's, which core 0 owns.
struct net_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0, tx_full = 0, rx_copied = 0, rx_short = 0,
                bad_used = 0, notifications = 0, tx_csum_offloaded = 0, rx_csum_valid = 0,
                rx_csum_partial = 0, link_changes = 0,
                rx_too_long = 0, // frames dropped: larger than a too-small caller buffer
      needs_reset = 0,           // the device set DEVICE_NEEDS_RESET and was stopped
      control_rejected = 0,      // the device refused the pair count (one pair is used)
      dma_map_failures = 0,      // sends refused and receive buffers parked: no mapping
      rx_merged = 0,             // frames gathered from several mergeable buffers
      tx_segmented = 0,          // frames sent for the device to cut (HOST_TSO4/6)
      rx_discarded = 0; // used entries dropped unread after a mergeable packet's broken first
};

// virtio_net_hdr fields (VIRTIO 1.2 5.1.6).
namespace net_hdr {
inline constexpr std::uint8_t needs_csum = 1, data_valid = 2;
inline constexpr std::uint8_t gso_none = 0, gso_tcpv4 = 1, gso_tcpv6 = 4, gso_ecn = 0x80;
inline constexpr std::size_t flags = 0, gso_type = 1, hdr_len = 2, gso_size = 4, csum_start = 6,
                             csum_offset = 8, num_buffers = 10;
} // namespace net_hdr
inline constexpr std::uint16_t net_s_link_up = 1;
// Feature bits and the control command used with several pairs (VIRTIO 1.2 5.1.3, 5.1.6.5).
namespace net_feature {
inline constexpr std::uint64_t ctrl_vq = std::uint64_t{1} << 17;
inline constexpr std::uint64_t mq = std::uint64_t{1} << 22;
} // namespace net_feature
inline constexpr std::uint8_t net_ctrl_mq = 4, net_ctrl_mq_vq_pairs_set = 0, net_ok = 0;
inline constexpr std::uint16_t net_config_max_pairs = 8; // le16 after mac[6] and status
// The most pairs whose control queue (index 2 * pairs) has a 16-bit queue index.
inline constexpr std::uint16_t max_control_pairs = 0x7fff;

enum class init_error : std::uint8_t {
  no_version_1,
  features_rejected,
  queue_unavailable,
  no_memory,
  no_buffers,
  vector_rejected, // an MSI-X vector the device did not take
  reset_timeout,   // the device did not finish resetting before initialization
  config_unstable, // the configuration generation kept changing while the MAC was read
  control_timeout, // the device did not answer the pair-count command (several pairs)
  bad_queue        // start() of a pair the device does not have, or started twice
};

// `Dma` is the device's DMA domain (decision 0039): leases are mapped per transfer
// (to_device to send, from_device to receive) and unmapped when the device is done with
// them; the rings and headers in `mem` are mapped once by init and unmapped after the
// device is reset. A map the domain refuses is a resource failure: a send is refused
// with no_buffer_space, a receive buffer waits unposted until a later poll() maps it,
// and stats().dma_map_failures counts both; init fails with no_memory when `mem` cannot
// be mapped.
template <transport T, machine::dma_domain Dma, unsigned MaxPairs = 1>
class net_device {
  // The rings are shared with the device for as long as it runs, so they need coherent
  // DMA (virtio devices are coherent on every machine vtr runs on, decision 0018).
  static_assert(Dma::coherent, "virtio::net_device needs a cache-coherent DMA domain");
  static_assert(MaxPairs >= 1 && MaxPairs <= 64, "1 to 64 queue pairs");
  static constexpr bool multi = MaxPairs > 1;
  static constexpr std::uint16_t control_size = 4; // three descriptors per command

public:
  class net_queue;

  net_device() noexcept {
    for (unsigned i = 0; i < MaxPairs; ++i)
      q_[i].d_ = this;
  }
  net_device(const net_device&) = delete;
  net_device& operator=(const net_device&) = delete;
  ~net_device() { shutdown(); }

  // DMA bytes for one pair's two rings, receive headers (n / 2, used without MRG_RXBUF) and
  // transmit records (n, of which n / 2 are used without INDIRECT_DESC: each a two-entry
  // indirect table, then the header); init needs pair_memory * MaxPairs plus, with several
  // pairs, the control queue and its command (memory_needed). Sized before negotiation,
  // for whatever the device offers.
  static constexpr std::size_t rx_hdr_bytes = 16, tx_record_bytes = 48;
  static constexpr std::size_t pair_memory(std::uint16_t qsize) noexcept {
    return 2 * split_queue::bytes_needed(qsize) + (std::size_t{qsize} / 2) * rx_hdr_bytes +
           std::size_t{qsize} * tx_record_bytes;
  }
  static constexpr std::size_t memory_needed(std::uint16_t qsize) noexcept {
    return pair_memory(qsize) * MaxPairs +
           (multi ? split_queue::bytes_needed(control_size) + 64 : 0);
  }

  // Initializes the device (VIRTIO 1.2 section 3.1.1). `mem` is DMA memory of at least
  // memory_needed(cfg.queue_size) bytes, 64-byte aligned; `rx_pool` supplies pair 0's
  // receive buffers (capacity >= rx_buffer_bytes(): 1526 with MRG_RXBUF, else 1514; a
  // queue of n descriptors posts n of them with MRG_RXBUF, else n / 2). Other pairs are
  // started by queue(i).start() on their own cores.
  std::expected<void, init_error> init(T& t, Dma& dma, std::span<std::byte> mem,
                                       buffer_pool& rx_pool, const net_config& cfg) noexcept {
    if (!t.reset())
      return std::unexpected(init_error::reset_timeout); // nothing posted yet
    t_ = &t;
    dma_ = &dma;
    t.set_status(status::acknowledge);
    t.set_status(status::acknowledge | status::driver);
    const std::uint64_t offered = t.device_features();
    if (!(offered & feature::version_1))
      return fail(init_error::no_version_1);
    std::uint64_t wanted = feature::version_1 | feature::net_mac | feature::net_status;
    if (cfg.event_idx)
      wanted |= feature::ring_event_idx;
    if (cfg.checksum_offload)
      wanted |= feature::net_csum | feature::net_guest_csum;
    if (cfg.mergeable_rx)
      wanted |= feature::net_mrg_rxbuf;
    if (cfg.indirect_desc)
      wanted |= feature::indirect_desc;
    // Segmentation needs the device to checksum (5.1.3.1), and both families: the stack
    // asks for it per frame without knowing which one a device would take.
    constexpr std::uint64_t tso = feature::net_host_tso4 | feature::net_host_tso6;
    if (cfg.segmentation_offload && cfg.checksum_offload && (offered & tso) == tso &&
        (offered & feature::net_csum))
      wanted |= tso;
    // The device's pairs, and where the control queue is (after its last pair).
    // max_virtqueue_pairs is read before FEATURES_OK (3.1.1 step 4 allows reading the
    // configuration then): a count outside 1..0x7fff is not taken, and the device is
    // driven as one without MQ. 0 and anything past 0x8000 break 5.1.4.2; 0x8000 is allowed
    // there, but its control queue (2 * 0x8000) has no 16-bit queue index (review P9D-2).
    std::uint16_t device_pairs = 1;
    if constexpr (multi)
      if ((offered & net_feature::ctrl_vq) && (offered & net_feature::mq) && cfg.max_pairs != 1) {
        const std::uint16_t dp = t.config16(net_config_max_pairs);
        if (dp >= 1 && dp <= max_control_pairs) {
          wanted |= net_feature::ctrl_vq | net_feature::mq;
          device_pairs = dp;
        }
      }
    features_ = offered & wanted;
    t.set_driver_features(features_);
    t.set_status(status::acknowledge | status::driver | status::features_ok);
    if (!(t.status() & status::features_ok))
      return fail(init_error::features_rejected);

    // The pairs used: the device's, at most MaxPairs and cfg.max_pairs.
    pairs_ = device_pairs < MaxPairs ? device_pairs : static_cast<std::uint16_t>(MaxPairs);
    if (cfg.max_pairs != 0 && cfg.max_pairs < pairs_)
      pairs_ = cfg.max_pairs;

    // A power of two (4.1.4.3.2), at most what every queue allows.
    std::uint16_t n = std::bit_floor(cfg.queue_size > max_queue ? max_queue : cfg.queue_size);
    for (std::uint16_t q = 0; q < 2 * pairs_; ++q) {
      const std::uint16_t m = t.queue_max(q);
      if (m == 0)
        return fail(init_error::queue_unavailable);
      while (n > m)
        n = static_cast<std::uint16_t>(n / 2);
    }
    if (n < 2 || mem.size() < memory_needed(n))
      return fail(init_error::no_memory);
    if (const auto a = dma.map_static(mem)) {
      mem_ = mem;
      mem_dma_ = *a;
    } else
      return fail(init_error::no_memory); // the device cannot reach it
    // A chain head is slot << shift: one descriptor per receive buffer with MRG_RXBUF, one
    // ring slot per transmit chain with INDIRECT_DESC, else two.
    rx_shift_ = (features_ & feature::net_mrg_rxbuf) ? 0 : 1;
    tx_shift_ = (features_ & feature::indirect_desc) ? 0 : 1;
    rx_slots_ = static_cast<std::uint16_t>(n >> rx_shift_);
    tx_slots_ = static_cast<std::uint16_t>(n >> tx_shift_);
    const std::size_t qbytes = split_queue::bytes_needed(n);
    const std::size_t pbytes = pair_memory(n);
    for (std::uint16_t i = 0; i < pairs_; ++i) {
      net_queue& p = q_[i];
      auto m = mem.subspan(i * pbytes, pbytes);
      p.rx_.init(m.subspan(0, qbytes), n);
      p.tx_.init(m.subspan(qbytes, qbytes), n);
      p.rx_.use_event_idx(features_ & feature::ring_event_idx);
      p.tx_.use_event_idx(features_ & feature::ring_event_idx);
      p.rx_.set_interrupts(true);
      // Receive headers (n / 2), then transmit records (n), 16-byte aligned.
      p.hdrs_ = m.data() + 2 * qbytes;
      p.tx_records_ = p.hdrs_ + (std::size_t{n} / 2) * rx_hdr_bytes;
      std::memset(p.hdrs_, 0, pbytes - 2 * qbytes);
      p.tx_.set_interrupts(cfg.tx_vector != no_vector);
      const auto vec = [&](std::uint16_t base) {
        return base == no_vector ? no_vector : static_cast<std::uint16_t>(base + i);
      };
      if (!setup(t, static_cast<std::uint16_t>(2 * i), p.rx_, vec(cfg.rx_vector)) ||
          !setup(t, static_cast<std::uint16_t>(2 * i + 1), p.tx_, vec(cfg.tx_vector)))
        return fail(init_error::vector_rejected);
    }
    if constexpr (multi)
      if (features_ & net_feature::mq) {
        ctl_.index = static_cast<std::uint16_t>(2 * device_pairs);
        if (t.queue_max(ctl_.index) < control_size)
          return fail(init_error::queue_unavailable);
        const std::size_t cbytes = split_queue::bytes_needed(control_size);
        ctl_.queue.init(mem.subspan(MaxPairs * pbytes, cbytes), control_size);
        ctl_.queue.set_interrupts(false);
        ctl_.command = mem.data() + MaxPairs * pbytes + cbytes;
        if (!setup(t, ctl_.index, ctl_.queue, no_vector))
          return fail(init_error::vector_rejected);
      }
    if (!t.set_config_vector((features_ & feature::net_status) ? cfg.config_vector : no_vector))
      return fail(init_error::vector_rejected);

    if (features_ & feature::net_mac) {
      // Six fields, read until the configuration generation is the same before and after
      // (2.5.1), so a change in between is not half seen. Bounded: a device whose
      // generation never settles fails initialization rather than hang it.
      bool stable = false;
      for (unsigned attempt = 0; attempt < config_read_attempts && !stable; ++attempt) {
        const std::uint8_t before = t.config_generation();
        for (std::uint16_t i = 0; i < 6; ++i)
          mac_.bytes[i] = t.config8(i);
        stable = t.config_generation() == before;
      }
      if (!stable)
        return fail(init_error::config_unstable);
    } else
      mac_ = {{0x02, 0x76, 0x74, 0x72, 0x00, 0x00}};

    for (std::uint16_t i = 0; i < pairs_; ++i) {
      net_queue& p = q_[i];
      p.tx_free_count_ = 0;
      for (std::uint16_t s = 0; s < tx_slots_; ++s)
        p.tx_free_[p.tx_free_count_++] = s;
    }
    if (!q_[0].post_all(rx_pool))
      return fail(init_error::no_buffers);
    t.set_status(status::acknowledge | status::driver | status::features_ok | status::driver_ok);
    ready_ = true;
    q_[0].kick(q_[0].rx_, 0);
    link_up_ = read_link();
    if constexpr (multi)
      if (pairs_ > 1) {
        const auto r = set_pairs(pairs_);
        if (!r)
          return fail(r.error());
        if (!*r) { // refused: the device stays at one pair (5.1.6.5.5)
          ++q_[0].stats_.control_rejected;
          pairs_ = 1;
        }
      }
    return {};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_ && !stopped(); }
  [[nodiscard]] std::uint64_t features() const noexcept { return features_; }
  // Queue pairs in use (1 without VIRTIO_NET_F_MQ, or with MaxPairs = 1).
  [[nodiscard]] unsigned pairs() const noexcept { return pairs_; }
  // Pair i (< pairs()), for the core that owns it.
  net_queue& queue(unsigned i) noexcept {
    VTR_ASSERT(i < MaxPairs);
    return q_[i];
  }

  // Link state (carrier). Without VIRTIO_NET_F_STATUS the link is always up.
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // Reads the link state (call on a config-change interrupt, or periodically); returns the
  // new state if it changed since the last call.
  //
  // A device that set DEVICE_NEEDS_RESET (VIRTIO 1.2 2.1.2: it hit an error it cannot
  // recover from) is reset and stops: its buffers are released after the reset, the link
  // reads down from then on (reported here if it was up), a waiting receive fails with
  // error::closed at the next poll, and stats().needs_reset counts it. ready() is then
  // false; initializing it again is the composition's choice.
  //
  // With several pairs the other cores are using their queues: this resets the device
  // (no more DMA), releases pair 0's buffers and marks the device stopped; each other pair
  // releases its own buffers into its own pool at its core's next poll, and fails its
  // waiting receive. Call shutdown() once those cores are done with their queues.
  std::optional<bool> link_changed() noexcept {
    if (!ready())
      return std::nullopt;
    if (t_->status() & status::needs_reset) {
      ++q_[0].stats_.needs_reset;
      if constexpr (multi) {
        reset_or_panic();
        stopped_.store(true, std::memory_order_release);
        q_[0].release_all();
      } else {
        shutdown();
      }
      if (!std::exchange(link_up_, false))
        return std::nullopt;
      ++q_[0].stats_.link_changes;
      return false;
    }
    const bool up = read_link();
    if (up == link_up_)
      return std::nullopt;
    link_up_ = up;
    ++q_[0].stats_.link_changes;
    return up;
  }

  // Resets the device, then releases every in-flight buffer; a waiting receive fails with
  // error::closed at the next poll. With several pairs this releases the other cores'
  // buffers into their pools: call it after those cores have stopped using their queues.
  void shutdown() noexcept {
    if (!t_)
      return;
    reset_or_panic();
    release_all();
    ready_ = false;
    t_ = nullptr;
  }
  // Whether init's ring memory is mapped for the device (from init until shutdown).
  [[nodiscard]] bool memory_mapped() const noexcept { return !mem_.empty(); }

  // --- one pair: the device is its queue ------------------------------------------------
  using receive_awaiter = typename net_queue::receive_awaiter;
  receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept
    requires(!multi)
  {
    return q_[0].receive(std::move(l), tok);
  }
  io::result<void> try_transmit(vtr::lease l) noexcept
    requires(!multi)
  {
    return q_[0].try_transmit(std::move(l));
  }
  io::result<void> try_transmit_segmented(vtr::lease l, std::uint32_t segment_size) noexcept
    requires(!multi)
  {
    return q_[0].try_transmit_segmented(std::move(l), segment_size);
  }
  bool poll() noexcept
    requires(!multi)
  {
    return q_[0].poll();
  }
  [[nodiscard]] bool rx_checksum_ok() const noexcept
    requires(!multi)
  {
    return q_[0].rx_checksum_ok();
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    io::packet_capabilities c;
    c.tx_checksum_offload = (features_ & feature::net_csum) != 0;
    if (features_ & feature::net_host_tso4)
      c.tso_max_frame = max_segmented_frame;
    return c;
  }
  [[nodiscard]] const net_stats& stats() const noexcept { return q_[0].stats_; }
  [[nodiscard]] std::uint16_t queue_size() const noexcept { return q_[0].rx_.size(); }
  // The capacity a receive buffer needs (posted ones, and a caller's lease to be swapped
  // in rather than copied into): the header and a full frame with MRG_RXBUF, else a frame.
  [[nodiscard]] std::uint32_t rx_buffer_bytes() const noexcept {
    return rx_shift_ == 0 ? max_frame + net_hdr_size : max_frame;
  }

  // --- a queue pair ---------------------------------------------------------------------
  class net_queue {
  public:
    net_queue() noexcept = default;
    net_queue(const net_queue&) = delete;
    net_queue& operator=(const net_queue&) = delete;

    // Posts this pair's receive buffers from `pool` (this core's) and lets the device fill
    // them. Pair 0 is started by init; every other pair once, on its own core.
    std::expected<void, init_error> start(buffer_pool& pool) noexcept {
      const auto i = index();
      if (!d_->ready() || i >= d_->pairs_ || started_)
        return std::unexpected(init_error::bad_queue);
      if (!post_all(pool))
        return std::unexpected(init_error::no_buffers);
      kick(rx_, static_cast<std::uint16_t>(2 * i));
      return {};
    }

    // --- packet_device -------------------------------------------------------------------
    class receive_awaiter;
    receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept {
      return {this, std::move(l), tok};
    }

    io::result<void> try_transmit(vtr::lease l) noexcept { return transmit(std::move(l), 0); }
    // A TCP frame of several segments (io::segmenting_packet_device), its checksum field
    // holding the pseudo-header sum over the whole length, for the device to cut into
    // `segment_size` bytes of payload each (VIRTIO 1.2 5.1.6.2: GSO_TCPV4 or GSO_TCPV6,
    // NEEDS_CSUM). Refused (invalid_argument) without HOST_TSO, for a frame that is not
    // IPv4 or IPv6 TCP without extension headers or fragmentation, and for one carrying
    // CWR (its ECN bit would need HOST_ECN; the TCP sender never puts it in a burst).
    io::result<void> try_transmit_segmented(vtr::lease l, std::uint32_t segment_size) noexcept {
      if (segment_size == 0 || segment_size > 0xffff)
        return std::unexpected(io::error::invalid_argument);
      return transmit(std::move(l), segment_size);
    }

  private:
    io::result<void> transmit(vtr::lease l, std::uint32_t segment_size) noexcept {
      if (!live()) // stopped, or a pair not started (5.1.6.5.5: none past the pair count)
        return std::unexpected(io::error::closed);
      reclaim_tx();
      if (l.size() > (segment_size ? max_segmented_frame : max_frame) || l.size() == 0)
        return std::unexpected(io::error::message_too_long);
      std::byte gso[net_hdr_size];
      if (segment_size != 0 && !gso_header(gso, l.bytes(), segment_size))
        return std::unexpected(io::error::invalid_argument);
      if (tx_free_count_ == 0) {
        ++stats_.tx_full;
        return std::unexpected(io::error::no_buffer_space);
      }
      const auto mapped = d_->dma_->map(l, machine::dma_direction::to_device);
      if (!mapped) { // the domain has no mapping for it now: as a full ring
        ++stats_.dma_map_failures;
        return std::unexpected(io::error::no_buffer_space);
      }
      const std::uint16_t s = tx_free_[--tx_free_count_];
      // Slot s's record: a two-entry indirect table, then the header.
      std::byte* rec = tx_records_ + std::size_t{s} * tx_record_bytes;
      std::byte* hdr = rec + 2 * sizeof(desc);
      if (segment_size != 0) {
        std::memcpy(hdr, gso, net_hdr_size);
        ++stats_.tx_segmented;
      } else {
        fill_tx_header(hdr, l);
      }
      // The chain: header, then frame; in the record's table with INDIRECT_DESC (one ring
      // slot), else in the ring itself (two).
      const desc chain[2] = {
          {d_->static_dma(hdr).value, net_hdr_size, desc_next, 1},
          {mapped->value, l.size(), 0, 0},
      };
      const auto head = static_cast<std::uint16_t>(s << d_->tx_shift_);
      if (d_->tx_shift_ == 0) {
        std::memcpy(rec, chain, sizeof chain);
        tx_.descriptor(head) = {d_->static_dma(rec).value, sizeof chain, desc_indirect, 0};
      } else {
        tx_.descriptor(head) = chain[0];
        tx_.descriptor(head).next = static_cast<std::uint16_t>(head + 1);
        tx_.descriptor(static_cast<std::uint16_t>(head + 1)) = chain[1];
      }
      tx_lease_[s] = std::move(l);
      tx_.publish(head);
      kick(tx_, static_cast<std::uint16_t>(2 * index() + 1));
      ++stats_.tx_frames;
      return {};
    }

  public:
    [[nodiscard]] io::mac_address mac() const noexcept { return d_->mac_; }
    [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
      return d_->capabilities();
    }
    // Whether the device vouched for the TCP/UDP checksum of the frame the last receive
    // completed with (GUEST_CSUM: DATA_VALID, or NEEDS_CSUM for a host-local frame whose
    // checksum was never computed). net::receive_loop passes it to stack::input.
    [[nodiscard]] bool rx_checksum_ok() const noexcept { return last_rx_csum_ok_; }

    // --- event_source --------------------------------------------------------------------
    bool poll() noexcept {
      if constexpr (multi)
        if (started_ && d_->stopped()) // reset by core 0: this core releases its buffers
          release_all();
      const bool ready = live(); // after shutdown, or before start, the rings are not ours
      bool progress = ready && reclaim_tx();
      if (ready && parked_count_ > 0 && repost_parked())
        progress = true;
      if (waiter_ && (waiter_->canceled_ || !ready || rx_.has_used())) {
        receive_awaiter* w = std::exchange(waiter_, nullptr);
        w->reg_.unregister();
        if (!w->canceled_ && ready)
          w->result_ = take_rx(std::move(w->l_));
        else if (!w->canceled_) // stopped: the caller gets its lease back with the error
          w->result_ = {std::unexpected(io::error::closed), std::move(w->l_)};
        w->done_ = true;
        w->h_.resume();
        progress = true;
      }
      return progress;
    }

    [[nodiscard]] const net_stats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::uint16_t queue_size() const noexcept { return rx_.size(); }

    class receive_awaiter {
    public:
      receive_awaiter(net_queue* q, vtr::lease l, io::cancel_token t) noexcept
          : q_(q), l_(std::move(l)), t_(t) {}
      receive_awaiter(const receive_awaiter&) = delete;
      ~receive_awaiter() {
        if (q_->waiter_ == this)
          q_->waiter_ = nullptr;
      }
      bool await_ready() noexcept {
        if (t_.requested()) {
          canceled_ = true;
          return true;
        }
        if (!q_->live())
          return true;
        if (q_->waiter_ == nullptr && q_->rx_.has_used()) {
          result_ = q_->take_rx(std::move(l_));
          done_ = true;
          return true;
        }
        return false;
      }
      void await_suspend(std::coroutine_handle<> h) noexcept {
        h_ = h;
        q_->waiter_ = this; // one receive at a time
        reg_.self = this;
        t_.register_callback(reg_, [](io::cancel_registration* r) noexcept {
          // Completed at the next poll(); cancellation callbacks never resume.
          static_cast<hook*>(r)->self->canceled_ = true;
        });
      }
      io::completion<std::size_t> await_resume() noexcept {
        if (done_ && !canceled_)
          return std::move(result_);
        return {std::unexpected(canceled_ ? io::error::canceled : io::error::closed),
                std::move(l_)};
      }

    private:
      friend class net_queue;
      struct hook : io::cancel_registration {
        receive_awaiter* self = nullptr;
      };
      net_queue* q_;
      vtr::lease l_;
      io::cancel_token t_;
      hook reg_;
      std::coroutine_handle<> h_{};
      io::completion<std::size_t> result_{std::unexpected(io::error::closed), {}};
      bool done_ = false;
      bool canceled_ = false;
    };

  private:
    friend class net_device;
    [[nodiscard]] std::uint16_t index() const noexcept {
      return static_cast<std::uint16_t>(this - d_->q_);
    }
    // The device runs and this pair was started (pair 0 by init): only then are its rings
    // the driver's to use.
    [[nodiscard]] bool live() const noexcept { return d_->ready() && started_; }
    bool post_all(buffer_pool& pool) noexcept {
      for (std::uint16_t s = 0; s < d_->rx_slots_; ++s) {
        vtr::lease l = pool.try_acquire();
        if (l.empty() || l.capacity() < d_->rx_buffer_bytes())
          return false;
        post_rx(s, std::move(l));
      }
      started_ = true;
      return true;
    }
    void kick(split_queue& vq, std::uint16_t q) noexcept {
      if (vq.needs_notify()) {
        d_->t_->notify(q);
        ++stats_.notifications;
      }
    }
    // Gives slot `s` to the device with `l`; when the domain cannot map `l` now, the lease
    // waits in parked_ (unmapped, invisible to the device) for repost_parked. False then.
    bool post_rx(std::uint16_t s, vtr::lease l) noexcept {
      l.clear();
      const auto mapped = d_->dma_->map(l, machine::dma_direction::from_device);
      if (!mapped) {
        ++stats_.dma_map_failures;
        parked_[s] = std::move(l);
        ++parked_count_;
        return false;
      }
      const auto head = static_cast<std::uint16_t>(s << d_->rx_shift_);
      if (d_->rx_shift_ == 0) { // MRG_RXBUF: the header goes at the start of the buffer
        rx_.descriptor(head) = {mapped->value, l.tailroom(), desc_write, 0};
      } else {
        std::byte* hdr = hdrs_ + std::size_t{s} * rx_hdr_bytes;
        rx_.descriptor(head) = {d_->static_dma(hdr).value, net_hdr_size,
                                static_cast<std::uint16_t>(desc_next | desc_write),
                                static_cast<std::uint16_t>(head + 1)};
        rx_.descriptor(static_cast<std::uint16_t>(head + 1)) = {mapped->value, l.tailroom(),
                                                                desc_write, 0};
      }
      rx_lease_[s] = std::move(l);
      rx_.publish(head);
      return true;
    }
    // Tries each parked receive buffer again (once per poll: a domain that stays
    // exhausted costs one map attempt per parked slot, never a loop); true if any posted.
    bool repost_parked() noexcept {
      bool posted = false;
      for (std::uint16_t s = 0; s < d_->rx_slots_ && parked_count_ > 0; ++s) {
        if (parked_[s].empty())
          continue;
        --parked_count_;
        if (post_rx(s, std::move(parked_[s])))
          posted = true;
        else
          break; // still refused: the rest wait for the next poll
      }
      if (posted)
        kick(rx_, static_cast<std::uint16_t>(2 * index()));
      return posted;
    }
    // Valid used entry (the head of a chain in flight) -> slot, or -1.
    int slot_of(const used_elem& e, const vtr::lease* leases, unsigned shift,
                std::uint16_t slots) noexcept {
      const std::uint32_t s = e.id >> shift;
      if ((e.id & ((1u << shift) - 1)) || s >= slots || leases[s].empty()) {
        ++stats_.bad_used;
        return -1;
      }
      return static_cast<int>(s);
    }
    int rx_slot_of(const used_elem& e) noexcept {
      return slot_of(e, rx_lease_, d_->rx_shift_, d_->rx_slots_);
    }
    void release_all() noexcept {
      for (std::uint16_t s = 0; s < max_queue; ++s) {
        d_->release(rx_lease_[s], machine::dma_direction::from_device);
        d_->release(tx_lease_[s], machine::dma_direction::to_device);
        parked_[s].reset(); // never mapped
      }
      parked_count_ = 0;
      started_ = false;
    }
    // The virtio_net_hdr sent with an ordinary frame `l` (VIRTIO 1.2 5.1.6.2): flags and
    // the checksum fields when CSUM was negotiated; gso_type, hdr_len and gso_size stay 0
    // (the frame is not cut: try_transmit_segmented's frames take gso_header instead),
    // num_buffers is 0 on transmit.
    void fill_tx_header(std::byte* hdr, const vtr::lease& l) noexcept {
      std::memset(hdr, 0, net_hdr_size);
      if (d_->features_ & feature::net_csum)
        mark_checksum(hdr, l.bytes());
    }
    // The header of a frame for the device to cut (VIRTIO 1.2 5.1.6.2.1): NEEDS_CSUM over
    // the TCP segment, gso_type by family, hdr_len the headers through TCP's, gso_size the
    // segment size. False if the frame cannot be segmented (see try_transmit_segmented).
    bool gso_header(std::byte* hdr, std::span<const std::byte> f,
                    std::uint32_t segment_size) const noexcept {
      if (!(d_->features_ & feature::net_host_tso4) || f.size() < 14 + 20)
        return false;
      std::size_t ip_len;
      std::uint8_t type;
      if (f[12] == std::byte{0x08} && f[13] == std::byte{0x00}) {
        const auto vihl = std::to_integer<std::uint8_t>(f[14]);
        ip_len = std::size_t{vihl & 0xfu} * 4;
        if ((vihl >> 4) != 4 || ip_len < 20 || f[23] != std::byte{6} ||
            (std::to_integer<std::uint8_t>(f[20]) & 0x3f) || f[21] != std::byte{0})
          return false;
        type = net_hdr::gso_tcpv4;
      } else if (f[12] == std::byte{0x86} && f[13] == std::byte{0xdd}) {
        if ((std::to_integer<std::uint8_t>(f[14]) >> 4) != 6 || f[20] != std::byte{6})
          return false; // not TCP right after the fixed header
        ip_len = 40;
        type = net_hdr::gso_tcpv6;
      } else {
        return false;
      }
      const std::size_t tcp = 14 + ip_len;
      if (f.size() < tcp + 20)
        return false;
      const std::size_t headers =
          tcp + std::size_t{std::to_integer<std::uint8_t>(f[tcp + 12])} / 16 * 4;
      if (headers < tcp + 20 || f.size() <= headers ||
          (std::to_integer<std::uint8_t>(f[tcp + 13]) & 0x80)) // CWR
        return false;
      std::memset(hdr, 0, net_hdr_size);
      hdr[net_hdr::flags] = std::byte{net_hdr::needs_csum};
      hdr[net_hdr::gso_type] = std::byte{type};
      const auto hl = static_cast<std::uint16_t>(headers);
      const auto gs = static_cast<std::uint16_t>(segment_size);
      const auto start = static_cast<std::uint16_t>(tcp);
      const std::uint16_t off = 16;
      std::memcpy(hdr + net_hdr::hdr_len, &hl, 2); // little-endian (checked in virtqueue)
      std::memcpy(hdr + net_hdr::gso_size, &gs, 2);
      std::memcpy(hdr + net_hdr::csum_start, &start, 2);
      std::memcpy(hdr + net_hdr::csum_offset, &off, 2);
      return true;
    }
    // Asks the device to complete the TCP or UDP checksum of an IPv4 frame (the stack
    // wrote the pseudo-header sum when capabilities() said tx_checksum_offload). Other
    // frames, fragments included, carry complete checksums and are left alone.
    void mark_checksum(std::byte* hdr, std::span<const std::byte> f) noexcept {
      if (f.size() < 34 || f[12] != std::byte{0x08} || f[13] != std::byte{0x00})
        return;
      const auto vihl = std::to_integer<std::uint8_t>(f[14]);
      const std::size_t ihl = std::size_t{vihl & 0xfu} * 4;
      if ((vihl >> 4) != 4 || ihl < 20 || f.size() < 14 + ihl + 8)
        return;
      if ((std::to_integer<std::uint8_t>(f[20]) & 0x3f) || f[21] != std::byte{0}) // MF/offset
        return;
      const auto proto = std::to_integer<std::uint8_t>(f[23]);
      std::uint16_t off;
      if (proto == 6)
        off = 16;
      else if (proto == 17)
        off = 6;
      else
        return;
      const auto start = static_cast<std::uint16_t>(14 + ihl);
      hdr[net_hdr::flags] = std::byte{net_hdr::needs_csum};
      std::memcpy(hdr + net_hdr::csum_start, &start, 2); // little-endian (checked in virtqueue)
      std::memcpy(hdr + net_hdr::csum_offset, &off, 2);
      ++stats_.tx_csum_offloaded;
    }
    bool reclaim_tx() noexcept {
      bool any = false;
      while (tx_.has_used()) {
        const int s = slot_of(tx_.pop_used(), tx_lease_, d_->tx_shift_, d_->tx_slots_);
        if (s < 0)
          continue;
        d_->release(tx_lease_[s], machine::dma_direction::to_device);
        tx_free_[tx_free_count_++] = static_cast<std::uint16_t>(s);
        any = true;
      }
      return any;
    }
    // The device's checksum verdict on the frame being completed (GUEST_CSUM).
    void note_rx_flags(std::byte flags) noexcept {
      last_rx_csum_ok_ = false;
      if (!(d_->features_ & feature::net_guest_csum))
        return;
      const auto fl = std::to_integer<std::uint8_t>(flags);
      if (fl & net_hdr::data_valid) {
        last_rx_csum_ok_ = true;
        ++stats_.rx_csum_valid;
      } else if (fl & net_hdr::needs_csum) {
        last_rx_csum_ok_ = true;
        ++stats_.rx_csum_partial;
      }
    }
    // Takes slot s's buffer back from the device (post_rx maps it again).
    vtr::lease unpost_rx(std::uint16_t s) noexcept {
      vtr::lease l = std::move(rx_lease_[s]);
      d_->dma_->unmap(l, machine::dma_direction::from_device);
      return l;
    }
    // Pops `n` used receive entries and posts their buffers again: the rest of a packet
    // that is dropped. Entries naming no buffer in flight are counted (bad_used).
    void repost_used(std::uint16_t n) noexcept {
      for (; n > 0; --n) {
        const int s = rx_slot_of(rx_.pop_used());
        if (s >= 0)
          post_rx(static_cast<std::uint16_t>(s), unpost_rx(static_cast<std::uint16_t>(s)));
      }
    }
    // With MRG_RXBUF, after the first entry of a packet was refused (an id naming no buffer
    // in flight, or a length past its buffer): how many entries the packet has is unknown,
    // and its other parts, read as packets, would hand frame bytes on as headers (a part
    // reading num_buffers 1 delivered, shifted; a flags byte reading DATA_VALID). Every
    // entry the device has returned is dropped and its buffer posted again (the device
    // returns a packet's buffers together, 5.1.6.4.2, so the packet ends among them), and
    // stats().rx_discarded counts them (review P9D-6).
    void discard_returned() noexcept {
      const std::uint16_t n = rx_.used_count();
      stats_.rx_discarded += n;
      repost_used(n);
    }
    // Pops one received packet (the caller checked has_used()); `fresh` replaces it.
    io::completion<std::size_t> take_rx(vtr::lease fresh) noexcept {
      const auto rxq = static_cast<std::uint16_t>(2 * index());
      const bool mergeable = d_->rx_shift_ == 0;
      for (;;) {
        if (!rx_.has_used())
          return {std::unexpected(io::error::io_failure), std::move(fresh)};
        const used_elem e = rx_.pop_used();
        const int si = rx_slot_of(e);
        if (si < 0) {
          if (mergeable)
            discard_returned();
          continue;
        }
        const auto s = static_cast<std::uint16_t>(si);
        vtr::lease filled = unpost_rx(s); // posted cleared: the whole capacity is spare
        // With MRG_RXBUF the header leads the buffer and the frame follows it; without, the
        // header is in its own descriptor and the buffer holds the frame alone.
        const std::uint32_t start = mergeable ? net_hdr_size : 0;
        const std::byte* hdr = mergeable ? filled.storage() : hdrs_ + std::size_t{s} * rx_hdr_bytes;
        if (e.len < net_hdr_size || e.len - net_hdr_size > filled.tailroom() - start) {
          ++stats_.rx_short; // no header, or more than the buffer holds: never read past it
          post_rx(s, std::move(filled));
          if (mergeable)
            discard_returned();
          kick(rx_, rxq);
          continue;
        }
        const std::uint32_t len = e.len - net_hdr_size;
        if (mergeable) {
          std::uint16_t buffers = 0;
          std::memcpy(&buffers, hdr + net_hdr::num_buffers, 2); // little-endian
          if (buffers != 1) {
            auto r = take_merged(e, s, std::move(filled), buffers, fresh);
            kick(rx_, rxq);
            if (r)
              return std::move(*r);
            continue;
          }
        }
        if (len == 0) {
          ++stats_.rx_short;
          post_rx(s, std::move(filled));
          kick(rx_, rxq);
          continue;
        }
        filled.set_region(start, len); // the frame alone: the header is stripped
        ++stats_.rx_frames;
        note_rx_flags(hdr[net_hdr::flags]);
        if (fresh.capacity() >= d_->rx_buffer_bytes()) {
          post_rx(s, std::move(fresh));
          kick(rx_, rxq);
          return {len, std::move(filled)};
        }
        // Too small to post: copy into the caller's buffer and repost ours. A frame that
        // does not fit is dropped and reported, never cut short and passed on as whole.
        if (len > fresh.tailroom()) {
          ++stats_.rx_too_long;
          post_rx(s, std::move(filled));
          kick(rx_, rxq);
          return {std::unexpected(io::error::message_too_long), std::move(fresh)};
        }
        ++stats_.rx_copied;
        std::memcpy(fresh.append(len).data(), filled.bytes().data(), len);
        post_rx(s, std::move(filled));
        kick(rx_, rxq);
        return {len, std::move(fresh)};
      }
    }
    // A mergeable packet whose header (in `first`, slot s, used entry e) names `buffers`
    // other than 1 (VIRTIO 1.2 5.1.6.4): its buffers are the next buffers - 1 used entries,
    // gathered into `fresh` by copying. Every buffer it used is posted again. A completion
    // (taking `fresh`) when the packet is delivered or does not fit `fresh`; nullopt, with
    // `fresh` unchanged, when it is dropped: 0 buffers, more than the device has returned
    // (a device error: it must return them together, 5.1.6.4.2), or a part that is no
    // buffer in flight or longer than its buffer.
    std::optional<io::completion<std::size_t>> take_merged(const used_elem& e, std::uint16_t s,
                                                           vtr::lease first, std::uint16_t buffers,
                                                           vtr::lease& fresh) noexcept {
      const std::uint16_t returned = rx_.used_count();
      if (buffers == 0 || buffers - 1 > returned) { // (int arithmetic)
        ++stats_.bad_used;
        post_rx(s, std::move(first));
        // More than returned: the packet claims every entry there is (never read past it).
        if (buffers != 0)
          repost_used(returned);
        return std::nullopt;
      }
      const std::uint32_t base = fresh.size();
      const std::byte flags = first.storage()[net_hdr::flags];
      bool fits = true, valid = true;
      const auto gather = [&](const std::byte* p, std::uint32_t n) noexcept {
        if (!fits || !valid)
          return;
        if (n > fresh.tailroom()) {
          fits = false;
          return;
        }
        std::memcpy(fresh.append(n).data(), p, n);
      };
      gather(first.storage() + net_hdr_size, e.len - net_hdr_size);
      post_rx(s, std::move(first));
      for (std::uint16_t i = 1; i < buffers; ++i) {
        const used_elem part = rx_.pop_used();
        const int ps = rx_slot_of(part);
        if (ps < 0) {
          valid = false; // counted (bad_used); the remaining parts are still reposted
          continue;
        }
        vtr::lease b = unpost_rx(static_cast<std::uint16_t>(ps));
        if (part.len > b.tailroom()) {
          ++stats_.rx_short;
          valid = false;
        } else {
          gather(b.storage(), part.len);
        }
        post_rx(static_cast<std::uint16_t>(ps), std::move(b));
      }
      const std::uint32_t total = fresh.size() - base;
      if (!valid || (fits && total == 0)) {
        if (valid)
          ++stats_.rx_short;
        fresh.set_region(fresh.offset(), base);
        return std::nullopt;
      }
      if (!fits) { // a frame that does not fit is dropped and reported, never cut short
        ++stats_.rx_too_long;
        fresh.set_region(fresh.offset(), base);
        return io::completion<std::size_t>{std::unexpected(io::error::message_too_long),
                                           std::move(fresh)};
      }
      ++stats_.rx_frames;
      ++stats_.rx_merged;
      note_rx_flags(flags);
      return io::completion<std::size_t>{std::size_t{total}, std::move(fresh)};
    }

    net_device* d_ = nullptr;
    split_queue rx_, tx_;
    std::byte* hdrs_ = nullptr;       // receive headers, without MRG_RXBUF
    std::byte* tx_records_ = nullptr; // per transmit slot: indirect table, then header
    // Per slot: max_queue of each, for a queue with MRG_RXBUF and INDIRECT_DESC.
    vtr::lease rx_lease_[max_queue];
    vtr::lease tx_lease_[max_queue];
    vtr::lease parked_[max_queue]; // receive buffers the domain could not map yet
    std::uint16_t parked_count_ = 0;
    std::uint16_t tx_free_[max_queue]{};
    std::uint16_t tx_free_count_ = 0;
    receive_awaiter* waiter_ = nullptr;
    net_stats stats_{};
    bool last_rx_csum_ok_ = false;
    bool started_ = false;
  };

private:
  // A device that does not reset may still DMA into the buffers it holds, so they cannot be
  // released: that is fatal rather than a quiet use-after-free.
  void reset_or_panic() noexcept {
    if (!t_->reset())
      panic("virtio: the device did not reset; its buffers cannot be released");
  }
  std::unexpected<init_error> fail(init_error e) noexcept {
    reset_or_panic(); // stop any DMA before buffers are released
    t_->set_status(status::failed);
    release_all();
    ready_ = false;
    t_ = nullptr;
    return std::unexpected(e);
  }
  // A lease the device no longer holds: its mapping ends (an IOMMU entry or a bounce
  // buffer, per transfer), then it goes back to its pool. Every mapped lease leaves the
  // device through here or through unmap() before it is handed on.
  void release(vtr::lease& l, machine::dma_direction dir) noexcept {
    if (l.empty())
      return;
    dma_->unmap(l, dir);
    l.reset();
  }
  // Every buffer, then the ring memory (after the reset: the device no longer reads it).
  void release_all() noexcept {
    for (unsigned i = 0; i < MaxPairs; ++i)
      q_[i].release_all();
    if (!mem_.empty())
      dma_->unmap_static(mem_);
    mem_ = {};
  }
  // The device's address of `p`, which lies in init's memory (mapped once, whole).
  [[nodiscard]] dma_addr static_dma(const void* p) const noexcept {
    return mem_dma_ + static_cast<std::uint64_t>(static_cast<const std::byte*>(p) - mem_.data());
  }
  bool setup(T& t, std::uint16_t q, split_queue& vq, std::uint16_t vector) noexcept {
    const bool ok = t.setup_queue(q, vq.size(), static_dma(vq.desc_area()),
                                  static_dma(vq.avail_area()), static_dma(vq.used_area()), vector);
    t.enable_queue(q);
    return ok;
  }
  bool read_link() const noexcept {
    if (!(features_ & feature::net_status))
      return true;
    return (t_->config16(6) & net_s_link_up) != 0; // le16 status after the MAC
  }
  // VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET (5.1.6.5.5): true if the device took it, false if it
  // answered with an error, control_timeout if it never answered (bounded wait).
  std::expected<bool, init_error> set_pairs(std::uint16_t n) noexcept
    requires(multi)
  {
    std::byte* c = ctl_.command; // class, command | pairs (le16) | ack
    c[0] = std::byte{net_ctrl_mq};
    c[1] = std::byte{net_ctrl_mq_vq_pairs_set};
    std::memcpy(c + 2, &n, 2); // little-endian (checked in virtqueue)
    c[4] = std::byte{0xff};
    split_queue& q = ctl_.queue;
    q.descriptor(0) = {static_dma(c).value, 2, desc_next, 1};
    q.descriptor(1) = {static_dma(c + 2).value, 2, desc_next, 2};
    q.descriptor(2) = {static_dma(c + 4).value, 1, desc_write, 0};
    q.publish(0);
    t_->notify(ctl_.index);
    for (unsigned i = 0; i < control_poll_attempts; ++i)
      if (q.has_used()) {
        (void)q.pop_used();
        return std::to_integer<std::uint8_t>(*static_cast<volatile std::byte*>(c + 4)) == net_ok;
      }
    return std::unexpected(init_error::control_timeout);
  }

  struct no_control {};
  struct control_state {
    split_queue queue;
    std::byte* command = nullptr;
    std::uint16_t index = 0;
  };

  T* t_ = nullptr;
  Dma* dma_ = nullptr;
  std::span<std::byte> mem_{}; // init's memory while mapped for the device
  dma_addr mem_dma_{};
  net_queue q_[MaxPairs];
  std::uint16_t rx_slots_ = 0, tx_slots_ = 0; // receive buffers and transmit chains per queue
  std::uint8_t rx_shift_ = 1, tx_shift_ = 1;  // chain head = slot << shift
  std::uint16_t pairs_ = 1;
  std::uint64_t features_ = 0;
  io::mac_address mac_{};
  bool ready_ = false;
  bool link_up_ = true;
  // The control queue, with several pairs only.
  [[no_unique_address]] std::conditional_t<multi, control_state, no_control> ctl_;
  // With several pairs: set by core 0 once the device was reset after DEVICE_NEEDS_RESET;
  // each pair's core then releases its own buffers at its next poll (M3 review M3A-3).
  struct no_stop_flag {};
  [[no_unique_address]] std::conditional_t<multi, std::atomic<bool>, no_stop_flag> stopped_{};
  [[nodiscard]] bool stopped() const noexcept {
    if constexpr (multi)
      return stopped_.load(std::memory_order_acquire);
    else
      return false;
  }
};

} // namespace vtr::virtio
