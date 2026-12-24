// Contract suite for GPIO implementations (decision 0088): the simulated bank (sim.hpp)
// and, with their register models, the BCM2835 and RP1 drivers.
//
// Fixture requirements:
//   typename F::output_type; F::output_type& output();  // a digital_output pin
//   bool output_line();       // the level on that pin's line, seen from outside
//   typename F::input_type;  F::input_type& input();    // an edge_input pin
//   void drive_input(bool);   // the outside drives the input's line to a level
//   bool run(vtr::task<void>); // drives the implementation's poll() until the task ends
// Optional:
//   mux(), pads(): a pin_mux and a pad_control of the bank; pin_count(): its pins;
//   unsupported_pad(): a pad_config the bank refuses (pad cases need them, otherwise they
//   pass without checking);
//   level_interrupt(): whether the input's level interrupt is enabled in the hardware now
//   (checked where the input is a level_input; the level cases pass without checking where
//   it is not one).
// The output starts low and the input's line starts low and is not armed.
#pragma once

#include <iterator>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/io/testing/report.hpp>

namespace vtr::gpio::testing {

using io::testing::report;

namespace cases {

template <class F>
vtr::task<void> output_levels(F& f, report& r) {
  auto& o = f.output();
  o.write(true);
  VTR_CONTRACT(r, f.output_line());
  o.write(true); // writing the same level again changes nothing
  VTR_CONTRACT(r, f.output_line());
  o.write(false);
  VTR_CONTRACT(r, !f.output_line());
  co_return;
}

// A toggle inverts the line each time; an implementation without one passes.
template <class F>
vtr::task<void> toggle(F& f, report& r) {
  if constexpr (toggle_output<typename F::output_type>) {
    auto& o = f.output();
    o.write(false);
    o.toggle();
    VTR_CONTRACT(r, f.output_line());
    o.toggle();
    VTR_CONTRACT(r, !f.output_line());
  } else {
    (void)f;
    (void)r;
  }
  co_return;
}

template <class F>
vtr::task<void> input_follows(F& f, report& r) {
  f.drive_input(true);
  VTR_CONTRACT(r, f.input().read());
  f.drive_input(false);
  VTR_CONTRACT(r, !f.input().read());
  co_return;
}

template <class F>
vtr::task<void> drive_seq(F& f, bool level) {
  f.drive_input(level);
  co_return;
}
// Two levels in a row: `first`, then its inverse.
template <class F>
vtr::task<void> drive_pulse(F& f, bool first) {
  f.drive_input(first);
  f.drive_input(!first);
  co_return;
}

template <class F>
vtr::task<void> wait_into(F& f, result<edge_event>& out, io::cancel_token t = {}) {
  out = co_await f.input().wait_edge(t);
}

// Armed for rising edges: a rising edge completes the wait; a falling one alone does not.
template <class F>
vtr::task<void> rising_only(F& f, report& r) {
  auto& in = f.input();
  VTR_CONTRACT(r, in.arm(edge::rising).has_value());
  result<edge_event> ev{std::unexpected(error::fault)};
  co_await vtr::when_all(wait_into(f, ev), drive_seq(f, true));
  VTR_CONTRACT(r, ev.has_value() && ev->seen == edge::rising && ev->count >= 1);
  // The falling edge is not latched: the next wait completes only with the next rise.
  co_await vtr::when_all(wait_into(f, ev), drive_pulse(f, false));
  VTR_CONTRACT(r, ev.has_value() && ev->seen == edge::rising);
  in.disarm();
  f.drive_input(false);
}

template <class F>
vtr::task<void> falling_only(F& f, report& r) {
  auto& in = f.input();
  f.drive_input(true);
  VTR_CONTRACT(r, in.arm(edge::falling).has_value());
  result<edge_event> ev{std::unexpected(error::fault)};
  co_await vtr::when_all(wait_into(f, ev), drive_seq(f, false));
  VTR_CONTRACT(r, ev.has_value() && ev->seen == edge::falling && ev->count >= 1);
  in.disarm();
}

// Edges that come before the wait are latched and reported, not lost, and several of
// both kinds coalesce into one completion.
template <class F>
vtr::task<void> latched_before_wait(F& f, report& r) {
  auto& in = f.input();
  VTR_CONTRACT(r, in.arm(edge::both).has_value());
  f.drive_input(true);
  f.drive_input(false);
  f.drive_input(true);
  f.drive_input(false);
  // run() has polled at most between the cases; give the implementation a poll by
  // waiting: the latched edges complete the wait (at once or at its next poll).
  auto ev = co_await in.wait_edge();
  VTR_CONTRACT(r, ev.has_value() && ev->seen == edge::both && ev->count >= 1);
  in.disarm();
}

// Arming discards what was latched before it.
template <class F>
vtr::task<void> arm_discards_earlier(F& f, report& r) {
  auto& in = f.input();
  VTR_CONTRACT(r, in.arm(edge::both).has_value());
  f.drive_input(true);
  f.drive_input(false);
  VTR_CONTRACT(r, in.arm(edge::both).has_value()); // re-armed: the two edges are gone
  result<edge_event> ev{std::unexpected(error::fault)};
  co_await vtr::when_all(wait_into(f, ev), drive_seq(f, true));
  VTR_CONTRACT(r, ev.has_value() && ev->seen == edge::rising); // the falling one was before
  in.disarm();
  f.drive_input(false);
}

template <class F>
vtr::task<void> not_armed(F& f, report& r) {
  f.input().disarm();
  auto ev = co_await f.input().wait_edge();
  VTR_CONTRACT(r, !ev && ev.error() == error::not_armed);
}

template <class F>
vtr::task<void> second_waiter(F& f, result<edge_event>& out) {
  out = co_await f.input().wait_edge();
}
template <class F>
vtr::task<void> second_then_edge(F& f, result<edge_event>& second) {
  co_await second_waiter(f, second);
  f.drive_input(true);
}

// A second task waiting on the same pin is refused with busy; the first still gets its
// edge.
template <class F>
vtr::task<void> one_waiter(F& f, report& r) {
  auto& in = f.input();
  VTR_CONTRACT(r, in.arm(edge::rising).has_value());
  result<edge_event> first{std::unexpected(error::fault)}, second{std::unexpected(error::fault)};
  co_await vtr::when_all(wait_into(f, first), second_then_edge(f, second));
  VTR_CONTRACT(r, !second && second.error() == error::busy);
  VTR_CONTRACT(r, first.has_value() && first->seen == edge::rising);
  in.disarm();
  f.drive_input(false);
}

inline vtr::task<void> cancel_now(io::cancel_source& s) {
  s.request_cancel();
  co_return;
}

// A cancel completes a suspended wait with canceled; an edge after it is kept for the
// next wait.
template <class F>
vtr::task<void> cancel_waiting(F& f, report& r) {
  auto& in = f.input();
  VTR_CONTRACT(r, in.arm(edge::rising).has_value());
  io::cancel_source src;
  result<edge_event> ev{std::unexpected(error::fault)};
  co_await vtr::when_all(wait_into(f, ev, src.token()), cancel_now(src));
  VTR_CONTRACT(r, !ev && ev.error() == error::canceled);
  f.drive_input(true);
  auto next = co_await in.wait_edge();
  VTR_CONTRACT(r, next.has_value() && next->seen == edge::rising);
  in.disarm();
  f.drive_input(false);
}

// A token canceled before the wait: canceled, and nothing latched is consumed.
template <class F>
vtr::task<void> cancel_before(F& f, report& r) {
  auto& in = f.input();
  VTR_CONTRACT(r, in.arm(edge::rising).has_value());
  f.drive_input(true);
  io::cancel_source src;
  src.request_cancel();
  auto ev = co_await in.wait_edge(src.token());
  VTR_CONTRACT(r, !ev && ev.error() == error::canceled);
  auto next = co_await in.wait_edge();
  VTR_CONTRACT(r, next.has_value() && next->seen == edge::rising);
  in.disarm();
  f.drive_input(false);
}

template <class F>
vtr::task<void> disarm_now(F& f) {
  f.input().disarm();
  co_return;
}

// Disarming while a task waits completes it with disarmed.
template <class F>
vtr::task<void> disarm_while_waiting(F& f, report& r) {
  VTR_CONTRACT(r, f.input().arm(edge::both).has_value());
  result<edge_event> ev{std::unexpected(error::fault)};
  co_await vtr::when_all(wait_into(f, ev), disarm_now(f));
  VTR_CONTRACT(r, !ev && ev.error() == error::disarmed);
}

// --- level waits, on a pin whose edges are not armed (level.hpp's level_input) ----------------

// The input's level interrupt is `on`, where the fixture can say.
template <class F>
bool level_interrupt_is(F& fixture, bool on) {
  if constexpr (requires { fixture.level_interrupt(); })
    return fixture.level_interrupt() == on;
  else
    return true;
}
template <class F>
vtr::task<void> level_into(F& fixture, bool level, result<void>& out, io::cancel_token token = {}) {
  out = co_await fixture.input().wait_level(level, token);
}
// Run while another task waits: its interrupt is on, then the line moves to `level`.
template <class F>
vtr::task<void> level_later(F& fixture, report& rep, bool level) {
  VTR_CONTRACT(rep, level_interrupt_is(fixture, true));
  fixture.drive_input(level);
  co_return;
}

// Each level completes the wait for it, with the interrupt on only while the task waits.
template <class F>
vtr::task<void> level_reached(F& fixture, report& rep) {
  if constexpr (level_input<typename F::input_type>) {
    for (const bool level : {true, false}) {
      fixture.drive_input(!level);
      VTR_CONTRACT(rep, level_interrupt_is(fixture, false));
      result<void> got{std::unexpected(error::fault)};
      co_await vtr::when_all(level_into(fixture, level, got), level_later(fixture, rep, level));
      VTR_CONTRACT(rep, got.has_value());
      VTR_CONTRACT(rep, fixture.input().read() == level);
      VTR_CONTRACT(rep, level_interrupt_is(fixture, false));
    }
  }
}

// A pin already at the level completes the wait, and does so again: a level is a state, not
// an event used up.
template <class F>
vtr::task<void> level_already(F& fixture, report& rep) {
  if constexpr (level_input<typename F::input_type>) {
    auto& in = fixture.input();
    fixture.drive_input(true);
    for (int i = 0; i < 2; ++i) {
      const result<void> got = co_await in.wait_level(true);
      VTR_CONTRACT(rep, got.has_value());
    }
    fixture.drive_input(false);
    const result<void> low = co_await in.wait_level(false);
    VTR_CONTRACT(rep, low.has_value());
    VTR_CONTRACT(rep, level_interrupt_is(fixture, false));
  }
}

template <class F>
vtr::task<void> second_then_level(F& fixture, result<void>& second) {
  co_await level_into(fixture, true, second);
  fixture.drive_input(true);
}
// A second task waiting on the pin's level is refused with busy; the first gets its level.
template <class F>
vtr::task<void> level_one_waiter(F& fixture, report& rep) {
  if constexpr (level_input<typename F::input_type>) {
    result<void> first{std::unexpected(error::fault)}, second{};
    co_await vtr::when_all(level_into(fixture, true, first), second_then_level(fixture, second));
    VTR_CONTRACT(rep, !second && second.error() == error::busy);
    VTR_CONTRACT(rep, first.has_value());
    fixture.drive_input(false);
  }
}

// A cancel completes a suspended wait and turns its interrupt off; a token canceled before
// refuses the wait though the pin is at the level; the pin can be waited on after.
template <class F>
vtr::task<void> level_cancel(F& fixture, report& rep) {
  if constexpr (level_input<typename F::input_type>) {
    io::cancel_source src;
    result<void> got{};
    co_await vtr::when_all(level_into(fixture, true, got, src.token()), cancel_now(src));
    VTR_CONTRACT(rep, !got && got.error() == error::canceled);
    VTR_CONTRACT(rep, level_interrupt_is(fixture, false));
    got = co_await fixture.input().wait_level(false, src.token());
    VTR_CONTRACT(rep, !got && got.error() == error::canceled);
    co_await vtr::when_all(level_into(fixture, true, got), level_later(fixture, rep, true));
    VTR_CONTRACT(rep, got.has_value());
    fixture.drive_input(false);
  }
}

// The mux and pads take a valid request, refuse a pin past the bank with
// invalid_argument, and refuse an option the bank lacks with unsupported.
template <class F>
vtr::task<void> mux_and_pads(F& f, report& r) {
  if constexpr (requires {
                  f.mux();
                  f.pads();
                  f.pin_count();
                  f.unsupported_pad();
                }) {
    const dynamic_index past{f.pin_count()};
    auto fn = typename std::remove_reference_t<decltype(f.mux())>::function_type{};
    VTR_CONTRACT(r, f.mux().select(dynamic_index{0}, fn).has_value());
    VTR_CONTRACT(r, f.mux().select(past, fn).error() == error::invalid_argument);
    VTR_CONTRACT(r, f.pads().configure_pad(dynamic_index{0}, pad_config{}).has_value());
    VTR_CONTRACT(r, f.pads().configure_pad(past, pad_config{}).error() == error::invalid_argument);
    VTR_CONTRACT(r, f.pads().configure_pad(dynamic_index{0}, f.unsupported_pad()).error() ==
                        error::unsupported);
  } else {
    (void)f;
    (void)r;
  }
  co_return;
}

} // namespace cases

inline constexpr const char* case_names[] = {
    "output_levels",        "toggle",        "input_follows",
    "rising_only",          "falling_only",  "latched_before_wait",
    "arm_discards_earlier", "not_armed",     "one_waiter",
    "cancel_waiting",       "cancel_before", "disarm_while_waiting",
    "level_reached",        "level_already", "level_one_waiter",
    "level_cancel",         "mux_and_pads"};

template <class F>
report run_case(F& f, std::string_view name) {
  using namespace cases;
  struct entry {
    const char* name;
    vtr::task<void> (*fn)(F&, report&);
  };
  const entry all[] = {
      {"output_levels", &output_levels<F>},
      {"toggle", &cases::toggle<F>},
      {"input_follows", &input_follows<F>},
      {"rising_only", &rising_only<F>},
      {"falling_only", &falling_only<F>},
      {"latched_before_wait", &latched_before_wait<F>},
      {"arm_discards_earlier", &arm_discards_earlier<F>},
      {"not_armed", &cases::not_armed<F>},
      {"one_waiter", &one_waiter<F>},
      {"cancel_waiting", &cancel_waiting<F>},
      {"cancel_before", &cancel_before<F>},
      {"disarm_while_waiting", &disarm_while_waiting<F>},
      {"level_reached", &level_reached<F>},
      {"level_already", &level_already<F>},
      {"level_one_waiter", &level_one_waiter<F>},
      {"level_cancel", &level_cancel<F>},
      {"mux_and_pads", &mux_and_pads<F>},
  };
  static_assert(std::size(all) == std::size(case_names));
  report r;
  for (const auto& c : all) {
    if (name != c.name)
      continue;
    r.suite_case = c.name;
    if (!f.run(c.fn(f, r)))
      r.expr = "did not complete (a wait never resumed)";
    return r;
  }
  r.suite_case = "unknown case";
  r.expr = "no GPIO contract case of that name";
  return r;
}

} // namespace vtr::gpio::testing
