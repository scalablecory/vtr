// The buffer_ring of tcp_receive_streams (receive.hpp): one that knows its streams, and keeps a
// line of those that have something to receive and found no buffer.
//
// A buffer that a reader gives back goes to the first in the line, past the kernel's ring: who
// comes later takes it from nobody. What goes back to the pool by another way (a writer's
// buffer, another ring's) is given to the line by serve_line(), which each in it calls once in
// a while.
//
// A tcp_exchange_stream may share it. Its buffers tell the line nothing when they come back.
#pragma once

#include <cstdint>
#include <vtr/core/intrusive.hpp>
#include <vtr/uring/buffer_ring.hpp>
#include <vtr/uring/detail/flow_trial.hpp>

namespace vtr::uring {

namespace detail {
struct attached_hook : vtr::list_hook {};
struct in_line_hook : vtr::list_hook {};
// A stream's state as its buffers know it: on the list of the streams, and perhaps in the line.
struct receive_user : attached_hook, in_line_hook {
  // An empty buffer for it, which has left the line. Resumes nothing.
  void (*lend)(receive_user& user, vtr::lease buffer) noexcept = nullptr;
  // The buffers go; the user has been detached. Panics when its stream is still open.
  void (*buffers_end)(receive_user& user) noexcept = nullptr;

  [[nodiscard]] bool in_line() const noexcept {
    return static_cast<const in_line_hook&>(*this).linked();
  }
};
} // namespace detail

// The ring and its line (the header comment).
class receive_buffers : public buffer_ring {
public:
  // As buffer_ring's. The headroom is at least io::received_pieces::head_size (a stream refuses
  // the ring otherwise).
  using buffer_ring::buffer_ring;
  // Every stream over it has been closed: panics for an open one.
  ~receive_buffers();

  // The rest is for the streams.
  // buffer_ring's, whose lease serves the line when it is given back.
  vtr::lease take(std::uint16_t id, std::uint32_t size) noexcept;
  void attach(detail::receive_user& user) noexcept { users_.push_back(user); }
  void detach(detail::receive_user& user) noexcept { users_.erase(user); }
  void stand_in_line(detail::receive_user& user) noexcept { line_.push_back(user); }
  void leave_line(detail::receive_user& user) noexcept {
    if (user.in_line())
      line_.erase(user);
  }
  [[nodiscard]] bool has_line() const noexcept { return !line_.empty(); }
  // Lends what the pool has to the line, from its first on.
  void serve_line() noexcept;
  // The most that one of its buffers receives.
  [[nodiscard]] std::uint32_t largest_arrival() const noexcept {
    return source().buffer_size() - headroom();
  }
  // Whether the streams use one receive for many arrivals (receive.hpp): where the kernel bounds
  // it and tells its end, which a trial says when the process makes its first receive_buffers
  // (detail/flow_trial.hpp).
  [[nodiscard]] bool flows() const noexcept { return flows_; }
  // From now on a receive for each arrival, as on a kernel that failed the trial. For tests.
  void receive_singly() noexcept { flows_ = false; }

private:
  static void recycle(void* ctx, std::byte* storage) noexcept;
  // To the first in the line. The buffer counts as a reader's already.
  void lend(entry& buffer) noexcept;

  vtr::intrusive_list<detail::receive_user, detail::attached_hook> users_;
  vtr::intrusive_list<detail::receive_user, detail::in_line_hook> line_;
  bool flows_ = detail::kernel_flows();
};

} // namespace vtr::uring
