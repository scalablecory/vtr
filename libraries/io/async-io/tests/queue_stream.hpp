// A stream.hpp `stream` driven by the test, for the tests of stream_ops.hpp, reader.hpp
// and stream_adapters.hpp: reads take the leases the test feeds (at once when one is
// queued), writes wait in a list until the test completes or fails the oldest, and every
// coroutine an operation's end makes ready is resumed only by poll(), never inside issue,
// cancel or close (stream_ops.hpp's rule). The state lives in queue_state, which the test
// owns and which outlives the streams over it; queue_stream is a handle to it.
#pragma once

#include <coroutine>
#include <cstring>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/io/stream.hpp>
#include <vtr/io/stream_ops.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::io::test {

struct queue_state;

struct queue_read_ops {
  using stream_type = queue_state;
  static void issue(queue_state& state, lease_read& op);
  static void cancel(queue_state& state, lease_read& op) noexcept;
};
struct queue_write_ops {
  using stream_type = queue_state;
  static void issue(queue_state& state, lent_write& op);
  static void cancel(queue_state& state, lent_write& op) noexcept;
};

// The test's side of one queue stream.
struct queue_state {
  explicit queue_state(vtr::buffer_pool& pool) noexcept : source(&pool) {}
  queue_state(const queue_state&) = delete;
  queue_state& operator=(const queue_state&) = delete;

  vtr::buffer_pool* source;                   // reads' buffers and buffers()
  std::deque<vtr::lease> rx;                  // fed and not read yet
  lease_read* reader = nullptr;               // the read waiting for rx
  write_list writes;                          // pending writes, oldest first
  std::vector<std::coroutine_handle<>> ready; // ended operations' coroutines, for poll()
  std::string wire;                           // the bytes of the writes completed
  error read_failure{};                       // reads end with it once rx is empty
  int reads_issued = 0;
  int writes_issued = 0;
  bool ended = false;  // feed_end() was called
  bool closed = false; // close() was called

  void make_ready(std::coroutine_handle<> waiter) {
    if (waiter)
      ready.push_back(waiter);
  }
  // Queues `chars` in a buffer of the pool, placed `headroom` bytes in; the waiting read
  // takes it.
  void feed(std::string_view chars, std::uint32_t headroom = 0) {
    vtr::lease buffer = source->try_acquire(headroom);
    VTR_ASSERT(!buffer.empty() && chars.size() <= buffer.tailroom());
    std::memcpy(buffer.append(static_cast<std::uint32_t>(chars.size())).data(), chars.data(),
                chars.size());
    rx.push_back(std::move(buffer));
    serve();
  }
  void feed_end() {
    ended = true;
    serve();
  }
  void fail_reads(error code) {
    read_failure = code;
    serve();
  }
  void serve() {
    if (reader == nullptr)
      return;
    lease_read& op = *std::exchange(reader, nullptr);
    if (!rx.empty()) {
      make_ready(op.deliver(std::move(rx.front())));
      rx.pop_front();
    } else if (read_failure != error{}) {
      make_ready(op.end(read_failure));
    } else if (ended) {
      make_ready(op.deliver({}));
    } else {
      reader = &op;
    }
  }
  // Ends the oldest pending write with `code`; on success its bytes go to `wire`.
  void complete_write(error code = {}) {
    lent_write* op = writes.pop_front();
    VTR_ASSERT(op != nullptr);
    if (code == error{})
      wire.append(reinterpret_cast<const char*>(op->bytes().data()), op->bytes().size());
    make_ready(op->end(code));
  }
  [[nodiscard]] std::string_view front_bytes() noexcept {
    const auto bytes = writes.front().bytes();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
  }
  // Resumes every coroutine made ready, in order. Returns how many.
  int poll() {
    int resumed = 0;
    while (!ready.empty()) {
      const std::coroutine_handle<> next = ready.front();
      ready.erase(ready.begin());
      next.resume();
      ++resumed;
    }
    return resumed;
  }
  void close() noexcept {
    if (closed)
      return;
    closed = true;
    rx.clear();
    if (lease_read* op = std::exchange(reader, nullptr))
      make_ready(op->end(error::closed));
    while (lent_write* op = writes.pop_front())
      make_ready(op->end(error::closed));
  }
};

inline void queue_read_ops::issue(queue_state& state, lease_read& op) {
  if (state.reader != nullptr)
    vtr::panic("queue_stream: a second read");
  ++state.reads_issued;
  if (state.closed) {
    (void)op.end(error::closed);
    return;
  }
  state.reader = &op;
  if (!state.rx.empty() || state.ended || state.read_failure != error{}) {
    state.reader = nullptr;
    if (!state.rx.empty()) {
      (void)op.deliver(std::move(state.rx.front()));
      state.rx.pop_front();
    } else if (state.read_failure != error{}) {
      (void)op.end(state.read_failure);
    } else {
      (void)op.deliver({});
    }
  }
}
inline void queue_read_ops::cancel(queue_state& state, lease_read& op) noexcept {
  if (state.reader != &op)
    return;
  state.reader = nullptr;
  state.make_ready(op.end(error::canceled));
}
inline void queue_write_ops::issue(queue_state& state, lent_write& op) {
  ++state.writes_issued;
  if (state.closed) {
    (void)op.end(error::closed);
    return;
  }
  state.writes.push_back(op);
}
inline void queue_write_ops::cancel(queue_state& state, lent_write& op) noexcept {
  if (!op.linked())
    return;
  write_list::erase(op);
  state.make_ready(op.end(error::canceled));
}

// A handle to a queue_state: the stream.
class queue_stream {
public:
  explicit queue_stream(queue_state& state) noexcept : state_(&state) {}
  read_awaiter<queue_read_ops> read(cancel_token token = {}) { return {*state_, token}; }
  write_awaiter<queue_write_ops> write(std::span<const std::byte> bytes,
                                       write_option option = write_option::none,
                                       cancel_token token = {}) {
    return {*state_, bytes, option, token};
  }
  vtr::buffer_pool& buffers() noexcept { return *state_->source; }
  void close() noexcept { state_->close(); }

private:
  queue_state* state_;
};
static_assert(stream<queue_stream>);

inline std::span<const std::byte> bytes_of(std::string_view chars) noexcept {
  return {reinterpret_cast<const std::byte*>(chars.data()), chars.size()};
}
inline std::string_view chars_of(std::span<const std::byte> bytes) noexcept {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace vtr::io::test
