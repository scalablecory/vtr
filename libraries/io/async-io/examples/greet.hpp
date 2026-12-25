// The greeting protocol of the async-io guide, written once for every byte stream: a
// visitor sends its name and a line end, the server answers "hello, NAME" and hangs up.
// The guide runs it over io_uring's TCP and over a scripted stream in a test.
#pragma once

// guide: ends
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace io = vtr::io;

// How a visit ended. `canceled` and `timed_out` let io::within put a limit on it; the
// text of each is describe(), below.
enum class visit_end {
  greeted,
  left_without_a_name,
  name_too_long,
  no_memory,
  stream_failed,
  canceled,
  timed_out
};

// What a code in a read's or a write's result says of the visit.
constexpr visit_end ended_by(io::error e) noexcept {
  if (e == io::error::canceled)
    return visit_end::canceled;
  if (e == io::error::no_buffer_space)
    return visit_end::no_memory;
  return visit_end::stream_failed; // write_all's io_failure: the stream took nothing
}
// guide: end

constexpr std::string_view describe(visit_end e) noexcept {
  switch (e) {
  case visit_end::greeted:
    return "greeted";
  case visit_end::left_without_a_name:
    return "the visitor left without a name";
  case visit_end::name_too_long:
    return "name too long: hung up";
  case visit_end::no_memory:
    return "no memory: hung up";
  case visit_end::stream_failed:
    return "the stream took nothing: hung up";
  case visit_end::canceled:
    return "stopped";
  case visit_end::timed_out:
    return "no name in time: hung up";
  }
  return "?";
}

// guide: greet
inline constexpr std::size_t longest_name = 64;

// Answers one visitor. A connection that fails (a reset, a timeout, a peer gone before the
// end of the stream went out) throws a vtr::failure kind out of the read or the write; the
// caller catches it. The pool's buffers must hold a name, its line end and the answer.
template <io::converted_stream S>
vtr::task<visit_end> greet(S& stream, vtr::buffer_pool& buffers, io::cancel_token stop = {}) {
  vtr::lease got = buffers.try_acquire();
  if (got.empty())
    co_return visit_end::no_memory;
  // The name may come in several reads: read until the line ends.
  std::string_view text;
  while (!text.contains('\n')) {
    if (got.size() > longest_name || got.tailroom() == 0)
      co_return visit_end::name_too_long;
    auto read = co_await stream.read(std::move(got), stop);
    got = std::move(read.buffer);
    if (!read.status)
      co_return ended_by(read.status.error());
    if (*read.status == 0)
      co_return visit_end::left_without_a_name;
    text = {reinterpret_cast<const char*>(got.bytes().data()), got.size()};
  }
  const std::string_view name = text.substr(0, text.find_first_of("\r\n"));
  if (name.size() > longest_name)
    co_return visit_end::name_too_long;

  vtr::lease answer = buffers.try_acquire();
  if (answer.empty() || answer.tailroom() < name.size() + 8)
    co_return visit_end::no_memory;
  answer.append("hello, ");
  answer.append(name);
  answer.append("\n");
  // The whole answer, however many writes the stream takes, then the end of the stream.
  auto sent = co_await io::write_all(stream, std::move(answer), stop,
                                     io::write_option::flush_and_shutdown_write);
  if (!sent.status)
    co_return ended_by(sent.status.error());
  co_return visit_end::greeted;
}
// guide: end
