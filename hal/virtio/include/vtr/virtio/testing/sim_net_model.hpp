// A simulated virtio-net device: implements the transport concept with the register state
// machine of a modern virtio-pci device, and processes the driver's virtqueues in host
// memory (device addresses are host pointers). Faults can be injected. Models the offered
// features the driver may negotiate: EVENT_IDX (avail_event/used_event, counting the
// interrupts a real device would raise), CSUM (completes NEEDS_CSUM checksums on
// transmit), GUEST_CSUM (receive header flags chosen by the test), STATUS (link state),
// MRG_RXBUF (a frame spread over as many buffers as it needs, at most rx_buffer_limit
// bytes each, used together; num_buffers can be forged) and INDIRECT_DESC (indirect
// tables followed, and checked: no nesting, no NEXT beside INDIRECT, a length that is a
// multiple of 16). Not for images.
//
// A frame for the device to cut (HOST_TSO) is a violation here: the model that cuts it needs a
// network stack, and is a class derived from this one.
#pragma once

#include <algorithm>
#include <cstring>
#include <deque>
#include <span>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/virtio/transport.hpp>
#include <vtr/virtio/virtqueue.hpp>

namespace vtr::virtio::testing {

using machine::testing::host_dma;

// The device (above). It does not move while a driver runs.
class sim_net_model {
public:
  // What the device offers, and the faults that it has from the start.
  struct options {
    std::uint64_t features = feature::version_1 | feature::net_mac | feature::net_status |
                             feature::ring_event_idx | feature::net_csum | feature::net_guest_csum |
                             feature::net_mrg_rxbuf | feature::indirect_desc |
                             feature::net_host_tso4 | feature::net_host_tso6;
    std::uint16_t queue_max = 256;
    bool reject_features = false;
    bool reverse_tx_completion = false; // complete transmissions out of order
    bool corrupt_used_ids = false;      // report used ids that were never posted
    bool record_tx = true;              // keep transmitted frames in `sent` (benchmarks: no)
    std::uint16_t msix_vectors = 4;     // vectors the device takes
    bool config_changes_once = false;   // the generation moves during the first config read
    bool config_never_settles = false;  // the generation moves on every read
    bool never_resets = false;          // a write of 0 to the status never takes effect
    // Queue pairs (VIRTIO_NET_F_MQ with CTRL_VQ offered when above 1; at most max_pairs).
    std::uint16_t pairs = 1;
    bool refuse_pairs = false;   // answer VQ_PAIRS_SET with VIRTIO_NET_ERR
    bool ignore_control = false; // never answer a control command
    // max_virtqueue_pairs as the configuration reports it (-1: `pairs`); a device that
    // reports more than it has, or a value outside 1..0x8000 (5.1.4.2).
    std::int32_t reported_pairs = -1;
  };
  static constexpr std::uint16_t max_pairs = 8;
  unsigned generation_reads = 0;
  bool stuck_reset = false; // from now on, resets never complete (as options::never_resets)
  bool gone = false;        // left the bus: the status reads all ones, and no reset completes
  sim_net_model() : o_() {}
  explicit sim_net_model(options chosen);
  virtual ~sim_net_model() = default;

  // --- transport ---------------------------------------------------------------------------
  bool reset() noexcept;
  std::uint8_t status() noexcept { return gone ? status::absent : status_; }
  void set_status(std::uint8_t to) noexcept;
  std::uint64_t device_features() noexcept { return o_.features; }
  void set_driver_features(std::uint64_t accepted) noexcept;
  // Pairs' queues 0 to 2 * pairs - 1, then the control queue (with MQ).
  std::uint16_t queue_max(std::uint16_t index) noexcept;
  bool setup_queue(std::uint16_t index, std::uint16_t size, dma_addr da, dma_addr aa, dma_addr ua,
                   std::uint16_t vector) noexcept;
  void enable_queue(std::uint16_t index) noexcept { q_[index].enabled = true; }
  bool set_config_vector(std::uint16_t vector) noexcept;
  void notify(std::uint16_t index) noexcept;
  // A device that stops consuming its transmit queue (the ring fills), then catches up:
  // set hold_tx, then call release_tx().
  bool hold_tx = false;
  void release_tx();
  std::uint8_t config8(std::uint16_t off) noexcept;
  std::uint16_t config16(std::uint16_t off) noexcept;
  // Changes once while the driver reads, if asked to, so the driver must read again.
  std::uint8_t config_generation() noexcept;
  std::uint8_t isr() noexcept;

  // --- the wire ------------------------------------------------------------------------------
  // Delivers a frame into the next available receive buffer of `pair`'s receive queue;
  // false if none (or the pair is not in use: the device uses pairs past the first only
  // after VQ_PAIRS_SET, 5.1.6.5.5).
  bool deliver(std::span<const std::byte> frame, std::uint16_t pair = 0);
  // Mergeable receive buffers (VIRTIO 1.2 5.1.6.4): at most this many bytes, header
  // included, go into each buffer (0: as many as it holds), so a frame can be spread
  // over several; and the num_buffers written into the header (-1: the true count).
  std::size_t rx_buffer_limit = 0;
  int force_num_buffers = -1;
  // The next mergeable packet's first used entry gets a length past its buffer (2.7.8),
  // its other entries the true ones (a device that corrupts one entry).
  bool overlong_first_len = false;
  // Or an id naming no buffer (its buffer is then never returned).
  bool bad_first_id = false;

  std::deque<std::vector<std::byte>> sent;
  std::deque<std::uint16_t> sent_pair; // the pair each frame in `sent` went out on
  std::uint16_t active_pairs = 1;      // set by VQ_PAIRS_SET
  unsigned control_commands = 0;

  // --- a hostile device (fuzzing) ------------------------------------------------------------
  // Writes a used entry with any id and length into queue `qi` (0 receive, 1 transmit) and
  // publishes it, whether or not that buffer was ever posted.
  void inject_used(unsigned qi, std::uint16_t id, std::uint32_t len) noexcept;
  // Moves the published used index by `delta` without writing entries (stale or garbage
  // entries become visible, or entries are taken back).
  void skew_used(unsigned qi, std::uint16_t delta) noexcept;
  std::uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
  std::uint64_t driver_features = 0;
  unsigned resets = 0, notifications = 0, interrupts = 0, rx_dropped = 0, csum_completed = 0,
           isr_reads = 0, indirect_sent = 0, // frames sent through an indirect table
      gso_frames = 0, gso_pieces = 0;        // frames with gso_type set, and what they made
  std::uint8_t rx_flags = 0;                 // virtio_net_hdr flags put on received frames
  bool link = true;

  [[nodiscard]] bool driver_ok() const noexcept { return status_ & status::driver_ok; }
  // The MSI-X vector that queue `index` was set up with.
  [[nodiscard]] std::uint16_t vector_of(std::uint16_t index) const noexcept;
  // Whether queue `index` was enabled (queue_enable written) since the last reset.
  [[nodiscard]] bool enabled(std::uint16_t index) const noexcept { return q_[index].enabled; }
  // Driver-side rules of VIRTIO 1.2 broken so far (the device checks them on every
  // access; a conforming driver leaves this empty). With VTR_BARRIER_TRACE (the tests),
  // a notification with no store-ordering barrier since the last one is one too.
  std::vector<const char*> violations;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check ordering_;
#endif
  // The device hit an error it cannot recover from (VIRTIO 1.2 2.1.2): it sets
  // DEVICE_NEEDS_RESET and signals a configuration change.
  void enter_needs_reset() noexcept { status_ |= status::needs_reset; }

protected:
  // A frame with gso_type set (VIRTIO 1.2 5.1.6.2), which went out on `pair`, with its header.
  virtual void segment(const std::byte*, const std::vector<std::byte>&, std::uint16_t);
  void violation(const char* what);

private:
  struct queue {
    std::uint16_t size = 0;
    virtio::desc* desc = nullptr;
    std::uint16_t* avail = nullptr;
    std::uint16_t* used = nullptr;
    std::uint16_t vector = no_vector;
    bool enabled = false;
    bool starved = false; // receive: found empty, closed until notified
    std::uint16_t next_avail = 0;
    std::uint16_t used_idx = 0;
  };
  bool live(const queue& q) const noexcept;
  std::uint16_t avail_idx(const queue& q) noexcept;
  // Visits the descriptors of the chain at `head` in order, an indirect descriptor's table
  // in its place, checking 2.7.5, 2.7.5.1 and 2.7.5.3: readable descriptors before
  // writable ones; no loops or chains longer than the queue; INDIRECT only when
  // negotiated, never with NEXT, never inside a table, and a table length that is a
  // nonzero multiple of 16. False (after the violation) for a chain the device cannot
  // follow; it is then not used.
  template <class Visit>
  bool walk(const queue& q, std::uint16_t head, Visit&& visit);
  bool check_chain(const queue& q, std::uint16_t head);
  // Bytes the device may write into the chain at `head` (checked).
  std::size_t writable_bytes(const queue& q, std::uint16_t head);
  // A received packet: its header, then its frame.
  struct packet {
    std::span<const std::byte> hdr, frame;
    [[nodiscard]] std::size_t size() const noexcept { return hdr.size() + frame.size(); }
    // Copies n bytes from offset `pos` of the packet to `dst`.
    void copy(std::byte* dst, std::size_t pos, std::size_t n) const noexcept;
  };
  // Writes `p` from offset `from` into the writable descriptors of the chain at `head`, at
  // most `limit` bytes; returns the bytes written.
  std::size_t fill(const queue& q, std::uint16_t head, const packet& p, std::size_t from,
                   std::size_t limit);
  std::vector<std::uint16_t> heads_; // deliver_mergeable's, kept to reuse its storage
  // As many buffers as the packet needs, each written up to rx_buffer_limit, used together
  // (5.1.6.4.2): none is taken unless all are there (QEMU checks first, then waits for a
  // notification, as for an empty queue).
  bool deliver_mergeable(queue& q, std::byte (&hdr)[12], std::span<const std::byte> frame);
  bool event_idx() const noexcept { return driver_features & feature::ring_event_idx; }
  static void set_avail_event(queue& q, std::uint16_t v) noexcept;
  void push_used(queue& q, std::uint16_t id, std::uint32_t len, bool count_interrupt = false);
  // An entry at the device's used index, not yet visible to the driver.
  void write_used(queue& q, std::uint16_t id, std::uint32_t len);
  // Makes the entries written since `old` visible at once.
  void publish_used(queue& q, std::uint16_t old, bool count_interrupt);
  // Completes a NEEDS_CSUM checksum: the ones' complement sum from csum_start to the end,
  // complemented, at csum_start + csum_offset.
  void complete_checksum(const std::byte* hdr, std::vector<std::byte>& frame);
  std::uint16_t control_index() const noexcept { return static_cast<std::uint16_t>(2 * o_.pairs); }
  // One command per chain: class, command | data | ack (the driver's three descriptors).
  void process_control();
  void process_tx(std::uint16_t qi);

  static constexpr std::uint16_t queue_count = 2 * max_pairs + 1;
  options o_;
  std::uint8_t status_ = 0;
  std::uint8_t generation_ = 0;
  queue q_[queue_count]{};
};
static_assert(transport<sim_net_model>);

} // namespace vtr::virtio::testing

#include <vtr/virtio/testing/detail/sim_net_model_impl.hpp> // IWYU pragma: export
