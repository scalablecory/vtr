// How a response with rooms (vtr/http/room.hpp, decision 0294) gets its last bytes out over
// HTTP/1.1: the suite of ends that every version runs (vtr/http/testing/room_ends.hpp), each case
// under its own name, for a streaming handler and for a mixed one, whose client is watched.
// http2's http2_rooms_ends_test.cpp runs the same. Left out is flush_when_the_client_has_gone:
// with nothing left to send, HTTP/1.1 learns that its client went from the next write alone. Two
// run with the watch alone: their handlers wait for the stop that only it brings. What HTTP/1.1
// alone has is in http_rooms_test.cpp.
#include "rooms_twin.hpp"
#include <cstdio>
#include <vtr/testing/testing.hpp>

namespace {

// Runs one case of the suite; says what failed.
bool passes(void (*one)(io::testing::report&)) {
  io::testing::report results;
  one(results);
  if (!results.ok())
    std::fprintf(stderr, "  room_ends_impl.hpp:%d: %s\n", results.line, results.expr);
  return results.ok();
}

} // namespace

// Of both handlers.
#define CHECK_BOTH(name)                                                                           \
  CHECK(passes(ends::name<over_http1>));                                                           \
  CHECK(passes(ends::name<over_http1_watched>))

TEST_CASE("rooms: what was written with more behind a slice that the client takes in parts goes "
          "with it") {
  CHECK_BOTH(more_goes_with_the_slice_before_it);
}

TEST_CASE("rooms: text without a level goes when its handler waits, and its buffer comes back") {
  CHECK_BOTH(text_goes_when_its_handler_waits);
}

TEST_CASE("rooms: a slice goes when it is asked for, and one written with more when its handler "
          "waits") {
  CHECK_BOTH(each_level_goes_in_its_turn);
}

TEST_CASE("rooms: text that went with a slice leaves no buffer with a quiet handler") {
  CHECK_BOTH(text_goes_with_a_slice);
}

TEST_CASE("rooms: a stream that is quiet after its room is written holds no buffer") {
  CHECK_BOTH(quiet_holds_nothing);
}

TEST_CASE("rooms: trailers come after the last slice, whole") { CHECK_BOTH(trailers_follow); }

TEST_CASE("rooms: a flush of a response whose status HTTP refuses says no at once") {
  CHECK_BOTH(flush_of_a_refused_status);
}

TEST_CASE("rooms: an answer whose handler has returned arrives whole through a graceful stop") {
  CHECK_BOTH(stop_leaves_the_tail);
}

TEST_CASE("rooms: the last slice of a handler that was stopped arrives, flushed or not") {
  CHECK_BOTH(last_word_arrives);
}

TEST_CASE("rooms: a connection that breaks ends a flush and a finish that wait for a send") {
  CHECK(passes(ends::break_ends_the_waits<over_http1_watched>));
}

TEST_CASE("rooms: a handler that throws after its connection broke holds nothing with its answer") {
  CHECK(passes(ends::throw_after_a_break<over_http1_watched>));
}

TEST_CASE("rooms: a finish that comes while the transport is full ends when the connection does") {
  CHECK_BOTH(finish_while_the_transport_is_full);
}

TEST_CASE("rooms: a client that leaves in the tail frees it") {
  CHECK_BOTH(client_leaves_in_the_tail);
}

TEST_CASE("rooms: a slow client gets all when each buffer's worth takes less than write_timeout, "
          "and the whole more") {
  CHECK(passes(ends::slow_client_gets_all<over_http1_of<4096>>));
}

TEST_CASE("rooms: a handler of both kinds gives rooms in its streamed answers alone") {
  CHECK_BOTH(both_kinds);
}

TEST_CASE("rooms: a flushed slice sends the head of a response without a body, HEAD or 204") {
  CHECK_BOTH(flush_sends_a_head_alone);
}

TEST_CASE("rooms: a producer without an end is told at HEAD that nobody reads, in slices and in "
          "text") {
  CHECK_BOTH(endless_ends_at_head);
}

TEST_CASE("rooms: a HEAD declares the length that its GET has, or none") {
  CHECK_BOTH(head_has_the_length);
}

TEST_CASE("rooms: a status without content that is set after a slice sends no body") {
  CHECK_BOTH(late_status_without_content);
}

TEST_CASE("rooms: two writers flush at once, and neither waits for a time-out") {
  CHECK_BOTH(two_flush_at_once);
}

TEST_CASE("rooms: who stands in line longer than write_timeout keeps its place while buffers go") {
  CHECK(passes(ends::long_line_keeps_its_places<over_http1_of<65536, 8>>));
}

TEST_CASE("rooms: writers in line that do not use their turn pass it on") {
  CHECK_BOTH(unused_turns_are_passed_on);
}

TEST_CASE("rooms: slices written in any order are never taken for written ones") {
  CHECK_BOTH(gaps_in_any_order);
}

TEST_CASE("rooms: a body of the bytes that a returned buffer is filled with is only a body") {
  CHECK_BOTH(returned_byte_is_only_a_byte);
}

TEST_CASE("rooms: failure_response answers a throw while a read holds a slice") {
  CHECK_BOTH(throw_while_a_read_runs);
}

TEST_CASE("rooms: failure_response's answer of several buffers arrives whole, whatever the client "
          "takes") {
  CHECK_BOTH(failure_response_of_several_buffers);
}

TEST_CASE("rooms: a throw after refused memory gets one answer, failure_response's") {
  CHECK_BOTH(throw_after_refused_memory);
}

TEST_CASE("rooms: a refused wait that the handler keeps to itself ends as a 503, not as a shorter "
          "page") {
  CHECK_BOTH(refused_wait_kept_quiet);
}

TEST_CASE("rooms: a block refused at any place never ends as a shorter answer that looks whole") {
  CHECK_BOTH(refused_at_any_place);
}
