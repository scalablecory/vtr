// Transfers by one legacy channel of the BCM2835 DMA engine, as awaiters that own their
// buffers. The registers, the control block and the channel's own start and stop are in
// dma_engine.hpp.
//
// dma_channel<B, Domain, Clock> drives one channel the firmware leaves to the ARM
// (`brcm,dma-channel-mask`). Every address the engine sees comes from the channel's DMA
// domain (decision 0039): the control blocks (caller's memory, mapped to_device for each
// transfer, so a non-coherent domain cleans them), the source (to_device: cleaned) and the
// destination (from_device: invalidated when mapped and again when unmapped, after the
// engine is done and before the completion hands the lease back).
//   copy(src, dst)            src's bytes into dst's (the same size)
//   to_peripheral(src, p)     src's bytes to a peripheral's FIFO register, paced by its
//                             DREQ (PERMAP), the address not incremented
//   from_peripheral(dst, p)   dst's bytes from a peripheral's FIFO register, paced alike
// A transfer is one control block, or on a lite channel (7 to 14: TXFR_LEN is 16 bits) a
// chain of them, each at most 65532 bytes, up to the control blocks the caller gave.
// Lengths and addresses are whole 32-bit words (unsupported otherwise).
//
// Under a domain that is not coherent, a destination owns the cache lines it touches: the
// bytes that complete its first and last lines (dma_line_bytes) are its lease's own headroom
// and tailroom, which nobody writes until the completion. Any other destination is
// unsupported: a line shared with something the CPU writes meanwhile goes back to memory
// over the bytes the engine put there, and no maintenance afterwards finds them again. A
// source may share its lines.
//
// poll() starts the next transfer, sees END with no write outstanding or ERROR (DEBUG's bits
// cleared, the channel stopped: fault), unmaps and completes. No END by the bound (the
// slack plus the bytes at the slowest rate allowed) is timeout, and a cancel of the active
// transfer stops it; `transferred` is what the engine had moved (the control blocks done
// and the current one's TXFR_LEN).
//
// Interrupts (the last template argument, off by default): INTEN is set on a chain's last
// control block, so the channel's line rises when the whole transfer ends, and on an
// error. The composition polls the driver when the line fires and re-arms the line
// afterwards: every path of poll() that ends a transfer clears CS.INT first. Channels 11
// to 14 share one line, so poll every driver on it. The bound stays: a lost interrupt
// costs the wait until next_due(), not the transfer.
//
// Quarantine. Every stop (an error, the bound, a cancel) waits for the writes the engine
// has launched. When they do not drain the memory may still be written, so nothing of the
// transfer is given back: it completes as `fault` with no leases, wedged() is true, and
// the leases stay in the queue's slot, still mapped. Transfers queued or submitted
// meanwhile complete as `fault` with their leases at the next poll(). Nobody has to ask for
// the release: poll() looks again, next_due() is at most dma_wedged_recheck away, and once
// the writes have landed the channel is reset, the leases go back to their owners and
// transfers run again.
//
// Destroying the driver stops an abandoned transfer still running (a bounded wait). If the
// channel is wedged, or that stop fails, the destructor waits no longer and frees nothing:
// it leaves the channel paused and leaks the leases, never calling their release. So
// - what the leases came from must stay alive for the rest of the program (static storage):
//   a buffer pool destroyed with one still out panics, rather than reuse the memory;
// - the control blocks may be reused: a paused channel fetches none, and the engine only
//   ever reads them;
// - init() of a new driver on the channel finds the writes outstanding and refuses with
//   `fault`, leaving the channel paused, until they have landed.
//
// Not offered: 2D mode, 128-bit widths, the DMA4 channels of the BCM2711, channel 15
// (another block).
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/bcm2835/dma_engine.hpp> // IWYU pragma: export
#include <vtr/buffer/lease.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

// How often a wedged channel's outstanding writes are looked at again.
inline constexpr time::duration dma_wedged_recheck = time::milliseconds(1);

enum class dma_error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a malformed request (sizes that differ, an empty one)
  unsupported,      // what the channel cannot do (not whole words, past its control blocks, a
                    // destination that shares a cache line)
  unaddressable,    // a buffer or the control blocks outside what the engine reaches
  no_buffer_space,  // the channel's queue is full
  timeout,          // no END within the bound
  fault,            // the engine reported an error (DEBUG's bits), or the channel is wedged
  in_use,           // init: a channel the ARM may not use, or one with transfers in flight
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(dma_error why) noexcept {
  switch (why) {
  case dma_error::canceled:
    return "the copy was canceled";
  case dma_error::invalid_argument:
    return "there is nothing to copy, or the two sides differ in size";
  case dma_error::unsupported:
    return "this copy engine cannot make such a copy: too long, or not whole words";
  case dma_error::unaddressable:
    return "the copy engine cannot reach this memory";
  case dma_error::no_buffer_space:
    return "too many copies are waiting already";
  case dma_error::timeout:
    return "the copy did not end in time";
  case dma_error::fault:
    return "the copy engine failed";
  case dma_error::in_use:
    return "something else uses this copy engine";
  }
  return "unknown error";
}
template <class T>
using dma_result = std::expected<T, dma_error>;

struct dma_completion {
  dma_result<void> status;
  std::uint32_t transferred = 0; // bytes the engine moved
  vtr::lease buffer;             // the source of a copy or a to_peripheral; the destination
                                 // of a from_peripheral (empty when a wedged channel kept it)
  vtr::lease destination;        // a copy's destination
};

// A peripheral end: its FIFO register's bus address (0x7e204004 for SPI0's, say) and the
// DREQ that paces it (PERMAP: 6 for SPI0 TX, 7 for SPI0 RX, 2 for PCM TX, 3 for PCM RX,
// 5 for PWM, ...; 0 for none: the engine runs free).
struct dma_peripheral {
  dma_addr address{};
  std::uint8_t dreq = 0;
};

struct dma_channel_config {
  unsigned channel = 0;
  std::uint32_t channel_mask = 0; // required: brcm,dma-channel-mask (bit n: channel n)
  std::uint8_t priority = 0, panic_priority = 0;
  std::uint32_t min_bytes_per_second = 1'000'000; // the bound's rate: slower is timeout
  time::duration slack = time::milliseconds(10);
  std::uint32_t max_block_bytes = 0; // a control block's most; 0: the channel's limit
};

namespace detail {
enum class dma_kind : std::uint8_t { copy, to_peripheral, from_peripheral };
struct dma_params {
  dma_kind kind = dma_kind::copy;
  dma_peripheral peripheral{};
  vtr::lease* second = nullptr; // a copy's destination, taken by submit
};
struct dma_payload {
  dma_params p{};
  vtr::lease second; // a copy's destination, until the transfer ends
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth = 4,
          bool Interrupts = false>
class dma_channel {
  using queue_type = io::op_queue<detail::dma_payload, Depth>;
  using slot = typename queue_type::slot;
  using dir = machine::dma_direction;

public:
  struct transfer_ops {
    using backend_type = dma_channel;
    using table_type = typename queue_type::table_type;
    using params_type = detail::dma_params;
    using result_type = dma_completion;
    static table_type& table(dma_channel& c) noexcept { return c.q_.table(); }
    static io::result<bool> submit(dma_channel& c, slot& s, const params_type& p) noexcept;
    static void cancel(dma_channel& c, slot& s) noexcept { c.cancel(s); }
    static result_type finish(dma_channel&, slot& s) noexcept;
    static result_type fail(io::error e, vtr::lease&& buffer) noexcept;
  };
  using awaiter = io::slot_awaiter<transfer_ops>;

  // `bus`: the DMA block (its first 0x1000 bytes). `cbs`: control-block memory the engine
  // can reach, owned by the caller while the channel exists. `domain` and `clock` outlive
  // the channel. Nothing is touched until init().
  dma_channel(B bus, Domain& domain, Clock& clock, std::span<dma_cb> cbs,
              const dma_channel_config& cfg) noexcept
      : engine_(bus, cfg.channel), domain_(&domain), clock_(&clock), cbs_(cbs), cfg_(cfg) {}
  dma_channel(const dma_channel&) = delete;
  dma_channel& operator=(const dma_channel&) = delete;
  // The channel outlives its waiters; a transfer whose waiter is gone is stopped here, and
  // its leases released, or leaked when the engine may still write them (see the top).
  ~dma_channel();

  // Refuses a channel the ARM may not use (in_use) or past 14 (invalid_argument), no
  // control blocks (invalid_argument), blocks the engine cannot reach (unaddressable), and
  // a channel whose earlier writes are still outstanding (fault: try again later); enables
  // the channel in ENABLE, resets it and reads whether it is a lite one. It may be called
  // again: in_use, with nothing touched, while a transfer is queued, running or quarantined;
  // otherwise the channel begins anew, and one refused then takes no transfer.
  [[nodiscard]] dma_result<void> init() noexcept;

  // A copy's awaiter: the slot awaiter, and the destination until the channel takes it
  // (a copy refused or canceled before it was submitted hands it back in the completion).
  // Not movable: await it where it is made.
  class copy_awaiter {
  public:
    copy_awaiter(dma_channel& c, vtr::lease src, vtr::lease dst, io::cancel_token t) noexcept
        : dst_(std::move(dst)),
          inner_(c, std::move(src), detail::dma_params{detail::dma_kind::copy, {}, &dst_}, t) {}
    copy_awaiter(const copy_awaiter&) = delete;
    copy_awaiter& operator=(const copy_awaiter&) = delete;
    bool await_ready() noexcept { return inner_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return inner_.await_suspend(h); }
    dma_completion await_resume() noexcept;

  private:
    vtr::lease dst_;
    awaiter inner_;
  };

  copy_awaiter copy(vtr::lease src, vtr::lease dst, io::cancel_token t = {}) noexcept;
  awaiter to_peripheral(vtr::lease src, dma_peripheral p, io::cancel_token t = {}) noexcept;
  awaiter from_peripheral(vtr::lease dst, dma_peripheral p, io::cancel_token t = {}) noexcept;

  // --- io::event_source -----------------------------------------------------------------
  bool poll() noexcept;
  [[nodiscard]] time::instant next_due() const noexcept;

  [[nodiscard]] bool lite() const noexcept { return engine_.lite(); }
  // Whether the engine may still write a stopped transfer's memory (Quarantine, above).
  [[nodiscard]] bool wedged() const noexcept { return wedged_; }
  // The most one control block moves: the channel's TXFR_LEN limit, or the configured
  // max_block_bytes when that is smaller (whole words).
  [[nodiscard]] std::uint32_t per_block() const noexcept;
  [[nodiscard]] std::uint32_t max_transfer() const noexcept;
  // Transfers holding a slot, a quarantined one included.
  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept;
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] std::uint64_t faults() const noexcept { return faults_; }
  // How often a stop's writes did not drain: the transfers quarantined.
  [[nodiscard]] std::uint64_t stuck_writes() const noexcept { return stuck_writes_; }
  [[nodiscard]] std::uint64_t unaddressable() const noexcept { return unaddressable_; }

private:
  io::result<bool> submit(slot& s, const detail::dma_params& p) noexcept;
  void cancel(slot& s) noexcept;

  // The bus address of a mapping, if the engine (32-bit addresses) reaches it.
  static bool fits(const std::expected<dma_addr, machine::dma_error>& a, std::uint64_t n) noexcept;

  bool start_next() noexcept;

  // The control blocks for total_ bytes between two bus addresses: as many as the length
  // needs, chained.
  void write_blocks(const detail::dma_params& params, std::uint32_t from,
                    std::uint32_t to) noexcept;

  bool refuse() noexcept;

  // After the engine is done with them (END, or the channel reset): the destination's
  // unmap invalidates what the CPU may have fetched meanwhile.
  void unmap_all() noexcept;

  // Bytes the engine moved: the blocks before the current one, and the current one's
  // length less what TXFR_LEN still counts.
  std::uint32_t moved() noexcept;

  bool step() noexcept;

  // Stops the engine and completes the active transfer with `why`; or, when its writes do
  // not drain, with fault, its leases and mappings kept.
  bool stop_with(std::uint32_t transferred, dma_error why) noexcept;

  // Wedged: once the outstanding writes have landed, gives the quarantined leases back.
  bool release_quarantined() noexcept;

  // Wedged: the queue's head completes as fault, with its leases. False: none queued.
  bool fail_next() noexcept;

  bool complete(std::uint32_t transferred, dma_error e) noexcept;

  dma_engine<B> engine_;
  Domain* domain_;
  Clock* clock_;
  std::span<dma_cb> cbs_;
  dma_channel_config cfg_;
  queue_type q_;
  vtr::lease cb_lease_;
  // The transfer on the engine, or the quarantined one while wedged_ is set.
  slot* active_ = nullptr;
  io::op_id active_id_{};
  // The active transfer's bound; while wedged_, when the channel is looked at again.
  time::instant deadline_{};
  dir src_dir_ = dir::to_device;
  std::uint32_t cb_bus_ = 0, cb_count_ = 0, total_ = 0;
  bool ready_ = false, wedged_ = false, stop_requested_ = false, mapped_first_ = false,
       mapped_second_ = false;
  std::uint64_t timeouts_ = 0, faults_ = 0, stuck_writes_ = 0, unaddressable_ = 0;
};

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/dma_impl.hpp> // IWYU pragma: export
