// The bodies of serial::port's write() and ask() (port.hpp). A program that calls neither has
// nothing of them.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/serial/port.hpp>

namespace vtr::serial {

// Behind all others that are there, until it goes, also when its task is destroyed.
template <receiver Uart, std::size_t Characters>
class port<Uart, Characters>::turn : place {
public:
  explicit turn(port& of) noexcept : port_(&of) {
    this->closed = !of.listening_;
    place** end = &of.first_;
    while (*end != nullptr)
      end = &(*end)->next;
    *end = this;
  }
  turn(const turn&) = delete;
  turn& operator=(const turn&) = delete;
  ~turn() {
    place** at = &port_->first_;
    while (*at != this)
      at = &(*at)->next;
    *at = this->next;
  }

  [[nodiscard]] bool has_come() const noexcept { return port_->first_ == this; }
  // Throws: `state_conflict` (closed) once the port was stopped.
  void check() const {
    if (this->closed)
      vtr::raise<vtr::state_conflict>(vtr::errc::closed);
  }

private:
  port* port_;
};

template <receiver Uart, std::size_t Characters>
template <class Result, class Reply, io::timer_service Time>
auto port<Uart, Characters>::exchange(Time& time, std::string_view text, io::cancel_token stop,
                                      Reply reply) -> task<Result> {
  constexpr bool asks = std::same_as<Reply, answer>;
  // A UART holds as many as this at most (sender.hpp).
  constexpr std::int64_t most_held = 128;
  // After so many it is looked at again. The smallest UART holds eight, one of them is on the wire,
  // and most wires send ten bits for a character, not eleven: none runs empty between two looks.
  constexpr std::int64_t each_look = 6;
  // Who waits for its turn looks no more often than this: a question before it may take seconds.
  constexpr time::duration least_wait = time::milliseconds(1);

  turn mine(*this);
  mine.check();
  const std::uint32_t baud = uart_.baud();
  const time::duration look = std::max(sending_time(baud, each_look), least_wait);
  while (!mine.has_come()) {
    const auto slept = co_await time.sleep_until(time.now() + look, stop);
    mine.check();
    if constexpr (std::same_as<Result, bool>)
      if (!slept.has_value())
        co_return false;
  }
  if constexpr (asks) {
    // Sooner the answer would be taken for a line that had begun before the start. The port's own
    // look ends that, so it is waited for.
    while (settling_) {
      (void)co_await time.sleep_until(std::max(settled(), time.now() + look), stop);
      mine.check();
    }
    if (waiter_ != nullptr && !waiter_->canceled)
      vtr::panic("serial: ask() while another task waits for a line");
    // What is here by now is no answer.
    if (tail_ != line_)
      drop(stats_.cut);
    head_ = whole_ = line_;
  }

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
    mine.check();
    if constexpr (std::same_as<Result, bool>)
      if (!slept.has_value())
        co_return false;
  }
  if constexpr (asks) {
    io::cancel_source late;
    const typename Time::deadline bound(time, late, time.now() + reply.patience);
    co_return co_await read_line(reply.room, late.token());
  } else if constexpr (std::same_as<Result, bool>) {
    co_return true;
  }
}

template <receiver Uart, std::size_t Characters>
template <io::timer_service Time>
task<void> port<Uart, Characters>::write(Time& time, std::string_view text)
  requires sender<Uart>
{
  return exchange<void>(time, text, {}, no_answer{});
}

template <receiver Uart, std::size_t Characters>
template <io::timer_service Time>
task<bool> port<Uart, Characters>::write(Time& time, std::string_view text, io::cancel_token stop)
  requires sender<Uart>
{
  return exchange<bool>(time, text, stop, no_answer{});
}

template <receiver Uart, std::size_t Characters>
template <io::timer_service Time>
task<std::optional<std::string_view>>
port<Uart, Characters>::ask(Time& time, std::string_view question, std::span<char> room,
                            time::duration patience)
  requires sender<Uart>
{
  return exchange<std::optional<std::string_view>>(time, question, {}, answer{room, patience});
}

} // namespace vtr::serial
