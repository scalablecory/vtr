// A driver for an SD Host Controller (SD Association, SD Host Controller Simplified
// Specification version 4.20; decision 0080) as an sd::host_controller
// (libraries/storage/sd): the Arasan controller of the BCM2835/6/7 (`brcm,bcm2835-sdhci`,
// the "EMMC" block of the Raspberry Pi 1 to 3, Zero and Zero 2 W), QEMU's raspi3b and
// sdhci-pci. Programmed I/O through the buffer data port; no SDMA or ADMA.
//
// Every access is 32 bits wide: the BCM2835's Arasan core drops 8- and 16-bit writes (the
// Linux bcm2835 drivers shadow them), so the 16-bit registers are written in pairs
// (Block Size with Block Count, Transfer Mode with Command: one write starts the command)
// and the 8-bit ones by read-modify-write of their word, with the self-clearing and
// write-1-to-clear bits of the word written as 0.
//
// One request runs at a time (sd.hpp): poll() looks at the interrupt status and moves the
// request on: the command's completion and response (an R2 response is shifted to the
// register's numbering), then one block per Buffer Read Ready or Buffer Write Ready, then
// Transfer Complete (also the end of an R1b command's busy). A command or data error
// resets the CMD and DAT lines (a bounded wait) and completes the request with the error
// mapped as sd.hpp says. A canceled request is stopped the same way. Interrupts only wake
// the core: a composition binds the line and calls poll() (the status enables are on, the
// signal enables too, so a level line asserts while anything is pending).
//
// Bounded waits: the software resets and the internal clock's stability are polled at most
// `reset_polls` times; a command waits for the inhibit bits to clear at most
// `inhibit_limit` (750 ms, by the clock init() is given: longer than the 500 ms an SDXC
// card may stay busy after a write, shorter than sd::card's command limit) before it fails
// with io_failure, however often poll() runs.
//
// A host that is not running (before init(), after shutdown()) completes every request
// it is given with closed, from its next poll(), so a submitter is never left waiting.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/error.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sdhci {

inline constexpr std::uint32_t reset_polls = 100'000;
inline constexpr time::duration inhibit_limit = time::milliseconds(750);

namespace reg {
using regs::access;
// The 32-bit words of the register map (2.1); the 8- and 16-bit registers inside each
// are named in `bits`.
struct argument2 : regs::reg<0x00, std::uint32_t, access::rw> {};
struct block : regs::reg<0x04, std::uint32_t, access::rw> {}; // block size, block count
struct argument : regs::reg<0x08, std::uint32_t, access::rw> {};
struct command : regs::reg<0x0c, std::uint32_t, access::rw> {}; // transfer mode, command
struct response0 : regs::reg<0x10, std::uint32_t, access::ro> {};
struct response1 : regs::reg<0x14, std::uint32_t, access::ro> {};
struct response2 : regs::reg<0x18, std::uint32_t, access::ro> {};
struct response3 : regs::reg<0x1c, std::uint32_t, access::ro> {};
struct data : regs::reg<0x20, std::uint32_t, access::rw> {}; // buffer data port
struct present : regs::reg<0x24, std::uint32_t, access::ro> {};
struct host_control : regs::reg<0x28, std::uint32_t, access::rw> {};     // HC1, power, gap, wakeup
struct clock_control : regs::reg<0x2c, std::uint32_t, access::rw> {};    // clock, timeout, reset
struct interrupt_status : regs::reg<0x30, std::uint32_t, access::rw> {}; // normal, error (W1C)
struct interrupt_enable : regs::reg<0x34, std::uint32_t, access::rw> {};
struct signal_enable : regs::reg<0x38, std::uint32_t, access::rw> {};
struct host_control2 : regs::reg<0x3c, std::uint32_t, access::rw> {}; // auto CMD error, HC2
struct capabilities : regs::reg<0x40, std::uint32_t, access::ro> {};
struct capabilities1 : regs::reg<0x44, std::uint32_t, access::ro> {};
struct version : regs::reg<0xfc, std::uint32_t, access::ro> {}; // slot status, version
} // namespace reg

namespace bits {
// Transfer Mode (low half of 0x0c) and Command (high half).
inline constexpr std::uint32_t tm_block_count_enable = 1u << 1, tm_read = 1u << 4,
                               tm_multi_block = 1u << 5;
inline constexpr std::uint32_t cmd_resp_none = 0u << 16, cmd_resp_136 = 1u << 16,
                               cmd_resp_48 = 2u << 16, cmd_resp_48_busy = 3u << 16,
                               cmd_crc_check = 1u << 19, cmd_index_check = 1u << 20,
                               cmd_data_present = 1u << 21, cmd_index_shift = 24;
// Present State.
inline constexpr std::uint32_t ps_cmd_inhibit = 1u << 0, ps_dat_inhibit = 1u << 1,
                               ps_buffer_write = 1u << 10, ps_buffer_read = 1u << 11,
                               ps_card_inserted = 1u << 16;
// Host Control 1 (byte 0 of 0x28) and Power Control (byte 1).
inline constexpr std::uint32_t hc_4bit = 1u << 1, hc_high_speed = 1u << 2, hc_dma_mask = 3u << 3,
                               pc_power_on = 1u << 8, pc_volt_33 = 7u << 9;
// Clock Control (low half of 0x2c), Timeout Control (byte 2), Software Reset (byte 3).
inline constexpr std::uint32_t cc_internal_enable = 1u << 0, cc_internal_stable = 1u << 1,
                               cc_sd_enable = 1u << 2, cc_divider_hi_shift = 6,
                               cc_divider_lo_shift = 8, timeout_shift = 16, reset_all = 1u << 24,
                               reset_cmd = 1u << 25, reset_dat = 1u << 26;
// Normal Interrupt Status (low half of 0x30) and Error Interrupt Status (high half).
inline constexpr std::uint32_t int_cmd_complete = 1u << 0, int_transfer_complete = 1u << 1,
                               int_buffer_write = 1u << 4, int_buffer_read = 1u << 5,
                               int_card_insert = 1u << 6, int_card_remove = 1u << 7,
                               int_error = 1u << 15;
inline constexpr std::uint32_t err_cmd_timeout = 1u << 16, err_cmd_crc = 1u << 17,
                               err_cmd_end_bit = 1u << 18, err_cmd_index = 1u << 19,
                               err_data_timeout = 1u << 20, err_data_crc = 1u << 21,
                               err_data_end_bit = 1u << 22, err_current = 1u << 23,
                               err_auto_cmd = 1u << 24, err_adma = 1u << 25;
inline constexpr std::uint32_t err_cmd =
    err_cmd_timeout | err_cmd_crc | err_cmd_end_bit | err_cmd_index;
inline constexpr std::uint32_t err_data = err_data_timeout | err_data_crc | err_data_end_bit;
inline constexpr std::uint32_t err_all = 0xffffu << 16;
// What the driver enables (status and signal): command and transfer completion, the
// buffer, card insertion and removal, every error.
inline constexpr std::uint32_t int_used = int_cmd_complete | int_transfer_complete |
                                          int_buffer_write | int_buffer_read | int_card_insert |
                                          int_card_remove | err_all;
// Capabilities (0x40).
inline constexpr std::uint32_t cap_base_clock_shift = 8, cap_base_clock_mask_v3 = 0xff,
                               cap_base_clock_mask_v2 = 0x3f, cap_volt_33 = 1u << 24;
// Host Controller Version (high half of 0xfc), Specification Version Number.
inline constexpr std::uint32_t version_shift = 16, version_mask = 0xff;
inline constexpr std::uint32_t spec_v3 = 2; // 3.00
} // namespace bits

enum class init_error : std::uint8_t {
  reset_timeout, // the software reset did not finish
  no_clock,      // no base clock (neither the capabilities nor the caller give one)
  unsupported,   // the controller cannot supply 3.3 V
};

struct options {
  std::uint32_t base_clock_hz = 0; // 0: from the capabilities (the BCM2835's come from the tree)
  bool card_detect_broken = false; // the slot's card detect is not wired (the BCM2835's)
};

struct host_stats {
  std::uint64_t commands = 0, data_blocks = 0;
  std::uint64_t command_timeouts = 0, command_errors = 0; // CRC, end bit, index
  std::uint64_t data_timeouts = 0, data_errors = 0;       // CRC, end bit
  std::uint64_t other_errors = 0;                         // current limit, ADMA, ...
  std::uint64_t cancels = 0, line_resets = 0, reset_timeouts = 0, inhibit_timeouts = 0;
  std::uint64_t removals = 0; // requests failed with no card in the slot
  std::uint64_t stray = 0;    // buffer or completion interrupts with nothing to do
};

template <regs::bus B>
class host {
public:
  host() noexcept = default;
  host(const host&) = delete;
  host& operator=(const host&) = delete;
  ~host() { shutdown(); }

  // Resets the controller (Software Reset for All), powers the bus at 3.3 V, enables the
  // interrupts it uses and sets the identification clock. `bus`: the controller's 256
  // bytes of registers; `clock`: what the inhibit wait is timed by (it stays valid while
  // the host runs).
  std::expected<void, init_error> init(B bus, time::clock_ref clock, options o = {}) noexcept {
    shutdown();
    r_ = regs::block<B>(bus);
    clock_ = clock;
    o_ = o;
    version_ = (r_.template read<reg::version>().raw() >> bits::version_shift) & bits::version_mask;
    const std::uint32_t caps = r_.template read<reg::capabilities>().raw();
    if (!reset(bits::reset_all))
      return std::unexpected(init_error::reset_timeout);
    base_hz_ = o.base_clock_hz;
    if (base_hz_ == 0) {
      const std::uint32_t mask =
          version_ >= bits::spec_v3 ? bits::cap_base_clock_mask_v3 : bits::cap_base_clock_mask_v2;
      base_hz_ = ((caps >> bits::cap_base_clock_shift) & mask) * 1'000'000;
    }
    if (base_hz_ == 0)
      return std::unexpected(init_error::no_clock);
    if (!(caps & bits::cap_volt_33) && o.base_clock_hz == 0)
      return std::unexpected(init_error::unsupported);
    // 3.3 V, then power on (3.3: the voltage is selected before the power bit is set).
    std::uint32_t hc = r_.template read<reg::host_control>().raw() & 0xff;
    hc &= ~(bits::hc_dma_mask | bits::hc_4bit | bits::hc_high_speed);
    r_.template write<reg::host_control>(hc | bits::pc_volt_33);
    r_.template write<reg::host_control>(hc | bits::pc_volt_33 | bits::pc_power_on);
    r_.template write<reg::interrupt_status>(0xffffffffu); // clear what is pending
    r_.template write<reg::interrupt_enable>(bits::int_used);
    r_.template write<reg::signal_enable>(bits::int_used);
    ready_ = true;
    if (!set_clock(400'000))
      return std::unexpected(init_error::reset_timeout);
    return {};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const host_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint32_t base_clock() const noexcept { return base_hz_; }
  [[nodiscard]] std::uint32_t spec_version() const noexcept { return version_; }

  // --- sd::host_controller -------------------------------------------------------------
  bool card_present() const noexcept {
    if (!ready_)
      return false;
    if (o_.card_detect_broken)
      return true;
    return (r_.template read<reg::present>().raw() & bits::ps_card_inserted) != 0;
  }

  // The divided clock nearest below `hz` (3.2.1): a 10-bit divider of base / 2N on version
  // 3 controllers, powers of two up to 256 before; the internal clock is waited for, then
  // the SD clock is enabled.
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept {
    if (!ready_ || hz == 0)
      return std::unexpected(io::error::invalid_argument);
    std::uint32_t n = 0, actual = base_hz_;
    if (hz < base_hz_) {
      if (version_ >= bits::spec_v3) {
        n = (base_hz_ + 2 * hz - 1) / (2 * hz);
        n = std::min<std::uint32_t>(n, 0x3ff);
      } else {
        n = 1;
        while (n < 128 && base_hz_ / (2 * n) > hz)
          n <<= 1;
      }
      actual = base_hz_ / (2 * n);
    }
    std::uint32_t cc = r_.template read<reg::clock_control>().raw() & 0x00ff'0000; // timeout
    r_.template write<reg::clock_control>(cc); // SD clock off while it changes
    cc |= ((n & 0xff) << bits::cc_divider_lo_shift) | (((n >> 8) & 3) << bits::cc_divider_hi_shift);
    cc |= bits::cc_internal_enable;
    cc = (cc & ~(0xfu << bits::timeout_shift)) | (0xeu << bits::timeout_shift);
    r_.template write<reg::clock_control>(cc);
    bool stable = false;
    for (std::uint32_t i = 0; i < reset_polls && !stable; ++i)
      stable = (r_.template read<reg::clock_control>().raw() & bits::cc_internal_stable) != 0;
    if (!stable) {
      ++stats_.reset_timeouts;
      return std::unexpected(io::error::io_failure);
    }
    r_.template write<reg::clock_control>(cc | bits::cc_sd_enable);
    clock_hz_ = actual;
    return actual;
  }

  io::result<void> set_bus_width(std::uint8_t width) noexcept {
    if (!ready_ || (width != 1 && width != 4))
      return std::unexpected(io::error::invalid_argument);
    std::uint32_t hc = r_.template read<reg::host_control>().raw() & 0x0000'ffff;
    hc = width == 4 ? (hc | bits::hc_4bit) : (hc & ~bits::hc_4bit);
    r_.template write<reg::host_control>(hc);
    return {};
  }

  // Queues `r`; it starts at the next poll() (never completes here).
  void submit(sd::request& r) noexcept { q_.push_back(r); }

  // Moves the running request on; starts the next. True if anything happened.
  // Card insertion and removal are acknowledged here whatever runs (a level-triggered
  // line would otherwise stay up), and so is anything pending with no request running.
  bool poll() noexcept {
    if (!ready_) { // not running: what was submitted since is refused
      bool any = false;
      while (sd::request* r = q_.pop_front()) {
        r->status = std::unexpected(io::error::closed);
        r->on_complete(*r);
        any = true;
      }
      return any;
    }
    bool any = false;
    const std::uint32_t ev = r_.template read<reg::interrupt_status>().raw() &
                             (bits::int_card_insert | bits::int_card_remove);
    if (ev) {
      r_.template write<reg::interrupt_status>(ev);
      removed_ = (ev & bits::int_card_remove) != 0;
      any = true;
    }
    for (int round = 0; round < 64; ++round) {
      if (cur_ == nullptr && !start_next())
        break;
      if (!step())
        break;
      any = true;
    }
    if (cur_ == nullptr) {
      const std::uint32_t st = r_.template read<reg::interrupt_status>().raw() & bits::int_used;
      if (st) {
        r_.template write<reg::interrupt_status>(st);
        ++stats_.stray;
        any = true;
      }
    }
    return any;
  }

  // Fails every request with closed and stops the controller's clock.
  void shutdown() noexcept {
    if (!ready_)
      return;
    if (cur_ != nullptr) {
      (void)reset(bits::reset_cmd | bits::reset_dat);
      finish(std::unexpected(io::error::closed));
    }
    while (sd::request* r = q_.pop_front()) {
      r->status = std::unexpected(io::error::closed);
      r->on_complete(*r);
    }
    r_.template write<reg::signal_enable>(0);
    r_.template write<reg::clock_control>(0);
    ready_ = false;
  }

private:
  enum class phase : std::uint8_t { inhibit, command, data, busy };

  bool start_next() noexcept {
    sd::request* r = q_.pop_front();
    if (r == nullptr)
      return false;
    cur_ = r;
    phase_ = phase::inhibit;
    waiting_ = false;
    moved_ = 0;
    return true;
  }

  // One step of the running request; false if it waits for the controller.
  bool step() noexcept {
    sd::request& r = *cur_;
    if (r.token.requested()) {
      ++stats_.cancels;
      if (phase_ != phase::inhibit)
        line_reset(r.data != sd::data_direction::none);
      finish(std::unexpected(io::error::canceled));
      return true;
    }
    if (phase_ == phase::inhibit)
      return issue(r);
    const std::uint32_t st = r_.template read<reg::interrupt_status>().raw();
    if (st & bits::err_all) {
      r_.template write<reg::interrupt_status>(
          st &
          (bits::err_all | bits::int_error | bits::int_cmd_complete | bits::int_transfer_complete));
      line_reset(r.data != sd::data_direction::none);
      finish(std::unexpected(map_error(st)));
      return true;
    }
    if (removed_ && !card_present()) { // poll() saw Card Removal
      ++stats_.removals;
      line_reset(true);
      finish(std::unexpected(io::error::not_connected));
      return true;
    }
    switch (phase_) {
    case phase::command:
      if (!(st & bits::int_cmd_complete))
        return false;
      r_.template write<reg::interrupt_status>(bits::int_cmd_complete);
      read_response(r);
      if (r.data != sd::data_direction::none)
        phase_ = phase::data;
      else if (r.cmd.response == sd::response_type::r1b)
        phase_ = phase::busy;
      else
        finish({});
      return true;
    case phase::data:
      if (r.data == sd::data_direction::read && (st & bits::int_buffer_read) && moved_ < r.blocks) {
        r_.template write<reg::interrupt_status>(bits::int_buffer_read);
        auto out = r.buffer.append(r.block_size);
        for (std::uint32_t i = 0; i < r.block_size; i += 4) {
          const std::uint32_t w = r_.template read<reg::data>().raw();
          std::memcpy(out.data() + i, &w, 4);
        }
        ++moved_;
        ++stats_.data_blocks;
        return true;
      }
      if (r.data == sd::data_direction::write && (st & bits::int_buffer_write) &&
          moved_ < r.blocks) {
        r_.template write<reg::interrupt_status>(bits::int_buffer_write);
        const std::byte* in = r.buffer.bytes().data() + std::size_t{moved_} * r.block_size;
        for (std::uint32_t i = 0; i < r.block_size; i += 4) {
          std::uint32_t w;
          std::memcpy(&w, in + i, 4);
          r_.template write<reg::data>(w);
        }
        ++moved_;
        ++stats_.data_blocks;
        return true;
      }
      if (st & bits::int_transfer_complete) {
        r_.template write<reg::interrupt_status>(bits::int_transfer_complete);
        if (moved_ != r.blocks) { // the controller ended early and said nothing else
          line_reset(true);
          ++stats_.data_errors;
          finish(std::unexpected(io::error::io_failure));
        } else {
          finish({});
        }
        return true;
      }
      if (st & (bits::int_buffer_read | bits::int_buffer_write)) { // a block past the count
        r_.template write<reg::interrupt_status>(st &
                                                 (bits::int_buffer_read | bits::int_buffer_write));
        ++stats_.stray;
        return true;
      }
      return false;
    case phase::busy:
      if (!(st & bits::int_transfer_complete))
        return false;
      r_.template write<reg::interrupt_status>(bits::int_transfer_complete);
      finish({});
      return true;
    case phase::inhibit:
      break;
    }
    return false;
  }

  // Checks the request, waits for the inhibit bits and writes the command.
  bool issue(sd::request& r) noexcept {
    if (!card_present()) {
      ++stats_.removals;
      finish(std::unexpected(io::error::not_connected));
      return true;
    }
    const bool has_data = r.data != sd::data_direction::none;
    const std::uint64_t bytes = sd::data_bytes(r);
    if (has_data && (r.blocks == 0 || r.blocks > 0xffff || r.block_size == 0 ||
                     r.block_size > 2048 || r.block_size % 4 != 0 ||
                     (r.data == sd::data_direction::read && r.buffer.tailroom() < bytes) ||
                     (r.data == sd::data_direction::write && r.buffer.size() != bytes))) {
      finish(std::unexpected(io::error::invalid_argument));
      return true;
    }
    const bool busy = r.cmd.response == sd::response_type::r1b;
    const std::uint32_t need =
        bits::ps_cmd_inhibit | (has_data || busy ? bits::ps_dat_inhibit : 0u);
    if (r_.template read<reg::present>().raw() & need) {
      const time::instant now = clock_.now();
      if (!waiting_) {
        waiting_ = true;
        inhibit_since_ = now;
      } else if (now - inhibit_since_ >= inhibit_limit) {
        ++stats_.inhibit_timeouts;
        line_reset(true);
        finish(std::unexpected(io::error::io_failure));
        return true;
      }
      return false;
    }
    // Stale status from an earlier request must not end this one.
    r_.template write<reg::interrupt_status>(bits::int_cmd_complete | bits::int_transfer_complete |
                                             bits::int_buffer_read | bits::int_buffer_write |
                                             bits::err_all);
    std::uint32_t c = std::uint32_t{r.cmd.index} << bits::cmd_index_shift;
    switch (r.cmd.response) {
    case sd::response_type::none:
      c |= bits::cmd_resp_none;
      break;
    case sd::response_type::r2:
      c |= bits::cmd_resp_136 | bits::cmd_crc_check;
      break;
    case sd::response_type::r3: // no CRC, no index (4.9.4)
      c |= bits::cmd_resp_48;
      break;
    case sd::response_type::r1b:
      c |= bits::cmd_resp_48_busy | bits::cmd_crc_check | bits::cmd_index_check;
      break;
    default:
      c |= bits::cmd_resp_48 | bits::cmd_crc_check | bits::cmd_index_check;
      break;
    }
    if (has_data) {
      c |= bits::cmd_data_present | bits::tm_block_count_enable;
      if (r.data == sd::data_direction::read)
        c |= bits::tm_read;
      if (r.blocks > 1)
        c |= bits::tm_multi_block;
      r_.template write<reg::block>((r.blocks << 16) | r.block_size);
    }
    r_.template write<reg::argument>(r.cmd.argument);
    r_.template write<reg::command>(c); // starts the command
    ++stats_.commands;
    phase_ = phase::command;
    return true;
  }

  // R2: the controller drops the CRC and stores register bits [127:8] in [119:0] (2.2.7);
  // shifted back to the register's numbering, bits [7:0] zero.
  void read_response(sd::request& r) noexcept {
    const std::uint32_t w0 = r_.template read<reg::response0>().raw();
    if (r.cmd.response == sd::response_type::none) {
      r.response = {};
      return;
    }
    if (r.cmd.response != sd::response_type::r2) {
      r.response = {w0, 0, 0, 0};
      return;
    }
    const std::uint32_t w1 = r_.template read<reg::response1>().raw();
    const std::uint32_t w2 = r_.template read<reg::response2>().raw();
    const std::uint32_t w3 = r_.template read<reg::response3>().raw();
    r.response = {w0 << 8, (w1 << 8) | (w0 >> 24), (w2 << 8) | (w1 >> 24), (w3 << 8) | (w2 >> 24)};
  }

  io::error map_error(std::uint32_t st) noexcept {
    if (st & bits::err_cmd_timeout) {
      ++stats_.command_timeouts;
      return io::error::timed_out;
    }
    if (st & bits::err_cmd) {
      ++stats_.command_errors;
      return io::error::io_failure;
    }
    if (st & bits::err_data_timeout) {
      ++stats_.data_timeouts;
      return io::error::timed_out;
    }
    if (st & bits::err_data) {
      ++stats_.data_errors;
      return io::error::io_failure;
    }
    ++stats_.other_errors;
    return io::error::io_failure;
  }

  // Software Reset for the CMD line (and the DAT line): after an error, or to stop a
  // request (3.10). Bounded.
  void line_reset(bool dat) noexcept {
    ++stats_.line_resets;
    if (!reset(bits::reset_cmd | (dat ? bits::reset_dat : 0u)))
      ++stats_.reset_timeouts;
    r_.template write<reg::interrupt_status>(0xffff'0000u | bits::int_cmd_complete |
                                             bits::int_transfer_complete | bits::int_buffer_read |
                                             bits::int_buffer_write | bits::int_error);
  }
  bool reset(std::uint32_t which) noexcept {
    const std::uint32_t cc = r_.template read<reg::clock_control>().raw() & 0x00ff'ffff;
    r_.template write<reg::clock_control>(cc | which);
    for (std::uint32_t i = 0; i < reset_polls; ++i)
      if ((r_.template read<reg::clock_control>().raw() & which) == 0)
        return true;
    return false;
  }

  void finish(io::result<void> s) noexcept {
    sd::request* r = std::exchange(cur_, nullptr);
    r->status = s;
    r->on_complete(*r);
  }

  // The clock until init() gives one: never read (nothing runs before init).
  struct no_clock {
    time::instant now() const noexcept { return {}; }
  };
  static inline no_clock no_clock_{};

  mutable regs::block<B> r_{}; // reading Present State changes nothing
  time::clock_ref clock_{no_clock_};
  options o_{};
  std::uint32_t version_ = 0, base_hz_ = 0, clock_hz_ = 0;
  intrusive_list<sd::request> q_;
  sd::request* cur_ = nullptr;
  phase phase_ = phase::inhibit;
  std::uint32_t moved_ = 0;
  time::instant inhibit_since_{};
  host_stats stats_{};
  bool ready_ = false, removed_ = false, waiting_ = false;
};

} // namespace vtr::sdhci
