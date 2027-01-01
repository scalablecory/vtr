// The bodies of room_ends.hpp's pages and cases. Their declarations and contracts are in
// `../room_ends.hpp`, which includes this file at its end; included first, it includes
// room_ends.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/http/testing/room_ends.hpp> // IWYU pragma: keep

#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>

namespace vtr::http::testing::room_ends {

inline slice filled(room& of, std::string_view text) {
  slice piece = of.slice(0, text.size());
  std::memcpy(piece.bytes().data(), text.data(), text.size());
  return piece;
}

// --- the pages ------------------------------------------------------------------------------

template <io::timer_service Timers, class Refusal>
vtr::task<void> site<Timers, Refusal>::pause(time::duration time) {
  co_await io::pause_until(*ex, ex->now() + time, {});
}

template <io::timer_service Timers, class Refusal>
vtr::task<void> site<Timers, Refusal>::until(io::cancel_token stop) {
  co_await io::pause_until(*ex, ex->now() + time::seconds(60), stop);
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<void> site<Timers, Refusal>::one(Out& out, std::size_t size, io::write_level level) {
  auto buf = co_await out.send_room();
  if (buf)
    out.write(filled(buf, std::string(size, 'x')), level);
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<void> site<Timers, Refusal>::flushing(Out& out, char tag, int count) {
  for (int i = 0; i < count; ++i) {
    auto buf = co_await out.send_room();
    if (!buf)
      co_return;
    out.write(filled(buf, std::string(100, tag)));
    buf = {};
    if (!co_await out.flush())
      co_return;
  }
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<void> site<Timers, Refusal>::crumbs(Out& out, int count) {
  for (int i = 0; i < count; ++i) {
    auto buf = co_await out.send_room();
    if (!buf)
      co_return;
    out.write(filled(buf, "twelve bytes"));
  }
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<void> site<Timers, Refusal>::drops(Out& out) {
  const room unused = co_await out.send_room();
  rooms += unused ? 1 : 0;
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<bool> site<Timers, Refusal>::levels(std::string_view path, Out& out) {
  if (path == "/cut") { // `more` behind a slice that goes in parts, and a flush much later
    auto buf = co_await out.send_room();
    out.write(filled(buf, std::string(3000, 'a')), io::write);
    buf.consume(3000);
    co_await pause(time::microseconds(100));
    out.write(filled(buf, std::string(500, 'b')));
    co_await pause(time::milliseconds(100));
    flushed = co_await out.flush();
    co_await pause(time::seconds(10));
  } else if (path == "/more") { // `more` waits for the handler's next wait alone
    auto buf = co_await out.send_room();
    out.write(filled(buf, "asked"), io::write);
    buf.consume(5);
    co_await pause(time::milliseconds(10));
    out.write(filled(buf, " held"));
    co_await pause(time::milliseconds(10));
  } else if (path == "/text-then-slice") { // the slice asks for the text too
    (void)co_await out.write(std::string_view("text"));
    co_await one(out, 3, io::write);
    co_await pause(time::seconds(5));
  } else if (path == "/text-waits") { // text, and nothing after it for long
    (void)co_await out.write(std::string_view("text"));
    co_await pause(time::seconds(5));
  } else if (path == "/gone") { // finds out in a flush that nobody is there
    co_await one(out, 3, io::flush);
    co_await pause(time::milliseconds(50));
    flushed = co_await out.flush();
    said_no = !flushed;
  } else if (path == "/bad-status") {
    out.status = 600;
    co_await one(out, 3, io::more);
    const time::instant asked = ex->now();
    flushed = co_await out.flush();
    said_no = !flushed && ex->now() - asked < time::milliseconds(1);
  } else {
    co_return false;
  }
  co_return true;
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<bool> site<Timers, Refusal>::ends(std::string_view path, Out& out) {
  if (path == "/long") { // returns at once, its body still to go
    co_await one(out, 12'000, io::more);
  } else if (path == "/bye" || path == "/bye-flushed") { // a last word when it is stopped
    co_await one(out, 5, io::flush);
    co_await until(out.stop());
    co_await one(out, 3000, io::write);
    if (path == "/bye-flushed")
      flushed = co_await out.flush();
  } else if (path == "/more-later") { // more than the transport takes, and a late end
    co_await one(out, 3, io::flush);
    co_await pause(time::milliseconds(5));
    co_await one(out, 6000, io::write);
    co_await pause(time::milliseconds(20));
  } else if (path == "/three-full") {
    for (int i = 0; i < 3; ++i)
      co_await one(out, 3000, io::more);
    finished = co_await out.finish();
  } else if (path == "/trailers") {
    auto buf = co_await out.send_room();
    out.write(filled(buf, "body"));
    (void)out.add_trailer("x-sum", "17");
    finished = co_await out.finish();
  } else {
    co_return false;
  }
  co_return true;
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<bool> site<Timers, Refusal>::without_a_body(std::string_view path, Out& out) {
  if (path == "/late-204" || path == "/late-204-flushed") { // the status comes too late
    co_await one(out, 300, io::more);
    out.status = 204;
    if (path == "/late-204-flushed")
      flushed = co_await out.flush();
  } else if (path == "/quiet" || path == "/none") { // one flushed slice, and nothing for long
    co_await pause(time::milliseconds(1));          // the server has nothing else to do by then
    if (path == "/none")
      out.status = 204;
    co_await one(out, 3, io::flush);
    co_await pause(time::seconds(5));
  } else if (path == "/endless") { // as long as somebody reads
    while (rooms < 100'000) {
      auto buf = co_await out.send_room();
      if (!buf)
        break;
      ++rooms;
      out.write(filled(buf, "a little"));
    }
  } else if (path == "/endless-text") {
    const std::string piece(1000, 't');
    for (bool read = true; read && turns < 100'000; ++turns)
      read = co_await out.write(std::string_view(piece));
  } else {
    co_return false;
  }
  co_return true;
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<void> site<Timers, Refusal>::gaps(Out& out) {
  auto buf = co_await out.send_room();
  for (std::size_t i = 0; buf && i < 200; ++i) {
    slice one = buf.slice(1, 1);
    one.bytes()[0] = std::byte{'g'};
    if (!out.write(std::move(one)))
      break;
    buf.consume(2);
  }
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<bool> site<Timers, Refusal>::many_writers(std::string_view path, Out& out) {
  if (path == "/two-flush") {
    co_await vtr::when_all(flushing(out, 'a', 20), flushing(out, 'b', 20));
  } else if (path == "/three-slow") {
    co_await vtr::when_all(crumbs(out, 8), crumbs(out, 8), crumbs(out, 8));
  } else if (path == "/changes-its-mind") { // more in line than buffers will come free
    co_await crumbs(out, 4);
    co_await vtr::when_all(drops(out), drops(out), drops(out), drops(out), drops(out), drops(out));
  } else if (path == "/gaps") { // ten slices, written in an order that leaves gaps
    auto buf = co_await out.send_room();
    std::vector<slice> all;
    for (std::size_t i = 0; i < 10; ++i) {
      all.push_back(buf.slice(0, 2));
      std::memset(all.back().bytes().data(), static_cast<int>('0' + i), 2);
      buf.consume(2);
    }
    for (const std::size_t i : {0u, 2u, 4u, 6u, 8u, 1u, 9u, 3u, 7u, 5u})
      out.write(std::move(all[i]));
  } else if (path == "/200-gaps") { // none beside another: a place in the list for each
    co_await gaps(out);
  } else if (path == "/returned-byte") { // what an emptied buffer is filled with, as data
    const std::string bytes(16, static_cast<char>(vtr::returned_byte));
    (void)co_await out.write(std::string_view(bytes));
    auto buf = co_await out.send_room();
    out.write(filled(buf, bytes));
  } else {
    co_return false;
  }
  co_return true;
}

template <io::timer_service Timers, class Refusal>
template <class Out>
vtr::task<bool> site<Timers, Refusal>::failures(std::string_view path, Out& out) {
  if (path == "/throws") {
    throw std::runtime_error("no page");
  } else if (path == "/stopped-throws") { // nothing said before its stream is stopped
    ++turns;
    co_await until(out.stop());
    throw std::runtime_error("stopped");
  } else if (path == "/leased-throws") {
    auto buf = co_await out.send_room();
    kept = buf.slice(0, 100);
    reading = kept->lease();
    throw std::runtime_error("a read is under way");
  } else if (path == "/no-frame") { // the wait's frame is refused, and it says nothing of it
    co_await crumbs(out, 4);
    const Refusal none;
    try {
      (void)co_await out.send_room();
    } catch (const vtr::out_of_space&) {
      caught = true;
    }
  } else if (path == "/dry-throws") { // no buffer, and then a throw
    std::vector<vtr::lease> taken;
    for (vtr::lease each = pool->try_acquire(); !each.empty(); each = pool->try_acquire())
      taken.push_back(std::move(each));
    const room none = co_await out.send_room();
    caught = !none;
    taken.clear();
    throw std::runtime_error("no room");
  } else {
    co_return false;
  }
  co_return true;
}

template <io::timer_service Timers, class Refusal>
template <class Body, room_stream Out>
vtr::task<void> site<Timers, Refusal>::stream(const request_head& head, Body&, Out& out) {
  const std::string_view path = head.target;
  bool known = co_await levels(path, out);
  if (!known)
    known = co_await ends(path, out);
  if (!known)
    known = co_await without_a_body(path, out);
  if (!known)
    known = co_await many_writers(path, out);
  if (!known)
    known = co_await failures(path, out);
  if (!known)
    out.status = 404;
  ++returned;
}

template <io::timer_service Timers, class Refusal>
vtr::task<void> mixed_site<Timers, Refusal>::operator()(const request&, response& rs) {
  co_await this->pause(time::milliseconds(1));
  (void)rs.write("plain");
}

// --- the cases ------------------------------------------------------------------------------

// Ends the case at a check that fails. (VTR_CONTRACT is for coroutines.)
#define VTR_ROOM_ENDS(...)                                                                         \
  do {                                                                                             \
    if (!(__VA_ARGS__)) {                                                                          \
      results.expr = #__VA_ARGS__;                                                                 \
      results.line = __LINE__;                                                                     \
      return;                                                                                      \
    }                                                                                              \
  } while (0)

template <class V>
using plain_twin = typename V::template twin<site<typename V::timers, typename V::refusal>>;
template <class V>
using sorry_twin = typename V::template twin<sorry_site<typename V::timers, typename V::refusal>>;
template <class V>
using mixed_twin = typename V::template twin<mixed_site<typename V::timers, typename V::refusal>>;

template <class V>
void more_goes_with_the_slice_before_it(io::testing::report& results) {
  plain_twin<V> f({.takes = 1000, .latency = time::milliseconds(1)});
  auto& s = f.ask("/cut");
  f.pass(time::milliseconds(90)); // the flush comes later
  const std::string all = std::string(3000, 'a') + std::string(500, 'b');
  VTR_ROOM_ENDS(s.got == all);
  VTR_ROOM_ENDS(!f.h.flushed);
  f.pass(time::milliseconds(100));
  VTR_ROOM_ENDS(f.h.flushed);
  VTR_ROOM_ENDS(s.got == all);
  VTR_ROOM_ENDS(!s.ended);
}

template <class V>
void text_goes_when_its_handler_waits(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& text = f.ask("/text-waits");
  auto& slice = f.ask("/quiet");
  f.pass(time::milliseconds(5));
  VTR_ROOM_ENDS(slice.got == "xxx");
  VTR_ROOM_ENDS(text.heads == 1);
  VTR_ROOM_ENDS(text.got == "text");
  f.pass(time::milliseconds(5));
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void each_level_goes_in_its_turn(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/more");
  f.pass(time::milliseconds(9));
  VTR_ROOM_ENDS(s.got == "asked");
  f.pass(time::milliseconds(10));
  VTR_ROOM_ENDS(s.got == "asked held");
  VTR_ROOM_ENDS(!s.ended);
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(s.got == "asked held");
}

template <class V>
void text_goes_with_a_slice(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/text-then-slice");
  f.pass(time::milliseconds(5));
  VTR_ROOM_ENDS(s.got == "textxxx");
  VTR_ROOM_ENDS(f.h.returned == 0);
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void quiet_holds_nothing(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/quiet");
  f.pass(time::milliseconds(100));
  VTR_ROOM_ENDS(s.got == "xxx");
  VTR_ROOM_ENDS(!s.ended);
  VTR_ROOM_ENDS(f.held() == 0);
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
}

template <class V>
void trailers_follow(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/trailers");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.got == "body");
  VTR_ROOM_ENDS(s.trailers == "x-sum: 17\n");
  VTR_ROOM_ENDS(f.h.finished);
}

template <class V>
void flush_when_the_client_has_gone(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/gone");
  f.pass(time::milliseconds(10));
  VTR_ROOM_ENDS(s.got == "xxx");
  f.takes_back(s);
  VTR_ROOM_ENDS(f.until([&] { return f.h.returned == 1; }));
  VTR_ROOM_ENDS(f.h.said_no);
}

template <class V>
void flush_of_a_refused_status(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/bad-status");
  VTR_ROOM_ENDS(f.until([&] { return s.ended && f.h.returned == 1; }));
  VTR_ROOM_ENDS(s.status == 500);
  VTR_ROOM_ENDS(f.h.said_no);
}

template <class V>
void stop_leaves_the_tail(io::testing::report& results) {
  plain_twin<V> f({.takes = 1000, .latency = time::milliseconds(10)});
  auto& s = f.ask("/long");
  VTR_ROOM_ENDS(f.until([&] { return !s.got.empty(); }));
  VTR_ROOM_ENDS(f.h.returned == 1);
  VTR_ROOM_ENDS(s.got.size() < 6000);
  f.stop();
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.got.size() == 12'000);
  f.pass(time::milliseconds(1));
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void last_word_arrives(io::testing::report& results) {
  for (const char* const path : {"/bye", "/bye-flushed"}) {
    plain_twin<V> f({.takes = 1000, .latency = time::milliseconds(10)});
    auto& s = f.ask(path);
    VTR_ROOM_ENDS(f.until([&] { return s.got.size() == 5; }));
    f.stop();
    VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
    VTR_ROOM_ENDS(!s.reset);
    VTR_ROOM_ENDS(s.got.size() == 3005);
    VTR_ROOM_ENDS(f.h.returned == 1);
    VTR_ROOM_ENDS(f.h.flushed == (std::string_view(path) == "/bye-flushed"));
  }
}

template <class V>
void break_ends_the_waits(io::testing::report& results) {
  for (const char* const path : {"/two-flush", "/three-slow", "/long", "/bye-flushed"}) {
    plain_twin<V> f({.takes = 12, .latency = time::milliseconds(10)});
    auto& s = f.ask(path);
    VTR_ROOM_ENDS(f.until([&] { return !s.got.empty(); }));
    f.stops_reading();
    f.pass(time::milliseconds(1));
    f.hangs_up(); // without a word
    const time::instant gone = f.now();
    VTR_ROOM_ENDS(f.until([&] { return f.connections() == 0; }, time::seconds(20)));
    VTR_ROOM_ENDS(f.now() - gone < time::seconds(10)); // not write_timeout
    VTR_ROOM_ENDS(f.h.returned == 1);
    VTR_ROOM_ENDS(f.held() == 0);
  }
}

template <class V>
void throw_after_a_break(io::testing::report& results) {
  sorry_twin<V> f(options{});
  f.ask("/stopped-throws");
  VTR_ROOM_ENDS(f.until([&] { return f.h.turns == 1; }));
  f.stops_reading();
  f.pass(time::milliseconds(1));
  f.hangs_up();
  const time::instant gone = f.now();
  VTR_ROOM_ENDS(f.until([&] { return f.connections() == 0; }, time::seconds(60)));
  // Not write_timeout: nobody takes the answer now.
  VTR_ROOM_ENDS(f.now() - gone < time::seconds(10));
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void finish_while_the_transport_is_full(io::testing::report& results) {
  plain_twin<V> f({.transport = 2000});
  auto& s = f.ask("/more-later");
  VTR_ROOM_ENDS(f.until([&] { return !s.got.empty(); }));
  f.stops_reading(); // the server waits in its write
  f.pass(time::milliseconds(50));
  VTR_ROOM_ENDS(f.h.returned == 1);
  VTR_ROOM_ENDS(f.connections() == 1);
  const time::instant gone = f.now();
  f.hangs_up();
  VTR_ROOM_ENDS(f.until([&] { return f.connections() == 0; }, time::seconds(60)));
  VTR_ROOM_ENDS(f.now() - gone < time::seconds(10)); // not write_timeout
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void client_leaves_in_the_tail(io::testing::report& results) {
  plain_twin<V> f({.takes = 0});
  auto& s = f.ask("/long");
  f.pass(time::milliseconds(10));
  VTR_ROOM_ENDS(f.held() != 0);
  f.takes_back(s);
  f.pass(time::milliseconds(5));
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void slow_client_gets_all(io::testing::report& results) {
  plain_twin<V> f(
      {.takes = 1000, .latency = time::milliseconds(100), .write_timeout = time::seconds(1)});
  auto& s = f.ask("/three-full");
  const time::instant asked = f.now();
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.got.size() == 9000);
  VTR_ROOM_ENDS(f.now() - asked > time::milliseconds(1500)); // more than write_timeout
  VTR_ROOM_ENDS(f.h.finished);
}

template <class V>
void both_kinds(io::testing::report& results) {
  mixed_twin<V> f(options{});
  auto& plain = f.ask("/plain");
  auto& roomy = f.ask("/gaps");
  auto& again = f.ask("/plain");
  VTR_ROOM_ENDS(f.until([&] { return plain.ended && roomy.ended && again.ended; }));
  VTR_ROOM_ENDS(plain.got == "plain");
  VTR_ROOM_ENDS(roomy.got == "00224466881199337755");
  VTR_ROOM_ENDS(again.got == "plain");
  auto& head = f.ask("/quiet", "HEAD");
  VTR_ROOM_ENDS(f.until([&] { return head.ended; }, time::seconds(1)));
  VTR_ROOM_ENDS(!head.reset);
}

template <class V>
void flush_sends_a_head_alone(io::testing::report& results) {
  for (const bool head : {true, false}) {
    plain_twin<V> f(options{});
    auto& s = head ? f.ask("/quiet", "HEAD") : f.ask("/none");
    f.pass(time::milliseconds(100));
    VTR_ROOM_ENDS(s.ended && !s.reset);
    VTR_ROOM_ENDS(s.status == (head ? 200 : 204));
    VTR_ROOM_ENDS(s.got.empty());
    VTR_ROOM_ENDS(f.h.returned == 0);
  }
}

template <class V>
void endless_ends_at_head(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& slices = f.ask("/endless", "HEAD");
  VTR_ROOM_ENDS(f.until([&] { return slices.ended && f.h.returned == 1; }, time::seconds(1)));
  VTR_ROOM_ENDS(slices.status == 200);
  VTR_ROOM_ENDS(!slices.reset);
  // A buffer's worth of 8 bytes each, and it lets others have the core.
  VTR_ROOM_ENDS(f.h.rooms <= static_cast<int>(V::buffer / 8 + 1));
  auto& text = f.ask("/endless-text", "HEAD");
  VTR_ROOM_ENDS(f.until([&] { return text.ended && f.h.returned == 2; }, time::seconds(1)));
  VTR_ROOM_ENDS(text.status == 200);
  VTR_ROOM_ENDS(f.h.turns <= static_cast<int>(V::buffer / 1000 + 5));
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void head_has_the_length(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& get = f.ask("/gaps");
  auto& head = f.ask("/gaps", "HEAD");
  VTR_ROOM_ENDS(f.until([&] { return get.ended && head.ended; }));
  VTR_ROOM_ENDS(get.length == "20");
  VTR_ROOM_ENDS(head.length == "20");
  VTR_ROOM_ENDS(head.got.empty());
}

template <class V>
void late_status_without_content(io::testing::report& results) {
  for (const char* const path : {"/late-204", "/late-204-flushed"}) {
    plain_twin<V> f(options{});
    auto& s = f.ask(path);
    VTR_ROOM_ENDS(f.until([&] { return s.ended && f.h.returned == 1; }));
    VTR_ROOM_ENDS(!s.reset);
    VTR_ROOM_ENDS(s.heads == 1);
    VTR_ROOM_ENDS(s.status == 204);
    VTR_ROOM_ENDS(s.got.empty());
    f.pass(time::milliseconds(1));
    VTR_ROOM_ENDS(f.held() == 0);
  }
}

template <class V>
void two_flush_at_once(io::testing::report& results) {
  plain_twin<V> f({.takes = 1000, .latency = time::milliseconds(1)});
  auto& s = f.ask("/two-flush");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }, time::seconds(2)));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.got.size() == 4000);
  VTR_ROOM_ENDS(f.h.returned == 1);
}

template <class V>
void long_line_keeps_its_places(io::testing::report& results) {
  plain_twin<V> f(
      {.takes = 12, .latency = time::milliseconds(100), .write_timeout = time::milliseconds(500)});
  auto& s = f.ask("/three-slow");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.got.size() == std::size_t{24} * 12);
}

template <class V>
void unused_turns_are_passed_on(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/changes-its-mind");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }, time::seconds(1)));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.got.size() == std::size_t{4} * 12);
  VTR_ROOM_ENDS(f.h.rooms == 6);
}

template <class V>
void gaps_in_any_order(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/gaps");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(s.got == "00224466881199337755");
}

template <class V>
void returned_byte_is_only_a_byte(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/returned-byte");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(s.got == std::string(32, static_cast<char>(vtr::returned_byte)));
}

template <class V>
void throw_while_a_read_runs(io::testing::report& results) {
  sorry_twin<V> f(options{});
  auto& s = f.ask("/leased-throws");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(!s.reset);
  VTR_ROOM_ENDS(s.status == 500);
  VTR_ROOM_ENDS(s.got == "sorry");
  VTR_ROOM_ENDS(f.held() == 1); // the read's
  f.h.kept.reset();
  f.h.reading.reset();
  VTR_ROOM_ENDS(f.held() == 0);
}

template <class V>
void failure_response_of_several_buffers(io::testing::report& results) {
  for (const std::uint32_t takes : {1000u, 65535u, 1u << 20}) {
    sorry_twin<V> f({.takes = takes});
    while (f.h.sorry.size() < V::buffer * 2 + 20'000)
      f.h.sorry += std::to_string(f.h.sorry.size());
    auto& s = f.ask("/throws");
    VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
    VTR_ROOM_ENDS(!s.reset);
    VTR_ROOM_ENDS(s.status == 500);
    VTR_ROOM_ENDS(s.got.size() == f.h.sorry.size());
    VTR_ROOM_ENDS(s.got == f.h.sorry);
    f.pass(time::milliseconds(1));
    VTR_ROOM_ENDS(f.held() == 0);
  }
}

template <class V>
void throw_after_refused_memory(io::testing::report& results) {
  // The page takes three turns.
  sorry_twin<V> f({.takes = 2, .latency = time::milliseconds(1)});
  auto& s = f.ask("/dry-throws");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  f.pass(time::milliseconds(5));
  VTR_ROOM_ENDS(f.h.caught);
  VTR_ROOM_ENDS(s.heads == 1);
  VTR_ROOM_ENDS(s.status == 500);
  VTR_ROOM_ENDS(s.got == "sorry");
  VTR_ROOM_ENDS(!f.closed());
}

template <class V>
void refused_wait_kept_quiet(io::testing::report& results) {
  plain_twin<V> f(options{});
  auto& s = f.ask("/no-frame");
  VTR_ROOM_ENDS(f.until([&] { return s.ended; }));
  VTR_ROOM_ENDS(f.h.caught);
  VTR_ROOM_ENDS(s.status == 503);
  VTR_ROOM_ENDS(!s.got.contains("twelve bytes")); // at most the 503's own text
  f.pass(time::milliseconds(1));
  VTR_ROOM_ENDS(f.held() == 0);
}

// The general heap behind a connection's arenas, refusing from the `from`th block on.
struct dry_heap {
  int taken = 0, held = 0, from = 1 << 30;
  alloc::arena_memory memory{
      .take = [](void* ctx, std::size_t bytes, std::size_t) noexcept -> void* {
        auto& of = *static_cast<dry_heap*>(ctx);
        if (++of.taken >= of.from)
          return nullptr;
        ++of.held;
        return std::malloc(bytes);
      },
      .give =
          [](void* ctx, void* at, std::size_t, std::size_t) noexcept {
            --static_cast<dry_heap*>(ctx)->held;
            std::free(at);
          },
      .ctx = this,
      .keep_spare = false};
};

template <class V>
void refused_at_any_place(io::testing::report& results) {
  int whole = 0, refused = 0, needed = 1 << 30;
  for (int from = 1; from <= needed; ++from) {
    dry_heap heap;
    {
      plain_twin<V> f({.memory = &heap.memory});
      heap.from = from;
      auto& s = f.ask("/200-gaps");
      VTR_ROOM_ENDS(f.until([&] { return s.ended || f.closed(); }));
      if (s.status == 200 && s.ended && !s.reset) {
        VTR_ROOM_ENDS(s.got.size() == 200);
        needed = from; // it had all that it asked for
        ++whole;
      } else {
        VTR_ROOM_ENDS(s.status != 200); // no head of a page that isn't there
        VTR_ROOM_ENDS(s.reset || s.status == 503 || s.status == 500 || f.closed());
        ++refused;
      }
      f.pass(time::milliseconds(1));
      VTR_ROOM_ENDS(f.held() == 0);
    }
    VTR_ROOM_ENDS(heap.held == 0);
    VTR_ROOM_ENDS(from < 100);
  }
  VTR_ROOM_ENDS(whole == 1);
  VTR_ROOM_ENDS(refused >= 4); // the list's table grows to 256 places
}

#undef VTR_ROOM_ENDS

} // namespace vtr::http::testing::room_ends
