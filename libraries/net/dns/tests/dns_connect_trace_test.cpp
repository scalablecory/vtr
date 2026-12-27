// dns::connector's racing connect with throw-trace's capture linked (decision 0107): what
// the record of an exception from one of the race's children holds. A child has no async
// frame header (race.hpp): a throw in a task it awaits records the task and the child and
// ends there; a throw made in the child's own body is stored into the group without a chain,
// and the connect's rethrow gives the record the connect's chain instead.
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vtr/coro/async_frame.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/trace.hpp>

using namespace vtr;
using namespace vtr::time;
namespace trace = vtr::throw_trace;

namespace {

// What the test's coroutines saw of their frames, and the record the catch found.
struct seen {
  std::uintptr_t task = 0;           // the throwing task's frame function
  std::uintptr_t child = 0;          // the frame function of the attempt awaiting it
  std::uintptr_t child_resume = 0;   // that attempt's resume function (its frame's first word)
  std::uintptr_t connect = 0;        // the connect's frame function
  std::uintptr_t catcher = 0;        // the frame function of the coroutine awaiting the connect
  std::uintptr_t catcher_resume = 0; // its resume function (its frame's first word)
  trace::record found{};
  bool caught = false;
};

// Writes the awaiting task's frame function, and its awaiter's (an attempt's), without
// suspending.
struct probe {
  seen* out;
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> self) noexcept {
    out->task = vtr::frame_function(self.address());
    void* const parent = std::coroutine_handle<vtr::async_frame>::from_address(self.address())
                             .promise()
                             .continuation.address();
    out->child = vtr::frame_function(parent);
    std::memcpy(&out->child_resume, parent, sizeof out->child_resume);
    return false;
  }
  void await_resume() noexcept {}
};

// Writes the awaiting coroutine's frame function to `out`, and its resume function to
// `out_resume`, without suspending.
struct own_frame {
  std::uintptr_t* out;
  std::uintptr_t* out_resume;
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> self) noexcept {
    *out = vtr::frame_function(self.address());
    std::memcpy(out_resume, self.address(), sizeof *out_resume);
    return false;
  }
  void await_resume() noexcept {}
};

// Answers A with addresses 3 and 4 at once, AAAA with none.
struct two_addresses {
  task<dns::result> resolve(const char* /*host*/, std::uint16_t type, io::cancel_token) {
    dns::result r;
    if (type != dns::type_a) {
      r.code = dns::status::no_data;
      co_return r;
    }
    r.code = dns::status::ok;
    r.count = 2;
    for (std::size_t n = 0; n < 2; ++n) {
      const io::ipv4_address address = net::testing::addr(static_cast<std::uint8_t>(3 + n));
      for (int i = 0; i < 4; ++i)
        r.addresses[n][i] = static_cast<std::byte>(address.octet(i));
    }
    co_return r;
  }
};

// Connections that never connect: the attempt to address 3 records its frames, then throws
// from its task (`throw_in_task`) or fails; the attempt to address 4 throws from the call
// itself, in the attempt's own body.
struct throwing_streams {
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = io::testing::scripted_stream<false, 16>;

  task<io::result<stream_type>> connect(endpoint_type to, io::cancel_token /*stop*/) {
    if (to.address() == io::ipv6_address::mapped(net::testing::addr(4)))
      throw_at_call();
    return first(this);
  }
  [[gnu::noinline]] static void throw_at_call() { throw std::runtime_error("at the call"); }
  static task<io::result<stream_type>> first(throwing_streams* self) {
    co_await probe{self->saw};
    if (self->throw_in_task)
      throw std::runtime_error("in the attempt's task");
    co_return std::unexpected(io::error::canceled);
  }

  seen* saw; // where the first attempt's task writes its frames
  bool throw_in_task = false;
};

using connector_type = dns::connector<two_addresses, throwing_streams, exec::executor>;

struct trace_lab {
  static task<void> run_catching(trace_lab& self) {
    seen& saw = self.saw;
    co_await own_frame{&saw.catcher, &saw.catcher_resume};
    auto connecting = self.connector.connect("web.test", 80, {});
    saw.connect = vtr::frame_function(connecting.handle().address());
    try {
      (void)co_await std::move(connecting);
    } catch (const std::runtime_error& e) {
      if (const auto r = trace::find(e))
        saw.found = *r;
      saw.caught = true;
    }
  }
  void run() { REQUIRE(sim.run(run_catching(*this), seconds(10))); }

  net::testing::sim_network sim;
  seen saw;
  two_addresses lookups;
  throwing_streams streams{&saw};
  connector_type connector{lookups, streams, sim.ex};
};

// Whether `pc` (a return address) lies in the `size` bytes after `start`.
bool within(std::uintptr_t pc, std::uintptr_t start, std::uintptr_t size = 8192) {
  return start != 0 && pc > start && pc <= start + size;
}

#if VTR_ASYNC_FRAMES
// Whether `pc` lies in the function that starts at `start` rather than in the one at `other`:
// within `start`'s bytes, and `other` does not start between them.
bool nearer(std::uintptr_t pc, std::uintptr_t start, std::uintptr_t other) {
  return within(pc, start) && !(other > start && other < pc);
}
#endif

} // namespace

TEST_CASE("dns connect trace: a throw in a task an attempt awaits records the task and the "
          "attempt, and ends there") {
  trace_lab t;
  t.streams.throw_in_task = true;
  t.run();
  REQUIRE(t.saw.caught);
  const trace::record& r = t.saw.found;
  REQUIRE(r.object != nullptr);
  CHECK_EQ(r.awaited, 2u); // the race child is the chain's end: not the connect, not the group
  CHECK(!r.awaited_truncated);
  CHECK(r.awaiters[0] == t.saw.task);
  CHECK(r.awaiters[1] == t.saw.child);
  CHECK(t.saw.child != t.saw.connect);
}

TEST_CASE("dns connect trace: a throw in an attempt's own body has no chain at the attempt; "
          "the connect's rethrow gives it the connect's") {
  trace_lab t;
  t.run();
  REQUIRE(t.saw.caught);
  REQUIRE(t.saw.child != 0); // the first attempt ran, failed, and the second threw at the call
  const trace::record& r = t.saw.found;
  REQUIRE(r.object != nullptr);
  REQUIRE(r.awaited >= 2u);
  CHECK(r.awaiters[0] == t.saw.connect);
#if VTR_ASYNC_FRAMES
  // The catcher is given by the place it waits for the connect (coro's walk_awaiters): an
  // address inside its own code, not the attempt's.
  CHECK(r.awaiters[1] != t.saw.catcher);
  CHECK(nearer(r.awaiters[1], t.saw.catcher_resume, t.saw.child_resume));
  CHECK(!nearer(r.awaiters[1], t.saw.child_resume, t.saw.catcher_resume));
#else
  CHECK(r.awaiters[1] == t.saw.catcher);
#endif
  for (std::uint8_t i = 0; i < r.awaited; ++i)
    CHECK(r.awaiters[i] != t.saw.child);
  // The attempt's body is in the machine trace: the throw was made inside its resume.
  bool in_attempt = false;
  for (std::uint8_t i = 0; i < r.count; ++i)
    in_attempt = in_attempt || within(r.frames[i], t.saw.child_resume);
  CHECK(in_attempt);
}
