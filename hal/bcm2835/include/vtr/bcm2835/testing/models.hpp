// Register models of the BCM2835-family blocks for tests and examples, written from the
// BCM2835 ARM Peripherals manual (interrupt controller, system timer, AUX), the BCM2836
// QA7 note (local controller) and the firmware's mailbox property interface; the RNG and
// PM blocks, which no public manual covers, from the device tree bindings (as QEMU's
// models are). Each is a regs::sim_space with side effects in hooks, so an access the
// block would not accept (an undeclared offset, a wrong width, a write to a read-only
// register) is a recorded fault. Hand a model's `s.bus()` to the driver. Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/bcm2835/bcm2835.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::testing {

// The registers of a block here, and the bus type a driver over one takes.
using space = regs::sim_space<64>;
using bus = space::bus_type;

// The BCM2835 interrupt controller: raise an interrupt by its bit in `raw`.
struct armctrl_model {
  space s;
  std::uint32_t raw[3] = {}; // raised: basic (bits 0-7), GPU 0-31, GPU 32-63
  std::uint32_t enabled[3] = {};
  // The silicon's reading Linux's irq-bcm2835 is consistent with: the GPU interrupts
  // basic_pending has shortcuts for (7, 9, 10, 18, 19, 53-57, 62) show only in bits 10
  // to 20, not in bits 8 and 9. False: QEMU's model (bits 8 and 9 for any of a bank's).
  bool shortcuts = false;
  armctrl_model();
  template <class R, int Bank, bool On>
  void add_enable();
};

// The BCM2836's local controller: each core's timers, mailboxes and the line from the GPU's
// interrupt controller.
struct local_model {
  space s;
  std::uint32_t timer_ctl[4] = {}, mbox_ctl[4] = {}, mbox[4][4] = {};
  std::uint32_t timers_raised[4] = {}; // bit n: timer n's line is raised on that core
  bool gpu_raised = false;
  std::uint32_t gpu_core = 0;
  local_model();
};

// The system timer: tick() lets time pass.
struct timer_model {
  space s;
  std::uint64_t counter = 0;
  // Counts added after each read of CLO (a carry can land between the halves).
  std::uint64_t advance_per_read = 0;
  std::uint32_t compare[4] = {};
  std::uint32_t matched = 0;
  timer_model();
  // The counter moves on by `us`; channels whose compare value it passes match.
  void tick(std::uint64_t us);
};

// The AUX block's enables and the mini UART: `sent` is what the driver wrote to the line,
// arrives() what came from it.
struct aux_model {
  space aux, mu;
  std::string sent;
  std::deque<std::uint8_t> received;
  unsigned fifo_room = 8; // bytes the transmit FIFO takes before it reports full
  bool drains = true;     // the FIFO empties as fast as it is written
  bool on_wire = false;   // a character has left the FIFO and is not out yet
  // Without `drains`: the time of one character passes on the wire.
  void passes() {
    on_wire = fifo_room < 8;
    fifo_room += on_wire ? 1 : 0;
  }
  bool overrun = false; // a character was lost: LSR bit 1, until LSR is read
  // A character from the line: lost when eight are waiting.
  void arrives(char byte);
  aux_model();
  bool enabled() const { return (aux.peek(aux_regs::enables::offset) & 1) != 0; }
  bool tx_on() const { return (mu.peek(mu_regs::cntl::offset) & 2) != 0; }
  // Whether the receiver's interrupt is raised: it is on, and a character waits.
  [[nodiscard]] bool interrupts() const {
    return (mu.peek(mu_regs::ier::offset) & 1) != 0 && !received.empty();
  }
};

// The mailbox, and a firmware that answers its property channel. The driver's buffers are in
// `ram`, which the firmware sees at bus address `ram_bus`.
struct mailbox_model {
  space s;
  std::uint8_t* ram = nullptr; // the test's memory as the VideoCore sees it
  std::uint64_t ram_bus = 0, ram_size = 0;
  std::deque<std::uint32_t> to_arm; // mailbox 0
  unsigned busy_reads = 0;          // status1 reads that report full before the write
  bool never_empty = false;         // status0 never says that mailbox 0 is empty
  bool answer = true;               // the firmware answers at all: else it loses them
  bool late = false;                // it leaves them where they are, until answer_held()
  std::deque<std::uint32_t> held;   // those
  // It has stopped: what is written stays in mailbox 1, which is then full, until go_on(). The
  // manual does not say how many messages it holds; QEMU's holds more.
  static constexpr std::size_t places = 8;
  bool stopped = false;
  std::deque<std::uint32_t> unread;
  bool refuse = false;        // it answers with the code for a request that it could not read
  unsigned lose_messages = 0; // the next N answers are written, and their messages lost
  bool answer_tags = true;    // it knows the tags
  std::vector<std::uint32_t> foreign_before; // messages on other channels queued first
  std::uint32_t revision = 0xa02082, arm_mem = 0x3c000000, clock = 48'000'000;
  std::uint32_t calls = 0;
  // A fuller firmware (firmware_model.hpp) answering the property channel instead.
  std::function<void(std::uint32_t*, std::uint32_t)> firmware;

  mailbox_model();

  // Where memory is that is in more than one piece: in the place of `ram`, when it is set.
  std::function<std::span<std::uint32_t>(std::uint32_t bus_addr)> find_words;

  // The words of `ram` from a bus address to its end; empty when it is not in `ram`.
  std::span<std::uint32_t> words_at(std::uint32_t bus_addr);

  std::uint32_t last = 0; // the last message written
  // The ARM wrote a message: the firmware answers it in place.
  void message(std::uint32_t msg);
  // The firmware answers one message.
  void answer_to(std::uint32_t msg);
  // It answers those that it held, in their order, or the first `most` of them.
  void answer_held(std::size_t most = ~std::size_t{0});
  // It runs again, and reads what waited, as it does each message.
  void go_on();
  // Whether the interrupt's line is held: the ARM wants it, and a message waits.
  [[nodiscard]] bool interrupts() const;

  // The firmware's side, for the tags the tests use: answers the `count` words of a message
  // in place.
  void process(std::uint32_t* out_words, std::uint32_t count);
};

// The memory policy of a driver that shares a buffer with the mailbox model: an address in
// the memory at `base` is "physical" at its offset from `phys_base`, and cleaning and
// invalidating are counted. One such memory a program: the members are static.
struct test_memory {
  static constexpr bool coherent = false;
  static inline std::uint8_t* base = nullptr;
  static inline std::uint64_t phys_base = 0x1000;
  static inline unsigned cleans = 0, invalidates = 0;
  // A physical address, as the drivers read one from their memory policy.
  struct phys {
    std::uint64_t value;
  };
  static phys phys_of(const void* at) noexcept {
    return {phys_base + static_cast<std::uint64_t>(static_cast<const std::uint8_t*>(at) - base)};
  }
  static void clean(std::span<const std::byte>) noexcept { ++cleans; }
  static void invalidate(std::span<const std::byte>) noexcept { ++invalidates; }
};
// The same memory, snooped by the device.
struct snooped_memory : test_memory {
  static constexpr bool coherent = true;
};

// The random number generator, with words that are not random: a fixed sequence from `next`,
// or what `fifo` holds.
struct rng_model {
  space s;
  std::deque<std::uint32_t> fifo;
  bool refill = true; // a word is always ready (QEMU's model); false: the FIFO drains
  std::uint32_t next = 0x12345678;
  rng_model();
};

// The power manager with its watchdog: `resets` and `power_offs` count what it did to the
// board.
struct pm_model {
  space s;
  unsigned resets = 0, power_offs = 0, bad_passwords = 0;
  std::uint32_t rstc = 0, rsts = 0x1000, wdog = 0;
  pm_model();
  void add(std::uint32_t off, std::uint32_t pm_model::* field);
  // The watchdog counts down `ticks`; at zero with WRCFG full reset, the SoC resets (or
  // powers off, with the halt partition in RSTS).
  void run(std::uint32_t ticks);
};

} // namespace vtr::bcm2835::testing

#include <vtr/bcm2835/testing/detail/models_impl.hpp> // IWYU pragma: export
