// What every serial::receiver promises (receiver.hpp), as cases over a rig: the receiver and the
// wire before it. For the tests of a UART's driver over its register model.
//
//   struct my_rig {
//     static constexpr std::size_t depth = 32;     // characters that the UART holds
//     auto& uart();                                // the receiver, its baud rate set
//     void arrives(char c);                        // a good character, lost when the UART is full
//     bool raised();                               // whether it interrupts
//     // Optional:
//     void arrives_late(char c);                   // just after the UART was seen to be empty
//     void arrives_damaged(char c);
//     void arrives_break();
//     void arrives_before_it_is_set_up(char c);    // then its baud rate is set again
//     void set_up();                               // its baud rate is set again
//   };
//   CHECK_EQ(serial::testing::broken_promise<my_rig>(), "");
//
// And what a serial::sender promises (sender.hpp), when the rig has these too:
//
//     void passes();                               // the time of one character on the wire
//     std::string out();                           // the characters whose last bit has left the
//     pin
//   CHECK_EQ(serial::testing::broken_sender_promise<my_rig>(), "");
//
// Each case has a rig of its own.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vtr/serial/receiver.hpp>
#include <vtr/serial/sender.hpp>

namespace vtr::serial::testing {

// Everything that a receiver has, up to "nothing".
struct batch {
  std::string values;     // of the characters that are good
  unsigned placed = 0;    // flaws at a place
  unsigned unplaced = 0;  // and without one
  flaw what = flaw::none; // the last of them
  bool ends = false;      // it said "nothing", and does not interrupt after that
  bool early = false;     // a character came after a flaw without a place

  [[nodiscard]] unsigned flaws() const noexcept { return placed + unplaced; }
};

// Takes them.
template <class Rig>
batch take_all(Rig& rig) {
  batch all;
  for (int more = 0; more < 1000; ++more) {
    const auto got = rig.uart().take();
    if (!got) {
      all.ends = !rig.raised();
      return all;
    }
    all.early |= got->placed && all.unplaced != 0;
    if (got->what == flaw::none) {
      all.values += got->value;
    } else {
      all.what = got->what;
      ++(got->placed ? all.placed : all.unplaced);
    }
  }
  return all;
}

namespace detail {

template <class Rig>
std::string_view order_broken() {
  Rig rig;
  rig.uart().listen(true);
  if (rig.raised())
    return "an empty UART does not interrupt";
  if (const batch all = take_all(rig); !all.ends || !all.values.empty() || all.flaws() != 0)
    return "an empty UART has nothing";
  for (const std::string_view text : {"a", "bc", "\xff\r\n"}) {
    for (const char c : text)
      rig.arrives(c);
    if (!rig.raised())
      return "a character interrupts, also after a \"nothing\"";
    const batch all = take_all(rig);
    if (all.values != text || all.flaws() != 0)
      return "characters come in their order";
    if (!all.ends)
      return "\"nothing\" comes after them, and the interrupt is gone";
  }
  return {};
}

template <class Rig>
std::string_view listening_broken() {
  Rig rig;
  if (rig.uart().baud() == 0)
    return "it knows the baud rate that it was set to";
  rig.arrives('0');
  if (rig.raised())
    return "who has not listened yet is not interrupted";
  rig.uart().listen(true);
  if (take_all(rig).values != "0")
    return "what came before is kept";
  rig.uart().listen(false);
  rig.arrives('a');
  if (rig.raised())
    return "who does not listen is not interrupted";
  rig.uart().listen(true);
  if (take_all(rig).values != "a")
    return "what came before is kept";
  rig.arrives('b');
  return rig.raised() ? "" : "who listens again is interrupted";
}

// What happens while nobody listens is told to who listens next, also when `set_up` comes between.
template <class Rig, class Fault>
std::string_view away_broken(Fault fault, flaw what, bool set_up) {
  Rig rig;
  rig.uart().listen(true);
  rig.uart().listen(false);
  fault(rig);
  if constexpr (requires { rig.set_up(); })
    if (set_up) {
      rig.set_up();
      what = flaw::none; // it may have thrown the damaged one away
      rig.arrives('a');
      if (rig.raised())
        return "who has not listened yet is not interrupted";
    }
  rig.uart().listen(true);
  const batch all = take_all(rig);
  if (all.flaws() == 0 || (what != flaw::none && all.what != what) || !all.ends)
    return "a fault while nobody listens is told";
  rig.arrives('b');
  if (!rig.raised())
    return "who listens again is interrupted";
  const batch next = take_all(rig);
  return next.values == "b" && next.flaws() == 0 ? "" : "a fault while nobody listens is told once";
}

template <class Rig>
std::string_view away_broken() {
  std::string_view broken;
  for (const bool set_up : {false, true}) {
    if (broken.empty())
      broken = away_broken<Rig>(
          [](Rig& rig) {
            for (std::size_t i = 0; i < Rig::depth + 5; ++i)
              rig.arrives('a');
          },
          flaw::lost, set_up);
    if constexpr (requires(Rig rig) { rig.arrives_damaged('a'); })
      if (broken.empty())
        broken =
            away_broken<Rig>([](Rig& rig) { rig.arrives_damaged('a'); }, flaw::damaged, set_up);
  }
  return broken;
}

template <class Rig>
std::string_view loss_broken(std::size_t gone) {
  Rig rig;
  rig.uart().listen(true);
  for (int round = 0; round < 2; ++round) {
    for (std::size_t i = 0; i < Rig::depth + gone; ++i)
      rig.arrives('a');
    const batch all = take_all(rig);
    if (all.flaws() != 1 || all.what != flaw::lost)
      return "characters that are lost are told, once";
    if (all.values.size() + all.placed < Rig::depth || !all.ends)
      return "what the UART held is given";
    if (all.early)
      return "a flaw without a place is told when the UART is empty";
    rig.arrives('b');
    if (const batch next = take_all(rig); next.values != "b" || next.flaws() != 0)
      return "a loss is told before \"nothing\", not after";
  }
  for (std::size_t i = 0; i < Rig::depth; ++i)
    rig.arrives('a');
  if (const batch all = take_all(rig); all.flaws() != 0 || all.values.size() != Rig::depth)
    return "a full UART has lost nothing";
  return {};
}

template <class Rig>
std::string_view last_look_broken() {
  Rig rig;
  rig.uart().listen(true);
  rig.arrives('a');
  rig.arrives_late('b');
  std::string got = take_all(rig).values;
  if (rig.raised())
    got += take_all(rig).values;
  if (got != "ab")
    return "a character that comes at the last look is given, or interrupts";
  rig.arrives('c');
  return rig.raised() ? "" : "the interrupt comes again after that";
}

template <class Rig>
std::string_view damage_broken() {
  Rig rig;
  rig.uart().listen(true);
  rig.arrives('a');
  rig.arrives_damaged('b');
  rig.arrives('c');
  const batch all = take_all(rig);
  if (all.flaws() != 1 || all.what != flaw::damaged || !all.ends)
    return "a damaged character is told";
  if (all.early)
    return "a flaw without a place is told when the UART is empty";
  if (all.placed == 1 && all.values != "ac")
    return "a damaged character is not given as a good one";
  rig.arrives('d');
  if (const batch next = take_all(rig); next.values != "d" || next.flaws() != 0)
    return "a damaged character is told once";
  return {};
}

template <class Rig>
std::string_view break_broken() {
  Rig rig;
  rig.uart().listen(true);
  rig.arrives('a');
  rig.arrives_break();
  rig.arrives('b');
  const batch all = take_all(rig);
  if (all.placed != 1 || all.what != flaw::line_break || all.values != "ab" || !all.ends)
    return "a BREAK is told, at its place";
  return {};
}

template <class Rig>
std::string_view setting_up_broken() {
  Rig rig;
  rig.arrives_before_it_is_set_up('1');
  rig.uart().listen(true);
  batch all = take_all(rig);
  if (all.values != "1" && all.what != flaw::lost)
    return "a character that the setting up throws away is told as lost";
  rig.arrives('2');
  all = take_all(rig);
  return all.values == "2" && all.flaws() == 0 ? "" : "that is told once";
}

template <class Rig>
std::string_view sending_broken() {
  Rig rig;
  auto& uart = rig.uart();
  uart.listen(true);
  if (!uart.drained() || !uart.room())
    return "a UART that was given nothing is drained, and has room";
  std::string given;
  for (int round = 0; round < 2; ++round) { // full, then with one more behind that
    while (uart.room()) {
      if (given.size() == 5000)
        return "a UART that sends nothing is full at some time";
      given += static_cast<char>('a' + given.size() % 26);
      uart.send(given.back());
    }
    if (uart.drained())
      return "what was given is not out at once";
    if (round == 0) {
      rig.passes();
      rig.passes();
      if (!uart.room())
        return "there is room again when one is out";
    }
  }
  if (rig.raised())
    return "sending does not interrupt";
  for (std::size_t steps = 0; !uart.drained(); ++steps) {
    if (steps == given.size() + 2)
      return "it is drained when the last one is out";
    rig.passes();
  }
  if (rig.out().size() < given.size())
    return "it is not drained while the last one is on the wire";
  return rig.out() == given ? "" : "all of them go out, in their order";
}

// Whoever sends reads registers that may forget what the receiver has to tell.
template <class Rig>
std::string_view sending_hides() {
  Rig rig;
  rig.uart().listen(true);
  for (std::size_t i = 0; i < Rig::depth + 1; ++i)
    rig.arrives('a');
  (void)rig.uart().drained();
  if (take_all(rig).what != flaw::lost)
    return "a loss that the sender's look came upon is told";
  for (std::size_t i = 0; i < Rig::depth + 1; ++i)
    rig.arrives('a');
  if (rig.uart().room())
    rig.uart().send('x');
  return take_all(rig).what == flaw::lost ? "" : "a loss that the sender's look came upon is told";
}

} // namespace detail

// The first promise of a sender that is not kept, or nothing.
template <class Rig>
std::string_view broken_sender_promise() {
  const std::string_view broken = detail::sending_broken<Rig>();
  return broken.empty() ? detail::sending_hides<Rig>() : broken;
}

// The first promise that is not kept, or nothing.
template <class Rig>
std::string_view broken_promise() {
  std::string_view broken = detail::order_broken<Rig>();
  if (broken.empty())
    broken = detail::listening_broken<Rig>();
  if (broken.empty())
    broken = detail::away_broken<Rig>();
  for (const std::size_t gone : {std::size_t{1}, std::size_t{5}})
    if (broken.empty())
      broken = detail::loss_broken<Rig>(gone);
  if constexpr (requires(Rig rig) { rig.arrives_late('a'); })
    if (broken.empty())
      broken = detail::last_look_broken<Rig>();
  if constexpr (requires(Rig rig) { rig.arrives_damaged('a'); })
    if (broken.empty())
      broken = detail::damage_broken<Rig>();
  if constexpr (requires(Rig rig) { rig.arrives_break(); })
    if (broken.empty())
      broken = detail::break_broken<Rig>();
  if constexpr (requires(Rig rig) { rig.arrives_before_it_is_set_up('a'); })
    if (broken.empty())
      broken = detail::setting_up_broken<Rig>();
  return broken;
}

} // namespace vtr::serial::testing
