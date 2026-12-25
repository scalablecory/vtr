// A register model of an SD Host Controller (SD Host Controller Simplified Specification
// 4.20) with one slot, programmed I/O and ADMA2, for the driver tests: the registers as a
// regs::sim_space of 32-bit words (an 8- or 16-bit access is a recorded fault, as the
// BCM2835's Arasan core drops them), with the side effects the driver relies on:
//  - Software Reset (0x2c byte 3) clears itself at once (never with `reset_sticks`) and
//    resets what it names; Internal Clock Stable follows Internal Clock Enable (never
//    with `clock_never_stable`);
//  - a write of the Command register (0x0c high half) starts the command on the attached
//    card model in the slot (sd::testing::sim_card): Command Inhibit (CMD) is set until the
//    model's next step(), which latches the response (R2 stored as register bits [127:8]
//    in [119:0], 2.2.7) and Command Complete, or a command timeout, CRC, end-bit or index
//    error;
//  - data: Buffer Read Ready when a block came from the card (512 bytes in the buffer,
//    read out as 128 words), Buffer Write Ready when the buffer is empty for the next
//    block, Transfer Complete after the last block (Block Count Enable) and at the end
//    of an R1b command's busy; data CRC and data timeout errors from the card's faults;
//  - Normal and Error Interrupt Status latch only what Status Enable allows and clear by
//    writing 1; the Error Interrupt summary bit is the OR of the error bits.
// Every rule the driver breaks is recorded in `violations`: a command written while Command Inhibit
// is set, or with data while Command Inhibit (DAT) is set; a command while the bus is unpowered or
// the SD clock is off; the buffer read or written when it is not ready, or past a block; a response
// type, CRC check or index check that does not fit the command (R2: 136 bits, no index check; R3:
// no CRC or index check; R1b: busy); a block size other than the memory card's (512, 64 for a
// switch status); High Speed Enable changed while the SD clock runs; and with `loses_close_writes`,
// as the BCM2835's core does, Host Control or Clock Control written twice with fewer than
// `crossing_accesses` register accesses between, which stand for the time that this core needs. A
// memory card is told the clock and the timing it is run at, and checks them against its speed
// (sim_card).
//
// With an SDIO card in the slot (sim_sdhci<sdio::testing::sim_io_card>): blocks of 1
// to 512 bytes, whose last word is read with a value of its own in its spare bytes; a CMD53
// that the card refuses in R5 leaves the DAT line active, with no data and no timeout; and
// the card interrupt (2.2.17, bit 8), which is the card's level and not a latch: a write
// does not clear it, its status enable drops it, and with four data lines it is there only
// while the SD clock runs and no data moves.
//
// ADMA2 (1.13), where the capabilities have it and `memory` is set: a command with DMA Enable
// and 32-bit ADMA2 selected moves a block a step() by the descriptors at the ADMA System
// Address (tran, link and nop lines), through `memory` only. The block count goes down to 0
// (2.2.3). An invalid line, or a table that ends before the transfer (length mismatch), or an
// address `memory` does not have, is an ADMA error with the ADMA Error Status (2.2.30). More
// violations: DMA with another selection, a table or data address that is not a multiple of 4,
// a table that goes on after the transfer, and, with VTR_BARRIER_TRACE, a command that starts
// DMA with no store barrier before it. With `resets_stick` a software reset does nothing, and
// the DMA runs on. Not modelled: SDMA, 64-bit descriptors, the DMA interrupt.
//
// Written from the SD Host Controller specification; it encodes the same reading of the
// specification as the driver, so QEMU's sdhci (raspi3b, sdhci-pci: kernel_sd_raspi3b_qemu)
// is the independent check, and in phase 15 a Pi.
#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/barrier/dma.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sdhci/sdhci.hpp>
#include <vtr/sdhci/testing/bounce_dma.hpp>

namespace vtr::sdhci::testing {

struct sim_options {
  std::uint32_t version = bits::spec_v3;                 // Specification Version Number
  std::uint32_t capabilities = (100u << 8) | (1u << 24); // 100 MHz base, 3.3 V
  std::uint32_t base_clock_hz = 0;                       // where the capabilities do not say
  bool reset_sticks = false;
  bool clock_never_stable = false;
  bool inhibit_sticks = false;     // Command Inhibit (CMD) never clears
  bool loses_close_writes = false; // the BCM2835's core, for a host<bcm2835_emmc<...>>
};

// Register accesses in 10 us, at a tenth of a microsecond each.
inline constexpr std::uint64_t crossing_accesses = 100;

// See the header comment.
template <class Card = sd::testing::sim_card>
class sim_sdhci {
  using self = sim_sdhci;

public:
  using space = regs::sim_space<22>;
  using options = sim_options;
  static constexpr bool memory_card = std::is_same_v<Card, sd::testing::sim_card>;

  explicit sim_sdhci(Card& card, options o = {}) : card_(&card), o_(o) { declare(); }
  sim_sdhci(const sim_sdhci&) = delete;
  sim_sdhci& operator=(const sim_sdhci&) = delete;

  space s;
  std::vector<const char*> violations;
  bool inserted = true;
  bool locked = false; // the card's lock switch, with a wire for it
  // A controller that ends the next data transfer after this many blocks with Transfer
  // Complete and no error (a fault the driver must not take as success); -1: never.
  int end_transfer_after = -1;
  unsigned commands = 0, resets = 0, blocks = 0;
  bounce_dma* memory = nullptr;  // what ADMA2 reaches
  bool resets_stick = false;     // from now on a software reset does nothing and never ends
  bool break_next_table = false; // the next transfer's first line loses its Valid bit
  unsigned dma_blocks = 0;       // blocks moved by ADMA2

  typename space::bus_type bus() noexcept { return s.bus(); }
  // The interrupt line: a status bit whose signal is enabled.
  bool irq() const noexcept { return (status() & s.peek(reg::signal_enable::offset)) != 0; }
  void remove_card() {
    inserted = false;
    latch(bits::int_card_remove);
  }
  std::uint32_t clock_divider() const noexcept {
    const auto cc = static_cast<std::uint32_t>(s.peek(reg::clock_control::offset));
    return ((cc >> bits::cc_divider_lo_shift) & 0xff) |
           (((cc >> bits::cc_divider_hi_shift) & 3) << 8);
  }
  std::uint32_t clock_hz() const noexcept {
    const std::uint32_t base =
        o_.base_clock_hz != 0
            ? o_.base_clock_hz
            : ((o_.capabilities >> bits::cap_base_clock_shift) & 0xff) * 1'000'000;
    const std::uint32_t n = clock_divider();
    return n == 0 ? base : base / (2 * n);
  }
  bool high_speed() const noexcept { return high_speed_; }
  // Command Inhibit (DAT): a data transfer or a busy the controller still runs.
  bool dat_busy() const noexcept { return dat_active_ || busy_end_; }
  bool four_bit() const noexcept {
    return (s.peek(reg::host_control::offset) & bits::hc_4bit) != 0;
  }

  // One action of the controller: a pending command answered, a block moved, a busy
  // ended. True if anything happened.
  bool step() {
    if (pending_cmd_) {
      pending_cmd_ = false;
      run_command();
      return true;
    }
    if (busy_end_) {
      busy_end_ = false;
      dat_active_ = false;
      latch(bits::int_transfer_complete);
      return true;
    }
    if (!dat_active_)
      return false;
    if (dma_) {
      dma_block();
      return true;
    }
    if (reading_) {
      if (buf_ready_ || done_blocks_ == want_blocks_)
        return false;
      bool crc = false;
      buf_.fill(std::byte{0xe7}); // what the spare bytes of the last word hold
      if (!inserted || !card_->read_block(std::span(buf_).first(size_), crc)) {
        end_data(bits::err_data_timeout);
        return true;
      }
      if (crc) {
        end_data(bits::err_data_crc);
        return true;
      }
      at_ = 0;
      buf_ready_ = true;
      latch(bits::int_buffer_read);
      return true;
    }
    // Writing: a full buffer goes to the card.
    if (!buf_full_)
      return false;
    buf_full_ = false;
    bool crc = false;
    if (!inserted || !card_->write_block(std::span<const std::byte>(buf_).first(size_), crc)) {
      end_data(bits::err_data_timeout);
      return true;
    }
    if (crc) {
      end_data(bits::err_data_crc);
      return true;
    }
    ++blocks;
    if (++done_blocks_ == want_blocks_ || ends_early()) {
      dat_active_ = false;
      latch(bits::int_transfer_complete);
    } else {
      at_ = 0;
      buf_ready_ = true;
      latch(bits::int_buffer_write);
    }
    return true;
  }

private:
  // One block of a transfer that DMA moves.
  void dma_block() {
    const auto part = std::span(buf_).first(size_);
    if (!reading_ && !dma_move(part))
      return;
    bool crc = false;
    const bool moved =
        inserted && (reading_ ? card_->read_block(part, crc) : card_->write_block(part, crc));
    if (!moved || crc) {
      end_data(moved ? bits::err_data_crc : bits::err_data_timeout);
      return;
    }
    if (reading_ && !dma_move(part))
      return;
    ++blocks;
    ++dma_blocks;
    ++done_blocks_;
    s.poke(reg::block::offset, (std::uint64_t{want_blocks_ - done_blocks_} << 16) | size_);
    if (done_blocks_ == want_blocks_ || ends_early()) {
      if (done_blocks_ == want_blocks_ && (piece_left_ != 0 || !last_piece_))
        violations.push_back("a descriptor table longer than the transfer");
      dat_active_ = false;
      latch(bits::int_transfer_complete);
    }
  }
  // Moves the block's bytes by the descriptors; false: an ADMA error ended the transfer.
  bool dma_move(std::span<std::byte> part) {
    while (!part.empty()) {
      if (piece_left_ == 0 && !next_piece())
        return false;
      const auto n = std::min<std::size_t>(part.size(), piece_left_);
      std::byte* at = memory->reach(piece_at_, n, reading_);
      if (at == nullptr)
        return adma_error(3); // ST_TFR
      if (reading_)
        std::memcpy(at, part.data(), n);
      else
        std::memcpy(part.data(), at, n);
      piece_at_ += n;
      piece_left_ -= static_cast<std::uint32_t>(n);
      part = part.subspan(n);
    }
    return true;
  }
  // Fetches lines up to the next one that moves data.
  bool next_piece() {
    if (last_piece_)
      return adma_error(4 | 3); // the table is shorter than the transfer
    for (int lines = 0; lines < 1024; ++lines) {
      if (line_at_ % 4 != 0)
        violations.push_back("a descriptor at an address that is not a multiple of 4");
      std::byte* line = memory->reach(line_at_, 8, false);
      if (line == nullptr)
        return adma_error(1); // ST_FDS
      const std::uint32_t head =
          load_le32(line) & ~std::uint32_t{std::exchange(break_next_table, false)};
      const std::uint32_t address = load_le32(line + 4);
      if ((head & 1) == 0)
        return adma_error(1);
      const std::uint32_t act = (head >> 4) & 3;
      line_at_ = act == 3 ? address : line_at_ + 8;
      last_piece_ = (head & 2) != 0;
      if (act == 2) {
        if (address % 4 != 0)
          violations.push_back("a data address that is not a multiple of 4");
        piece_at_ = address;
        piece_left_ = (head >> 16) == 0 ? 65536 : head >> 16;
        return true;
      }
      if (last_piece_)
        return adma_error(4 | 3);
    }
    return adma_error(1);
  }
  bool adma_error(std::uint32_t where) {
    s.poke(reg::adma_error::offset, where);
    end_data(bits::err_adma);
    return false;
  }
  void start_dma() {
    if ((s.peek(reg::host_control::offset) & bits::hc_dma_mask) != bits::hc_dma_adma2 ||
        (o_.capabilities & bits::cap_adma2) == 0 || memory == nullptr) {
      violations.push_back("DMA the controller does not have, or has not selected");
      dma_ = false;
      return;
    }
    line_at_ = s.peek(reg::adma_address::offset);
    piece_left_ = 0;
    last_piece_ = false;
  }

  std::uint32_t status() const noexcept {
    std::uint32_t v = static_cast<std::uint32_t>(s.peek(reg::interrupt_status::offset));
    if (v & bits::err_all)
      v |= bits::int_error;
    if (card_interrupt())
      v |= bits::int_card;
    return v;
  }
  // The card interrupt's flag: the card's level where the controller looks at it.
  bool card_interrupt() const noexcept {
    if constexpr (memory_card) {
      return false;
    } else {
      const auto cc = static_cast<std::uint32_t>(s.peek(reg::clock_control::offset));
      const bool looks = !four_bit() || ((cc & bits::cc_sd_enable) != 0 && !dat_active_);
      return (s.peek(reg::interrupt_enable::offset) & bits::int_card) != 0 && inserted && looks &&
             card_->interrupt();
    }
  }
  void latch(std::uint32_t b) noexcept {
    s.raise(reg::interrupt_status::offset, b & s.peek(reg::interrupt_enable::offset));
  }

  void declare() {
    s.add(reg::argument2::offset, 4, regs::access::rw);
    s.add(reg::block::offset, 4, regs::access::rw, 0, nullptr, &on_block, this);
    s.add(reg::argument::offset, 4, regs::access::rw);
    s.add(reg::command::offset, 4, regs::access::rw, 0, nullptr, &on_command, this);
    for (std::uint32_t off = reg::response0::offset; off <= reg::response3::offset; off += 4)
      s.add(off, 4, regs::access::ro);
    s.add(reg::data::offset, 4, regs::access::rw, 0, &on_data_read, &on_data_write, this);
    s.add(reg::present::offset, 4, regs::access::ro, 0, &on_present, nullptr, this);
    s.add(reg::host_control::offset, 4, regs::access::rw, 0, nullptr, &on_host_control, this);
    s.add(reg::clock_control::offset, 4, regs::access::rw, 0, nullptr, &on_clock, this);
    s.add(reg::interrupt_status::offset, 4, regs::access::w1c, 0, &on_status, nullptr, this);
    s.add(reg::interrupt_enable::offset, 4, regs::access::rw);
    s.add(reg::signal_enable::offset, 4, regs::access::rw);
    s.add(reg::host_control2::offset, 4, regs::access::rw);
    s.add(reg::capabilities::offset, 4, regs::access::ro, o_.capabilities);
    s.add(reg::capabilities1::offset, 4, regs::access::ro);
    if (o_.capabilities & bits::cap_adma2) {
      s.add(reg::adma_error::offset, 4, regs::access::ro);
      s.add(reg::adma_address::offset, 4, regs::access::rw);
    }
    s.add(reg::version::offset, 4, regs::access::ro, std::uint64_t{o_.version} << 16);
  }

  static std::uint64_t on_status(void* ctx, space::slot&) noexcept {
    return static_cast<self*>(ctx)->status();
  }
  static std::uint64_t on_present(void* ctx, space::slot&) noexcept {
    auto& m = *static_cast<self*>(ctx);
    std::uint32_t v = 0;
    if (m.pending_cmd_ || m.o_.inhibit_sticks)
      v |= bits::ps_cmd_inhibit;
    if (m.dat_active_ || m.busy_end_)
      v |= bits::ps_dat_inhibit;
    if (m.dat_active_ && m.buf_ready_)
      v |= m.reading_ ? bits::ps_buffer_read : bits::ps_buffer_write;
    if (m.inserted)
      v |= bits::ps_card_inserted | (1u << 17) | (1u << 18);
    if (!m.locked)
      v |= bits::ps_write_enabled;
    return v;
  }
  static void on_block(void* ctx, space::slot&, std::uint64_t) noexcept {
    auto& m = *static_cast<self*>(ctx);
    if (m.dat_active_)
      m.violations.push_back("Block Size or Count written during a transfer");
  }
  // Host Control or Clock Control written; `last`: the register accesses there were at the
  // write before.
  void written_after(std::uint64_t& last) {
    const std::uint64_t now = s.reads() + s.writes();
    if (o_.loses_close_writes && last != 0 && now - last < crossing_accesses)
      violations.push_back("a register written again before the BCM2835 has the first write");
    last = now;
  }
  static void on_host_control(void* ctx, space::slot&, std::uint64_t w) noexcept {
    auto& m = *static_cast<self*>(ctx);
    m.written_after(m.host_control_at_);
    const bool on = (w & bits::hc_high_speed) != 0;
    if (on != m.high_speed_ && (m.s.peek(reg::clock_control::offset) & bits::cc_sd_enable) != 0)
      m.violations.push_back("High Speed Enable changed while the SD clock runs");
    m.high_speed_ = on;
  }
  static void on_clock(void* ctx, space::slot& sl, std::uint64_t w) noexcept {
    auto& m = *static_cast<self*>(ctx);
    m.written_after(m.clock_at_);
    if (w & (bits::reset_all | bits::reset_cmd | bits::reset_dat)) {
      ++m.resets;
      if (m.resets_stick)
        return;
      if (w & bits::reset_all)
        m.reset_everything();
      if (w & (bits::reset_all | bits::reset_cmd))
        m.pending_cmd_ = false;
      if (w & (bits::reset_all | bits::reset_dat)) {
        m.dat_active_ = m.buf_ready_ = m.buf_full_ = m.busy_end_ = false;
      }
      if (!m.o_.reset_sticks)
        sl.value &= ~std::uint64_t{bits::reset_all | bits::reset_cmd | bits::reset_dat};
    }
    if ((w & bits::cc_internal_enable) && !m.o_.clock_never_stable)
      sl.value |= bits::cc_internal_stable;
    else
      sl.value &= ~std::uint64_t{bits::cc_internal_stable};
    if ((w & bits::cc_sd_enable) && !(w & bits::cc_internal_enable))
      m.violations.push_back("SD Clock Enable without the internal clock");
  }
  void reset_everything() {
    for (std::uint32_t off :
         {reg::argument2::offset, reg::block::offset, reg::argument::offset, reg::command::offset,
          reg::host_control::offset, reg::interrupt_status::offset, reg::interrupt_enable::offset,
          reg::signal_enable::offset, reg::host_control2::offset})
      s.poke(off, 0);
    high_speed_ = false;
    pending_cmd_ = dat_active_ = buf_ready_ = buf_full_ = busy_end_ = false;
  }

  static void on_command(void* ctx, space::slot& sl, std::uint64_t w) noexcept {
    auto& m = *static_cast<self*>(ctx);
    const auto c = static_cast<std::uint32_t>(w);
    const bool data = (c & bits::cmd_data_present) != 0;
    const auto rt = c & (3u << 16);
    if (m.pending_cmd_ || m.o_.inhibit_sticks)
      m.violations.push_back("a command written while Command Inhibit (CMD) is set");
    if ((data || rt == bits::cmd_resp_48_busy) && (m.dat_active_ || m.busy_end_))
      m.violations.push_back("a data or busy command while Command Inhibit (DAT) is set");
    const auto hc = static_cast<std::uint32_t>(m.s.peek(reg::host_control::offset));
    const auto cc = static_cast<std::uint32_t>(m.s.peek(reg::clock_control::offset));
    if (!(hc & bits::pc_power_on) || (hc & (7u << 9)) != bits::pc_volt_33)
      m.violations.push_back("a command with the bus unpowered or not at 3.3 V");
    if (!(cc & bits::cc_sd_enable) || !(cc & bits::cc_internal_stable))
      m.violations.push_back("a command with the SD clock off");
#if defined(VTR_BARRIER_TRACE)
    if ((c & bits::tm_dma_enable) != 0 && !m.command_check_.ordered())
      m.violations.push_back("a command that starts DMA with no store barrier before it");
#endif
    sl.value = w;
    m.cmd_ = c;
    m.pending_cmd_ = true;
    ++m.commands;
  }

  // What the command's response is (4.9; SDIO 4.2 and 5) and so how it must be programmed.
  sd::response_type fitting(std::uint8_t index) const {
    if (index == sd::cmd::go_idle_state)
      return sd::response_type::none;
    if constexpr (memory_card) {
      const bool app = card_->app_pending();
      if (index == sd::cmd::all_send_cid || index == sd::cmd::send_csd)
        return sd::response_type::r2;
      if (app && index == sd::cmd::sd_send_op_cond)
        return sd::response_type::r3;
      if (!app && (index == sd::cmd::select_card || index == sd::cmd::stop_transmission))
        return sd::response_type::r1b;
    } else {
      if (index == 5) // R4, which has no CRC and no index either
        return sd::response_type::r3;
      if (index == sd::cmd::select_card)
        return sd::response_type::r1b;
    }
    return sd::response_type::r1;
  }

  void run_command() {
    const std::uint32_t c = cmd_;
    const auto index = static_cast<std::uint8_t>((c >> bits::cmd_index_shift) & 0x3f);
    const auto rt = c & (3u << 16);
    const bool crc_check = (c & bits::cmd_crc_check) != 0;
    const bool index_check = (c & bits::cmd_index_check) != 0;
    const bool data = (c & bits::cmd_data_present) != 0;
    const sd::response_type want = fitting(index);
    const std::uint32_t want_rt = want == sd::response_type::none  ? bits::cmd_resp_none
                                  : want == sd::response_type::r2  ? bits::cmd_resp_136
                                  : want == sd::response_type::r1b ? bits::cmd_resp_48_busy
                                                                   : bits::cmd_resp_48;
    if (rt != want_rt)
      violations.push_back("a response type that does not fit the command");
    if (want == sd::response_type::r3 && (crc_check || index_check))
      violations.push_back("R3 with a CRC or index check (it has neither)");
    if (want == sd::response_type::r2 && index_check)
      violations.push_back("R2 with an index check (it has no index)");
    const auto blk = static_cast<std::uint32_t>(s.peek(reg::block::offset));
    size_ = blk & 0xfff;
    if constexpr (memory_card) {
      card_->bus_hz = clock_hz();
      card_->bus_high_speed = high_speed_;
      if (data && size_ != Card::block_size(index)) {
        violations.push_back("a block size other than the memory card's");
        size_ = Card::block_size(index);
      }
    }
    if (data && (size_ == 0 || size_ > 512)) {
      violations.push_back("a block size of 0, or over 512");
      size_ = 512;
    }
    if (!inserted) {
      latch(bits::err_cmd_timeout);
      return;
    }
    const auto rep =
        card_->command({index, static_cast<std::uint32_t>(s.peek(reg::argument::offset)), want});
    if (rt != bits::cmd_resp_none) {
      if (!rep.answered) {
        latch(bits::err_cmd_timeout);
        return;
      }
      if (rep.crc_error && crc_check) {
        latch(bits::err_cmd_crc);
        return;
      }
      const auto& w = rep.words;
      if (rt == bits::cmd_resp_136) {
        s.poke(reg::response0::offset, (w[0] >> 8) | (w[1] << 24));
        s.poke(reg::response1::offset, (w[1] >> 8) | (w[2] << 24));
        s.poke(reg::response2::offset, (w[2] >> 8) | (w[3] << 24));
        s.poke(reg::response3::offset, w[3] >> 8);
      } else {
        s.poke(reg::response0::offset, w[0]);
      }
    }
    latch(bits::int_cmd_complete);
    if (rt == bits::cmd_resp_48_busy) {
      busy_end_ = true;
      return;
    }
    if (!data)
      return;
    // The card refused it: no data follows. Without an SDIO card's data the controller still
    // waits for some (its data timeout is far longer than a test's), the DAT line held.
    const std::uint32_t refusals = memory_card ? sd::status::errors : bits::sdio_failures;
    if (rep.words[0] & refusals) {
      dma_ = false;
      dat_active_ = !memory_card;
      reading_ = true;
      buf_ready_ = false;
      done_blocks_ = want_blocks_ = 0;
      return;
    }
    reading_ = (c & bits::tm_read) != 0;
    want_blocks_ = (c & bits::tm_block_count_enable) ? (blk >> 16) : 1;
    if (!(c & bits::tm_multi_block))
      want_blocks_ = 1;
    done_blocks_ = 0;
    dat_active_ = true;
    buf_full_ = false;
    at_ = 0;
    dma_ = (c & bits::tm_dma_enable) != 0;
    if (dma_)
      start_dma();
    buf_ready_ = !reading_ && !dma_;
    if (buf_ready_)
      latch(bits::int_buffer_write);
  }

  static std::uint64_t on_data_read(void* ctx, space::slot&) noexcept {
    auto& m = *static_cast<self*>(ctx);
    if (!m.dat_active_ || !m.reading_ || !m.buf_ready_) {
      m.violations.push_back("the buffer read when Buffer Read Enable is clear");
      return 0;
    }
    std::uint32_t v;
    std::memcpy(&v, m.buf_.data() + m.at_, 4);
    m.at_ += 4;
    if (m.at_ >= m.size_) {
      m.buf_ready_ = false;
      ++m.blocks;
      if (++m.done_blocks_ == m.want_blocks_ || m.ends_early()) {
        m.dat_active_ = false;
        m.latch(bits::int_transfer_complete);
      }
    }
    return v;
  }
  static void on_data_write(void* ctx, space::slot&, std::uint64_t w) noexcept {
    auto& m = *static_cast<self*>(ctx);
    if (!m.dat_active_ || m.reading_ || !m.buf_ready_) {
      m.violations.push_back("the buffer written when Buffer Write Enable is clear");
      return;
    }
    const auto v = static_cast<std::uint32_t>(w);
    std::memcpy(m.buf_.data() + m.at_, &v, 4);
    m.at_ += 4;
    if (m.at_ >= m.size_) {
      m.buf_ready_ = false;
      m.buf_full_ = true;
    }
  }

  // The `end_transfer_after` fault, once.
  bool ends_early() noexcept {
    if (end_transfer_after < 0 || done_blocks_ != static_cast<std::uint32_t>(end_transfer_after))
      return false;
    end_transfer_after = -1;
    return true;
  }
  void end_data(std::uint32_t err) {
    dat_active_ = buf_ready_ = buf_full_ = false;
    latch(err);
  }

  Card* card_;
  options o_;
  std::uint32_t size_ = 512; // the running transfer's block size
  std::uint32_t cmd_ = 0;
  bool pending_cmd_ = false, busy_end_ = false, dat_active_ = false, reading_ = false;
  bool buf_ready_ = false, buf_full_ = false;
  bool high_speed_ = false;                          // Host Control 1's High Speed Enable
  std::uint64_t host_control_at_ = 0, clock_at_ = 0; // when each was last written, in accesses
  std::uint32_t want_blocks_ = 0, done_blocks_ = 0, at_ = 0;
  std::array<std::byte, 512> buf_{};
  // The running transfer's ADMA2: the next line, and what is left of the last one's piece.
  bool dma_ = false, last_piece_ = false;
  std::uint64_t line_at_ = 0, piece_at_ = 0;
  std::uint32_t piece_left_ = 0;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check command_check_;
#endif
};

} // namespace vtr::sdhci::testing
