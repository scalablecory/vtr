// The chip's watchdog: it starts the board anew when the program no longer says that it is well.
// `watchdog` (decision 0276).
//
//   static pico::computer computer(pico::watchdog, ...);
//   auto [dog, ...] = computer.start();
//   for (;;) {
//     dog.start(seconds(8)); // the board starts anew if this does not come round in time
//     co_await ...
//   }
//
// Call it in the task whose work matters, and in that one alone. Then a task that waits for ever
// is noticed too, and not only a program that stands still. **Two tasks that both start it hide
// each other's hang**: one of them is enough to keep the board going. Nothing else calls it:
// `computer.run` does not. Before the first call nothing is watched.
//
// The board begins again, and the program starts from its main. Until its start-up runs each pin
// goes on driving the level that it had at that instant; then it has the one of the list
// (rest.hpp). A panic is seen for as long as the time that was left, and then the board starts
// anew as well. So it does after a return from main.
//
// **It does not help when the board's crystal dies**: its count comes from the crystal, as the
// program's timers do. Then the program sleeps for ever, its pins as it left them.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/watchdog.hpp>
#include <vtr/time/time.hpp>

namespace vtr::pico2 {

// What computer::start() throws for the watchdog (start_error.hpp).
enum class watchdog_error : std::uint8_t { no_tick = 8 };
constexpr auto errors_of(watchdog_error) noexcept {
  return vtr::list_errors<watchdog_error>(
      "pico2 watchdog", {{watchdog_error::no_tick, "the watchdog's clock does not tick"}});
}

// The type of `watchdog`.
struct watchdog_t : wiring {
  // What start() gives for it.
  template <class Chip>
  class part {
  public:
    explicit part(const Chip& chip) noexcept
        : dog_(chip.at(rp2350::base::watchdog), chip.at(rp2350::base::psm),
               chip.at(rp2350::base::ticks)) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;

    // The board starts anew after `limit`, unless this is called again before, or stop(). Panics
    // for a time that is not positive or longer than the chip can count, 16.7 seconds.
    void start(time::duration limit) noexcept {
      constexpr std::int64_t most = std::int64_t{rp2350::watchdog_max_us} * 1000;
      if (limit.ns <= 0 || limit.ns > most ||
          !dog_.start(static_cast<std::uint32_t>((limit.ns + 999) / 1000)))
        vtr::panic("pico2: the watchdog takes a time of up to 16.7 seconds");
    }
    // It does nothing until the next start(). The computer's end does this too.
    void stop() noexcept { dog_.stop(); }
    // Whether the program runs because the watchdog started the board anew. **Do not take it alone
    // for a hang**: the boot ROM restarts the board by the watchdog too, as after a new program
    // was copied to it, and what it leaves here then has not been seen on a board.
    [[nodiscard]] bool started_the_board() noexcept { return dog_.started_the_chip(); }

    // For the computer only (parts.hpp).
    static void first() noexcept {}
    template <class... Wires>
    void start(basic_computer<Chip, Wires...>&) {
      if (!dog_.prepare(rp2350::plan_12mhz.xin_hz / 1'000'000))
        detail::refuse(watchdog_error::no_tick);
    }
    static bool poll() noexcept { return false; }

  private:
    rp2350::watchdog<typename Chip::registers> dog_;
  };
};
inline constexpr watchdog_t watchdog{};

} // namespace vtr::pico2
