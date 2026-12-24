// A register model of the BCM2835's SDHOST block with one slot (sd::testing::sim_card), for
// the driver tests and the fuzz target. No manual describes the block. The offsets and bits
// are those that Linux's drivers/mmc/host/bcm2835.c and QEMU's hw/sd/bcm2835_sdhost.c agree
// on; what follows is behaviour as those two show it, read as references:
//  - SDCMD with NEW starts a command; NEW stays set for `command_steps` calls of step()
//    (Linux polls it; QEMU answers at once), then clears, with FAIL and a bit of SDHSTS
//    when the card did not answer (CMD_TIME_OUT) or its CRC was bad (CRC7);
//  - the FIFO of 16 words, its level and the state machine in SDEDM. A read block comes in
//    `words_per_step` words a step. FORCE_DATA_MODE ends the transfer (Linux);
//  - the FIFO full during a read: neither source says what the block does. `on_overrun`
//    chooses: it waits (the default, and what Linux's driver relies on), it loses words and
//    says so (FIFO_ERROR), or it loses words and says nothing;
//  - after the last word the state machine is in its CRC state for a step, then in data
//    mode, or in the waiting state with `waits_after_data` (Linux handles both); CRC16 and
//    REW_TIME_OUT come from the card's faults;
//  - SDHSTS clears by writing 1; BUSY_IRPT and the data flag need their enable bits;
//  - BUSY_IRPT comes only when the card went busy: for CMD12 after a write, and not for CMD7
//    or CMD12 after a read with BUSYWAIT. No source says what the block does there, so the
//    model does what a driver must not rely on (QEMU raises it for each);
//  - the power bit: a command before `power_steps` steps with it set is a violation.
// Reads of SDARG, SDTOUT, SDCDIV and SDHCFG are violations: QEMU does not answer them.
//
// Rules the driver breaks are in `violations`: a command while NEW is set, while the state
// machine is busy or with words in the FIFO; SDDATA read when empty or written when full or
// outside a write; a transfer without its count; a response type that does not fit the
// command; SLOW_CARD not set (the divisor would then not be the one that was asked for).
//
// The model and the driver encode one reading of two drivers and an emulator. QEMU
// (rpi_3b_sdhost_qemu) is the independent check of the register layout; a board is the only
// one of the timing.
#pragma once

#include <array>
#include <cstring>
#include <deque>
#include <vector>
#include <vtr/bcm2835/sdhost.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/sd/testing/sim_card.hpp>

namespace vtr::bcm2835::testing {

// What the block does when a word comes to a full FIFO.
enum class overrun : std::uint8_t { waits, loses_and_says, loses_silently };

// The block. Its clock is step(): one action each. The card must outlive it.
class sdhost_model {
public:
  using space = regs::sim_space<16>;

  explicit sdhost_model(sd::testing::sim_card& card) : card_(&card) { declare(); }
  sdhost_model(const sdhost_model&) = delete;
  sdhost_model& operator=(const sdhost_model&) = delete;

  space registers;
  std::vector<const char*> violations;
  // --- timing and faults ------------------------------------------------------------------
  int command_steps = 1;       // step()s from SDCMD to the response
  unsigned words_per_step = 4; // that the card's side moves
  overrun on_overrun = overrun::waits;
  bool waits_after_data = false;    // a transfer ends in READWAIT or WRITESTART1
  bool new_sticks = false;          // NEW never clears by itself
  bool new_survives_reset = false;  // nor by a reset of the block
  bool fail_without_reason = false; // the next command: FAIL, no bit in SDHSTS
  bool r3_reports_crc7 = false;     // R3's missing CRC reported as a CRC7 error
  bool busy_never_ends = false;     // no BUSY_IRPT
  bool settle_never_ends = false;   // the state machine stays in its CRC state
  bool never_ready = false;         // ... stays out of data mode, whatever it is told
  int stop_after_words = -1;        // the card's side stops there, saying nothing
  int extra_words = 0;              // the next read brings these after its last
  // --- counters ---------------------------------------------------------------------------
  unsigned commands = 0, resets = 0, lost_words = 0;
  std::size_t deepest = 0; // the FIFO's highest level

  typename space::bus_type bus() noexcept { return registers.bus(); }
  // The interrupt line, as QEMU's: an event latched whose enable was set.
  bool irq() const noexcept {
    return (status_ & (sdhost_regs::sts_busy | sdhost_regs::sts_block | sdhost_regs::sts_sdio)) !=
           0;
  }
  bool powered() const noexcept { return powered_; }
  std::uint32_t divider() const noexcept { return reg(sdhost_regs::cdiv); }
  std::uint32_t timeout_clocks() const noexcept { return reg(sdhost_regs::tout); }
  bool four_bit() const noexcept {
    return (reg(sdhost_regs::hcfg) & sdhost_regs::cfg_wide_ext) != 0;
  }
  void raise(std::uint32_t bits) noexcept { status_ |= bits; }        // SDHSTS, by hand
  void set_edm(std::uint32_t value) noexcept { forced_edm_ = value; } // what SDEDM reads, once
  void push(std::uint32_t word) { fifo_.push_back(word); }

  // One action of the block. True if anything happened.
  bool step() {
    if (pending_) {
      if (new_sticks || --wait_ > 0)
        return !new_sticks;
      pending_ = false;
      run_command();
      return true;
    }
    if (busy_) {
      if (busy_never_ends || !card_busy_)
        return false;
      busy_ = false;
      latch(sdhost_regs::sts_busy, sdhost_regs::cfg_busy_irq);
      return true;
    }
    switch (fsm_) {
    case sdhost_regs::fsm_read_data:
      return read_step();
    case sdhost_regs::fsm_write_data:
      return write_step();
    case sdhost_regs::fsm_read_crc:
    case sdhost_regs::fsm_write_crc:
      if (settle_never_ends)
        return false;
      end_block();
      return true;
    default:
      return false;
    }
  }

private:
  std::uint32_t reg(std::uint32_t offset) const noexcept {
    return static_cast<std::uint32_t>(registers.peek(offset));
  }
  void violate(const char* what) { violations.push_back(what); }
  void latch(std::uint32_t event, std::uint32_t enable) noexcept {
    if ((reg(sdhost_regs::hcfg) & enable) != 0)
      status_ |= event;
  }

  void declare() {
    using namespace sdhost_regs;
    const auto rw = regs::access::rw;
    registers.add(cmd, 4, rw, 0, &on_command_read, &on_command, this);
    for (std::uint32_t offset : {arg, tout, cdiv})
      registers.add(offset, 4, rw, 0, &on_unreadable, nullptr, this);
    registers.add(hcfg, 4, rw, 0, &on_unreadable, nullptr, this);
    for (std::uint32_t offset : {rsp0, rsp1, rsp2, rsp3})
      registers.add(offset, 4, regs::access::ro);
    registers.add(hsts, 4, rw, 0, &on_status, &on_status_write, this);
    registers.add(vdd, 4, rw, 0, nullptr, &on_power, this);
    registers.add(edm, 4, rw, 0, &on_mode, &on_mode_write, this);
    registers.add(hbct, 4, rw);
    registers.add(data, 4, rw, 0, &on_data_read, &on_data_write, this);
    registers.add(hblc, 4, rw, 0, nullptr, &on_count, this);
  }

  static sdhost_model& self(void* ctx) noexcept { return *static_cast<sdhost_model*>(ctx); }
  static std::uint64_t on_unreadable(void* ctx, space::slot& slot) noexcept {
    self(ctx).violate("a register read that QEMU does not answer");
    return slot.value;
  }
  static std::uint64_t on_status(void* ctx, space::slot&) noexcept { return self(ctx).status_; }
  static void on_status_write(void* ctx, space::slot&, std::uint64_t value) noexcept {
    self(ctx).status_ &= ~static_cast<std::uint32_t>(value);
  }
  static std::uint64_t on_command_read(void* ctx, space::slot& slot) noexcept {
    auto& m = self(ctx);
    return (slot.value & ~std::uint64_t{sdhost_regs::cmd_new}) |
           (m.pending_ ? sdhost_regs::cmd_new : 0u);
  }
  static void on_power(void* ctx, space::slot&, std::uint64_t value) noexcept {
    auto& m = self(ctx);
    if (m.powered_ && value == 0) // the block's state goes with its power
      m.fifo_.clear();
    m.powered_ = value != 0;
    m.fsm_ = sdhost_regs::fsm_ident;
    m.busy_ = false;
    if (!m.new_survives_reset)
      m.pending_ = false;
    m.resets += value == 0;
  }
  static std::uint64_t on_mode(void* ctx, space::slot& slot) noexcept {
    auto& m = self(ctx);
    if (m.forced_edm_ != no_edm) // the fuzz target's word
      return std::exchange(m.forced_edm_, no_edm);
    return (slot.value & ~std::uint64_t{0x1ff}) | (m.never_ready ? 7u : m.fsm_) |
           (std::uint64_t{m.fifo_.size()} << sdhost_regs::edm_level_shift);
  }
  static void on_mode_write(void* ctx, space::slot& slot, std::uint64_t value) noexcept {
    auto& m = self(ctx);
    if ((value & sdhost_regs::edm_force_data_mode) != 0)
      m.fsm_ = sdhost_regs::fsm_data;
    slot.value &= ~std::uint64_t{sdhost_regs::edm_force_data_mode};
  }
  static void on_count(void* ctx, space::slot&, std::uint64_t value) noexcept {
    self(ctx).blocks_left_ = static_cast<std::uint32_t>(value);
  }

  static void on_command(void* ctx, space::slot& slot, std::uint64_t value) noexcept {
    using namespace sdhost_regs;
    auto& m = self(ctx);
    const auto word = static_cast<std::uint32_t>(value);
    slot.value = word & ~cmd_fail;
    if ((word & cmd_new) == 0)
      return;
    if (m.pending_)
      m.violate("a command written while NEW is set");
    if (m.fsm_ != fsm_ident && m.fsm_ != fsm_data)
      m.violate("a command while the state machine is busy");
    if (!m.fifo_.empty())
      m.violate("a command with words in the FIFO");
    if (!m.powered_)
      m.violate("a command with the block's power off");
    const std::uint32_t config = m.reg(hcfg);
    if ((config & cfg_slow_card) == 0)
      m.violate("a command without SLOW_CARD: the divisor would be cut to three bits");
    if ((word & (cmd_read | cmd_write)) != 0 && (m.blocks_left_ == 0 || m.reg(hbct) == 0))
      m.violate("a transfer without a block size and count");
    m.pending_ = true;
    m.wait_ = m.command_steps;
    ++m.commands;
  }

  // The response type (4.9) the command has.
  sd::response_type expected(std::uint8_t index) const {
    const bool app = card_->app_pending();
    const bool deselects = index == sd::cmd::select_card && reg(sdhost_regs::arg) >> 16 == 0;
    if (index == sd::cmd::go_idle_state || (!app && deselects))
      return sd::response_type::none;
    if (index == sd::cmd::all_send_cid || index == sd::cmd::send_csd)
      return sd::response_type::r2;
    if (app && index == sd::cmd::sd_send_op_cond)
      return sd::response_type::r3;
    if (!app && (index == sd::cmd::select_card || index == sd::cmd::stop_transmission))
      return sd::response_type::r1b;
    return sd::response_type::r1;
  }

  void refuse(std::uint32_t status) noexcept {
    registers.raise(sdhost_regs::cmd, sdhost_regs::cmd_fail);
    status_ |= status;
  }

  void run_command() {
    using namespace sdhost_regs;
    const std::uint32_t word = reg(cmd);
    const auto index = static_cast<std::uint8_t>(word & cmd_index_mask);
    const auto want = expected(index);
    card_busy_ = want == sd::response_type::r1b && index == sd::cmd::stop_transmission && wrote_;
    if ((word & (cmd_read | cmd_write)) != 0)
      wrote_ = (word & cmd_write) != 0;
    if (((word & cmd_no_response) != 0) != (want == sd::response_type::none) ||
        ((word & cmd_long_response) != 0) != (want == sd::response_type::r2) ||
        ((word & cmd_busywait) != 0 && want != sd::response_type::r1b))
      violate("a response type that does not fit the command");
    if (card_busy_ && (word & cmd_busywait) == 0)
      violate("a command that makes the card busy, without BUSYWAIT");
    if (std::exchange(fail_without_reason, false)) {
      refuse(0);
      return;
    }
    const auto answer = card_->command({index, reg(arg), want});
    if (want != sd::response_type::none) {
      if (!answer.answered) {
        refuse(sts_cmd_time_out);
        return;
      }
      for (std::uint32_t i = 0; i < 4; ++i)
        registers.poke(rsp0 + 4 * i, answer.words[i]);
      if (answer.crc_error || (want == sd::response_type::r3 && r3_reports_crc7)) {
        refuse(sts_crc7);
        return;
      }
    }
    busy_ = (word & cmd_busywait) != 0;
    if ((word & (cmd_read | cmd_write)) == 0 || (answer.words[0] & sd::status::errors) != 0)
      return; // the card refused it: no data follows
    fsm_ = (word & cmd_read) != 0 ? fsm_read_data : fsm_write_data;
    at_ = 0;
    moved_ = 0;
    if (fsm_ == fsm_read_data)
      load_block();
  }

  std::uint32_t block_words() const noexcept { return reg(sdhost_regs::hbct) / 4; }

  void load_block() {
    bool crc = false;
    std::array<std::byte, 512> bytes{};
    at_ = 0;
    if (!card_->read_block(bytes, crc)) {
      fsm_ = sdhost_regs::fsm_read_wait;
      status_ |= sdhost_regs::sts_rew_time_out;
      return;
    }
    bad_crc_ = crc;
    std::memcpy(block_.data(), bytes.data(), bytes.size());
  }

  void take_in(std::uint32_t word) {
    if (fifo_.size() < sdhost_regs::fifo_words) {
      fifo_.push_back(word);
      deepest = std::max(deepest, fifo_.size());
    } else {
      ++lost_words;
      if (on_overrun == overrun::loses_and_says)
        status_ |= sdhost_regs::sts_fifo;
    }
  }

  bool stopped() const noexcept {
    return stop_after_words >= 0 && moved_ >= static_cast<unsigned>(stop_after_words);
  }

  bool read_step() {
    if (stopped()) { // the block thinks it is done
      fsm_ = sdhost_regs::fsm_data;
      return true;
    }
    bool any = false;
    for (unsigned i = 0; i < words_per_step && at_ < block_words() && !stopped(); ++i) {
      if (fifo_.size() == sdhost_regs::fifo_words && on_overrun == overrun::waits)
        break;
      take_in(block_[at_++]);
      ++moved_;
      any = true;
    }
    if (any && fifo_.size() >= sdhost_regs::fifo_threshold) {
      status_ |= sdhost_regs::sts_data;
      latch(sdhost_regs::sts_sdio, sdhost_regs::cfg_data_irq);
    }
    if (at_ == block_words()) {
      fsm_ = sdhost_regs::fsm_read_crc;
      any = true;
    }
    return any;
  }

  bool write_step() {
    if (stopped()) {
      fsm_ = sdhost_regs::fsm_data;
      return true;
    }
    bool any = false;
    for (unsigned i = 0; i < words_per_step && at_ < block_words() && !fifo_.empty(); ++i) {
      block_[at_++] = fifo_.front();
      fifo_.pop_front();
      ++moved_;
      any = true;
    }
    if (at_ == block_words()) {
      fsm_ = sdhost_regs::fsm_write_crc;
      any = true;
    }
    return any;
  }

  // The CRC state ends: the block was good or not, and the next one starts or the state
  // machine rests.
  void end_block() {
    using namespace sdhost_regs;
    const bool reading = fsm_ == fsm_read_crc;
    if (!reading) {
      std::array<std::byte, 512> bytes{};
      std::memcpy(bytes.data(), block_.data(), bytes.size());
      bool crc = false;
      if (!card_->write_block(bytes, crc)) {
        fsm_ = fsm_write_start1;
        status_ |= sts_rew_time_out;
        return;
      }
      bad_crc_ = crc;
    }
    if (std::exchange(bad_crc_, false)) {
      fsm_ = reading ? fsm_read_wait : fsm_write_start1;
      status_ |= sts_crc16;
      return;
    }
    if (blocks_left_ != 0 && --blocks_left_ != 0) {
      fsm_ = reading ? fsm_read_data : fsm_write_data;
      at_ = 0;
      if (reading)
        load_block();
      return;
    }
    for (int extra = reading ? std::exchange(extra_words, 0) : 0; extra > 0; --extra)
      take_in(0xdead'beef);
    fsm_ = !waits_after_data ? fsm_data : reading ? fsm_read_wait : fsm_write_start1;
  }

  static std::uint64_t on_data_read(void* ctx, space::slot&) noexcept {
    auto& m = self(ctx);
    if (m.fifo_.empty()) {
      m.violate("SDDATA read with the FIFO empty");
      return 0;
    }
    const std::uint32_t word = m.fifo_.front();
    m.fifo_.pop_front();
    return word;
  }
  static void on_data_write(void* ctx, space::slot&, std::uint64_t value) noexcept {
    auto& m = self(ctx);
    if ((m.reg(sdhost_regs::cmd) & sdhost_regs::cmd_write) == 0)
      m.violate("SDDATA written outside a write");
    if (m.fifo_.size() == sdhost_regs::fifo_words) {
      m.violate("SDDATA written with the FIFO full");
      return;
    }
    m.fifo_.push_back(static_cast<std::uint32_t>(value));
  }

  static constexpr std::uint32_t no_edm = ~std::uint32_t{0};

  sd::testing::sim_card* card_;
  std::deque<std::uint32_t> fifo_;
  std::array<std::uint32_t, 256> block_{};
  std::uint32_t status_ = 0, fsm_ = sdhost_regs::fsm_ident, blocks_left_ = 0;
  std::uint32_t at_ = 0, forced_edm_ = no_edm; // the next word of block_; set_edm()'s value
  unsigned moved_ = 0;                         // words of the transfer
  int wait_ = 0;
  bool pending_ = false, busy_ = false, bad_crc_ = false, powered_ = false;
  bool wrote_ = false;     // the last command with data was a write
  bool card_busy_ = false; // the last command made the card busy
};

} // namespace vtr::bcm2835::testing
