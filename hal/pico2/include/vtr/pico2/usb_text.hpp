// A Pico 2's text over the USB cable that powers it: the computer sees a serial port, for which it
// has the driver, and any terminal shows what the program says (decision 0280).
//
//   static pico::computer computer(pico::usb_text);
//   auto [text] = computer.start();
//   pico::say("ready");                      // or vtr::platform::print("%d degrees\n", n)
//
// **The program never waits for a computer.** While nobody reads, the last 1,024 characters are
// kept, and who opens the port gets them first. When more was said, the oldest lines are gone, and
// a line in their place says how many characters are missing. `text.heard()` says whether somebody
// reads.
//
// For a reader who is slower than the program, `say` holds the core for 2 ms at the most, and for
// a fifth of the time over a longer while. Then the oldest text goes. So a sound that plays and a
// watchdog of the same list have their time.
//
// Text goes out while the program waits (`co_await`), and at the end of each line. A program that
// computes for a while without either is a port that does not answer. That does no harm, but while
// the computer meets the board: it gives up after a request that had no answer for 50 ms (USB 2.0,
// 9.2.6.4), and some tries.
//
// **After the end of the program the port goes on**, after a panic too: its words wait until a
// terminal is opened. With `watchdog` in the list the board starts anew instead, and the next
// program says those words first (last_words.hpp), also when a terminal had shown them: whoever
// opens it again finds them there. Of several ends in a row that nobody has read, the first is
// kept. A panic before start() has no words, and nor has a task that hangs until the watchdog.
//
// **The computer sees a board with a test number**, 1209:0001 of pid.codes, which is for a desk
// alone. Whoever gives a board away, or sells it, needs a number of their own:
//
//   inline constexpr vtr::usb_device::identity mine{
//       .vendor = ..., .product = ..., .maker = "me", .name = "my lamp"};
//   static pico::computer computer(pico::usb_text_as<mine>);
//
// What it cannot do: say one of the first five of start_error, which come before it, and tell a
// computer that sleeps from a cable that is out.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/last_words.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/rp2350/timer_clock.hpp>
#include <vtr/rp2350/usb_device.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb_device/descriptors.hpp>
#include <vtr/usb_device/device.hpp>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/typing.hpp>

namespace vtr::pico2 {

// What a computer shows of a board that has no number of its own.
inline constexpr usb_device::identity test_identity{.vendor = usb_device::test_vendor,
                                                    .product = usb_device::test_product,
                                                    .maker = "vtr",
                                                    .name = "Pico 2 (test number)"};

// The type of `usb_text`.
template <const usb_device::identity& Who>
struct usb_text_t : wiring {
  static constexpr std::uint32_t blocks = rp2350::reset_bit(rp2350::block_reset::usbctrl);
  static constexpr std::uint64_t interrupts = std::uint64_t{1} << rp2350::usb_regs::interrupt_line;
  static constexpr bool speaks = true;

  // What start() gives for it.
  template <class Chip>
  class part {
  public:
    // The longest time that `say` holds the core at once, and which part of the time altogether.
    static constexpr time::duration longest_hold = time::milliseconds(2);
    static constexpr std::int64_t hold_share = 5;
    // How long the computer sees no board at a start, so that it meets it anew.
    static constexpr time::duration unplugged = time::milliseconds(10);

    explicit part(const Chip& chip) noexcept
        : chip_(chip), clock_(rp2350::timer<registers>(chip.at(rp2350::base::timer0)), 1'000'000),
          usb_(chip.at(rp2350::base::usb), chip.at(rp2350::base::usb_memory)),
          text_(Who, time::clock_ref(clock_)), device_(usb_, text_) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;
    // The end of the computer, and not stop(): what a failed start throws is still said.
    ~part() { hush(); }

    // Whether somebody reads now, as far as the cable tells.
    [[nodiscard]] bool heard() const noexcept { return text_.heard(); }

    // What somebody types there (vtr/usb_device/typing.hpp): the next line, which the terminal
    // shows meanwhile, or the next key, which it does not. With a token they give an optional,
    // which is empty when they were stopped. Panics when another task waits in one of them.
    [[nodiscard]] auto read_line() noexcept { return listen().read_line(); }
    [[nodiscard]] auto read_line(io::cancel_token stop) noexcept {
      return listen().read_line(stop);
    }
    [[nodiscard]] auto read() noexcept { return listen().read(); }
    [[nodiscard]] auto read(io::cancel_token stop) noexcept { return listen().read(stop); }

    // For the computer only (parts.hpp). A start that is tried again resets the controller; what
    // was said stays here for the reader.
    void first() noexcept { hush(); }
    void start(auto&) noexcept {
      usb_.start();
      if (words().kept()) {
        words().told_by(chip_.build());
        text_.say_first(words().view());
      }
      // The timer counts: the start has seen that its tick runs. It stands still only when the
      // crystal dies now.
      for (unsigned polls = unplugged_polls; polls != 0 && clock_.now().ns < unplugged.ns;
           --polls) {
      }
      device_.connect();
      speaking = this;
      console = &write;
      chip_.go_on_after_end(&ends);
    }
    bool poll() noexcept {
      move();
      return hears_ != nullptr && hears_(*this, false);
    }
    static void stop() noexcept {}
    void woke() noexcept {
      if (hears_ != nullptr)
        (void)hears_(*this, true);
    }

  private:
    using registers = typename Chip::registers;
    using controller = rp2350::usb_controller<registers>;
    static constexpr unsigned unplugged_polls = 10'000'000;
    // More than fit into longest_hold: a poll reads the timer and the controller, at least five
    // times, and each takes three cycles or more. A crystal that dies stops the timer.
    static constexpr unsigned most_polls = 20'000;

    last_words& words() noexcept { return chip_.words(); }
    // What the cable wants. It resumes no task: `say` calls it from within one.
    void move() noexcept {
      const bool said_before = text_.says_first();
      device_.poll();
      if (said_before && !text_.says_first() && !over_)
        words().forget();
    }
    // The reader of what is typed: a static of its own, and called through `hears_`, so that a
    // program which only says has none of it. A list has one `usb_text`.
    static usb_device::typing& keys() noexcept {
      static constinit usb_device::typing it;
      return it;
    }
    usb_device::typing& listen() noexcept {
      if (hears_ == nullptr)
        keys().begin_anew(); // another computer object may have been before this one
      hears_ = &hear;
      return keys();
    }
    // `woke`: the processor has slept until now.
    static bool hear(part& me, bool woke) noexcept {
      if (woke) {
        keys().rested(me.clock_.now());
        return false;
      }
      if (me.over_)
        keys().no_more();
      if (keys().serve(me.text_, me.usb_))
        me.move(); // shows it. A packet that comes meanwhile has its interrupt, and ends the sleep
      return keys().resume();
    }
    void hush() noexcept {
      if (speaking != this)
        return;
      device_.disconnect();
      chip_.go_on_after_end(nullptr);
      console = nullptr;
      speaking = nullptr;
    }
    // The text_sink.
    static void write(const char* text, std::size_t size) noexcept { speaking->say({text, size}); }
    void say(std::string_view text) noexcept {
      if (keeps_)
        words().add(text);
      bool line = false;
      while (!text.empty()) {
        const std::string_view piece = text.substr(0, 32);
        make_room(2 * piece.size()); // a line end takes two
        text_.add(piece);
        line = line || piece.find('\n') != std::string_view::npos;
        text.remove_prefix(piece.size());
      }
      if (line)
        move();
    }
    // Only for a reader, and only within the budget.
    void make_room(std::size_t much) noexcept {
      if (text_.room() >= much || !text_.heard())
        return;
      const time::instant begun = clock_.now();
      budget_ns_ = std::min(budget_ns_ + (begun - budget_at_).ns / hold_share, longest_hold.ns);
      time::instant now = begun;
      unsigned polls = most_polls;
      for (; polls != 0 && text_.room() < much && text_.heard() && (now - begun).ns < budget_ns_;
           --polls) {
        move();
        now = clock_.now();
      }
      // Without a poll left the time stands still, and nothing is held any more.
      budget_ns_ = polls == 0 ? 0 : budget_ns_ - std::min((now - begun).ns, budget_ns_);
      budget_at_ = now;
    }

    static void end() noexcept {
      part& me = *speaking;
      if (me.over_)
        return;
      me.over_ = true;
      // When a program ends again and again, its first end that nobody has read is the cause.
      me.keeps_ = !me.words().kept() || me.words().who != me.chip_.build();
      if (me.keeps_) {
        me.text_.say_first({}); // another program's: they lie where these go
        me.words().begin(me.chip_.build());
      }
    }
    // They stay kept when a computer has them: the watchdog may take the port a moment later, and
    // a terminal that is opened again shows nothing of before. The next program says them again.
    static void serve() noexcept { speaking->poll(); }
    static constexpr after_end ends{&end, &serve};
    static inline constinit part* speaking = nullptr;

    [[no_unique_address]] Chip chip_;
    rp2350::timer_clock<registers> clock_;
    controller usb_;
    usb_device::serial<> text_;
    usb_device::device<controller, usb_device::serial<>> device_;
    time::instant budget_at_{};                // when `say` held the core last
    std::int64_t budget_ns_ = longest_hold.ns; // for how long it still may, at that time
    // Once the program has read what is typed.
    bool (*hears_)(part&, bool) noexcept = nullptr;
    bool over_ = false, keeps_ = false; // the program has ended; what it says is kept
  };
};
template <const usb_device::identity& Who>
inline constexpr usb_text_t<Who> usb_text_as{};
inline constexpr usb_text_t<test_identity> usb_text{};

} // namespace vtr::pico2
