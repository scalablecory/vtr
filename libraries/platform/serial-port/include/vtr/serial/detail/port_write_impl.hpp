// The bodies of serial::port's write() and ask() (port.hpp). A program that calls neither has
// nothing of them.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/serial/port.hpp>

namespace vtr::serial {

// Counts a task that uses the port, until it has ended or is destroyed.
template <receiver Uart, std::size_t Characters>
class port<Uart, Characters>::caller {
public:
  explicit caller(port& of) noexcept : port_(&of) {
    if (++port_->callers_ == 0) [[unlikely]]
      vtr::panic("serial: more than 255 tasks write to one port");
  }
  caller(const caller&) = delete;
  caller& operator=(const caller&) = delete;
  ~caller() { --port_->callers_; }

private:
  port* port_;
};

// The port's sending side is one write's until this goes, also when its task is destroyed.
template <receiver Uart, std::size_t Characters>
class port<Uart, Characters>::turn {
public:
  explicit turn(port& of) noexcept : port_(&of) { port_->writing_ = true; }
  turn(const turn&) = delete;
  turn& operator=(const turn&) = delete;
  ~turn() { port_->writing_ = false; }

private:
  port* port_;
};

template <receiver Uart, std::size_t Characters>
template <bool Stops, io::timer_service Time>
auto port<Uart, Characters>::send_all(Time& time, std::string_view text, io::cancel_token stop)
    -> task<std::conditional_t<Stops, bool, void>> {
  // A UART holds as many as this at most, of this text and of what somebody put() before it.
  constexpr std::int64_t most_held = 128;
  // After so many it is looked at again. The smallest UART holds eight, one of them is on the wire,
  // and most wires send ten bits for a character, not eleven: none runs empty between two looks.
  constexpr std::int64_t each_look = 6;
  const caller here(*this);
  const std::uint32_t baud = uart_.baud();
  const std::uint8_t started = starts_; // another one after a start(), which may empty the UART

  // One text after another. Who has just written and writes again lets those go first that wait.
  for (bool waited = false; listening_ && started == starts_ && (writing_ || (wanted_ && !waited));
       waited = true) {
    wanted_ = true;
    const auto slept = co_await time.sleep_until(time.now() + sending_time(baud, each_look), stop);
    if constexpr (Stops)
      if (!slept.has_value())
        co_return false;
  }
  if (!listening_ || started != starts_)
    vtr::raise<vtr::state_conflict>(vtr::errc::closed);
  wanted_ = false;
  const turn mine(*this);

  const time::duration longest = sending_time(baud, most_held) + line_pause(baud);
  time::instant last = time.now(); // when the UART last took a character
  for (std::size_t given = 0;;) {
    const std::size_t before = given;
    while (given != text.size() && given - before < most_at_once && uart_.room())
      uart_.send(text[given++]);
    if (given == text.size() && uart_.drained())
      break;
    const time::instant now = time.now();
    if (given != before)
      last = now;
    else if (now - last >= longest)
      vtr::raise<vtr::io_failure>(write_error::stands_still);
    // Of the last ones it is known that as many wait as were given just now; then one by one.
    const std::int64_t wait =
        given != text.size()
            ? each_look
            : std::clamp<std::int64_t>(static_cast<std::int64_t>(given - before), 1, each_look);
    const auto slept = co_await time.sleep_until(now + sending_time(baud, wait), stop);
    if (!listening_ || started != starts_)
      vtr::raise<vtr::state_conflict>(vtr::errc::closed);
    if constexpr (Stops)
      if (!slept.has_value())
        co_return false;
  }
  if constexpr (Stops)
    co_return true;
}

template <receiver Uart, std::size_t Characters>
template <io::timer_service Time>
task<void> port<Uart, Characters>::write(Time& time, std::string_view text)
  requires sender<Uart>
{
  return send_all<false>(time, text, {});
}

template <receiver Uart, std::size_t Characters>
template <io::timer_service Time>
task<bool> port<Uart, Characters>::write(Time& time, std::string_view text, io::cancel_token stop)
  requires sender<Uart>
{
  return send_all<true>(time, text, stop);
}

template <receiver Uart, std::size_t Characters>
template <io::timer_service Time>
task<std::optional<std::string_view>>
port<Uart, Characters>::ask(Time& time, std::string_view question, std::span<char> room,
                            time::duration patience)
  requires sender<Uart>
{
  const caller here(*this);
  // Sooner the answer would be taken for a line that had begun before the start.
  while (listening_ && settling_ && time.now() < settled_)
    (void)co_await time.sleep_until(settled_, io::cancel_token{});
  // What is here by now is no answer.
  if (tail_ != line_)
    drop(stats_.cut);
  head_ = whole_ = line_;
  co_await send_all<false>(time, question, {});
  io::cancel_source late;
  const typename Time::deadline bound(time, late, time.now() + patience);
  co_return co_await read_line(room, late.token());
}

} // namespace vtr::serial
