// The bodies of serial::port (port.hpp).
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/serial/port.hpp>

namespace vtr::serial {

// The wait for a line, which holds nothing but its place at the port. Destroyed before it ends, it
// leaves the port, and the line stays there.
template <receiver Uart, std::size_t Characters>
template <bool Stops>
class [[nodiscard]] port<Uart, Characters>::next_line : waiter {
public:
  next_line(port& from, std::span<char> room, io::cancel_token stop) noexcept
      : port_(&from), stop_(stop) {
    this->room = room;
  }
  next_line(const next_line&) = delete;
  next_line& operator=(const next_line&) = delete;
  ~next_line() {
    if (port_->waiter_ == this)
      port_->waiter_ = nullptr;
  }

  bool await_ready() noexcept {
    if (port_->waiter_ != nullptr)
      vtr::panic("serial::port: two tasks wait for a line");
    if constexpr (Stops) {
      this->canceled = stop_.requested();
      if (this->canceled)
        return true;
    }
    this->size = port_->give(this->room);
    return this->size.has_value() || !port_->listening_;
  }
  void await_suspend(std::coroutine_handle<> task) noexcept {
    this->task = task;
    port_->waiter_ = this;
    if constexpr (Stops) {
      told_.whom = this;
      (void)stop_.register_callback(told_, [](io::cancel_registration* self) noexcept {
        static_cast<told*>(self)->whom->canceled = true;
      });
    }
  }
  // The line, in the caller's room.
  std::conditional_t<Stops, std::optional<std::string_view>, std::string_view> await_resume() {
    if constexpr (Stops)
      if (this->canceled)
        return std::nullopt;
    if (!this->size)
      vtr::raise<vtr::state_conflict>(vtr::errc::closed);
    return std::string_view(this->room.data(), *this->size);
  }

private:
  struct told : io::cancel_registration {
    waiter* whom = nullptr;
  };
  struct never {};

  port* port_;
  io::cancel_token stop_;
  [[no_unique_address]] std::conditional_t<Stops, told, never> told_{};
};

template <receiver Uart, std::size_t Characters>
port<Uart, Characters>::~port() {
  VTR_ASSERT(waiter_ == nullptr);
  if (listening_)
    uart_.listen(false);
}

template <receiver Uart, std::size_t Characters>
auto port<Uart, Characters>::read_line(std::span<char> room) noexcept -> next_line<false> {
  return next_line<false>(*this, room, {});
}

template <receiver Uart, std::size_t Characters>
auto port<Uart, Characters>::read_line(std::span<char> room, io::cancel_token stop) noexcept
    -> next_line<true> {
  return next_line<true>(*this, room, stop);
}

template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::start(line_rules rules) noexcept {
  if (listening_)
    return;
  tail_ = line_ = whole_; // a line that stop() cut is none
  after_cr_ = dropping_ = false;
  settling_ = listening_ = true;
  pause_ = line_pause(uart_.baud());
  if (pause_ < rules.pause)
    pause_ = rules.pause;
  silence_ = rules.silence;
  uart_.listen(true);
  // What waits came at a time that nobody knows, and there may have been more of it.
  bool waited = false;
  for (unsigned taken = 0; taken < most_at_once && uart_.take(); ++taken)
    waited = true;
  last_ = clock_.now();
  settled_ = last_ + line_pause(uart_.baud());
  if (waited) {
    settling_ = false; // the line that is on its way goes, however late its end comes
    drop(stats_.lost);
  }
}

template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::stop() noexcept {
  if (!listening_)
    return;
  uart_.listen(false);
  listening_ = settling_ = false;
  (void)resume_waiter();
}

template <receiver Uart, std::size_t Characters>
bool port<Uart, Characters>::poll() noexcept {
  if (!listening_)
    return resume_waiter();
  bool any = false, empty = false;
  time::instant now{};
  for (unsigned taken = 0; taken < most_at_once && !empty; ++taken) {
    const std::optional<character> got = uart_.take();
    if (!any)
      now = clock_.now(); // after the UART was asked: a silence is as long as it says at least
    any |= got.has_value();
    if (!got)
      empty = true;
    else if (got->what == flaw::none)
      add(got->value, now);
    else if (got->placed)
      drop(reason_of(got->what));
    else
      doubt_all(reason_of(got->what));
    if (got)
      last_ = now;
  }
  if (empty)
    whole_ = line_;
  if (empty && tail_ != line_ && now - last_ >= pause_)
    drop(stats_.unfinished); // it is told now, and not when something comes
  if (settling_ && !any && now >= settled_)
    settling_ = false; // the line was silent: what comes now begins a line
  const bool resumed = resume_waiter();
  return any || resumed;
}

template <receiver Uart, std::size_t Characters>
time::instant port<Uart, Characters>::next_deadline() const noexcept {
  if (waiter_ != nullptr && waiter_->canceled)
    return time::instant{}; // at once
  if (settling_)
    return settled_;
  return listening_ && tail_ != line_ ? last_ + pause_ : time::instant::max();
}

template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::add(char c, time::instant now) noexcept {
  const bool ends = c == '\r' || (c == '\n' && !after_cr_);
  const bool rest_of_end = c == '\n' && after_cr_;
  after_cr_ = c == '\r';
  if (rest_of_end)
    return;
  if (settling_) {
    settling_ = false;
    if (!ends) // else nothing of it came: the next one is whole
      drop(stats_.cut);
  }
  const time::duration silent = now - last_;
  if (tail_ != line_) {
    if (silent >= pause_)
      drop(stats_.unfinished);
  } else if (!ends && silence_.ns > 0 && silent >= silence_) {
    drop(stats_.cut);
  }
  if (ends)
    end_line();
  else if (!dropping_)
    store(c);
}

template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::end_line() noexcept {
  if (!dropping_ && tail_ != line_)
    store('\n');
  dropping_ = false; // also when there was no room for the end
  line_ = tail_;
}

template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::store(char c) noexcept {
  if (tail_ - head_ == Characters) {
    drop(line_ == head_ ? stats_.too_long : stats_.no_room);
    return;
  }
  kept_[tail_++ % Characters] = c;
}

// Drops the line that is coming, to its end. It is counted once, by what happened first.
template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::drop(std::uint64_t& reason) noexcept {
  if (!dropping_)
    ++reason;
  dropping_ = true;
  tail_ = line_;
}

// The flaw is somewhere in this batch: none of its lines is given.
template <receiver Uart, std::size_t Characters>
void port<Uart, Characters>::doubt_all(std::uint64_t& reason) noexcept {
  if (line_ != whole_)
    dropping_ = false; // whole lines go, whatever the one that is coming was dropped for
  line_ = whole_;
  drop(reason);
}

template <receiver Uart, std::size_t Characters>
std::uint64_t& port<Uart, Characters>::reason_of(flaw what) noexcept {
  settling_ = false; // the line was not silent: it is dropped to its end
  after_cr_ = false;
  return what == flaw::lost ? stats_.lost : stats_.damaged;
}

// The oldest whole line that fits, in `room`; those before it that do not are dropped.
template <receiver Uart, std::size_t Characters>
std::optional<std::size_t> port<Uart, Characters>::give(std::span<char> room) noexcept {
  while (head_ != whole_) {
    std::size_t size = 0;
    for (char c = 0; (c = kept_[head_++ % Characters]) != '\n'; ++size)
      if (size < room.size())
        room[size] = c;
    if (size <= room.size()) {
      ++stats_.lines;
      return size;
    }
    ++stats_.too_long;
  }
  return std::nullopt;
}

// The last thing that a call does: the task may do anything, but destroy the port.
template <receiver Uart, std::size_t Characters>
bool port<Uart, Characters>::resume_waiter() noexcept {
  waiter* const who = waiter_;
  if (who == nullptr)
    return false;
  if (!who->canceled)
    who->size = give(who->room);
  if (!who->canceled && !who->size && listening_)
    return false;
  waiter_ = nullptr;
  who->task.resume();
  return true;
}

} // namespace vtr::serial
