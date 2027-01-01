// How a response with rooms (vtr/http/room.hpp, decision 0294) gets its last bytes out, whoever
// ends it, as pages and cases for every version of HTTP that gives them: a flush behind a slice
// that the client takes in parts, a graceful stop, a body that nobody reads, several writers that
// flush, failures with a read or a refusal under way. rooms.hpp beside it has the contract of the
// rooms themselves. For tests only.
//
// A version says how its server and its client are run, in a class `V`:
//
//   using timers = ...;    an io::timer_service, on a virtual clock
//   using refusal = ...;   while one lives, the next coroutine frame is refused
//   static constexpr std::size_t buffer = ...;  bytes of the response pool's buffers
//   template <class Site> class twin;           a served `Site h` with a client, made from
//                                               room_ends::options
//
// A twin, whose `h.ex` and `h.pool` are set when it is made:
//
//   auto& ask(const char* path, const char* method = "GET");  asks, beside what was asked before
//   bool until(done, duration limit = 10 s);  runs until done(); false when that does not come
//   void pass(duration);                      runs for that long
//   instant now();
//   void stop();                     the server's graceful stop
//   void takes_back(answer&);        the client no longer wants that one
//   void stops_reading();            the client takes nothing more, without a word
//   void hangs_up();                 the client's end of the connection closes
//   bool closed();                   the server closed the connection
//   std::uint32_t held();            buffers of the response pool that are out
//   std::uint32_t connections();     open at the server
//
// What ask() returns stays where it is and fills as the client reads: `status`, `got` (the body),
// `length` (the content-length field, as text), `trailers` ("name: value\n" each), `heads` (head
// and trailer sections that came), `ended`, and `reset`: it ended, and not as a whole response.
//
// Each case is a function that runs to its first failed check, which `results` then names. One
// test case for each keeps its name in the test's output.
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/room.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/testing/report.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http::testing::room_ends {

// What a twin is made with.
struct options {
  std::uint32_t takes = 65535; // bytes that the client takes before the server hears of it
  time::duration latency = time::microseconds(50); // one way
  time::duration write_timeout = time::seconds(30);
  std::uint32_t transport = 0;           // bytes that the stream below holds; 0: the twin's choice
  alloc::arena_memory* memory = nullptr; // of the connection's arenas, when not null
};

// A slice at the front of `of` that holds `text`.
inline slice filled(room& of, std::string_view text);

// The pages. What each does stands beside its path, in stream().
template <io::timer_service Timers, class Refusal>
struct site {
  Timers* ex = nullptr;
  buffer_pool* pool = nullptr; // the response pool
  int returned = 0;            // handlers that ended without a throw
  int rooms = 0;               // rooms had by the endless pages and by drops()
  int turns = 0;               // pieces that they wrote as text
  bool flushed = false, said_no = false, caught = false;
  bool finished = false;     // what finish() said in the pages that call it
  std::optional<slice> kept; // of /leased-throws
  vtr::lease reading;        // of `kept`

  vtr::task<void> pause(time::duration time);
  // Until `stop`, or for a minute.
  vtr::task<void> until(io::cancel_token stop);
  // One slice of `size` bytes in a room of its own.
  template <class Out>
  vtr::task<void> one(Out& out, std::size_t size, io::write_level level);
  // Small slices, each in a room of its own and each flushed.
  template <class Out>
  vtr::task<void> flushing(Out& out, char tag, int count);
  // Slices of 12 bytes, each in a room of its own.
  template <class Out>
  vtr::task<void> crumbs(Out& out, int count);
  // Waits for a room and writes nothing into it.
  template <class Out>
  vtr::task<void> drops(Out& out);

  template <class Body, room_stream Out>
  vtr::task<void> stream(const request_head& head, Body&, Out& out);

private:
  // Parts of stream(), by what their pages are about; each says whether the page was its own.
  template <class Out>
  vtr::task<bool> levels(std::string_view path, Out& out);
  template <class Out>
  vtr::task<bool> ends(std::string_view path, Out& out);
  template <class Out>
  vtr::task<bool> without_a_body(std::string_view path, Out& out);
  template <class Out>
  vtr::task<bool> many_writers(std::string_view path, Out& out);
  template <class Out>
  vtr::task<bool> failures(std::string_view path, Out& out);
  template <class Out>
  vtr::task<void> gaps(Out& out);
};

// The same with an answer of its own for a handler that throws.
template <io::timer_service Timers, class Refusal>
struct sorry_site : site<Timers, Refusal> {
  void failure_response(const request_head&, const std::exception*, auto& rs) noexcept {
    rs.status = 500;
    (void)rs.write(std::string_view(sorry));
  }
  std::string sorry = "sorry";
};

// Answers /plain whole, and streams the others with rooms.
template <io::timer_service Timers, class Refusal>
struct mixed_site : site<Timers, Refusal> {
  bool streams(const request_head& head) const noexcept { return head.target != "/plain"; }
  vtr::task<void> operator()(const request&, response& rs);
};

// When bytes go.
template <class V>
void more_goes_with_the_slice_before_it(io::testing::report& results);
template <class V>
void text_goes_when_its_handler_waits(io::testing::report& results);
template <class V>
void each_level_goes_in_its_turn(io::testing::report& results);
template <class V>
void text_goes_with_a_slice(io::testing::report& results);
template <class V>
void quiet_holds_nothing(io::testing::report& results);
template <class V>
void trailers_follow(io::testing::report& results);

// A flush that can't say yes.
template <class V>
void flush_when_the_client_has_gone(io::testing::report& results);
template <class V>
void flush_of_a_refused_status(io::testing::report& results);

// The server's stop.
template <class V>
void stop_leaves_the_tail(io::testing::report& results);
template <class V>
void last_word_arrives(io::testing::report& results);

// The client goes, or is slow.
template <class V>
void break_ends_the_waits(io::testing::report& results);
template <class V>
void throw_after_a_break(io::testing::report& results);
template <class V>
void finish_while_the_transport_is_full(io::testing::report& results);
template <class V>
void client_leaves_in_the_tail(io::testing::report& results);
template <class V>
void slow_client_gets_all(io::testing::report& results);

// A handler of both kinds.
template <class V>
void both_kinds(io::testing::report& results);

// Nobody reads the body.
template <class V>
void flush_sends_a_head_alone(io::testing::report& results);
template <class V>
void endless_ends_at_head(io::testing::report& results);
template <class V>
void head_has_the_length(io::testing::report& results);
template <class V>
void late_status_without_content(io::testing::report& results);

// Several writers.
template <class V>
void two_flush_at_once(io::testing::report& results);
template <class V>
void long_line_keeps_its_places(io::testing::report& results);
template <class V>
void unused_turns_are_passed_on(io::testing::report& results);

// What is taken for written.
template <class V>
void gaps_in_any_order(io::testing::report& results);
template <class V>
void returned_byte_is_only_a_byte(io::testing::report& results);

// Failures.
template <class V>
void throw_while_a_read_runs(io::testing::report& results);
template <class V>
void failure_response_of_several_buffers(io::testing::report& results);
template <class V>
void throw_after_refused_memory(io::testing::report& results);
template <class V>
void refused_wait_kept_quiet(io::testing::report& results);
template <class V>
void refused_at_any_place(io::testing::report& results);

} // namespace vtr::http::testing::room_ends

#include <vtr/http/testing/detail/room_ends_impl.hpp> // IWYU pragma: export
