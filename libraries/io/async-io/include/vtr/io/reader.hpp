// io::reader: the contiguous window a parser sits on, over any stream.hpp `stream`
// (decision 0054 item 17; the review's 07-parsing.md, "The wrapper and its strategies").
//
// The window is the received bytes not yet consumed, always contiguous. fill() reads once
// from the stream and joins the new buffer to the window by the cheaper copy: when the
// window is empty the new buffer becomes the window (no copy); otherwise the window is
// carried into the new buffer's headroom when it has room and the window is the smaller
// side, or the new bytes are appended behind the window (after moving the window to the
// front of its buffer when that makes room). The window never grows past one buffer: when
// it fills its buffer, the rest of the new buffer waits for the next fill. This default
// carry policy refuses need()/until() beyond the stream's buffer size. The append policy
// instead retains caller-supplied storage and uses that storage's capacity as its bound.
//
// consume() drops bytes from the front. Carry releases an empty buffer; append retains
// its storage. take() hands bytes out as a lease, without a copy for a whole carry
// window, else copied into a buffer from the stream's source (until decision 0053's
// counted parts make a split free). Append always copies to retain its storage.
//
// One coroutine uses a reader at a time; it holds no lock and resumes nothing itself. The
// stream must outlive it. need() and until() are coroutines (a frame each, from the
// default frame allocator); fill() is an awaiter with no frame of its own.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/stream.hpp>

namespace vtr::io {

// What a reader counted: the cost of keeping its window contiguous.
struct reader_stats {
  std::uint64_t reads = 0;          // buffers the stream returned
  std::uint64_t carried_bytes = 0;  // window bytes copied into a new buffer's headroom
  std::uint64_t appended_bytes = 0; // new bytes copied behind the window
  std::uint64_t moved_bytes = 0;    // window bytes moved to the front of their buffer
  std::uint64_t taken_copies = 0;   // take() calls that copied
};

// Refill policies: carry uses received buffers; append retains caller-owned storage.
struct carry {};
struct append {};

// The window over stream S. Append retains the supplied lease even when consumed;
// its capacity, rather than the source buffer size, bounds need() and until().
template <stream S, class Refill = carry>
  requires(std::is_same_v<Refill, carry> || std::is_same_v<Refill, append>)
class reader {
  static constexpr bool appends = std::is_same_v<Refill, append>;
  using inner_read = decltype(std::declval<S&>().read(cancel_token{}));

public:
  class fill_awaiter;

  // `from` must outlive the reader.
  explicit reader(S& from) noexcept
    requires(!appends)
      : s_(&from) {}
  // `storage` becomes the window, including its active bytes; `from` must outlive us.
  reader(S& from, vtr::lease storage) noexcept
    requires(appends)
      : s_(&from), window_(std::move(storage)) {
    VTR_ASSERT(!window_.empty());
  }
  reader(const reader&) = delete;
  reader& operator=(const reader&) = delete;

  // The unconsumed bytes; valid until the next fill(), consume() or take().
  [[nodiscard]] std::span<const std::byte> window() const noexcept { return window_.bytes(); }
  // Whether the stream ended (everything after the window is gone).
  [[nodiscard]] bool at_end() const noexcept { return eof_ && held_.empty(); }
  [[nodiscard]] const reader_stats& stats() const noexcept { return stats_; }

  // Reads once from the stream (or joins bytes an earlier fill could not fit) and joins
  // them to the window. Completes with true when it joined bytes or the window is full,
  // false at the end of the stream; `canceled` (and the stream's other values) as values.
  // Throws: what the stream's read throws.
  fill_awaiter fill(cancel_token token = {}) { return {*this, token}; }

  // Waits until the window holds at least `count` bytes. True; false when the stream ended
  // first (the window holds what remains). Throws: invalid_argument when `count` is over the
  // policy's capacity (carry: source buffer size; append: supplied storage capacity);
  // what the stream's read throws.
  vtr::task<outcome<bool>> need(std::size_t count, cancel_token token = {});

  // Waits until the window holds `delimiter` within its first `max` bytes. The length up
  // to and including the delimiter; 0 when the stream ended, or `max` bytes came, without
  // it (window().size() says which). Throws: invalid_argument for an empty delimiter or a
  // `max` over the policy's capacity; what the stream's read throws.
  vtr::task<outcome<std::size_t>> until(std::span<const std::byte> delimiter, std::size_t max,
                                        cancel_token token = {});

  // Drops the first `count` window bytes (count <= window().size()).
  void consume(std::size_t count) noexcept {
    VTR_ASSERT(count <= window_.size());
    window_.trim_front(static_cast<std::uint32_t>(count));
    if (window_.size() == 0) {
      if constexpr (appends)
        window_.set_region(0, 0);
      else
        window_ = std::move(held_); // empty when nothing is held: the buffer goes back
    }
  }

  // The first min(max, window().size()) bytes as a lease of their own, consumed from the
  // window: the window's own buffer for a whole carry window, else a copy into a buffer
  // from the stream's source. An empty window gives an empty lease. `no_buffer_space`
  // when the copy found the source empty or its buffer too small; consumes nothing.
  outcome<vtr::lease> take(std::size_t max) {
    const std::size_t n = std::min<std::size_t>(max, window_.size());
    if (n == 0)
      return vtr::lease{};
    if (!appends && n == window_.size()) {
      vtr::lease whole = std::move(window_);
      window_ = std::move(held_);
      return whole;
    }
    vtr::lease copy = s_->buffers().try_acquire(0);
    if (copy.empty())
      return std::unexpected(error::no_buffer_space);
    if (n > copy.tailroom())
      return std::unexpected(error::no_buffer_space);
    std::memcpy(copy.append(static_cast<std::uint32_t>(n)).data(), window_.bytes().data(), n);
    ++stats_.taken_copies;
    consume(n);
    return copy;
  }

private:
  void join() noexcept;
  void check_size(std::size_t size) const;

  S* s_;
  vtr::lease window_; // holds the window as its active region
  vtr::lease held_;   // bytes read but not joined: the window filled its buffer
  reader_stats stats_;
  bool eof_ = false; // the stream returned its end
};

// One read of the stream, joined into the window (reader::fill).
template <stream S, class Refill>
  requires(std::is_same_v<Refill, carry> || std::is_same_v<Refill, append>)
class reader<S, Refill>::fill_awaiter {
public:
  fill_awaiter(reader& owner, cancel_token token) : reader_(&owner) {
    if (!owner.held_.empty() || owner.eof_)
      return; // join what is held, or report the end: no read
    ::new (static_cast<void*>(&inner_)) inner_read(owner.s_->read(token));
    engaged_ = true;
  }
  fill_awaiter(const fill_awaiter&) = delete;
  fill_awaiter& operator=(const fill_awaiter&) = delete;
  ~fill_awaiter() {
    if (engaged_)
      inner_.~inner_read();
  }

  bool await_ready() { return !engaged_ || inner_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> awaiting) {
    return inner_.await_suspend(awaiting);
  }
  // Throws: what the stream's read throws.
  outcome<bool> await_resume() {
    reader& owner = *reader_;
    if (engaged_) {
      outcome<vtr::lease> got = inner_.await_resume();
      if (!got)
        return std::unexpected(got.error());
      if (got->empty()) {
        owner.eof_ = true;
        return false;
      }
      ++owner.stats_.reads;
      owner.held_ = std::move(*got);
    } else if (owner.held_.empty()) {
      return false; // the end was reached before
    }
    owner.join();
    return true;
  }

private:
  reader* reader_;
  union {
    inner_read inner_; // the stream's read, while engaged_
  };
  bool engaged_ = false; // inner_ holds a read
};

template <stream S, class Refill>
  requires(std::is_same_v<Refill, carry> || std::is_same_v<Refill, append>)
void reader<S, Refill>::join() noexcept {
  vtr::lease& in = held_;
  const std::uint32_t have = window_.size();
  if (!appends && have == 0) {
    window_ = std::move(in);
    return;
  }
  // Carry: the window is the smaller side and fits the new buffer's headroom.
  if (!appends && have <= in.headroom() && have < in.size()) {
    std::memcpy(in.prepend(have).data(), window_.bytes().data(), have);
    stats_.carried_bytes += have;
    window_ = std::move(in);
    return;
  }
  // Append, moving the window to the front of its buffer first when that makes room.
  if (window_.tailroom() < in.size() && window_.headroom() != 0) {
    std::memmove(window_.storage(), window_.bytes().data(), have);
    window_.set_region(0, have);
    stats_.moved_bytes += have;
  }
  const std::uint32_t n = std::min(in.size(), window_.tailroom());
  std::memcpy(window_.append(n).data(), in.bytes().data(), n);
  stats_.appended_bytes += n;
  in.trim_front(n);
  if (in.size() == 0)
    in.reset();
}

template <stream S, class Refill>
  requires(std::is_same_v<Refill, carry> || std::is_same_v<Refill, append>)
void reader<S, Refill>::check_size(std::size_t size) const {
  const auto capacity = appends ? window_.headroom() + window_.size() + window_.tailroom()
                                : s_->buffers().buffer_size();
  if (size > capacity)
    vtr::raise<vtr::invalid_argument>(error::invalid_argument);
}

template <stream S, class Refill>
  requires(std::is_same_v<Refill, carry> || std::is_same_v<Refill, append>)
vtr::task<outcome<bool>> reader<S, Refill>::need(std::size_t count, cancel_token token) {
  check_size(count);
  while (window_.size() < count) {
    const std::size_t had = window_.size();
    outcome<bool> filled = co_await fill(token);
    if (!filled)
      co_return std::unexpected(filled.error());
    if (!*filled)
      co_return false;
    if (window_.size() == had) // its buffer is full and smaller than `count`
      vtr::raise<vtr::invalid_argument>(error::invalid_argument);
  }
  co_return true;
}

template <stream S, class Refill>
  requires(std::is_same_v<Refill, carry> || std::is_same_v<Refill, append>)
vtr::task<outcome<std::size_t>> reader<S, Refill>::until(std::span<const std::byte> delimiter,
                                                         std::size_t max, cancel_token token) {
  if (delimiter.empty())
    vtr::raise<vtr::invalid_argument>(error::invalid_argument);
  check_size(max);
  std::size_t from = 0; // where the delimiter may still start: earlier bytes were searched
  for (;;) {
    const std::span<const std::byte> w = window();
    const auto at = std::search(w.begin() + static_cast<std::ptrdiff_t>(from), w.end(),
                                delimiter.begin(), delimiter.end());
    if (at != w.end()) {
      const std::size_t length = static_cast<std::size_t>(at - w.begin()) + delimiter.size();
      co_return length <= max ? length : 0;
    }
    if (w.size() >= max)
      co_return std::size_t{0};
    from = w.size() >= delimiter.size() ? w.size() - delimiter.size() + 1 : 0;
    const std::size_t had = w.size();
    outcome<bool> filled = co_await fill(token);
    if (!filled)
      co_return std::unexpected(filled.error());
    if (!*filled || window_.size() == had) // ended, or its buffer is full below `max`
      co_return std::size_t{0};
  }
}

} // namespace vtr::io
