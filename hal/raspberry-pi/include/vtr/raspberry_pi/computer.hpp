// For those who write a program for a Raspberry Pi: the whole computer as one object. Its parts are
// given it, and it has their interrupts, the program's timers and its loop:
//
//   static pi::computer<start_up> computer;
//   static pi::usb_port usb(computer);     // usb_port.hpp
//   usb.start();                           // its interrupt is bound, and the loop knows it
//   computer.run(work(computer, usb));
//
// (pi::board, in board.hpp, is for those who write a start-up or a driver and have a loop of their
// own. A computer is one, so each part takes either.)
//
// It has run in QEMU and on the simulated Pi (testing/sim_pi.hpp), and on no real one yet.
//
// `start_up` is what brought the processor up. On vtr's own image it is
// platform::raspberry_pi_start_up, of <vtr/platform/raspberry_pi.hpp>. One of your own has what
// the concept `pi::start_up` below lists.
//
// The program asks the firmware without holding the core:
//
//   const auto heat = co_await computer.temperature();
//   if (heat.known())
//     show(heat.degrees());
//
// A firmware that says nothing is no error that a program would stop for: a device that runs for
// months meets it, and goes on. So the answer is a value, which is known or not, and nothing is
// thrown. It comes within a second, as an answer or as "not known", and within two when the
// firmware has just come back. The next question is a new one each time: nothing has to be
// restarted after a silence, and an answer that comes too late harms none.
//
// The computer and its parts are static, as above: they live as long as the program. The firmware
// writes its answers into the computer, a late one too, so to destroy it while one is due panics.
//
// It allocates nothing. A program that asks nothing has no code for the questions, but the 400
// bytes that they need are in the object.
#pragma once

#include <algorithm>
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/question.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/charconv/text.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/seat.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// The interrupt of the firmware's mailbox: `interrupts = <0 1>` of its node in the devicetree of
// the BCM2837.
inline constexpr interrupt mailbox_interrupt{0, 1};

// What a start-up gives to a computer: a clock, the processor's sleep, its kind of memory, and
// four functions.
//
//   using memory = ...;      // how a pointer becomes a physical address, and how the processor's
//                            // caches are cleaned: hal/aarch64's noncoherent_memory
//   clock                    // the time, which goes on by itself
//   idle                     // sleeps until an interrupt, or until a time: the loop's wait()
//   map_registers(at, size)  // makes the physical addresses from `at` on readable and writable as
//                            // device memory: every access happens, once and in order. Gives the
//                            // address, which has to be the same number; nullptr if it cannot
//   map_screen(at, size)     // the same for the picture's memory, whose writes may be combined.
//                            // Any address will do
//   bind(source, bank, number, line) // from now on the interrupt handler answers the chip's
//                            // interrupt `number` of `bank`, as a devicetree numbers them, with
//                            // source.raise(line), and shuts it, since the device holds it until
//                            // it is served. It may begin open. `source` is the same at every
//                            call,
//                            // and lives as long as the computer. False if it cannot
//   static open(line)        // opens a line that the handler shut
//
// The handler does nothing else: no lock, no memory, no part of the program.
template <class S>
concept start_up =
    machine::dma_memory<typename S::memory> && exec::interrupt_gate<S> &&
    requires(S& s, exec::basic_interrupt_source<S>& source, std::uint64_t n, unsigned line) {
      { s.clock.now() } noexcept -> std::same_as<time::instant>;
      { s.idle } -> io::blocking_event_source;
      { s.map_registers(n, n) } -> std::same_as<volatile void*>;
      { s.map_screen(n, n) } -> std::same_as<volatile void*>;
      { s.bind(source, line, line, line) } -> std::same_as<bool>;
    };

// What each answer of the firmware can say: whether it is one.
class firmware_answer {
public:
  using words = std::array<std::uint32_t, 2>;
  explicit firmware_answer(const std::expected<words, bcm2835::firmware_error>& said) noexcept
      : said_(said) {}

  [[nodiscard]] bool known() const noexcept { return said_.has_value(); }
  // Why it is not known, in words. "" when it is.
  [[nodiscard]] const char* why() const noexcept {
    return said_ ? "" : bcm2835::describe(said_.error());
  }

protected:
  // Panics when it is not known.
  [[nodiscard]] std::uint32_t word(std::size_t index) const noexcept {
    VTR_ASSERT(said_.has_value());
    return (*said_)[index];
  }
  void refuse(bcm2835::firmware_refusal why) noexcept {
    said_ = std::unexpected(bcm2835::firmware_error::of(why));
  }

private:
  std::expected<words, bcm2835::firmware_error> said_;
};

// How hot the processor is.
class heat : public firmware_answer {
public:
  explicit heat(const std::expected<words, bcm2835::firmware_error>& said) noexcept
      : firmware_answer(said) {
    if (known() && word(0) != sensor)
      refuse(bcm2835::firmware_refusal::bad_answer);
  }
  // In degrees Celsius, to the nearest one. Only when it is known: it panics otherwise.
  [[nodiscard]] int degrees() const noexcept {
    return static_cast<int>((std::uint64_t{word(1)} + 500) / 1000);
  }
  // That for a person: "47 °C". Panics as degrees() does: what to show instead is the program's.
  [[nodiscard]] auto text() const noexcept {
    constexpr std::string_view unit = " \xc2\xb0"
                                      "C";
    constexpr std::size_t most_digits = 7; // of 2^32 thousandths
    return charconv::text<most_digits + unit.size()>(
        [&](std::span<char, most_digits + unit.size()> out) {
          const auto number = charconv::digits(degrees());
          const auto end = std::ranges::copy(number.view(), out.begin()).out;
          return static_cast<std::size_t>(std::ranges::copy(unit, end).out - out.begin());
        });
  }

  static constexpr std::uint32_t sensor = 0; // there is one
};

// Whether the power supply is strong enough.
class supply : public firmware_answer {
public:
  using firmware_answer::firmware_answer;
  // Its voltage is too low now. False when that is not known.
  [[nodiscard]] bool weak() const noexcept { return known() && state().under_voltage(); }
  // It is, or was once since the Pi was switched on. False when that is not known.
  [[nodiscard]] bool was_weak() const noexcept {
    return weak() ||
           (known() && (state().occurred() & bcm2835::throttle_state::under_voltage_bit) != 0);
  }
  // What else the firmware tells with it: whether it slows the processor. Only when it is known.
  [[nodiscard]] bcm2835::throttle_state state() const noexcept { return {word(0)}; }
};

namespace detail {

// A task that waits for an answer.
struct answer_waiter : auto_unlink_hook {
  exec::schedule_node node{};
  std::expected<firmware_answer::words, bcm2835::firmware_error> answer =
      std::unexpected(bcm2835::firmware_error::of(bcm2835::mailbox_error::no_answer));
};

// The two questions of a computer, as one of its parts. `Computer` outlives it.
template <class Computer>
class firmware_questions {
  using memory = typename Computer::memory_type;

public:
  // A question and who waits for its answer.
  struct one {
    one(std::uint32_t tag, std::size_t words) noexcept : asked(tag, 0, words, pi3.ram_on_the_bus) {}
    bcm2835::question<memory> asked;
    intrusive_list<answer_waiter> waiting{};
  };

  explicit firmware_questions(Computer& computer) noexcept : computer_(&computer) {}

  void ask(one& which, answer_waiter& who) noexcept;
  bool poll() noexcept;
  [[nodiscard]] time::instant next_deadline() noexcept;
  // The end: the mailbox interrupts no more. True when the firmware may still write an answer here.
  // No code of it is in a program that never asked.
  [[nodiscard]] bool stop() noexcept { return stop_ != nullptr && stop_(*this); }

  one temperature{bcm2835::tag::temperature, 2};
  one power_supply{bcm2835::tag::throttled, 1};

private:
  // Messages that are taken in one round. A mailbox with more is broken: it rests for a
  // look_period.
  static constexpr unsigned most_messages = 32;

  template <class F>
  void each(F&& act) {
    act(temperature);
    act(power_supply);
  }
  bool tell(one& which) noexcept;

  Computer* computer_;
  bool (*stop_)(firmware_questions&) noexcept = nullptr; // from the first question on
  std::uint64_t dropped_ = 0;                            // the mailbox's foreign(), as last seen
  time::instant rests_until_{};                          // the mailbox is not read before
  bool rests_ = false;
  seat seat_{}; // from the first question on
};

// The start-up, and the executor on its clock, before the board that needs them.
template <class S>
struct begun {
  template <class... Args>
  explicit begun(Args&&... args) : start_up_{std::forward<Args>(args)...} {}
  S start_up_;
  exec::executor time_{time::clock_ref(start_up_.clock)};
};

// What the board is made of: the mapped chip, or what a simulated start-up has in its place.
template <class S>
struct chip_of {
  using type = mapped_chip<typename S::memory>;
  static type make(S&) noexcept { return type(pi3); }
};
template <class S>
  requires requires(S& s) { s.chip(); }
struct chip_of<S> {
  using type = decltype(std::declval<S&>().chip());
  static type make(S& s) noexcept { return s.chip(); }
};

} // namespace detail

// The computer (above): a Raspberry Pi 3, or another one with its chip (pi::pi3). A program has
// one, which outlives its parts and does not move.
template <class StartUp>
class computer : private detail::begun<StartUp>,
                 public board<typename StartUp::memory, typename detail::chip_of<StartUp>::type> {
  using begun = detail::begun<StartUp>;
  using chip = detail::chip_of<StartUp>;
  using board_type = board<typename StartUp::memory, typename chip::type>;
  using questions = detail::firmware_questions<computer>;
  static_assert(start_up<StartUp>);

  // co_await gives an Answer.
  template <class Answer>
  class [[nodiscard]] question_wait {
  public:
    question_wait(computer& of, typename questions::one& which) noexcept
        : computer_(&of), which_(&which) {}
    question_wait(const question_wait&) = delete;
    question_wait& operator=(const question_wait&) = delete;
    ~question_wait() { computer_->time().unpost(waiter_.node); } // ended, and not resumed yet

    [[nodiscard]] bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> waiting) noexcept {
      waiter_.node.handle = waiting;
      computer_->questions_.ask(*which_, waiter_);
    }
    Answer await_resume() const noexcept { return Answer(waiter_.answer); }

  private:
    computer* computer_;
    typename questions::one* which_;
    detail::answer_waiter waiter_{};
  };

public:
  using memory_type = typename StartUp::memory;
  using seat_type = seat;

  // The arguments are the start-up's. It maps the registers, and asks nothing yet.
  // Throws: `invalid_argument` (unsupported) if the start-up cannot map them.
  template <class... Args>
  explicit computer(Args&&... args);
  // Panics while the firmware owes an answer, which it would write into what comes after. What it
  // cannot see is a second copy of a question that is held for more than a second after the first
  // was answered (bcm2835/question.hpp).
  ~computer();

  // The program's timers: `co_await computer.time().sleep_for(seconds(5))`.
  [[nodiscard]] exec::executor& time() noexcept { return this->time_; }

  // How hot the processor is, and whether the power supply is strong enough, by the firmware.
  // `co_await` gives a pi::heat and a pi::supply (above). Several tasks may ask at once. A task
  // that is destroyed while it waits asks no more.
  [[nodiscard]] question_wait<heat> temperature() noexcept {
    return {*this, questions_.temperature};
  }
  [[nodiscard]] question_wait<supply> power_supply() noexcept {
    return {*this, questions_.power_supply};
  }

  // Runs the program until `work` has ended, and gives what that returned: the parts that were
  // started, or are meanwhile, the timers, and `more`, further sources such as a network stack's. A
  // driver of your own for a device of the chip is a part and takes a place (take(), below): the
  // interrupt handler raises one source, the computer's, and one in `more` would hear nothing. An
  // exception that leaves `work` panics, with the name of its type and no more unless the program
  // links the throw trace. A program that wants to say why catches it in `work`.
  template <class T, io::event_source... More>
  T run(task<T> work, More&... more) {
    return exec::run(time(), std::move(work), start_up_facts().idle, *this, more...);
  }

  // --- for the parts ---
  // Gives `part` its place in the loop and the interrupt `which`; one that has a place keeps it.
  // False when the interrupt cannot be bound.
  template <class Part>
  [[nodiscard]] bool take(seat& place, Part& part, interrupt which) noexcept;
  // The start-up itself.
  [[nodiscard]] StartUp& start_up_facts() noexcept { return this->start_up_; }

  // --- an event source, for run() ---
  bool poll() noexcept;
  [[nodiscard]] time::instant next_deadline() noexcept;

private:
  // The interrupts that are bound, each to the line of its place in the list.
  static constexpr unsigned most_lines = 8;

  seat* not_polled() noexcept;

  exec::basic_interrupt_source<StartUp> interrupts_{begun::time_};
  intrusive_list<seat> seats_{};
  std::array<interrupt, most_lines> lines_{};
  unsigned bound_ = 0;
  std::uint32_t round_ = 0;
  questions questions_{*this};
};

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/computer_impl.hpp> // IWYU pragma: export
