// The BCM2835 DMA engine's legacy channels (`brcm,bcm2835-dma`, 0x7e007000: channels 0 to
// 14 at 0x100 each; INT_STATUS 0xfe0, ENABLE 0xff0). Written from the BCM2835 ARM
// Peripherals manual, chapter 4, and the abort sequence Linux's bcm2835-dma uses:
//   CS          0x00  ACTIVE 0, END 1 (W1C), INT 2 (W1C), DREQ 3, PAUSED 4, ERROR 8,
//                     PRIORITY 19:16, PANIC_PRIORITY 23:20, WAITING_FOR_OUTSTANDING_WRITES 6,
//                     WAIT_FOR_OUTSTANDING_WRITES 28, ABORT 30, RESET 31
//   CONBLK_AD   0x04  the control block's bus address (32-byte aligned)
//   TI .. NEXTCONBK   0x08..0x1c: the control block as loaded; TXFR_LEN counts down
//   DEBUG       0x20  READ_LAST_NOT_SET 0, FIFO_ERROR 1, READ_ERROR 2 (W1C), LITE 28
// A control block (dma_cb) is 8 words: TI, SOURCE_AD, DEST_AD, TXFR_LEN, STRIDE,
// NEXTCONBK and two reserved; TI's bits: INTEN 0, TDMODE 1, WAIT_RESP 3, DEST_INC 4,
// DEST_WIDTH 5, DEST_DREQ 6, DEST_IGNORE 7, SRC_INC 8, SRC_WIDTH 9, SRC_DREQ 10,
// SRC_IGNORE 11, BURST_LENGTH 15:12, PERMAP 20:16, WAITS 25:21, NO_WIDE_BURSTS 26.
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
// The channel is polled: poll() starts the next transfer (CONBLK_AD, then CS = ACTIVE
// with WAIT_FOR_OUTSTANDING_WRITES and the priorities), sees END (cleared by writing it)
// or ERROR (DEBUG's bits cleared, the channel reset: fault), unmaps and completes. No END
// by the bound (the slack plus the bytes at the slowest rate allowed) is timeout, and a
// cancel of the active transfer stops it: ACTIVE cleared (paused), a bounded wait for the
// outstanding writes, then RESET; `transferred` is what the engine had moved (the control
// blocks done and the current one's TXFR_LEN). A wait for writes that never drain is
// counted (stuck_writes()) and the channel reset anyway.
// Not offered: 2D mode, 128-bit widths, the channel interrupt (polled; INTEN off), the
// DMA4 channels of the BCM2711, channel 15 (another block).
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/bcm2835/op_queue.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace dma_regs {
inline constexpr std::uint32_t cs = 0x00, conblk_ad = 0x04, ti = 0x08, source_ad = 0x0c,
                               dest_ad = 0x10, txfr_len = 0x14, stride = 0x18, nextconbk = 0x1c,
                               debug = 0x20;
inline constexpr std::uint32_t int_status = 0xfe0, enable = 0xff0, channel_stride = 0x100;
inline constexpr std::uint32_t cs_active = 1u, cs_end = 1u << 1, cs_int = 1u << 2,
                               cs_dreq = 1u << 3, cs_paused = 1u << 4, cs_waiting_writes = 1u << 6,
                               cs_error = 1u << 8, cs_wait_writes = 1u << 28, cs_abort = 1u << 30,
                               cs_reset = 1u << 31;
inline constexpr unsigned cs_priority_shift = 16, cs_panic_shift = 20;
inline constexpr std::uint32_t ti_inten = 1u, ti_tdmode = 1u << 1, ti_wait_resp = 1u << 3,
                               ti_dest_inc = 1u << 4, ti_dest_width = 1u << 5,
                               ti_dest_dreq = 1u << 6, ti_dest_ignore = 1u << 7,
                               ti_src_inc = 1u << 8, ti_src_width = 1u << 9, ti_src_dreq = 1u << 10,
                               ti_src_ignore = 1u << 11;
inline constexpr unsigned ti_permap_shift = 16;
inline constexpr std::uint32_t debug_read_last_not_set = 1u, debug_fifo_error = 1u << 1,
                               debug_read_error = 1u << 2, debug_lite = 1u << 28;
inline constexpr std::uint32_t debug_errors =
    debug_read_last_not_set | debug_fifo_error | debug_read_error;
} // namespace dma_regs

inline constexpr unsigned dma_legacy_channels = 15;  // 0..14 in the block; 15 lives elsewhere
inline constexpr std::uint32_t dma_lite_max = 65532; // TXFR_LEN's 16 bits, whole words
inline constexpr std::uint32_t dma_full_max = 0x3ffffffc;
// How many reads of CS the abort waits for outstanding writes to drain.
inline constexpr unsigned dma_max_polls = 10000;

struct alignas(32) dma_cb {
  std::uint32_t ti = 0, source_ad = 0, dest_ad = 0, txfr_len = 0, stride = 0, nextconbk = 0;
  std::uint32_t reserved[2]{};
};
static_assert(sizeof(dma_cb) == 32);

enum class dma_error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a malformed request (sizes that differ, an empty one)
  unsupported,      // what the channel cannot do (not whole words, past its control blocks)
  unaddressable,    // a buffer or the control blocks outside what the engine reaches
  no_buffer_space,  // the channel's queue is full
  timeout,          // no END within the bound
  fault,            // the engine reported an error (DEBUG's bits)
  in_use,           // init: the channel is not one the ARM may use
};
template <class T>
using dma_result = std::expected<T, dma_error>;

struct dma_completion {
  dma_result<void> status;
  std::uint32_t transferred = 0; // bytes the engine moved
  vtr::lease buffer;             // the source of a copy or a to_peripheral; the destination
                                 // of a from_peripheral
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

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth = 4>
class dma_channel {
  using queue_type = op_queue<detail::dma_payload, Depth>;
  using slot = typename queue_type::slot;
  using dir = machine::dma_direction;

public:
  struct transfer_ops {
    using backend_type = dma_channel;
    using table_type = typename queue_type::table_type;
    using params_type = detail::dma_params;
    using result_type = dma_completion;
    static table_type& table(dma_channel& c) noexcept { return c.q_.table(); }
    static io::result<bool> submit(dma_channel& c, slot& s, const params_type& p) noexcept {
      return c.submit(s, p);
    }
    static void cancel(dma_channel& c, slot& s) noexcept { c.cancel(s); }
    static result_type finish(dma_channel&, slot& s) noexcept {
      dma_result<void> st{};
      if (0 > s.result)
        st = std::unexpected(static_cast<dma_error>(-s.result));
      return {st, s.payload.transferred, std::move(s.buffer), std::move(s.payload.second)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e == io::error::no_buffer_space ? dma_error::no_buffer_space
                              : e == io::error::canceled      ? dma_error::canceled
                              : e == io::error::unsupported   ? dma_error::unsupported
                                                              : dma_error::invalid_argument),
              0,
              std::move(l),
              {}};
    }
  };
  using awaiter = io::slot_awaiter<transfer_ops>;

  // `bus`: the DMA block (its first 0x1000 bytes). `cbs`: control-block memory the engine
  // can reach, owned by the caller while the channel exists. `domain` and `clock` outlive
  // the channel. Nothing is touched until init().
  dma_channel(B bus, Domain& domain, Clock& clock, std::span<dma_cb> cbs,
              const dma_channel_config& cfg) noexcept
      : bus_(bus), domain_(&domain), clock_(&clock), cbs_(cbs), cfg_(cfg),
        base_(cfg.channel * dma_regs::channel_stride) {}
  dma_channel(const dma_channel&) = delete;
  dma_channel& operator=(const dma_channel&) = delete;
  // The channel outlives its transfers (the slots and control blocks are its own).
  ~dma_channel() {
    if (ready_)
      domain_->unmap_static(std::as_bytes(cbs_));
  }

  // Refuses a channel the ARM may not use (in_use) or past 14 (invalid_argument), or no
  // control blocks (invalid_argument); enables the channel in ENABLE, resets it and reads
  // whether it is a lite one.
  dma_result<void> init() noexcept {
    if (cfg_.channel >= dma_legacy_channels || cbs_.empty() ||
        (reinterpret_cast<std::uintptr_t>(cbs_.data()) & 31u) != 0)
      return std::unexpected(dma_error::invalid_argument);
    if ((cfg_.channel_mask & (1u << cfg_.channel)) == 0)
      return std::unexpected(dma_error::in_use);
    const std::span<const std::byte> cb_bytes = std::as_bytes(cbs_);
    const auto a = domain_->map_static(cb_bytes);
    if (!fits(a, cb_bytes.size()))
      return std::unexpected(dma_error::unaddressable);
    cb_bus_ = static_cast<std::uint32_t>(a->value);
    const std::uint32_t en = bus_.template read<std::uint32_t>(dma_regs::enable);
    bus_.template write<std::uint32_t>(dma_regs::enable, en | (1u << cfg_.channel));
    wr(dma_regs::cs, dma_regs::cs_reset);
    lite_ = (rd(dma_regs::debug) & dma_regs::debug_lite) != 0;
    ready_ = true;
    return {};
  }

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
    dma_completion await_resume() noexcept {
      dma_completion c = inner_.await_resume();
      if (!c.destination && dst_)
        c.destination = std::move(dst_);
      return c;
    }

  private:
    vtr::lease dst_;
    awaiter inner_;
  };

  copy_awaiter copy(vtr::lease src, vtr::lease dst, io::cancel_token t = {}) noexcept {
    return {*this, std::move(src), std::move(dst), t};
  }
  awaiter to_peripheral(vtr::lease src, dma_peripheral p, io::cancel_token t = {}) noexcept {
    return {*this, std::move(src), detail::dma_params{detail::dma_kind::to_peripheral, p}, t};
  }
  awaiter from_peripheral(vtr::lease dst, dma_peripheral p, io::cancel_token t = {}) noexcept {
    return {*this, std::move(dst), detail::dma_params{detail::dma_kind::from_peripheral, p}, t};
  }

  // --- io::event_source -----------------------------------------------------------------
  bool poll() noexcept {
    bool any = false;
    for (;;) {
      if (q_.complete_canceled(-static_cast<std::int64_t>(dma_error::canceled))) {
        any = true;
        continue;
      }
      if (active_ == nullptr) {
        if (!start_next())
          break;
        any = active_ == nullptr || any; // a refusal completed at once
        continue;
      }
      if (!step())
        break;
      any = true;
    }
    return any;
  }
  [[nodiscard]] time::instant next_due() const noexcept {
    if (active_ != nullptr)
      return deadline_;
    return q_.empty() ? time::instant::max() : time::instant::min();
  }

  [[nodiscard]] bool lite() const noexcept { return lite_; }
  // The most one control block moves: the channel's TXFR_LEN limit, or the configured
  // max_block_bytes when that is smaller (whole words).
  [[nodiscard]] std::uint32_t per_block() const noexcept {
    const std::uint32_t hw = lite_ ? dma_lite_max : dma_full_max;
    const std::uint32_t cap = cfg_.max_block_bytes & ~3u;
    return cap != 0 && cap < hw ? cap : hw;
  }
  [[nodiscard]] std::uint32_t max_transfer() const noexcept {
    const std::uint64_t per = per_block();
    const std::uint64_t all = per * cbs_.size();
    return all > dma_full_max ? dma_full_max : static_cast<std::uint32_t>(all);
  }
  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept {
    return q_.table().stats();
  }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] std::uint64_t faults() const noexcept { return faults_; }
  [[nodiscard]] std::uint64_t stuck_writes() const noexcept { return stuck_writes_; }
  [[nodiscard]] std::uint64_t unaddressable() const noexcept { return unaddressable_; }

private:
  std::uint32_t rd(std::uint32_t off) noexcept {
    return bus_.template read<std::uint32_t>(base_ + off);
  }
  void wr(std::uint32_t off, std::uint32_t v) noexcept {
    bus_.template write<std::uint32_t>(base_ + off, v);
  }

  io::result<bool> submit(slot& s, const detail::dma_params& p) noexcept {
    const bool copying = p.kind == detail::dma_kind::copy;
    if (!ready_ || (copying && p.second == nullptr))
      return std::unexpected(io::error::invalid_argument);
    const std::uint32_t n = s.buffer.size();
    if (n == 0 || (copying && p.second->size() != n))
      return std::unexpected(io::error::invalid_argument);
    if (n % 4 != 0 || n > max_transfer() ||
        (reinterpret_cast<std::uintptr_t>(s.buffer.bytes().data()) & 3u) != 0 ||
        (copying && (reinterpret_cast<std::uintptr_t>(p.second->bytes().data()) & 3u) != 0) ||
        (!copying && ((p.peripheral.address.value & 3u) != 0 || p.peripheral.dreq > 31)))
      return std::unexpected(io::error::unsupported);
    s.payload.p = p;
    s.payload.p.second = nullptr;
    if (copying)
      s.payload.second = std::move(*p.second);
    s.payload.cancel = false;
    s.payload.transferred = 0;
    q_.push(s);
    return false;
  }
  void cancel(slot& s) noexcept {
    s.payload.cancel = true;
    if (&s == active_)
      stop_requested_ = true; // stopped from poll(): a cancel resumes nothing
  }

  // The bus address of a mapping, if the engine (32-bit addresses) reaches it.
  static bool fits(const std::expected<dma_addr, machine::dma_error>& a, std::uint64_t n) noexcept {
    return a && a->value + n <= 0x1'0000'0000ull;
  }

  bool start_next() noexcept {
    io::op_id id{};
    slot* s = q_.front(id);
    if (s == nullptr)
      return false;
    q_.pop();
    active_ = s;
    active_id_ = id;
    stop_requested_ = false;
    const detail::dma_params& p = s->payload.p;
    const std::uint32_t n = s->buffer.size();
    // The memory ends, mapped for the way the bytes go.
    const bool src_mem = p.kind != detail::dma_kind::from_peripheral;
    src_dir_ = src_mem ? dir::to_device : dir::from_device;
    const auto a = domain_->map(s->buffer, src_dir_);
    if (!fits(a, machine::dma_range(s->buffer).size())) {
      if (a)
        domain_->unmap(s->buffer, src_dir_);
      return refuse();
    }
    mapped_first_ = true;
    std::uint32_t from = 0, to = 0;
    if (p.kind == detail::dma_kind::copy) {
      const auto b = domain_->map(s->payload.second, dir::from_device);
      if (!fits(b, machine::dma_range(s->payload.second).size())) {
        if (b)
          domain_->unmap(s->payload.second, dir::from_device);
        unmap_all();
        return refuse();
      }
      mapped_second_ = true;
      from = static_cast<std::uint32_t>(a->value);
      to = static_cast<std::uint32_t>(b->value);
    } else if (p.kind == detail::dma_kind::to_peripheral) {
      from = static_cast<std::uint32_t>(a->value);
      to = static_cast<std::uint32_t>(p.peripheral.address.value);
    } else {
      from = static_cast<std::uint32_t>(p.peripheral.address.value);
      to = static_cast<std::uint32_t>(a->value);
    }
    // The control blocks: as many as the length needs, chained.
    const std::uint32_t per = per_block();
    cb_count_ = (n + per - 1) / per;
    std::uint32_t ti = dma_regs::ti_wait_resp;
    if (p.kind == detail::dma_kind::copy)
      ti |= dma_regs::ti_src_inc | dma_regs::ti_dest_inc;
    else if (p.kind == detail::dma_kind::to_peripheral)
      ti |= dma_regs::ti_src_inc | (p.peripheral.dreq != 0 ? dma_regs::ti_dest_dreq : 0u) |
            (std::uint32_t{p.peripheral.dreq} << dma_regs::ti_permap_shift);
    else
      ti |= dma_regs::ti_dest_inc | (p.peripheral.dreq != 0 ? dma_regs::ti_src_dreq : 0u) |
            (std::uint32_t{p.peripheral.dreq} << dma_regs::ti_permap_shift);
    const bool src_inc = (ti & dma_regs::ti_src_inc) != 0,
               dst_inc = (ti & dma_regs::ti_dest_inc) != 0;
    for (std::uint32_t i = 0; i < cb_count_; ++i) {
      const std::uint32_t off = i * per, len = n - off < per ? n - off : per;
      cbs_[i] = {ti,
                 src_inc ? from + off : from,
                 dst_inc ? to + off : to,
                 len,
                 0,
                 i + 1 < cb_count_ ? cb_bus_ + (i + 1) * 32u : 0u,
                 {}};
    }
    // The blocks as written reach memory before the engine reads them: mapped to_device
    // (a non-coherent domain cleans them) for as long as the transfer runs.
    const std::span<std::byte> cb_bytes = std::as_writable_bytes(cbs_.first(cb_count_));
    cb_lease_ = vtr::lease::borrow(cb_bytes);
    cb_lease_.append(static_cast<std::uint32_t>(cb_bytes.size()));
    const auto c = domain_->map(cb_lease_, dir::to_device);
    if (!c || c->value != cb_bus_) { // the same memory init() mapped: cannot differ
      if (c)
        domain_->unmap(cb_lease_, dir::to_device);
      cb_lease_.reset();
      unmap_all();
      return refuse();
    }
    total_ = n;
    const std::uint64_t ns = std::uint64_t{n} * 1'000'000'000ull /
                             (cfg_.min_bytes_per_second ? cfg_.min_bytes_per_second : 1);
    deadline_ = clock_->now() + time::nanoseconds(static_cast<std::int64_t>(ns)) + cfg_.slack;
    wr(dma_regs::cs, dma_regs::cs_end | dma_regs::cs_int); // stale flags cleared
    wr(dma_regs::conblk_ad, cb_bus_);
    wr(dma_regs::cs, dma_regs::cs_active | dma_regs::cs_wait_writes |
                         (std::uint32_t{cfg_.priority & 15u} << dma_regs::cs_priority_shift) |
                         (std::uint32_t{cfg_.panic_priority & 15u} << dma_regs::cs_panic_shift));
    return true;
  }

  bool refuse() noexcept {
    ++unaddressable_;
    return complete(0, dma_error::unaddressable);
  }

  // After the engine is done with them (END, or the channel reset): the destination's
  // unmap invalidates what the CPU may have fetched meanwhile.
  void unmap_all() noexcept {
    if (cb_lease_) {
      domain_->unmap(cb_lease_, dir::to_device);
      cb_lease_.reset();
    }
    if (mapped_second_)
      domain_->unmap(active_->payload.second, dir::from_device);
    if (mapped_first_)
      domain_->unmap(active_->buffer, src_dir_);
    mapped_first_ = mapped_second_ = false;
  }

  // Bytes the engine moved: the blocks before the current one, and the current one's
  // length less what TXFR_LEN still counts.
  std::uint32_t moved() noexcept {
    const std::uint32_t at = rd(dma_regs::conblk_ad);
    if (at == 0)
      return total_;
    const std::uint32_t per = per_block();
    const std::uint32_t i = (at - cb_bus_) / 32u;
    if (at < cb_bus_ || i >= cb_count_)
      return 0;
    const std::uint32_t left = rd(dma_regs::txfr_len) & (lite_ ? 0xffffu : 0x3fffffffu);
    const std::uint32_t len = cbs_[i].txfr_len;
    return i * per + (left <= len ? len - left : 0);
  }

  // Pause, let the writes in flight land (bounded), reset.
  void stop_channel() noexcept {
    wr(dma_regs::cs, 0);
    unsigned k = 0;
    while ((rd(dma_regs::cs) & dma_regs::cs_waiting_writes) != 0 && ++k < dma_max_polls) {
    }
    if (k == dma_max_polls)
      ++stuck_writes_;
    wr(dma_regs::cs, dma_regs::cs_reset);
  }

  bool step() noexcept {
    const std::uint32_t cs = rd(dma_regs::cs);
    if ((cs & dma_regs::cs_error) != 0) {
      ++faults_;
      const std::uint32_t moved_bytes = moved();
      wr(dma_regs::debug, rd(dma_regs::debug) & dma_regs::debug_errors);
      stop_channel();
      unmap_all();
      return complete(moved_bytes, dma_error::fault);
    }
    if ((cs & dma_regs::cs_end) != 0 && (cs & dma_regs::cs_active) == 0) {
      wr(dma_regs::cs, dma_regs::cs_end | dma_regs::cs_int);
      unmap_all();
      return complete(total_, dma_error{});
    }
    if (stop_requested_ || clock_->now() >= deadline_) {
      const bool canceled = stop_requested_;
      if (!canceled)
        ++timeouts_;
      wr(dma_regs::cs, 0); // paused: TXFR_LEN and CONBLK_AD hold still
      const std::uint32_t moved_bytes = moved();
      stop_channel();
      unmap_all();
      return complete(moved_bytes, canceled ? dma_error::canceled : dma_error::timeout);
    }
    return false;
  }

  bool complete(std::uint32_t transferred, dma_error e) noexcept {
    slot* s = std::exchange(active_, nullptr);
    s->payload.transferred = transferred;
    // An abandoned slot is released here, and its payload (the destination) with it.
    q_.complete(active_id_, e == dma_error{} ? 0 : -static_cast<std::int64_t>(e));
    return true;
  }

  B bus_;
  Domain* domain_;
  Clock* clock_;
  std::span<dma_cb> cbs_;
  dma_channel_config cfg_;
  std::uint32_t base_;
  queue_type q_;
  vtr::lease cb_lease_;
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{};
  dir src_dir_ = dir::to_device;
  std::uint32_t cb_bus_ = 0, cb_count_ = 0, total_ = 0;
  bool ready_ = false, lite_ = false, stop_requested_ = false, mapped_first_ = false,
       mapped_second_ = false;
  std::uint64_t timeouts_ = 0, faults_ = 0, stuck_writes_ = 0, unaddressable_ = 0;
};

} // namespace vtr::bcm2835
