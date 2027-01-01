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
// Negotiated when offered and enabled in net_config, each with a software path kept:
// EVENT_IDX, CSUM, GUEST_CSUM, STATUS, MRG_RXBUF, INDIRECT_DESC, HOST_TSO4 and HOST_TSO6,
// and with MaxPairs > 1 CTRL_VQ and MQ (README, Features). What throws: README, Errors.
//
// The member functions' bodies are in detail/net_impl.hpp, included at the end.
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
  bool event_idx = true;        // negotiate VIRTIO_F_RING_EVENT_IDX if offered
  bool checksum_offload = true; // negotiate CSUM and GUEST_CSUM if offered
  bool mergeable_rx = true;     // negotiate MRG_RXBUF if offered
  bool indirect_desc = true;    // negotiate INDIRECT_DESC if offered
  // Negotiate HOST_TSO4 and HOST_TSO6 when both are offered, with CSUM (VIRTIO 1.2
  // 5.1.3.1): capabilities() then gives tso_max_frame, and try_transmit_segmented sends
  // a TCP frame of several segments that the device cuts.
  bool segmentation_offload = true;

  // Whether init takes it as it is written. Otherwise init rounds queue_size down to one that is
  // valid, or fails for one below 2.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return queue_size >= 2 && queue_size <= max_queue && std::has_single_bit(queue_size);
  }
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
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(init_error why) noexcept {
  switch (why) {
  case init_error::no_version_1:
    return "the card is of a kind from before virtio 1.0";
  case init_error::features_rejected:
    return "the card refuses what it offered itself";
  case init_error::queue_unavailable:
    return "the card has no queue for packets, or too few";
  case init_error::no_memory:
    return "there is too little memory for the rings, or none that the card can reach";
  case init_error::no_buffers:
    return "there are no buffers to receive into";
  case init_error::vector_rejected:
    return "the card does not take an interrupt";
  case init_error::reset_timeout:
    return "the card does not answer";
  case init_error::config_unstable:
    return "the card's description keeps changing while its address is read";
  case init_error::control_timeout:
    return "the card does not say whether it takes several queues";
  case init_error::bad_queue:
    return "the card has no such queue, or it is started already";
  }
  return "unknown error";
}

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
  // started by queue(i).start() on their own cores. A device that an earlier init started is
  // shut down first (shutdown(), with its rule about several pairs); a receive that waits then
  // goes on with the new device.
  std::expected<void, init_error> init(T& t, Dma& dma, std::span<std::byte> mem,
                                       buffer_pool& rx_pool, const net_config& cfg) noexcept;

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
  // reads down from then on (reported here if it was up), a waiting receive throws
  // io_failure at the next poll (README, Errors), and stats().needs_reset counts it.
  // ready() is then false; initializing it again is the composition's choice.
  //
  // With several pairs the other cores are using their queues: this resets the device
  // (no more DMA), releases pair 0's buffers and marks the device stopped; each other pair
  // releases its own buffers into its own pool at its core's next poll, and fails its
  // waiting receive. Call shutdown() once those cores are done with their queues.
  std::optional<bool> link_changed() noexcept;

  // Resets the device, then releases every in-flight buffer; a waiting receive throws
  // state_conflict (closed) at the next poll. With several pairs this releases the other cores'
  // buffers into their pools: call it after those cores have stopped using their queues.
  void shutdown() noexcept;
  // Whether init's ring memory is mapped for the device (from init until shutdown).
  [[nodiscard]] bool memory_mapped() const noexcept { return !mem_.empty(); }

  // --- one pair: the device is its queue ------------------------------------------------
  using receive_awaiter = typename net_queue::receive_awaiter;
  receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept
    requires(!multi)
  {
    return q_[0].receive(std::move(l), tok);
  }
  io::outcome<void> try_transmit(vtr::lease l)
    requires(!multi)
  {
    return q_[0].try_transmit(std::move(l));
  }
  io::outcome<void> try_transmit_segmented(vtr::lease l, std::uint32_t segment_size)
    requires(!multi)
  {
    return q_[0].try_transmit_segmented(std::move(l), segment_size);
  }
  [[nodiscard]] bool has_room(std::size_t frames) noexcept
    requires(!multi)
  {
    return q_[0].has_room(frames);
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
  // Whether a receive waits, and whether the next poll() ends it though no frame has come: it was
  // canceled, or the device stopped.
  [[nodiscard]] bool receiving() const noexcept
    requires(!multi)
  {
    return q_[0].waiter_ != nullptr;
  }
  [[nodiscard]] bool receive_ends() const noexcept
    requires(!multi)
  {
    return receiving() && (q_[0].receive_canceled() || !ready());
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept;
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
    std::expected<void, init_error> start(buffer_pool& pool) noexcept;

    // --- packet_device -------------------------------------------------------------------
    class receive_awaiter;
    receive_awaiter receive(vtr::lease l, io::cancel_token tok = {}) noexcept {
      return {this, std::move(l), tok};
    }

    io::outcome<void> try_transmit(vtr::lease l) { return transmit(std::move(l), 0); }
    // A TCP frame of several segments (io::segmenting_packet_device), its checksum field
    // holding the pseudo-header sum over the whole length, for the device to cut into
    // `segment_size` bytes of payload each (VIRTIO 1.2 5.1.6.2: GSO_TCPV4 or GSO_TCPV6,
    // NEEDS_CSUM). Refused (invalid_argument) without HOST_TSO, for a frame that is not
    // IPv4 or IPv6 TCP without extension headers or fragmentation, and for one carrying
    // CWR (its ECN bit would need HOST_ECN; the TCP sender never puts it in a burst).
    io::outcome<void> try_transmit_segmented(vtr::lease l, std::uint32_t segment_size);
    // io::bounded_packet_device.
    [[nodiscard]] bool has_room(std::size_t frames) noexcept {
      if (tx_free_count_ >= frames || !live())
        return true;
      reclaim_tx();
      return tx_free_count_ >= frames;
    }

  private:
    io::outcome<void> transmit(vtr::lease l, std::uint32_t segment_size);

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
    bool poll() noexcept;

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
      bool await_ready() noexcept;
      void await_suspend(std::coroutine_handle<> h) noexcept;
      // Throws: io::raise_packet_failure's kinds for a code that is not a value (README).
      io::completion<std::size_t> await_resume();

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
    [[nodiscard]] bool receive_canceled() const noexcept { return waiter_->canceled_; }
    bool post_all(buffer_pool& pool) noexcept;
    void kick(split_queue& vq, std::uint16_t q) noexcept;
    // Gives slot `s` to the device with `l`; when the domain cannot map `l` now, the lease
    // waits in parked_ (unmapped, invisible to the device) for repost_parked. False then.
    bool post_rx(std::uint16_t s, vtr::lease l) noexcept;
    // Tries each parked receive buffer again (once per poll: a domain that stays
    // exhausted costs one map attempt per parked slot, never a loop); true if any posted.
    bool repost_parked() noexcept;
    // Valid used entry (the head of a chain in flight) -> slot, or -1.
    int slot_of(const used_elem& e, const vtr::lease* leases, unsigned shift,
                std::uint16_t slots) noexcept;
    int rx_slot_of(const used_elem& e) noexcept {
      return slot_of(e, rx_lease_, d_->rx_shift_, d_->rx_slots_);
    }
    void release_all() noexcept;
    // The virtio_net_hdr sent with an ordinary frame `l` (VIRTIO 1.2 5.1.6.2): flags and
    // the checksum fields when CSUM was negotiated; gso_type, hdr_len and gso_size stay 0
    // (the frame is not cut: try_transmit_segmented's frames take gso_header instead),
    // num_buffers is 0 on transmit.
    void fill_tx_header(std::byte* hdr, const vtr::lease& l) noexcept;
    // The header of a frame for the device to cut (VIRTIO 1.2 5.1.6.2.1): NEEDS_CSUM over
    // the TCP segment, gso_type by family, hdr_len the headers through TCP's, gso_size the
    // segment size. False if the frame cannot be segmented (see try_transmit_segmented).
    bool gso_header(std::byte* hdr, std::span<const std::byte> f,
                    std::uint32_t segment_size) const noexcept;
    // Asks the device to complete the TCP or UDP checksum of an IPv4 frame (the stack
    // wrote the pseudo-header sum when capabilities() said tx_checksum_offload). Other
    // frames, fragments included, carry complete checksums and are left alone.
    void mark_checksum(std::byte* hdr, std::span<const std::byte> f) noexcept;
    bool reclaim_tx() noexcept;
    // The device's checksum verdict on the frame being completed (GUEST_CSUM).
    void note_rx_flags(std::byte flags) noexcept;
    // Takes slot s's buffer back from the device (post_rx maps it again).
    vtr::lease unpost_rx(std::uint16_t s) noexcept;
    // Pops `n` used receive entries and posts their buffers again: the rest of a packet
    // that is dropped. Entries naming no buffer in flight are counted (bad_used).
    void repost_used(std::uint16_t n) noexcept;
    // With MRG_RXBUF, after the first entry of a packet was refused (an id naming no buffer
    // in flight, or a length past its buffer): how many entries the packet has is unknown,
    // and its other parts, read as packets, would hand frame bytes on as headers (a part
    // reading num_buffers 1 delivered, shifted; a flags byte reading DATA_VALID). Every
    // entry the device has returned is dropped and its buffer posted again (the device
    // returns a packet's buffers together, 5.1.6.4.2, so the packet ends among them), and
    // stats().rx_discarded counts them (review P9D-6).
    void discard_returned() noexcept;
    // Pops one received packet (the caller checked has_used()); `fresh` replaces it.
    io::completion<std::size_t> take_rx(vtr::lease fresh) noexcept;
    // A mergeable packet whose header (in `first`, slot s, used entry e) names `buffers`
    // other than 1 (VIRTIO 1.2 5.1.6.4): its buffers are the next buffers - 1 used entries,
    // gathered into `fresh` by copying. Every buffer it used is posted again. A completion
    // (taking `fresh`) when the packet is delivered or does not fit `fresh`; nullopt, with
    // `fresh` unchanged, when it is dropped: 0 buffers, more than the device has returned
    // (a device error: it must return them together, 5.1.6.4.2), or a part that is no
    // buffer in flight or longer than its buffer.
    std::optional<io::completion<std::size_t>> take_merged(const used_elem& e, std::uint16_t s,
                                                           vtr::lease first, std::uint16_t buffers,
                                                           vtr::lease& fresh) noexcept;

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
  // One copy: init, link_changed and shutdown each come to it, and none of them is hot.
  [[gnu::noinline]] void reset_or_panic() noexcept {
    if (!stop_device(*t_))
      panic("virtio: the device did not reset; its buffers cannot be released");
  }
  std::unexpected<init_error> fail(init_error e) noexcept;
  // A lease the device no longer holds: its mapping ends (an IOMMU entry or a bounce
  // buffer, per transfer), then it goes back to its pool. Every mapped lease leaves the
  // device through here or through unmap() before it is handed on.
  void release(vtr::lease& l, machine::dma_direction dir) noexcept;
  // Every buffer, then the ring memory (after the reset: the device no longer reads it).
  void release_all() noexcept;
  // The device's address of `p`, which lies in init's memory (mapped once, whole).
  [[nodiscard]] dma_addr static_dma(const void* p) const noexcept {
    return mem_dma_ + static_cast<std::uint64_t>(static_cast<const std::byte*>(p) - mem_.data());
  }
  bool setup(T& t, std::uint16_t q, split_queue& vq, std::uint16_t vector) noexcept;
  // The device runs, whatever became of an earlier one. No other pair has started yet.
  void mark_ready() noexcept {
    ready_ = true;
    failed_ = false;
    if constexpr (multi)
      stopped_.store(false, std::memory_order_relaxed);
  }
  bool read_link() const noexcept;
  // VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET (5.1.6.5.5): true if the device took it, false if it
  // answered with an error, control_timeout if it never answered (bounded wait).
  std::expected<bool, init_error> set_pairs(std::uint16_t n) noexcept
    requires(multi);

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
  bool failed_ = false; // stopped after DEVICE_NEEDS_RESET (one pair; several: stopped_)
  bool link_up_ = true;
  // The control queue, with several pairs only.
  [[no_unique_address]] std::conditional_t<multi, control_state, no_control> ctl_;
  // With several pairs: set by core 0 once the device was reset after DEVICE_NEEDS_RESET;
  // each pair's core then releases its own buffers at its next poll (M3 review M3A-3).
  struct no_stop_flag {};
  [[no_unique_address]] std::conditional_t<multi, std::atomic<bool>, no_stop_flag> stopped_{};
  [[nodiscard]] bool stopped() const noexcept;
  // A pair not live: io_failure after DEVICE_NEEDS_RESET, else closed (shut down, not started).
  [[nodiscard]] io::error stop_code() const noexcept {
    return stopped() || failed_ ? io::error::io_failure : io::error::closed;
  }
};

} // namespace vtr::virtio

#include <vtr/virtio/detail/net_impl.hpp> // IWYU pragma: export
