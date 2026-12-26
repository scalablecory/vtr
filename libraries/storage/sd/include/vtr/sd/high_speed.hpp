// An SD memory card at high speed (decision 0080): sd::card (card.hpp) with the bus timing
// of the card and the controller raised to 50 MHz by SWITCH_FUNC, CMD6 (SD Physical Layer
// Simplified Specification 6.00, 4.3.10). A composition that uses sd::card has none of it.
//
// init() identifies the card as sd::card does. Where the controller can do high speed and
// the card has the switch command class (CSD CCC bit 10), it then asks the card whether it
// has the function (CMD6 mode 0), switches it (mode 1), waits for the card to have changed,
// changes the controller, and reads the function's status once more at the new speed. A card
// that has no high speed, or that refuses the switch, stays at default speed. A CMD6 that
// fails (a CRC error, no answer) leaves the card's function unknown: the card is identified
// again, which resets it (CMD0; the specification asks for a power cycle, which no
// controller here can do), and stays at default speed.
//
// A card or a slot that does not carry high speed: after `errors_before_fall_back` requests
// in a row that ended with a transfer error or a missing answer, the next request identifies
// the card again and leaves it at default speed (counted in `fallen_back`). A card whose
// high speed failed, here or at init(), is known by its CID: init() on another card, or
// after another card, tries again.
//
// A lost card (card.hpp) is asked for its status and else identified again as there, and its
// speed raised again; an exchanged card ends the use of it as there, also when it is found by
// the identification after a failed switch or for the fall-back. A request whose cancellation
// interrupts that leaves it to the next.
//
// Errors, values and the throwing operations are sd::card's. Coroutine frames: one per
// operation over sd::card's, and while a card is identified three more at most, the first of
// which is no part of a request's (card.hpp has why, and what a refused frame does).
//
// The bodies are in detail/high_speed_impl.hpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sd {

inline constexpr std::uint32_t high_speed_hz = 50'000'000;
// SWITCH_FUNC's status, and its arguments for function 1 (high speed) of group 1 with every
// other group left as it is (4.3.10.2, table 4-11).
inline constexpr std::uint32_t switch_status_bytes = 64;
inline constexpr std::uint32_t check_high_speed = 0x00ff'fff1;
inline constexpr std::uint32_t switch_high_speed = 0x80ff'fff1;
// The card changes within 8 clocks of the status (4.3.10.3): 20 us at the 400 kHz of the
// slowest bus.
inline constexpr time::duration switch_time = time::microseconds(100);
inline constexpr unsigned errors_before_fall_back = 3;

// What a switch status says about group 1, the bus speed (table 4-13).
struct switch_status {
  std::uint16_t supported = 0; // a bit per function
  std::uint8_t selected = 0;   // the function the command selects; 15: refused
  constexpr bool high_speed() const noexcept { return (supported & 2) != 0 && selected == 1; }
};
constexpr switch_status
parse_switch_status(std::span<const std::byte, switch_status_bytes> status) noexcept {
  return {.supported = static_cast<std::uint16_t>(std::to_integer<unsigned>(status[12]) << 8 |
                                                  std::to_integer<unsigned>(status[13])),
          .selected = static_cast<std::uint8_t>(status[16] & std::byte{0xf})};
}

// Whether a card has SWITCH_FUNC: class 10 of the CSD's card command classes (5.3.2).
constexpr bool has_switch_command(const std::array<std::uint32_t, 4>& csd) noexcept {
  return register_bits(csd, 94, 94) != 0;
}

// How often high_speed_card changed the speed, or could not.
struct high_speed_stats {
  std::uint64_t raised = 0;      // cards brought to high speed
  std::uint64_t refused = 0;     // cards that do not have it, or did not switch
  std::uint64_t failed = 0;      // switches that failed: the card identified again
  std::uint64_t fallen_back = 0; // cards taken back to default speed for their errors
};

// See the header comment. `H` and `T` must outlive it.
template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
class high_speed_card {
public:
  high_speed_card(H& host, T& timers) noexcept : card_(host, timers) {
    static_assert(io::block_device<high_speed_card>); // here, where the class is complete
  }

  [[nodiscard]] bool ready() const noexcept { return card_.ready(); }
  [[nodiscard]] bool exchanged() const noexcept { return card_.exchanged(); }
  [[nodiscard]] const card_info& info() const noexcept { return card_.info(); }
  [[nodiscard]] const card_stats& stats() const noexcept { return card_.stats(); }
  [[nodiscard]] const high_speed_stats& speed_stats() const noexcept { return stats_; }
  // The card and the controller are at high speed (info().clock_hz is the clock).
  [[nodiscard]] bool high_speed() const noexcept { return high_; }

  io::block_geometry geometry() const noexcept { return card_.geometry(); }

  // sd::card's operations; init() also raises the speed.
  task<io::result<void>> init(io::cancel_token stop);
  // init() by the name that every device has whose medium can be changed (vtr::drive calls it).
  task<io::result<void>> find_medium(io::cancel_token stop = {}) { return init(stop); }
  // As sd::card's.
  [[nodiscard]] std::optional<std::uint32_t> medium_sign() const noexcept
    requires detecting_host<H>
  {
    return card_.medium_sign();
  }
  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return card_.medium_finds(); }
  [[nodiscard]] T& timers() const noexcept { return card_.timers(); }
  using transfer = task_awaiter<io::completion<std::size_t>>;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    return transfer(read(lba, count, std::move(buffer), stop));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    return transfer(write(lba, std::move(data), stop, how));
  }
  task_awaiter<io::outcome<void>> flush(io::cancel_token stop = {}) {
    return task_awaiter<io::outcome<void>>(check_idle(stop));
  }

private:
  // The bodies of the three above.
  task<io::completion<std::size_t>> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                                         io::cancel_token stop);
  task<io::completion<std::size_t>> write(std::uint64_t lba, vtr::lease data, io::cancel_token stop,
                                          io::block_write how);
  task<io::outcome<void>> check_idle(io::cancel_token stop);

  // Counts a request's errors when it ends, however it ends; not a request that card_ is to
  // refuse because another runs.
  class watch {
  public:
    explicit watch(high_speed_card& c) noexcept
        : c_(c.card_.busy_ ? nullptr : &c), errors_(c.errors()), blocks_(c.blocks()) {}
    watch(const watch&) = delete;
    watch& operator=(const watch&) = delete;
    ~watch() {
      if (c_ != nullptr)
        c_->judge(errors_, blocks_);
    }

  private:
    high_speed_card* c_;
    std::uint64_t errors_, blocks_;
  };

  std::uint64_t errors() const noexcept {
    return card_.stats_.transfer_errors + card_.stats_.command_timeouts;
  }
  std::uint64_t blocks() const noexcept {
    return card_.stats_.blocks_read + card_.stats_.blocks_written;
  }
  void judge(std::uint64_t errors_before, std::uint64_t blocks_before) noexcept;

  // The card must be found, or identified, before a request. False also where card_ will
  // refuse the request or end it as canceled.
  bool unsettled(const io::cancel_token& stop) const noexcept {
    return (!settled_ || card_.lost_) && card_.ready() && !card_.busy_ && !stop.requested();
  }
  // Finds or identifies it. In a frame of its own, as card's find_card.
  [[gnu::noinline]] task<io::result<void>> settle(io::cancel_token stop);
  // Identifies the card (card::identify) and raises its speed.
  task<io::result<void>> bring_up(io::cancel_token stop);
  // The switch: true at high speed, false where the card stays at default speed.
  task<io::result<bool>> raise(io::cancel_token stop);

  card<H, T> card_;
  high_speed_stats stats_{};
  alignas(64) std::array<std::byte, switch_status_bytes> status_{};
  std::array<std::uint32_t, 4> distrusted_{}; // the CID of a card left at default speed
  unsigned bad_requests_ = 0;                 // in a row, at high speed
  bool settled_ = false; // the card and the controller are known to have the same speed
  bool high_ = false;
};

} // namespace vtr::sd

#include <vtr/sd/detail/high_speed_impl.hpp> // IWYU pragma: export
