// Simulated SD for the card driver and controller tests (hosted: it allocates):
//  - `sim_card`: an SD memory card as the bus sees it, written from the SD Physical Layer
//    Simplified Specification 9.10: the card states (4.1, 4.3), the identification
//    sequence, CMD8's echo, ACMD41's power-up delay, the relative address, CID and CSD
//    (version 1.0 for SDSC, 2.0 for SDHC), select, bus width, block length, single- and
//    multi-block reads and writes, STOP_TRANSMISSION, the programming state after a write
//    and the card status. A command in a state that does not accept it answers with
//    ILLEGAL_COMMAND in the next status (4.10.1) and is recorded in `violations`, as is a
//    data transfer the host started without its command. Faults: removed (nothing answers),
//    commands that time out, CRC errors on responses or data, a card that never finishes
//    power-up, write protection, a busy state that lasts N status reads, an error found
//    while programming (reported in one status read and cleared by it), a CMD55 not taken
//    as one, error bits in R6, and a card taken out and put back (`power_cycle`);
//    SWITCH_FUNC (4.3.10) with its 64-byte status, for the bus speed group only: the
//    function changes when the status has been read, and CMD0 and power reset it. A
//    controller that sets `bus_hz` has its clock and timing checked against the card's
//    speed at every command in the transfer states;
//  - `sim_host`: a host controller (sd.hpp) over one sim_card, one command per poll and one
//    data block per poll after it, with a switch for a controller that never completes. It
//    is an sd::high_speed_host.
// hal/sdhci's register model drives the same card, so one card model serves every
// controller. The bodies of both are in detail/sim_card_impl.hpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>
#include <vtr/sd/sd.hpp>

namespace vtr::sd::testing {

struct card_options {
  bool high_capacity = true;   // SDHC (CSD 2.0, block addressed); false: SDSC (CSD 1.0)
  bool version2 = true;        // answers CMD8 (false: a version 1 card, SDSC only)
  std::uint64_t blocks = 4096; // 2 MiB (SDHC: a multiple of 1024)
  int power_up_polls = 3;      // ACMD41s answered busy before power-up is done
  std::uint16_t rca = 0x4567;
  int zero_rca_answers = 0;       // CMD3 answers with RCA 0 this many times first
  std::uint8_t tran_speed = 0x32; // 25 MHz
  std::uint32_t serial = 0x12345678;
  bool switch_command = true; // class 10 in the CSD, and CMD6 answered
  bool high_speed = true;     // function 1 of the bus speed group
};

// One response: what the card sent, or nothing (a command timeout), and whether its CRC
// arrives corrupted.
struct reply {
  bool answered = false;
  bool crc_error = false;
  bool long_response = false;
  std::array<std::uint32_t, 4> words{}; // as request::response
};

class sim_card {
public:
  using options = card_options;
  explicit sim_card(options o = {}) : o_(o), data_(o.blocks * 512) { build_registers(); }

  options o_;
  std::vector<const char*> violations;
  // --- faults ------------------------------------------------------------------------------
  bool removed = false;
  // With `removed`: a controller that reports no error for an empty slot, whose lines read
  // low. Every response is 0, and so is every block read, with its CRC16 (0) right.
  bool empty_reads_zero = false;
  bool never_powered_up = false;
  bool write_protected = false;
  std::set<std::uint8_t> no_answer; // commands that time out
  int response_crc_errors = 0;      // the next N responses arrive with a bad CRC
  int data_crc_errors = 0;          // the next N data blocks (either way) have a bad CRC
  int data_stalls = 0;              // the next N data blocks never come (a data timeout)
  // Blocks that the card's own correction cannot restore: it sends nothing for one and says
  // CARD_ECC_FAILED in its next status. A write to the block cures it.
  std::set<std::uint64_t> unreadable;
  int removed_after_writes = 0; // the card is pulled out when it has got N more blocks; 0: not
  int busy_status_reads = 2;    // CMD13s that see the programming state after a write
  bool answer_cmd8_wrongly = false;
  // An error the card finds while programming the next write (e.g. CC_ERROR): reported in
  // the first CMD13 sent in `prg` (or, `program_error_late`, in the one that shows the card
  // back in `tran`), and cleared by that read (4.10.1, clear condition C).
  std::uint32_t program_error = 0;
  bool program_error_late = false;
  bool cmd55_without_app_cmd = false; // CMD55 answered without APP_CMD (and not taken)
  std::uint16_t r6_status = 0;        // ORed into CMD3's status bits (15:0 of R6)
  bool switch_refused = false;        // CMD6 mode 1 selects no function (4.3.10.3)
  int bad_switch_status = 0;          // the CRC of the Nth switch status from now is bad
  int bad_after = -1; // at high speed every data block after this many has a bad CRC; -1: none
  // --- the bus, set by the controller ------------------------------------------------------
  std::uint32_t bus_hz = 0;    // 0: not known, and not checked
  bool bus_high_speed = false; // the controller's timing
  // --- counters -------------------------------------------------------------------------
  unsigned commands = 0, blocks_read = 0, blocks_written = 0, stops = 0, status_reads = 0;
  std::vector<std::uint8_t> log; // command indexes in order (application ones + 100)

  std::span<std::byte> block(std::uint64_t lba) {
    return std::span(data_).subspan(static_cast<std::size_t>(lba * 512), 512);
  }
  card_state state() const noexcept { return state_; }
  // The card taken out and put back (or another put in): powered up again, idle, no
  // relative address; its registers and the address it will publish are `o_`'s.
  void power_cycle();
  std::uint32_t bus_width() const noexcept { return width_; }
  bool app_pending() const noexcept { return app_; }
  bool high_speed() const noexcept { return high_speed_; }
  // The size of the block a data command moves.
  static constexpr std::uint32_t block_size(std::uint8_t index) noexcept {
    return index == cmd::switch_func ? 64 : 512;
  }

  // A command and its response (4.7.4).
  reply command(const command& c);

  // The next data block of a read (512 bytes, or a switch status, 64): false if the card is
  // not sending; `crc` is set when it arrives corrupted.
  bool read_block(std::span<std::byte> out, bool& crc);
  // The next data block of a write; false if the card is not receiving; `crc`: the card
  // saw a CRC error (it discards the block and reports it in the CRC status).
  bool write_block(std::span<const std::byte> in, bool& crc);

private:
  std::uint16_t state_bits() const noexcept {
    return static_cast<std::uint16_t>(static_cast<unsigned>(state_) << 9);
  }
  reply& finish(reply& r) {
    if (response_crc_errors > 0) {
      --response_crc_errors;
      r.crc_error = true;
    }
    return r;
  }
  // R1: the status as of before the command took effect for state changes the spec
  // reports that way (`shown`), with the pending error bits, cleared on read.
  reply& r1(reply& r, std::uint32_t extra, std::optional<card_state> shown = std::nullopt);
  // An illegal command is not answered; ILLEGAL_COMMAND shows in the next status.
  reply& illegal(reply& r) {
    pending_ |= status::illegal_command;
    violations.push_back("a command the card's state does not accept");
    return r;
  }
  reply& status_error(reply& r, std::uint32_t bits) {
    pending_ |= bits;
    return r1(r, 0);
  }
  // Addressed commands for another RCA are ignored (no response).
  reply& addressed_elsewhere(reply& r, const sd::command&) { return r; }
  // Idle, as CMD0 and power leave the card.
  void reset();
  reply& block_command(reply& r, const sd::command& c);
  reply& switch_function(reply& r, std::uint32_t argument);
  void check_bus();
  bool spoils_block() noexcept;

  void build_registers();
  static void put(std::array<std::uint32_t, 4>& r, unsigned hi, unsigned lo, std::uint32_t v) {
    for (unsigned b = lo; b <= hi; ++b) {
      const std::uint32_t bit = (v >> (b - lo)) & 1u;
      r[b / 32] = (r[b / 32] & ~(1u << (b % 32))) | (bit << (b % 32));
    }
  }

  std::vector<std::byte> data_;
  std::array<std::uint32_t, 4> cid_{}, csd_{};
  card_state state_ = card_state::idle;
  std::uint32_t ocr_ = 0, pending_ = 0, width_ = 1;
  std::uint16_t rca_ = 0;
  bool app_ = false, cmd8_ = false, multi_ = false, blocklen_set_ = false;
  std::uint64_t at_ = 0;
  int busy_left_ = 0;
  // The bus speed, and a CMD6 whose status has not been read: what it changes it to.
  bool high_speed_ = false, switching_ = false, next_speed_ = false;
  std::array<std::byte, 64> switch_status_{};
};

// A host controller over one sim_card: one command per poll, then one data block per poll.
class sim_host {
public:
  explicit sim_host(sim_card& c) : card_(&c) {}
  sim_host(const sim_host&) = delete;
  sim_host& operator=(const sim_host&) = delete;
  ~sim_host() { shutdown(); }

  bool hang = false;        // requests are taken and never completed
  int lose_read_blocks = 0; // the next N blocks read are not put in the lease
  bool present = true;
  bool locked = false; // the card's lock switch
  std::uint32_t clock_hz = 0, max_clock = 50'000'000;
  std::uint8_t width = 1;
  unsigned clock_sets = 0;
  std::uint64_t started = 0;
  bool can_high_speed = true, high_speed = false;

  bool card_present() const noexcept { return present; }
  // A test that puts another card in adds one to `inserted`; without one this slot has no wire.
  std::optional<std::uint32_t> inserted = 1;
  std::optional<std::uint32_t> card_sign() const noexcept {
    return present || !inserted ? inserted : 0;
  }
  bool write_protected() const noexcept { return locked; }
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept {
    ++clock_sets;
    clock_hz = std::min(hz, max_clock);
    card_->bus_hz = clock_hz;
    card_->bus_high_speed = high_speed;
    return clock_hz;
  }
  bool has_high_speed() const noexcept { return can_high_speed; }
  io::result<void> set_high_speed(bool on) noexcept {
    high_speed = on;
    clock_hz = 0; // stopped: a command before the next set_clock() is a violation
    return {};
  }
  io::result<void> set_bus_width(std::uint8_t w) noexcept {
    if (w != 1 && w != 4)
      return std::unexpected(io::error::invalid_argument);
    width = w;
    return {};
  }
  void submit(request& r) noexcept { q_.push_back(r); }

  bool poll() noexcept;

  void shutdown() noexcept;

private:
  void finish(io::result<void> s) noexcept {
    request* r = std::exchange(cur_, nullptr);
    r->status = s;
    r->on_complete(*r);
  }
  sim_card* card_;
  intrusive_list<request> q_;
  request* cur_ = nullptr;
  int phase_ = 0;
  std::uint32_t moved_ = 0;
};

} // namespace vtr::sd::testing

#include <vtr/sd/testing/detail/sim_card_impl.hpp> // IWYU pragma: export
