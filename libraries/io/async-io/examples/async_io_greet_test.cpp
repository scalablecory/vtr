// A test of the greeting (greet.hpp) with no network: a scripted stream gives the name in
// two pieces, takes the answer in two writes, ends early and fails, as the test says.
#include "greet.hpp"

#include <cstdio>
#include <string_view>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace {

using stream = io::testing::scripted_stream<>;

// Runs greet to its end and keeps how it ended, or that the connection failed.
vtr::task<void> visit(stream& s, vtr::buffer_pool& buffers, std::string_view& out) {
  try {
    out = describe(co_await greet(s, buffers));
  } catch (const vtr::connection_failure&) {
    out = "the connection failed";
  }
}

int failures = 0;

void check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
  failures += ok ? 0 : 1;
}

} // namespace

int main() {
  vtr::paged_buffer_pool<> buffers{2048};

  // guide: pieces
  {
    stream s;
    std::string_view end;
    if (!vtr::start_detached(visit(s, buffers, end)))
      return 1;
    s.feed("Ad"); // the name in two pieces
    s.poll();
    s.feed("a\n");
    s.poll();
    check(s.pending_bytes() == "hello, Ada\n", "the answer waits to be written");
    s.complete_write(4); // the stream takes 4 bytes; write_all writes the rest
    s.poll();
    check(s.pending_bytes() == "o, Ada\n", "write_all goes on with the rest");
    check(s.pending_option() == io::write_option::flush_and_shutdown_write,
          "the end of the stream rides with the last bytes");
    s.complete_write();
    s.poll();
    check(end == "greeted" && s.wire() == "hello, Ada\n", "greeted");
  }
  // guide: end
  {
    stream s;
    std::string_view end;
    if (!vtr::start_detached(visit(s, buffers, end)))
      return 1;
    s.feed("Ad");
    s.feed_eof();
    s.poll();
    s.poll();
    check(end == "the visitor left without a name", "a visitor who leaves");
  }
  {
    stream s;
    std::string_view end;
    if (!vtr::start_detached(visit(s, buffers, end)))
      return 1;
    s.fail_reads(io::error::connection_reset);
    s.poll();
    check(end == "the connection failed", "a reset");
  }
  return failures == 0 ? 0 : 1;
}
