// The SDIO bus with one card on it (decision 0219): starts the card, reads what it says of
// itself, and carries out reads and writes of its functions' registers and FIFOs, over a
// controller that satisfies sdio::host_controller (hal/sdhci with its SDIO option).
//
//   sdio::bus bus(executor, controller);
//   co_await bus.start(stop);
//   auto radio = bus.function(1);
//   co_await radio.enable({.block_size = 64}, stop);
//   auto got = co_await radio.read(address, sdio::addressing::counting, 128, lease, stop);
//
// One operation runs at a time, and the others take turns in the order they asked, however
// many there are. A transfer is split into the commands the card can take, and moves
// exactly the bytes asked for.
//
// When a command gets no answer, or a damaged one, the bus asks the card (0219, item 6):
// at most `max_questions` CMD52s, the first of whose answers says whether the card had
// refused the command because it came damaged. Then the bus sends it again, at most
// `max_repeats` times. Without that word the command may have been carried out, and the bus
// repeats only reads and writes of the card's own fixed registers. Any other operation
// throws io_failure with its effect unknown: a register may be written, a FIFO's bytes
// gone. The card stays usable. Users of a FIFO need a protocol of their own that notices.
//
// A card that answers no question is lost: every operation, and the interrupt's waiter,
// throws io_failure (not_connected) until start() is called again.
//
// Cancellation is a value. A waiting operation that is canceled has sent nothing. One in
// progress stops between two commands, never inside one: a command ends within its limit.
//
// The bus and its controller run on one core. The controller is polled by the composition;
// the bus relies on that for every wait. A task that has begun an operation is not
// destroyed before it ends, and the bus outlives its operations.
//
// The bodies are in detail/bus_impl.hpp.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/sdio/cis.hpp>
#include <vtr/sdio/protocol.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sdio {

// Called from a controller's poll() when the card holds its interrupt. It must not throw.
using interrupt_fn = void (*)(void* context) noexcept;

// An sd::host_controller that also
//  - takes a data block of any size from 1 to 512 bytes, exactly: a last word's spare bytes
//    do not reach the buffer;
//  - ends a CMD53 as io_failure, waiting for no data, when its R5 has one of flag::failures;
//    request::response holds the R5 then, as after every answer that came undamaged;
//  - reports the card's interrupt. arm_card_interrupt(fn, context) has poll() call `fn`
//    once, when the card holds the interrupt, at once if it does already. poll() stops
//    looking at it before it calls, so that a level the card still holds does not keep the
//    interrupt line up. disarm_card_interrupt() ends that without a call.
template <class H>
concept host_controller =
    sd::host_controller<H> && requires(H& host, interrupt_fn fn, void* context) {
      { host.arm_card_interrupt(fn, context) } noexcept;
      { host.disarm_card_interrupt() } noexcept;
    };

inline constexpr unsigned max_questions = 3, max_repeats = 2, max_starts = 3;
inline constexpr time::duration access_limit = time::seconds(1);   // a register's access (6.2)
inline constexpr time::duration power_up_limit = time::seconds(1); // CMD5 until ready (3.2)
inline constexpr time::duration power_up_poll = time::milliseconds(10);
inline constexpr time::duration ready_poll = time::milliseconds(10);
// The least time a function has to become ready; its CIS may say more.
inline constexpr time::duration ready_limit = time::seconds(1);
// The wait after an interrupt that none of the functions waited for has pending.
inline constexpr time::duration spurious_pause = time::milliseconds(1);
inline constexpr std::uint32_t identification_hz = 400'000, default_speed_hz = 25'000'000;

// What the card says of one of its functions.
struct function_info {
  bool present = false;       // false for a number the card counts but has no function for
  std::uint8_t interface = 0; // the standard interface code (table 6-4), 0: none
  std::uint16_t manufacturer = 0, product = 0; // the function's own, 0 where it names none
  std::uint16_t max_block_size = 0;            // also the most bytes in a command without blocks
  time::duration ready_after{}; // how long the card says the function takes; 0: nothing said
};

// What start() found.
struct card_info {
  std::uint16_t manufacturer = 0, product = 0;
  std::uint8_t revision = 0;   // the CCCR's first register: CCCR format and SDIO version
  std::uint8_t capability = 0; // the CCCR's capability register
  bool memory = false;         // a combo card; its memory is left alone
  std::uint8_t bus_width = 1;
  std::uint32_t clock_hz = 0;
  std::array<function_info, max_function + 1> functions{}; // [0] is not used
};

// How enable() sets a function up.
struct function_config {
  std::uint32_t block_size = 0; // 0: the largest the function and the bus can, at most 512
  time::duration ready_limit{}; // 0: what the card says, at least sdio::ready_limit

  // Refuses a block that no card may have, and a limit before now.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return block_size <= max_bytes && ready_limit >= time::duration{};
  }
};

// Counts since the bus was made. A card or a line that is going bad shows in the first
// group while every operation still succeeds.
struct bus_stats {
  std::uint64_t unanswered = 0; // commands without an answer
  std::uint64_t damaged_answers = 0;
  std::uint64_t questions = 0;    // CMD52s sent to ask the card after one of those
  std::uint64_t refused = 0;      // commands that the card said it had not carried out
  std::uint64_t repeats = 0;      // commands sent again
  std::uint64_t late_reports = 0; // answers that called the command before damaged or illegal

  std::uint64_t unknown_effects = 0; // operations that failed and may have been carried out
  std::uint64_t failed_flags = 0;    // commands the card answered with one of flag::failures
  std::uint64_t data_errors = 0;     // transfers whose data failed or did not come
  std::uint64_t aborts = 0;          // functions stopped by I/O Abort after one
  std::uint64_t lost_cards = 0;
  std::uint64_t idle_interrupts = 0; // interrupts with none of the waited functions pending
  std::uint64_t commands = 0, bytes_read = 0, bytes_written = 0;
};

// One function of a started card, as bus::function() gives it: a number and the start it
// belongs to. It may be copied. After a later start() every operation of it throws
// state_conflict (closed): the card may be another one.
//
// Throws: each operation `state_conflict` (closed) as above and when the function is not
// enabled; `io_failure` with not_connected for a lost card, timed_out or io_failure for a
// failed command (the bus's header comment). A card may report the error of a function's
// command, or of its data, only in the answer to that function's next one (6.12): an
// operation can then throw for the one before it. A lease comes back with a value, and is
// released before a throw.
template <class Bus>
class function_ref {
public:
  function_ref(Bus& bus, std::uint8_t number, std::uint32_t start) noexcept
      : bus_(&bus), start_(start), number_(number) {}

  [[nodiscard]] std::uint8_t number() const noexcept { return number_; }
  [[nodiscard]] const function_info& info() const noexcept {
    return bus_->info().functions[number_];
  }

  // Sets the function's block size, enables it and waits until it is ready. One that was
  // enabled before under this start is first disabled and waited for until it is off, which
  // resets it. A function that did not become ready, or whose wait was canceled, is disabled
  // again; after any other throw it may still run in the card, until the next write of the
  // enable register (another enable or disable). Values: canceled. Throws: `io_failure`
  // (timed_out) when it did not go off, or become ready, within the limit;
  // `invalid_argument` for a config that is not valid() or a block larger than the
  // function's largest; `state_conflict` (exists) when it is enabled, or another enable() of
  // it runs.
  auto enable(function_config config, io::cancel_token stop = {}) {
    return bus_->enable(*this, config, stop);
  }
  // Values: canceled, with nothing done.
  auto disable(io::cancel_token stop = {}) { return bus_->disable(*this, stop); }

  // One register, by CMD52. Values: canceled, with nothing sent. Throws: `invalid_argument`
  // for an address outside the function's 17-bit space.
  auto read_byte(std::uint32_t address, io::cancel_token stop = {}) {
    return bus_->read_byte(*this, address, stop);
  }
  auto write_byte(std::uint32_t address, std::uint8_t value, io::cancel_token stop = {}) {
    return bus_->write_byte(*this, address, value, stop);
  }

  // Appends `bytes` bytes to `into`, whose spare space must hold them; writes the bytes of
  // `data`, which comes back unchanged. The status is the bytes moved. Values: canceled;
  // the lease is then as it came, and what was moved until then stays moved. Throws:
  // `invalid_argument` for no bytes, too little space, or addresses (the last one counted
  // to, with addressing::counting) outside the function's space.
  auto read(std::uint32_t address, addressing mode, std::uint32_t bytes, vtr::lease into,
            io::cancel_token stop = {}) {
    return bus_->read(*this, address, mode, bytes, std::move(into), stop);
  }
  auto write(std::uint32_t address, addressing mode, vtr::lease data, io::cancel_token stop = {}) {
    return bus_->write(*this, address, mode, std::move(data), stop);
  }

private:
  template <host_controller H>
  friend class bus;
  Bus* bus_;
  std::uint32_t start_;
  std::uint8_t number_;
};

// See the header comment.
template <host_controller H>
class bus {
public:
  using function_type = function_ref<bus>;

  // Both must outlive the bus.
  bus(exec::executor& ex, H& host) noexcept
      : ex_(&ex), host_(&host), turns_(ex, 1), raised_(ex, 0) {}
  bus(const bus&) = delete;
  bus& operator=(const bus&) = delete;
  // The controller has the address of the request that runs, which is in here.
  ~bus() {
    if (turns_.available() == 0 || waiting_) [[unlikely]]
      vtr::panic("sdio: a bus was destroyed while an operation ran (await the operation first)");
    host_->disarm_card_interrupt();
  }

  // Resets the card's I/O side, finds the card, reads its description and sets the clock and
  // the bus width; with an answer missing before the card is selected, tries again, at most
  // max_starts times in all. Functions handed out before are over, and an interrupt's waiter
  // ends with closed. Values: canceled; the bus is then not started. Throws: `io_failure`
  // when the card does not answer (timed_out), does not become ready (timed_out) or fails;
  // `invalid_argument` (unsupported) for a card without I/O functions, without 3.3 V, or
  // whose description lacks a mandatory part.
  task<io::outcome<void>> start(io::cancel_token stop = {});

  [[nodiscard]] bool started() const noexcept { return started_; }
  // The card did not answer the bus's questions, and no start() has begun since. A card that
  // is removed while no operation runs is not lost yet: the next operation finds out.
  [[nodiscard]] bool lost() const noexcept { return lost_; }
  [[nodiscard]] const card_info& info() const noexcept { return info_; }
  [[nodiscard]] const bus_stats& stats() const noexcept { return stats_; }

  // Function `number`. Throws: `state_conflict` (closed) before a start() succeeded;
  // `invalid_argument` for a number the card has no function for.
  [[nodiscard]] function_type function(std::uint8_t number);

  // Function 0: any register may be read, and those of the maker's range (cccr::vendor)
  // written; the bus writes the others. Values and throws as function_ref's.
  task<io::outcome<std::uint8_t>> read_common(std::uint32_t address, io::cancel_token stop = {});
  task<io::outcome<void>> write_common(std::uint32_t address, std::uint8_t value,
                                       io::cancel_token stop = {});

  // Waits until a function of `mask` (bit n: function n) has its interrupt pending, and
  // gives those that have. Only these functions may raise the card's interrupt then. The
  // interrupt is a level: the user clears its cause in the function and waits again, and
  // nothing raised in between is missed. There is one waiter at a time. A card that is
  // removed does not end the wait by itself, only once an operation finds it gone: a driver
  // with nothing else to do reads a register now and then. Values: canceled.
  // Throws: `state_conflict` (exists) while another waits, or (closed) as function_ref;
  // `invalid_argument` for a mask with no function, or with one the card does not have;
  // `io_failure` as every operation.
  task<io::outcome<std::uint8_t>> wait_interrupt(std::uint8_t mask, io::cancel_token stop = {});

private:
  friend class function_ref<bus>;

  // One command as an operation asks for it.
  struct step {
    std::uint8_t command = cmd::io_rw_direct;
    std::uint32_t argument = 0;
    std::uint8_t function = 0;
    bool safe_twice = false; // carrying it out twice is the same as once
    sd::data_direction data = sd::data_direction::none;
    std::uint32_t block_size = 0, blocks = 0;
  };
  // What a question's answer said of the command before it, when it was the first question.
  enum class verdict : std::uint8_t { damaged, illegal, nothing };

  // Gives the turn back.
  class turn {
  public:
    explicit turn(sync::semaphore& turns) noexcept : turns_(&turns) {}
    turn(const turn&) = delete;
    turn& operator=(const turn&) = delete;
    ~turn() { turns_->release(); }

  private:
    sync::semaphore* turns_;
  };
  // Returns the request's lease when a transfer ends in a throw.
  struct lease_holder {
    sd::request* request;
    ~lease_holder() { request->buffer.reset(); }
  };
  // The interrupt's waiter is over: takes back what was set up for it.
  struct wait_end {
    bus* self;
    ~wait_end();
  };
  // An enable() of the start `start` is over: from `begun` on it had the function to itself.
  struct setting_up {
    bus* self;
    std::uint32_t start;
    std::uint8_t bit;
    bool begun = false;
    ~setting_up();
  };

  task<io::outcome<void>> enable(function_type f, function_config config, io::cancel_token stop);
  task<io::outcome<void>> disable(function_type f, io::cancel_token stop);
  task<io::outcome<std::uint8_t>> read_byte(function_type f, std::uint32_t address,
                                            io::cancel_token stop);
  task<io::outcome<void>> write_byte(function_type f, std::uint32_t address, std::uint8_t value,
                                     io::cancel_token stop);
  task<io::completion<std::size_t>> read(function_type f, std::uint32_t address, addressing mode,
                                         std::uint32_t bytes, vtr::lease into,
                                         io::cancel_token stop);
  task<io::completion<std::size_t>> write(function_type f, std::uint32_t address, addressing mode,
                                          vtr::lease data, io::cancel_token stop);
  task<io::completion<std::size_t>> transfer(function_type f, sd::data_direction way,
                                             std::uint32_t address, addressing mode,
                                             std::uint32_t bytes, vtr::lease buffer,
                                             io::cancel_token stop);

  // Writes the function's I/O Enable bit (and before `on` its block size `block`), then
  // waits until I/O Ready follows it; false when it did not within `limit`, or on `stop`.
  task<bool> turn_function(function_type f, bool on, std::uint32_t block, time::duration limit,
                           io::cancel_token stop);

  // Throws what an operation of the start `start` may not go on for.
  void check_start(std::uint32_t start) const;
  // The next command of a transfer with `left` bytes to go; `at` is where it starts.
  step next_step(std::uint8_t function, sd::data_direction way, std::uint32_t at, addressing mode,
                 std::uint32_t left) const noexcept;

  // One request on the controller, for at most `limit`.
  task<io::result<void>> send(const step& now, sd::response_type response, time::duration limit);
  // One command of an operation, with all that item 6 of 0219 says; its R5.
  task<std::uint32_t> carry_out(step now);
  // Asks the card after a command that got no answer; `stop` is the function whose transfer
  // must be stopped, 0: none. Throws when the card is lost.
  task<verdict> ask(std::uint8_t stop);
  task<void> write_register(std::uint32_t address, std::uint8_t value);
  task<std::uint8_t> read_register(std::uint32_t address);

  // CMD5 to CMD7: the card selected at the identification clock. A result's error is one
  // that another try may not have.
  task<io::result<void>> identify(io::cancel_token stop);
  task<io::result<void>> select();            // CMD3 and CMD7
  task<void> describe(io::cancel_token stop); // the CCCR, the bus's width and clock, each function
  task<cis_info> read_cis(std::uint32_t pointer_at, cis_kind kind, bool& out_present);

  [[noreturn]] void lose_card();
  void wake_waiter() noexcept;
  static void on_interrupt(void* self) noexcept { static_cast<bus*>(self)->wake_waiter(); }

  exec::executor* ex_;
  H* host_;
  sync::semaphore turns_;  // one unit: the turn
  sync::semaphore raised_; // a unit when the waiter must look: an interrupt, a loss, a start
  sd::request req_{};      // the running command, and a transfer's lease
  card_info info_{};
  bus_stats stats_{};
  std::array<std::uint16_t, max_function + 1> block_size_{}; // 0: the function has no blocks
  std::uint32_t start_ = 0;           // counts start()s: what a function_ref is checked against
  std::uint8_t io_enable_ = 0;        // as next written to the card
  std::uint8_t interrupt_enable_ = 0; // as written to the card; 0: not known, or never written
  std::uint8_t ready_ = 0;            // functions that enable() has finished with
  std::uint8_t setting_up_ = 0;       // functions that an enable() is at work on
  std::uint8_t used_ = 0;             // functions enabled since the start, by a write at least
  bool started_ = false, lost_ = false;
  bool waiting_ = false; // wait_interrupt() runs
  bool woken_ = false;   // raised_ has been given its unit
};

template <host_controller H>
bus(exec::executor&, H&) -> bus<H>;

} // namespace vtr::sdio

#include <vtr/sdio/detail/bus_impl.hpp> // IWYU pragma: export
