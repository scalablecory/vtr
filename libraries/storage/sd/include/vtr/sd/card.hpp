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
// for a card that cannot run at 3.3 V or answers like an MMC card. After a data command
// that failed or was canceled, CMD12 and CMD13 bring the card back to the transfer state
// (best effort; counted).
//
// read_blocks, write_blocks and flush are converted (decision 0096; concepts.hpp's
// block_device): they throw io_failure for every failure of the card or the controller,
// the code kept (io_failure, timed_out, not_connected), state_conflict (closed) before
// init() succeeded, and invalid_argument (invalid_argument) for a request the checks
// refuse. The lease is back in its pool when the failure is thrown. Values: the bytes
// moved, canceled, and no_buffer_space while another request runs. init() keeps its
// io::result until 13j's E9; vtr/sd/legacy.hpp has the old form of the operations.
//
// CMD55's response: only APP_CMD is required (the card took the next command as an
// application command); ILLEGAL_COMMAND and COM_CRC_ERROR there report the command before
// it (clear condition B: a version 1 card's unanswered CMD8 shows up this way), every
// other error bit fails the command.
//
// A lost card: a request that finds no card (not_connected) or a card that does not
// answer (a command timeout; how a removal looks where the slot has no card detect) marks
// the card lost. The next request first asks for the card's status; a card that does not
// answer in the transfer state (removed and inserted again, or another card) is
// identified again (counted in `reidentified`; its geometry may differ), and the request
// then runs. A card that cannot be identified fails that request; the next one tries
// again.
//
// Every command runs under a time limit (`command_limit`, 1 s; the controllers have
// shorter hardware timeouts): the limit cancels the request, and the controller completes
// a canceled request at its next poll() (sd.hpp's contract; hal/sdhci also completes, with
// closed, a request submitted while it is shut down). The request then fails with
// timed_out. The limit relies on the controller being polled: one nobody polls completes
// nothing.
//
// Coroutine frames: each operation (init, read_blocks, write_blocks, flush) is a task, and
// each command it sends one more under it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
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
};

template <host_controller H, io::timer_service T>
class card {
public:
  card(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {}
  card(const card&) = delete;
  card& operator=(const card&) = delete;

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const card_info& info() const noexcept { return info_; }
  [[nodiscard]] const card_stats& stats() const noexcept { return stats_; }

  io::block_geometry geometry() const noexcept {
    io::block_geometry g;
    g.block_size = block_bytes;
    g.block_count = info_.blocks;
    g.max_transfer_blocks = max_transfer_blocks;
    g.buffer_alignment = 4; // controllers move 32-bit words
    g.queue_depth = 1;
    g.volatile_cache = false;
    g.native_fua = true;
    return g;
  }

  // Identifies the card and puts it in the transfer state (above).
  task<io::result<void>> init(io::cancel_token stop) {
    if (busy_) { // refused: nothing changes, the running request goes on
      ++stats_.refused_busy;
      co_return std::unexpected(io::error::no_buffer_space);
    }
    ready_ = false;
    busy_ = true;
    auto r = co_await identify(stop);
    busy_ = false;
    ready_ = r.has_value();
    lost_ = false;
    co_return r;
  }

  task<io::completion<std::size_t>> read_blocks(std::uint64_t lba, std::uint32_t count,
                                                vtr::lease l, io::cancel_token t = {}) {
    if (t.requested())
      co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(l)};
    if (!ready_) // before the geometry check: no card, no geometry
      co_return failed(io::error::closed, std::move(l));
    if (auto e = enter(); !e)
      co_return failed(e.error(), std::move(l));
    if (auto e = co_await find_card(t); !e) {
      busy_ = false;
      co_return failed(e.error(), std::move(l));
    }
    const auto bytes = io::check_block_read(geometry(), lba, count, l); // a new card's
    if (!bytes) {
      busy_ = false;
      co_return failed(bytes.error(), std::move(l));
    }
    ++stats_.reads;
    request& q = req_;
    q.cmd = {count == 1 ? cmd::read_single_block : cmd::read_multiple_block, address(lba),
             response_type::r1};
    q.data = data_direction::read;
    q.blocks = count;
    const std::uint32_t before = l.size();
    q.buffer = std::move(l);
    io::result<void> r = co_await run(q, t);
    if (r)
      r = check_r1(q.response[0]);
    l = std::move(q.buffer);
    if (r && l.size() - before != *bytes) { // a controller that lost data and said nothing
      ++stats_.transfer_errors;
      r = std::unexpected(io::error::io_failure);
    }
    if (count > 1 || !r)
      r = co_await finish_transfer(r, count > 1, false, t);
    busy_ = false;
    if (!r) {
      if (l.size() > before) // a canceled read's lease comes back as it went in
        l.trim_back(l.size() - before);
      co_return failed(r.error(), std::move(l));
    }
    stats_.blocks_read += count;
    co_return io::completion<std::size_t>{*bytes, std::move(l)};
  }

  task<io::completion<std::size_t>> write_blocks(std::uint64_t lba, vtr::lease l,
                                                 io::cancel_token t = {},
                                                 io::block_write = io::block_write::none) {
    if (t.requested())
      co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(l)};
    if (!ready_)
      co_return failed(io::error::closed, std::move(l));
    if (auto e = enter(); !e)
      co_return failed(e.error(), std::move(l));
    if (auto e = co_await find_card(t); !e) {
      busy_ = false;
      co_return failed(e.error(), std::move(l));
    }
    const auto count = io::check_block_write(geometry(), lba, l);
    if (!count) {
      busy_ = false;
      co_return failed(count.error(), std::move(l));
    }
    ++stats_.writes;
    request& q = req_;
    q.cmd = {*count == 1 ? cmd::write_block : cmd::write_multiple_block, address(lba),
             response_type::r1};
    q.data = data_direction::write;
    q.blocks = *count;
    q.buffer = std::move(l);
    io::result<void> r = co_await run(q, t);
    if (r)
      r = check_r1(q.response[0]);
    l = std::move(q.buffer);
    // A write is done when the card has programmed it: CMD12 after a multi-block write,
    // then wait for the transfer state (also after a failure, so the next request finds
    // the card idle).
    r = co_await finish_transfer(r, *count > 1, true, t);
    busy_ = false;
    if (!r)
      co_return failed(r.error(), std::move(l));
    stats_.blocks_written += *count;
    co_return io::completion<std::size_t>{std::size_t{*count} * block_bytes, std::move(l)};
  }

  // Nothing is cached: the card is asked for its status (it is there and idle).
  task<io::result<void>> flush(io::cancel_token t = {}) {
    if (t.requested())
      co_return std::unexpected(io::error::canceled);
    if (auto e = enter(); !e)
      co_return failed(e.error());
    if (auto e = co_await find_card(t); !e) {
      busy_ = false;
      co_return failed(e.error());
    }
    auto r = co_await send_status(t);
    busy_ = false;
    if (!r)
      co_return failed(r.error());
    co_return io::result<void>{};
  }

private:
  // A request's failure: a value if the block concept keeps it (canceled, no_buffer_space
  // while another request runs), else thrown through io::raise_block_failure with the
  // lease released first (closed: state_conflict; a code from the card or the controller:
  // io_failure; a refused request: invalid_argument).
  static io::completion<std::size_t> failed(io::error code, vtr::lease l) {
    return io::raise_failures(io::completion<std::size_t>{std::unexpected(code), std::move(l)},
                              &io::is_outcome, &io::raise_block_failure);
  }
  static io::result<void> failed(io::error code) {
    return io::raise_failures(io::result<void>{std::unexpected(code)}, &io::is_outcome,
                              &io::raise_block_failure);
  }
  io::result<void> enter() noexcept {
    if (!ready_)
      return std::unexpected(io::error::closed);
    if (busy_) {
      ++stats_.refused_busy;
      return std::unexpected(io::error::no_buffer_space);
    }
    busy_ = true;
    return {};
  }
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

  // One request under command_limit; its errors counted.
  task<io::result<void>> run(request& q, io::cancel_token stop) {
    io::linked_cancel_source src(stop);
    typename T::deadline dl(*timers_, src.source(), timers_->now() + command_limit);
    q.token = src.token();
    q.response = {};
    q.status = {};
    co_await submit(*h_, q);
    q.token = {};
    if (q.status)
      co_return io::result<void>{};
    const io::error e = q.status.error();
    if (e == io::error::canceled && !stop.requested()) {
      ++stats_.command_timeouts; // the limit, not the caller
      lost_ = true;
      co_return std::unexpected(io::error::timed_out);
    }
    if (e == io::error::timed_out) {
      ++stats_.command_timeouts;
      lost_ = true;
    } else if (e == io::error::io_failure) {
      ++stats_.transfer_errors;
    } else if (e == io::error::not_connected) {
      ++stats_.removed;
      lost_ = true;
    }
    co_return std::unexpected(e);
  }

  // Before a request on a card marked lost: is it still the card identified, in the
  // transfer state? If not, identify the card in the slot again.
  task<io::result<void>> find_card(io::cancel_token stop) {
    if (!lost_)
      co_return io::result<void>{};
    if (!h_->card_present()) {
      ++stats_.removed;
      co_return std::unexpected(io::error::not_connected);
    }
    auto s =
        co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1, stop);
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    if (s && state_of(*s) == card_state::tran) {
      lost_ = false;
      co_return io::result<void>{};
    }
    auto r = co_await identify(stop);
    if (!r)
      co_return r;
    lost_ = false;
    ++stats_.reidentified;
    co_return r;
  }

  // A command with no data; its first response word.
  task<io::result<std::uint32_t>> command(std::uint8_t index, std::uint32_t arg, response_type rt,
                                          io::cancel_token stop) {
    request& q = req_;
    q.cmd = {index, arg, rt};
    q.data = data_direction::none;
    q.blocks = 0;
    if (auto r = co_await run(q, stop); !r)
      co_return std::unexpected(r.error());
    co_return q.response[0];
  }
  task<io::result<std::uint32_t>> app_command(std::uint8_t index, std::uint32_t arg,
                                              response_type rt, io::cancel_token stop) {
    auto a =
        co_await command(cmd::app_cmd, std::uint32_t{info_.rca} << 16, response_type::r1, stop);
    if (!a)
      co_return a;
    // ILLEGAL_COMMAND and COM_CRC_ERROR here are the previous command's (clear condition B).
    constexpr std::uint32_t previous = status::illegal_command | status::com_crc_error;
    if (!(*a & status::app_cmd) || (*a & status::errors & ~previous)) {
      ++stats_.status_errors;
      co_return std::unexpected(io::error::io_failure);
    }
    co_return co_await command(index, arg, rt, stop);
  }
  task<io::result<std::uint32_t>> send_status(io::cancel_token stop) {
    auto s =
        co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1, stop);
    if (s && (*s & status::errors)) {
      ++stats_.status_errors;
      co_return std::unexpected(io::error::io_failure);
    }
    co_return s;
  }

  // After a data command: CMD12 when the card may still be in a data state (a multi-block
  // command, or a failure), then for writes (or a failure) CMD13 until the card is back in
  // the transfer state. `r` is the data command's result; a failure in the cleanup after a
  // success is the result. A removed card is not chased.
  task<io::result<void>> finish_transfer(io::result<void> r, bool multi, bool write,
                                         io::cancel_token stop) {
    if (!r && (r.error() == io::error::not_connected || r.error() == io::error::closed))
      co_return r;
    if (!r)
      ++stats_.recoveries;
    // The cleanup runs even if the caller canceled: the card must not be left mid-transfer.
    const io::cancel_token none{};
    (void)stop;
    if (r && multi) {
      auto s = co_await command(cmd::stop_transmission, 0, response_type::r1b, none);
      if (!s)
        r = std::unexpected(s.error());
      else if (*s & status::errors) { // e.g. OUT_OF_RANGE found during the transfer
        ++stats_.status_errors;
        r = std::unexpected(io::error::io_failure);
      }
    } else if (!r) {
      // Where did the failure leave the card? CMD12 only if it is still in a data state (a
      // card back in the transfer state takes CMD12 as an illegal command).
      auto s = co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1,
                                none);
      if (s && (state_of(*s) == card_state::data || state_of(*s) == card_state::rcv))
        (void)co_await command(cmd::stop_transmission, 0, response_type::r1b, none);
    }
    if (!write && r)
      co_return r;
    const time::instant end = timers_->now() + write_limit;
    // Errors found while programming are reported once, in whichever status read comes
    // first, `prg` or not (clear condition C): every response counts.
    std::uint32_t seen = 0;
    for (;;) {
      auto s = co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1,
                                none);
      if (s)
        seen |= *s & status::errors;
      if (s && state_of(*s) == card_state::tran && (*s & status::ready_for_data)) {
        if (r && seen != 0) {
          ++stats_.status_errors;
          r = std::unexpected(io::error::io_failure);
        }
        co_return r;
      }
      if (!s && s.error() == io::error::not_connected)
        co_return r ? io::result<void>(std::unexpected(s.error())) : r;
      if (timers_->now() >= end) {
        if (r) {
          ++stats_.busy_timeouts;
          r = std::unexpected(io::error::timed_out);
        }
        co_return r;
      }
      co_await io::pause_until(*timers_, timers_->now() + busy_poll, none);
    }
  }

  task<io::result<void>> identify(io::cancel_token stop) {
    info_ = {};
    if (!h_->card_present()) {
      ++stats_.removed;
      co_return std::unexpected(io::error::not_connected);
    }
    if (auto r = h_->set_bus_width(1); !r)
      co_return r;
    if (auto r = h_->set_clock(identification_hz); !r)
      co_return std::unexpected(r.error());
    if (auto r = co_await command(cmd::go_idle_state, 0, response_type::none, stop); !r)
      co_return std::unexpected(r.error());
    // CMD8: a version 2 card echoes the voltage and the pattern (4.3.13).
    auto c8 = co_await command(cmd::send_if_cond, if_cond_argument, response_type::r7, stop);
    if (c8) {
      if ((*c8 & 0xfff) != if_cond_argument) {
        ++stats_.status_errors;
        co_return std::unexpected(io::error::unsupported);
      }
      info_.version2 = true;
    } else if (c8.error() != io::error::timed_out) {
      co_return std::unexpected(c8.error());
    }
    // ACMD41 until busy is set (power-up done).
    const std::uint32_t arg = ocr::voltage_window | (info_.version2 ? ocr::ccs : 0);
    const time::instant end = timers_->now() + power_up_limit;
    for (;;) {
      auto o = co_await app_command(cmd::sd_send_op_cond, arg, response_type::r3, stop);
      if (!o) {
        // No answer to ACMD41 on a version 1 card: an MMC card, not this driver's.
        if (o.error() == io::error::timed_out && !info_.version2)
          co_return std::unexpected(io::error::unsupported);
        co_return std::unexpected(o.error());
      }
      if (!(*o & ocr::voltage_32_34))
        co_return std::unexpected(io::error::unsupported);
      if (*o & ocr::busy) {
        info_.ocr = *o;
        break;
      }
      if (timers_->now() >= end) {
        ++stats_.command_timeouts;
        co_return std::unexpected(io::error::timed_out);
      }
      co_await io::pause_until(*timers_, timers_->now() + power_up_poll, stop);
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
    }
    info_.high_capacity = info_.version2 && (info_.ocr & ocr::ccs);
    if (auto r = co_await command(cmd::all_send_cid, 0, response_type::r2, stop); !r)
      co_return std::unexpected(r.error());
    info_.cid = req_.response;
    // CMD3: the card publishes its relative address; 0 is not one (4.2.2), so ask again.
    for (int i = 0; i < 3 && info_.rca == 0; ++i) {
      auto r = co_await command(cmd::send_relative_addr, 0, response_type::r6, stop);
      if (!r)
        co_return std::unexpected(r.error());
      // R6 (4.9.5): the address, then status bits 23, 22, 19 and 12:0 in bits 15:0.
      if (*r & r6_errors) {
        ++stats_.status_errors;
        co_return std::unexpected(io::error::io_failure);
      }
      info_.rca = static_cast<std::uint16_t>(*r >> 16);
    }
    if (info_.rca == 0) {
      ++stats_.status_errors;
      co_return std::unexpected(io::error::io_failure);
    }
    if (auto r = co_await command(cmd::send_csd, std::uint32_t{info_.rca} << 16, response_type::r2,
                                  stop);
        !r)
      co_return std::unexpected(r.error());
    info_.csd = req_.response;
    const auto csd = parse_csd(info_.csd);
    if (!csd || csd->capacity < block_bytes || (csd->structure == 1) != info_.high_capacity) {
      ++stats_.status_errors;
      co_return std::unexpected(io::error::io_failure);
    }
    info_.blocks = csd->capacity / block_bytes;
    auto sel = co_await command(cmd::select_card, std::uint32_t{info_.rca} << 16,
                                response_type::r1b, stop);
    if (!sel)
      co_return std::unexpected(sel.error());
    if (auto r = check_r1(*sel); !r)
      co_return r;
    // Every SD memory card has a 4-bit bus (3.4).
    auto w = co_await app_command(cmd::set_bus_width, 2, response_type::r1, stop);
    if (!w)
      co_return std::unexpected(w.error());
    if (auto r = check_r1(*w); !r)
      co_return r;
    if (auto r = h_->set_bus_width(4); !r)
      co_return r;
    info_.bus_width = 4;
    if (!info_.high_capacity) {
      auto b = co_await command(cmd::set_blocklen, block_bytes, response_type::r1, stop);
      if (!b)
        co_return std::unexpected(b.error());
      if (auto r = check_r1(*b); !r)
        co_return r;
    }
    const std::uint32_t hz =
        csd->max_speed_hz < default_speed_hz ? csd->max_speed_hz : default_speed_hz;
    auto clk = h_->set_clock(hz);
    if (!clk)
      co_return std::unexpected(clk.error());
    info_.clock_hz = *clk;
    co_return io::result<void>{};
  }

  H* h_;
  T* timers_;
  request req_{};
  card_info info_{};
  card_stats stats_{};
  bool ready_ = false, busy_ = false;
  bool lost_ = false; // a request found no card or no answer: check it before the next
};

} // namespace vtr::sd
