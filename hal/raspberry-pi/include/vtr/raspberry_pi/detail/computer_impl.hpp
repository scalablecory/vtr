// The bodies of computer.hpp. Its declarations and contracts are in `../computer.hpp`, which
// includes this file at its end.
#pragma once

#include <vtr/raspberry_pi/computer.hpp>

namespace vtr::raspberry_pi {

namespace detail {

// The chip's registers: 16 MiB from the first one on.
inline constexpr std::uint64_t registers_size = 0x100'0000;

template <class Computer>
void firmware_questions<Computer>::ask(one& which, answer_waiter& who) noexcept {
  auto& mailbox = computer_->firmware().channel();
  if (!seat_.linked()) {
    // Without the interrupt an answer is seen at the next look, and is not lost.
    (void)computer_->take(seat_, *this, mailbox_interrupt);
    mailbox.interrupt(true);
    stop_ = [](firmware_questions& self) noexcept {
      self.computer_->firmware().channel().interrupt(false);
      const time::instant end = self.computer_->time().now();
      bool out = false;
      self.each([&](one& each) { out |= each.asked.out(end); });
      return out;
    };
  }
  const time::instant now = computer_->time().now();
  which.waiting.push_back(who);
  which.asked.ask(now);
  which.asked.send(mailbox, now);
}

// Everybody who waits for it gets the answer, and is resumed by the executor.
template <class Computer>
bool firmware_questions<Computer>::tell(one& which) noexcept {
  while (answer_waiter* who = which.waiting.pop_front()) {
    who->answer = which.asked.answer();
    computer_->time().post(who->node);
  }
  return true;
}

template <class Computer>
bool firmware_questions<Computer>::poll() noexcept {
  auto& mailbox = computer_->firmware().channel();
  const time::instant now = computer_->time().now();
  bool any = false;
  // A blocking call of a part took messages out of the mailbox: an answer may be among them.
  if (const std::uint64_t dropped = mailbox.foreign(); dropped != dropped_) {
    dropped_ = dropped;
    each([&](one& which) { any |= which.asked.look(now) && tell(which); });
  }
  if (rests_ && now >= rests_until_) {
    rests_ = false;
    mailbox.interrupt(true);
  }
  for (unsigned taken = 0; !rests_; ++taken) {
    const auto message = mailbox.take();
    if (!message)
      break;
    if (taken == most_messages) {
      rests_ = true;
      rests_until_ = now + look_period;
      mailbox.interrupt(false);
    }
    each([&](one& which) {
      any |= *message == which.asked.message() && which.asked.look(now) && tell(which);
    });
  }
  each([&](one& which) {
    which.asked.send(mailbox, now);
    any |= which.asked.expire(now) && tell(which);
  });
  return any;
}

template <class Computer>
time::instant firmware_questions<Computer>::next_deadline() noexcept {
  const time::instant now = computer_->time().now();
  time::instant due = rests_ ? rests_until_ : time::instant::max();
  each([&](one& which) {
    if (!which.asked.asked())
      return;
    const time::instant look =
        which.asked.begins() > now ? which.asked.begins() : now + look_period;
    const time::instant at = look < which.asked.end() ? look : which.asked.end();
    if (at < due)
      due = at;
  });
  return due;
}

} // namespace detail

template <class StartUp>
template <class... Args>
computer<StartUp>::computer(Args&&... args)
    : begun(std::forward<Args>(args)...),
      board_type(pi3, begun::time_, chip::make(begun::start_up_)) {
  const volatile void* at = begun::start_up_.map_registers(pi3.registers, detail::registers_size);
  if (reinterpret_cast<std::uintptr_t>(at) != pi3.registers)
    vtr::raise<vtr::invalid_argument>(start_up_error::no_registers);
}

template <class StartUp>
computer<StartUp>::~computer() {
  if (questions_.stop() || this->firmware().channel().abandoned())
    vtr::panic("pi::computer: it is destroyed while the firmware still owes it an answer");
}

template <class StartUp>
template <class Part>
bool computer<StartUp>::take(seat& place, Part& part, interrupt which) noexcept {
  if (place.linked())
    return true;
  unsigned line = 0;
  while (line < bound_ && lines_[line] != which)
    ++line;
  bool served = line < bound_;
  if (!served && bound_ < most_lines &&
      begun::start_up_.bind(interrupts_, which.bank, which.number, line)) {
    lines_[bound_++] = which;
    served = true;
  }
  seats_.for_each([&](const seat& other) {
    if (served && other.line_ == line)
      vtr::panic("pi::computer: two parts for one device");
  });
  place.line_ = served ? line : most_lines;
  place.part_ = &part;
  place.idle_ = 0;
  place.round_ = round_;
  place.poll_ = [](void* p) noexcept -> bool { return static_cast<Part*>(p)->poll(); };
  place.due_ = [](void* p) noexcept -> time::instant {
    if constexpr (exec::tells_deadline<Part>)
      return static_cast<Part*>(p)->next_deadline();
    else
      return time::instant::max();
  };
  seats_.push_back(place);
  if (served)
    StartUp::open(line);
  return served;
}

template <class StartUp>
seat* computer<StartUp>::not_polled() noexcept {
  for (seat& each : seats_)
    if (each.round_ != round_)
      return &each;
  return nullptr;
}

// A part's poll may end others, or start them: so the list is not walked, but asked again.
template <class StartUp>
bool computer<StartUp>::poll() noexcept {
  bool any = interrupts_.poll();
  ++round_;
  while (seat* const place = not_polled()) {
    place->round_ = round_;
    // Asked before the part is, so that an interrupt that comes meanwhile is for the next round.
    const unsigned line = place->line_;
    const bool raised = line < most_lines && interrupts_.wait(line).await_ready();
    const bool served = place->poll_(place->part_);
#ifdef VTR_DEBUG_CHECKS
    place->idle_ = raised && !served ? place->idle_ + 1 : 0;
    if (place->idle_ > exec::basic_interrupt_source<StartUp>::max_raised_in_a_row)
      vtr::panic(
          "pi::computer: a part's interrupt comes again and again, and it has nothing to do");
#endif
    if (raised)
      StartUp::open(line);
    any |= raised || served;
  }
  return any;
}

template <class StartUp>
time::instant computer<StartUp>::next_deadline() noexcept {
  time::instant due = time::instant::max();
  for (const seat& each : seats_)
    if (const time::instant at = each.due_(each.part_); at < due)
      due = at;
  return due;
}

} // namespace vtr::raspberry_pi
