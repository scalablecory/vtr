// A simulated SDIO card, and a simulated controller for it, for the tests of the bus and of
// controllers (hosted: it allocates). Written from the SDIO Simplified Specification 3.00.
//
// `sim_io_card` models: the states that CMD5, CMD3, CMD7 and the CCCR's RES move a card
// through (figure 3-2, 4.4); CMD52 and CMD53 with R5's flags, COM_CRC_ERROR and
// ILLEGAL_COMMAND in the answer to the next command (4.10.8), a refused command left
// unanswered; the CCCR and FBR registers that sdio::bus uses, with their read-only bits and
// reset values; a CIS for the card and for each function, which a test may damage; and
// functions, each with memory at counting addresses, a FIFO at one address, and an interrupt
// that is a level: IENM, IENx and the function's cause (6.3). A cause is cleared by writing
// to `cause_address`.
//
// Not modelled: SPI mode, SD memory (only R4's bit for it), suspend, read wait, interrupts
// between blocks, power control, code storage, and any timing. A card may take the line's
// commands during a transfer only as its SDC bit says: without it, only I/O Abort.
//
// Faults, all off at first: see the members. A rule that the host breaks is recorded in
// `violations`.
//
// `sim_io_host` is an sdio::host_controller over one such card: a poll() moves one command
// or one block.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <span>
#include <vector>
#include <vtr/sd/sd.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sdio/bus.hpp>

namespace vtr::sdio::testing {

using sd::testing::reply;

inline constexpr std::uint32_t function_memory = 0x8000; // bytes of a function's memory
inline constexpr std::uint32_t fifo_address = 0x8000;
inline constexpr std::uint32_t cause_address = 0x9000; // a write clears the interrupt's cause

// What kind of card it is.
struct card_options {
  std::uint8_t functions = 2;
  bool memory = false;
  std::uint32_t voltages = 0x00ff'8000;
  int power_up_polls = 2; // CMD5s with a voltage answered as not ready; -1: for ever
  std::uint16_t address = 0x1234;
  std::uint8_t capability = cccr::multi_block; // no SDC: only I/O Abort during a transfer
  std::uint8_t speed = 0x32;                   // 25 MHz (table 16-7)
  std::array<std::uint16_t, max_function + 1> max_block_size{0, 64, 512, 512, 512, 512, 512, 512};
  std::uint16_t ready_ticks = 0;
};

// What can happen to one command and its answer on the way.
enum class wire : std::uint8_t {
  command_dropped, // the card never sees it
  command_damaged, // the card sees a CRC error: no answer, COM_CRC_ERROR in the next one
  command_illegal, // the card finds it illegal: no answer, ILLEGAL_COMMAND in the next
  answer_dropped,  // the card has acted
  answer_damaged,  // the card has acted
};

// One function's insides, for a test to look at and to set up.
struct sim_function {
  std::vector<std::uint8_t> memory = std::vector<std::uint8_t>(function_memory);
  std::deque<std::uint8_t> fifo_out;        // what a read of the FIFO takes
  std::vector<std::uint8_t> fifo_in;        // what writes of the FIFO brought
  std::map<std::uint32_t, unsigned> writes; // how often each address was written
  bool cause = false;                       // it wants an interrupt
  bool cause_sticks = false;                // a write does not clear it
  int ready_polls = 1;                      // reads of the ready register until it is; -1: never
  int still_ready_polls = 0;                // such reads that say ready after it is disabled
  std::uint32_t refuse = 0;                 // flags for its next command (flag::failures)
};

// See the header comment.
class sim_io_card {
public:
  explicit sim_io_card(card_options options = {});

  std::vector<const char*> violations;
  std::array<sim_function, max_function + 1> functions; // [0] is not used
  // --- faults ---------------------------------------------------------------------------------
  bool removed = false;      // nothing answers
  bool refuse_abort = false; // I/O Abort is not answered
  // The transfer after this many of its blocks sends or takes no more; -1: never.
  int stop_after_blocks = -1;
  int damage_block = -1;       // the block with this number in the next transfer has a bad CRC
  bool idle_interrupt = false; // holds its interrupt with no function pending
  // `what` happens to the `times` commands `index` that follow `skip` others of it.
  void on_wire(wire what, std::uint8_t index, unsigned times = 1, unsigned skip = 0) {
    wires_.push_back({what, index, times, skip});
  }
  // --- what it saw ----------------------------------------------------------------------------
  std::vector<std::uint8_t> log; // command indexes, those it did not see included
  unsigned aborts = 0, resets = 0;

  // Function 0's area: CCCR, FBRs and CIS. A test may change its CIS.
  std::vector<std::uint8_t> common;
  // Where the CIS chains begin: [0] the card's.
  std::array<std::uint32_t, max_function + 1> cis_at{};

  [[nodiscard]] bool selected() const noexcept { return state_ == state::command; }
  [[nodiscard]] bool wide() const noexcept { return (common[cccr::bus_interface] & 3) == 2; }
  // The card's interrupt on DAT1.
  [[nodiscard]] bool interrupt() const noexcept;

  // Powers it off and on: every register at its reset value, not selected.
  void power_cycle();

  reply command(const sd::command& sent);
  // The running transfer's next block, whose size is out's or in's. False: the card sends or
  // takes none. `out_crc`: its CRC is wrong.
  bool read_block(std::span<std::byte> out, bool& out_crc);
  bool write_block(std::span<const std::byte> in, bool& out_crc);
  [[nodiscard]] bool transferring() const noexcept { return left_ != 0; }

private:
  enum class state : std::uint8_t { idle, ready, standby, command };
  struct wire_fault {
    wire what;
    std::uint8_t index;
    unsigned times, skip;
  };

  void build_cis();
  void reset_io();
  std::uint8_t pending() const noexcept;
  bool take_wire(std::uint8_t index, wire& out_what);
  reply answer(const sd::command& c); // as the undamaged card gives it
  reply direct(std::uint32_t argument);
  reply extended_command(std::uint32_t argument);
  reply refuse_command(); // not legal now: no answer, and a flag in the next
  std::uint32_t r5_word(std::uint32_t flags, std::uint8_t data);
  std::uint8_t read_register(std::uint8_t function, std::uint32_t address);
  void write_register(std::uint8_t function, std::uint32_t address, std::uint8_t value);
  std::uint8_t read_common(std::uint32_t address);
  void write_common(std::uint32_t address, std::uint8_t value);

  card_options o_;
  std::vector<wire_fault> wires_;
  state state_ = state::idle;
  int power_up_ = 0;
  std::uint32_t late_ = 0; // flag::about_previous for the next answer
  // The running CMD53: blocks left, and where the next byte goes.
  std::uint32_t left_ = 0, block_ = 0, at_ = 0, done_ = 0;
  std::uint8_t function_ = 0;
  bool writing_ = false, counting_ = false;
};

// See the header comment.
class sim_io_host {
public:
  explicit sim_io_host(sim_io_card& card) noexcept : card_(&card) {}

  bool present = true;
  bool stuck = false;  // completes only what is canceled
  bool closed = false; // shut down
  std::uint32_t clock_hz = 0;
  std::uint8_t width = 0;
  std::vector<sd::command> commands; // everything submitted that ran
  std::vector<const char*> violations;

  [[nodiscard]] bool card_present() const noexcept { return present; }
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept;
  io::result<void> set_bus_width(std::uint8_t bits) noexcept;
  void submit(sd::request& request) noexcept { queue_.push_back(request); }
  void arm_card_interrupt(interrupt_fn fn, void* context) noexcept {
    fn_ = fn;
    context_ = context;
  }
  void disarm_card_interrupt() noexcept { fn_ = nullptr; }
  [[nodiscard]] bool armed() const noexcept { return fn_ != nullptr; }
  bool poll() noexcept;

private:
  void finish(io::result<void> status) noexcept;
  void begin();
  void move();

  sim_io_card* card_;
  intrusive_list<sd::request> queue_;
  sd::request* running_ = nullptr; // its data stage runs
  std::uint32_t moved_ = 0;
  interrupt_fn fn_ = nullptr;
  void* context_ = nullptr;
};
static_assert(host_controller<sim_io_host>);

} // namespace vtr::sdio::testing

#include <vtr/sdio/testing/detail/sim_io_card_impl.hpp> // IWYU pragma: export
