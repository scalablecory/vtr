// A stream whose abandoned operations live on, as io_uring's and IOCP's do (concepts.hpp:
// "Destroying a suspended awaiter abandons the operation"): the lease of a read or a write whose
// awaiter is destroyed stays with the test, as the system's, until the test gives it back. So a
// test sees whether the memory is still there and nobody else has it.
//
// A read takes what `comes` has, and waits when that is empty. A waiting one ends at the test's
// `poll()` after its token was canceled. A write's token isn't heard.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::io::testing {

// The test's end. It outlives the stream.
struct keeping_wire {
  std::string_view comes;   // from the peer
  lease kept;               // an abandoned read's
  lease kept_write;         // an abandoned write's
  bool reading = false;     // a read waits
  bool writing = false;     // a write waits
  bool writes_wait = false; // else each is taken at once
  std::string went;         // what was written

  // Ends a waiting read that was canceled. False when there is none.
  bool poll() {
    if (!std::exchange(canceled_, false))
      return false;
    std::exchange(reader_, {}).resume();
    return true;
  }

private:
  friend class keeping_stream;
  bool canceled_ = false; // the waiting read's token was
  std::coroutine_handle<> reader_;
};

// The stream.
class keeping_stream {
public:
  explicit keeping_stream(keeping_wire& of) noexcept : wire_(&of) {}

  // A read: its lease is the wire's when it is destroyed while it waits.
  struct read_op : cancel_registration {
    read_op(keeping_wire& on, lease into, cancel_token by) noexcept
        : wire(&on), room(std::move(into)), stop(by) {}
    read_op(const read_op&) = delete;
    read_op& operator=(const read_op&) = delete;
    ~read_op() {
      unregister();
      if (waits) {
        wire->reading = wire->canceled_ = false;
        wire->kept = std::move(room);
      }
    }
    bool await_ready() const noexcept { return !wire->comes.empty(); }
    void await_suspend(std::coroutine_handle<> reader) noexcept {
      wire->reading = waits = true;
      wire->reader_ = reader;
      wire->canceled_ = !stop.register_callback(*this, [](cancel_registration* self) noexcept {
        static_cast<read_op*>(self)->wire->canceled_ = true;
      });
    }
    completion<std::size_t> await_resume() noexcept {
      unregister();
      if (std::exchange(waits, false)) {
        wire->reading = false;
        return {std::unexpected(error::canceled), std::move(room)};
      }
      const std::size_t size = std::min<std::size_t>(wire->comes.size(), room.tailroom());
      std::memcpy(room.append(static_cast<std::uint32_t>(size)).data(), wire->comes.data(), size);
      wire->comes.remove_prefix(size);
      return {size, std::move(room)};
    }

    keeping_wire* wire;
    lease room;
    cancel_token stop;
    bool waits = false;
  };

  // A write, the same.
  struct write_op {
    write_op(keeping_wire& on, lease from) noexcept : wire(&on), bytes(std::move(from)) {}
    write_op(const write_op&) = delete;
    write_op& operator=(const write_op&) = delete;
    ~write_op() {
      if (waits) {
        wire->writing = false;
        wire->kept_write = std::move(bytes);
      }
    }
    bool await_ready() const noexcept { return !wire->writes_wait; }
    void await_suspend(std::coroutine_handle<>) noexcept { wire->writing = waits = true; }
    completion<std::size_t> await_resume() {
      const auto all = bytes.bytes();
      wire->went.append(reinterpret_cast<const char*>(all.data()), all.size());
      return {all.size(), std::move(bytes)};
    }

    keeping_wire* wire;
    lease bytes;
    bool waits = false;
  };

  read_op read(lease room, cancel_token stop = {}) { return {*wire_, std::move(room), stop}; }
  write_op write(lease bytes, cancel_token = {}, write_mode = io::write) {
    return {*wire_, std::move(bytes)};
  }
  void shutdown_write() {}
  void close() noexcept {}

private:
  keeping_wire* wire_;
};
static_assert(converted_stream<keeping_stream>);

} // namespace vtr::io::testing
