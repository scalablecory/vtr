// An SD memory card as an io::block_device (decision 0080): the card's initialization and
// identification (SD Physical Layer Simplified Specification 9.10, 4.2), the move to the
// data transfer mode (4.3), and single- and multi-block reads and writes, over any
// sd::host_controller (sd.hpp).
//
// init(): CMD0; CMD8 (a card that does not answer is a version 1 card, one that answers
// with another pattern is refused); ACMD41 with HCS until the card reports power-up done
// (polled every 10 ms for up to 1 s, 4.2.3); CMD2, CMD3 (a relative address of 0 is asked
// again), CMD9, CMD7; ACMD6 for a 4-bit bus; CMD16 (512) on a standard-capacity card;
// then the clock the CSD allows, at most 25 MHz (default speed). Identification runs at
// 400 kHz. SDHC and SDXC cards are block addressed, SDSC cards byte addressed.
//
// Blocks are 512 bytes; a request moves up to `max_transfer_blocks` (128). Reads are CMD17
// or CMD18 followed by CMD12; writes CMD24 or CMD25 followed by CMD12, then CMD13 until the
// card is back in the transfer state with READY_FOR_DATA (every 1 ms, at most
// `write_limit`, 500 ms: 4.6.2.2 for SDXC). The error bits of every one of those CMD13
// responses count, the ones the card sends while still programming too: the errors found
// during programming are cleared when read (4.10.1, clear condition C), so the first
// status after the card notices them may be its only report. A write succeeds only if no
// response after it carried one. The card has no volatile cache (the cache of 4.17 is
// never enabled), so a completed write is durable and a flush only checks the card is
// there and idle.
//
// Errors (the request's, sd.hpp; and): io_failure for a response whose status has an error
// bit, or a register that does not parse; timed_out for a card that stays busy; closed
// before init() succeeded; no_buffer_space while another request runs (the queue depth is
// one; the running request is not disturbed, an init() refused so included); unsupported
// for a card that answers and cannot run at 3.3 V; not_connected from init() when nothing
// answers: the slot is empty, or holds an MMC card, which is silent too. After a data command
// that failed or was canceled, CMD12 and CMD13 bring the card back to the transfer state
// (best effort; counted).
//
// read_blocks, write_blocks and flush throw (decision 0096; the README's Errors has each
// case), after the card is back in the transfer state and the lease released:
// io_failure for a failure of the card or the controller, the code kept (io_failure,
// timed_out, not_connected; not_found, which means another card or none, not a missing
// file); state_conflict (closed) before init() succeeded; invalid_argument for a request the
// checks refuse. Values: the bytes moved, canceled, and no_buffer_space while another
// request runs. init() returns its code.
//
// CMD55's response: only APP_CMD is required (the card took the next command as an
// application command); ILLEGAL_COMMAND and COM_CRC_ERROR there report the command before
// it (clear condition B: a version 1 card's unanswered CMD8 shows up this way), every
// other error bit fails the command.
//
// A lost card: a request that finds no card (not_connected) or a card that does not
// answer (a command timeout; how a removal looks where the slot has no card detect) marks
// the card lost. The next request first asks for the card's status; a card that does not
// answer in the transfer state (removed and inserted again, reset, or another card) is
// identified again. The same card, by its whole CID (5.2), goes on (counted in
// `reidentified`), and the request runs. A failure after the CID was read fails the
// request, and the next one tries again.
//
// An exchanged card: another CID, one that cannot be read, or no card where it is looked
// for, ends the use of the card. That request and every later one, reads, writes and
// flushes, fails with io_failure (not_found) and sends nothing (exchanged() is true), until
// init() opens whatever card is there. So a file system never writes one card's sectors to
// another. The first request after a card was pulled fails with its own error
// (not_connected, or timed_out), and only the next one looks: a card put back between the
// two goes on. A card put in has been reset, so it answers no data command, and the
// exchange is found with or without a card detect. What is not found: the same card
// changed elsewhere meanwhile, and two cards of one CID (its makers must not do that).
//
// An empty slot whose controller reports no error: it gives a response of 0, and may give
// blocks of 0 with the right CRC. So a data command, CMD6 and flush()'s CMD13 succeed only
// if the response shows the card in `tran`, the state they need; any other marks the card
// lost and fails the request with io_failure.
//
// The last block: a card sends on until CMD12, so after a CMD18 that ended with its last
// block CMD12's answer may have OUT_OF_RANGE, which the host has to ignore (4.3.3).
//
// Every command runs under a time limit (`command_limit`, 1 s; the controllers have
// shorter hardware timeouts): the limit cancels the request, and the controller completes
// a canceled request at its next poll() (sd.hpp's contract; hal/sdhci also completes, with
// closed, a request submitted while it is shut down). The request then fails with
// timed_out. The limit relies on the controller being polled: one nobody polls completes
// nothing.
//
// Coroutine frames: each operation (init, read_blocks, write_blocks, flush) is a task, and
// each command it sends one more under it. The search for a lost card has a frame of its own,
// larger than a request's and taken only then. A frame that is refused throws out_of_space from
// any operation, init() too; one refused within a transfer leaves the card marked lost, so the
// next request identifies it again.
//
// The bodies of card's operations are in detail/card_impl.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sd {

inline constexpr time::duration command_limit = time::seconds(1);
inline constexpr time::duration power_up_limit = time::seconds(1);
inline constexpr time::duration power_up_poll = time::milliseconds(10);
inline constexpr time::duration write_limit = time::milliseconds(500);
inline constexpr time::duration busy_poll = time::milliseconds(1);
inline constexpr std::uint32_t identification_hz = 400'000;
inline constexpr std::uint32_t default_speed_hz = 25'000'000;
inline constexpr std::uint32_t block_bytes = 512;
inline constexpr std::uint32_t max_transfer_blocks = 128;
// R6's status bits 15, 14 and 13: COM_CRC_ERROR, ILLEGAL_COMMAND and ERROR (4.9.5).
inline constexpr std::uint32_t r6_errors = 0xe000;

struct card_info {
  bool version2 = false;      // answered CMD8
  bool high_capacity = false; // SDHC or SDXC (block addressed)
  std::uint16_t rca = 0;
  std::uint32_t ocr = 0;
  std::array<std::uint32_t, 4> cid{}, csd{};
  std::uint64_t blocks = 0;
  std::uint32_t clock_hz = 0;
  std::uint8_t bus_width = 1;
};

struct card_stats {
  std::uint64_t reads = 0, writes = 0, blocks_read = 0, blocks_written = 0;
  std::uint64_t command_timeouts = 0; // a command the card did not answer
  std::uint64_t transfer_errors = 0;  // CRC and other controller errors (io_failure)
  std::uint64_t status_errors = 0;    // a response with an error bit in its card status
  std::uint64_t removed = 0;          // requests that found no card
  std::uint64_t busy_timeouts = 0;    // writes the card stayed busy after
  std::uint64_t recoveries = 0;       // CMD12/CMD13 after a failed or canceled transfer
  std::uint64_t refused_busy = 0;     // requests while another ran
  std::uint64_t reidentified = 0;     // lost cards identified again by a request
  std::uint64_t exchanged = 0;        // lost cards in whose place another, or none, was found
};

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
class high_speed_card;

template <host_controller H, io::timer_service T>
class card {
public:
  card(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {
    static_assert(io::block_device<card>); // here, where the class is complete
  }
  card(const card&) = delete;
  card& operator=(const card&) = delete;
  // The controller has the address of the request that runs, which is in here.
  ~card() {
    if (busy_) [[unlikely]]
      vtr::panic("sd: a card was destroyed while a request ran (await the request first)");
  }

  [[nodiscard]] bool ready() const noexcept { return ready_ && !exchanged_; }
  // The card init() identified is no longer the one in the slot: only init() helps (above).
  [[nodiscard]] bool exchanged() const noexcept { return exchanged_; }
  // Of the card last identified; incomplete after an identification that failed.
  [[nodiscard]] const card_info& info() const noexcept { return info_; }
  [[nodiscard]] const card_stats& stats() const noexcept { return stats_; }

  io::block_geometry geometry() const noexcept;

  // Identifies the card, whichever it is, and puts it in the transfer state (above).
  task<io::result<void>> init(io::cancel_token stop);
  // The same, by the name that every device with a medium has (usb::stick, nvme::drive).
  task<io::result<void>> find_medium(io::cancel_token stop = {}) { return init(stop); }
  // Whether a card is in the slot, and whether it is another one (sd.hpp's detecting_host); the
  // card is asked nothing. For vtr::drive's changed().
  [[nodiscard]] std::optional<std::uint32_t> medium_sign() const noexcept
    requires detecting_host<H>
  {
    return h_->card_sign();
  }
  // How often a card was identified, by init() or by a request on a lost one: while it stays the
  // same the card was not away. For vtr::drive, in a slot without a card detect.
  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return finds_; }
  [[nodiscard]] T& timers() const noexcept { return *timers_; }

  using transfer = task_awaiter<io::completion<std::size_t>>;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    return transfer(read(lba, count, std::move(buffer), stop));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    return transfer(write(lba, std::move(data), stop, how));
  }
  // Nothing is cached: the card is asked for its status (it is there and idle).
  task_awaiter<io::outcome<void>> flush(io::cancel_token stop = {}) {
    return task_awaiter<io::outcome<void>>(check_idle(stop));
  }

private:
  template <host_controller H2, io::timer_service T2>
    requires high_speed_host<H2>
  friend class high_speed_card; // the same card at high speed (high_speed.hpp)

  // The bodies of the three above.
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                                         io::cancel_token stop);
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data, io::cancel_token stop,
                                          io::block_write);
  task<io::outcome<void>> check_idle(io::cancel_token stop);

  // Marks the card in use, or says why it cannot be used.
  io::result<void> enter() noexcept;
  // The end of what set `busy_`, however it ends: a coroutine frame that is refused throws, also
  // between the commands of a request.
  class in_use {
  public:
    explicit in_use(card& c) noexcept : card_(&c) {}
    in_use(const in_use&) = delete;
    in_use& operator=(const in_use&) = delete;
    ~in_use() {
      card_->req_.buffer.reset();
      card_->busy_ = false;
      card_->lost_ |= transfers_;
    }
    // From a data command until the card is back in the transfer state: a request that ends in
    // between leaves the card in a data state, and the next one identifies it again.
    void transfers(bool on) noexcept { transfers_ = on; }

  private:
    card* card_;
    bool transfers_ = false;
  };
  std::uint32_t address(std::uint64_t lba) const noexcept {
    return static_cast<std::uint32_t>(info_.high_capacity ? lba : lba * block_bytes);
  }
  io::result<void> check_r1(std::uint32_t r1) noexcept {
    if (r1 & status::errors) {
      ++stats_.status_errors;
      return std::unexpected(io::error::io_failure);
    }
    return {};
  }
  // The R1 of a command only the transfer state accepts (4.8: CMD6, 17, 18, 24 and 25), or
  // the status of a card that has to be idle. A response is a card's own only if it shows
  // that state, the one the command found it in (4.10.1).
  io::result<void> check_tran(std::uint32_t r1) noexcept {
    if (auto e = check_r1(r1); !e)
      return e;
    if (state_of(r1) == card_state::tran)
      return {};
    ++stats_.status_errors;
    lost_ = true;
    return std::unexpected(io::error::io_failure);
  }

  // One request under command_limit; its errors counted.
  task<io::result<void>> run(request& q, io::cancel_token stop);

  // Before a request on a card marked lost: is it still the card identified, in the
  // transfer state? If not, identify the card in the slot again. Its frame, larger than all of a
  // request's, is taken only then: the callers make the task in a variable, and `noinline` keeps
  // Clang from putting its frame in theirs all the same (a call that is inlined it may).
  [[gnu::noinline]] task<io::result<void>> find_card(io::cancel_token stop);

  // A command with no data; its first response word.
  task<io::result<std::uint32_t>> command(std::uint8_t index, std::uint32_t arg, response_type rt,
                                          io::cancel_token stop);
  task<io::result<std::uint32_t>> app_command(std::uint8_t index, std::uint32_t arg,
                                              response_type rt, io::cancel_token stop);
  // CMD13 to a card that has to be idle (check_tran).
  task<io::result<std::uint32_t>> send_status(io::cancel_token stop);

  // After a data command: CMD12 when the card may still be in a data state (a multi-block
  // command, or a failure), then for writes (or a failure) CMD13 until the card is back in
  // the transfer state. `r` is the data command's result; a failure in the cleanup after a
  // success is the result. A removed card is not chased. `expected`: error bits that CMD12's
  // answer may have after a success.
  task<io::result<void>> finish_transfer(io::result<void> r, bool multi, bool write,
                                         std::uint32_t expected, io::cancel_token stop);

  // Unsupported for a slot that answers neither CMD8 nor ACMD41 (an MMC card does that).
  // Once init() has handed a card out (`ready_`), a card found that is not that one, or
  // none, sets `exchanged_`: not_found.
  task<io::result<void>> identify(io::cancel_token stop);
  // Its first part: from CMD0 to the card's CID in `info_`, with the card in `ident`.
  task<io::result<void>> read_cid(io::cancel_token stop);
  // The end of an init(): the card it identified, if it did, is handed out.
  void hand_out(bool identified) noexcept {
    busy_ = lost_ = exchanged_ = false;
    ready_ = identified;
    cid_ = info_.cid;
    ++finds_;
  }
  // A request has identified the lost card again.
  void found_again() noexcept {
    ++stats_.reidentified;
    ++finds_;
  }

  H* h_;
  T* timers_;
  request req_{};
  card_info info_{};
  card_stats stats_{};
  std::array<std::uint32_t, 4> cid_{}; // the card init() handed out, while ready_
  std::uint32_t finds_ = 0;            // medium_finds()
  bool ready_ = false, busy_ = false;
  bool lost_ = false;      // a request found no card or no answer: check it before the next
  bool exchanged_ = false; // it was looked for and not found; until init()
};

} // namespace vtr::sd

#include <vtr/sd/detail/card_impl.hpp> // IWYU pragma: export
