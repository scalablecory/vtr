// A byte stream driven by the test, one operation at a time (decision 0052's tests): each
// write is held until the test completes it (in full or in part) or fails it; an owned
// write's buffer is held after completion until the test releases it (TCP releases on
// acknowledgement, later than completion). Reads complete with the bytes the test feeds,
// at EOF, or with an error. A converted stream (decision 0096): an error that is not a value
// (canceled, no_buffer_space) is thrown from the operation as concepts.hpp's byte_stream
// says, a write after shutdown_write() and an operation after close() as state_conflict
// (closed); a caller not yet converted wraps it in io::legacy_stream. Completions are delivered by
// poll(), never from inside the call that started the operation, the test's call that completed it,
// or a cancellation, as the stream contract requires (concepts.hpp). With `auto_writes`, writes
// complete in full at the next poll().
//
// A test-only double: fixed capacity (max_ops operations in flight, `capacity` bytes of
// fed input and of accepted output), panics when exceeded.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::io::testing {

template <bool Owned = false, std::size_t Capacity = 65536>
class scripted_stream {
public:
  static constexpr std::size_t max_ops = 32;
  static constexpr std::size_t capacity = Capacity;

  scripted_stream() noexcept = default;
  scripted_stream(scripted_stream&&) noexcept = default; // only before any operation
  scripted_stream& operator=(scripted_stream&&) noexcept = default;

  bool auto_writes = false;

  // --- the test's side ----------------------------------------------------------------

  // Writes waiting for the test, oldest first.
  [[nodiscard]] std::size_t pending_writes() const noexcept {
    std::size_t n = 0;
    for (const op& o : ops_)
      n += o.used && o.write && !o.ready;
    return n;
  }
  // The bytes of the oldest pending write (what is left of it) and its option.
  [[nodiscard]] std::string_view pending_bytes() const noexcept {
    const op* o = oldest_write();
    return o ? std::string_view(reinterpret_cast<const char*>(o->buf.bytes().data()), o->buf.size())
             : std::string_view{};
  }
  [[nodiscard]] write_option pending_option() const noexcept {
    const op* o = oldest_write();
    return o ? o->opt : write_option::none;
  }
  // Completes the oldest pending write with `n` bytes accepted (all of them by default;
  // an owned write takes all or nothing).
  void complete_write(std::size_t n = ~std::size_t{0}) noexcept {
    op* o = oldest_write();
    VTR_ASSERT(o);
    if (n > o->buf.size() || o->owned)
      n = o->buf.size();
    accept(*o, n);
  }
  void fail_write(error e = error::connection_reset) noexcept {
    op* o = oldest_write();
    VTR_ASSERT(o);
    o->res = std::unexpected(e);
    o->ready = true;
  }
  // Owned buffers completed and not yet released (held as TCP holds unacknowledged data).
  [[nodiscard]] std::size_t held() const noexcept {
    std::size_t n = 0;
    for (const op& o : ops_)
      n += o.used && o.holding;
    return n;
  }
  // Releases the oldest held owned buffer (back to its pool).
  void release_owned() noexcept {
    op* best = nullptr;
    for (op& o : ops_)
      if (o.used && o.holding && (!best || o.seq < best->seq))
        best = &o;
    VTR_ASSERT(best);
    best->buf.reset();
    best->holding = false;
    if (best->resumed || best->abandoned)
      *best = op{};
  }
  // Every byte accepted by a write so far, in order.
  [[nodiscard]] std::string_view wire() const noexcept {
    return {reinterpret_cast<const char*>(out_), out_size_};
  }
  [[nodiscard]] std::size_t writes_started() const noexcept { return writes_; }

  void feed(std::string_view s) noexcept {
    VTR_ASSERT(in_size_ + s.size() <= Capacity);
    std::memcpy(in_ + in_size_, s.data(), s.size());
    in_size_ += s.size();
  }
  void feed_eof() noexcept { eof_ = true; }
  void fail_reads(error e = error::connection_reset) noexcept { read_error_ = e; }

  // Resumes every operation that has completed. Returns whether any did.
  bool poll() noexcept {
    bool any = false;
    for (op& o : ops_) {
      if (!o.used || o.ready || o.write)
        continue;
      if (in_at_ < in_size_ || eof_ || read_error_ != error{}) // a read with something to give
        finish_read(o);
    }
    if (auto_writes)
      for (op& o : ops_)
        if (o.used && o.write && !o.ready)
          accept(o, o.buf.size());
    for (std::size_t i = 0; i < max_ops; ++i) {
      op& o = ops_[i];
      if (o.used && o.ready && !o.resumed && !o.abandoned && o.h) {
        o.resumed = true;
        auto h = std::exchange(o.h, {});
        any = true;
        h.resume();
      }
    }
    return any;
  }

  // --- the byte_stream side -----------------------------------------------------------

  class awaiter : cancel_registration {
  public:
    awaiter(scripted_stream* s, vtr::lease l, cancel_token t, write_option o, bool write,
            bool owned) noexcept
        : s_(s), l_(std::move(l)), t_(t), o_(o), write_(write), owned_(owned) {}
    awaiter(const awaiter&) = delete;
    ~awaiter() {
      unregister();
      if (idx_ < 0)
        return;
      op& o = s_->ops_[idx_];
      if (o.resumed)
        return;
      o.abandoned = true; // the buffer stays with the operation until it completes
      if (o.ready && !o.holding)
        o = op{};
    }
    bool await_ready() noexcept {
      if (t_.requested()) {
        early_ = error::canceled;
        return true;
      }
      if (s_->closed_ || (write_ && s_->shut_)) {
        early_ = error::closed;
        return true;
      }
      return false;
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      idx_ = s_->allocate();
      op& o = s_->ops_[idx_];
      o.write = write_;
      o.owned = owned_;
      o.opt = o_;
      o.buf = std::move(l_);
      o.h = h;
      o.seq = s_->seq_++;
      if (write_)
        ++s_->writes_;
      t_.register_callback(*this, &on_cancel);
    }
    // Throws: what raise_failure throws for a code that is not a value (concepts.hpp's
    // byte_stream), the lease released.
    completion<std::size_t> await_resume() { return raise_failures(take()); }

  private:
    completion<std::size_t> take() noexcept {
      unregister();
      if (idx_ < 0)
        return {std::unexpected(early_), std::move(l_)};
      op& o = s_->ops_[idx_];
      // A write's lease comes back with its region as given (callers trim it themselves);
      // an owned one that succeeded stays until released.
      completion<std::size_t> c{o.res, {}};
      if (!o.holding) {
        c.buffer = std::move(o.buf);
        o = op{};
      }
      idx_ = -1;
      return c;
    }
    static void on_cancel(cancel_registration* r) noexcept {
      auto* a = static_cast<awaiter*>(r);
      op& o = a->s_->ops_[a->idx_];
      if (o.ready)
        return;
      if (!o.write && a->s_->in_at_ < a->s_->in_size_) {
        a->s_->finish_read(o); // data already there is not lost
        return;
      }
      o.res = std::unexpected(error::canceled);
      o.ready = true;
    }
    scripted_stream* s_;
    vtr::lease l_;
    cancel_token t_;
    write_option o_;
    bool write_, owned_;
    int idx_ = -1;
    error early_{};
  };

  awaiter read(vtr::lease l, cancel_token t = {}) {
    return {this, std::move(l), t, write_option::none, false, false};
  }
  awaiter write(vtr::lease l, cancel_token t = {}, write_option o = write_option::none) {
    return {this, std::move(l), t, o, true, false};
  }
  awaiter write_owned(vtr::lease l, cancel_token t = {}, write_option o = write_option::none)
    requires Owned
  {
    return {this, std::move(l), t, o, true, true};
  }
  // Throws: state_conflict (closed) after close().
  void shutdown_write() {
    if (closed_)
      vtr::raise<vtr::state_conflict>(error::closed);
    shut_ = true;
  }
  void close() noexcept { closed_ = true; }
  // io::abortable_stream: closes, and records that the peer would have seen a reset.
  void abort() noexcept {
    closed_ = true;
    aborted_ = true;
  }
  [[nodiscard]] bool closed() const noexcept { return closed_; }
  [[nodiscard]] bool aborted() const noexcept { return aborted_; }

private:
  struct op {
    bool used = false, write = false, owned = false, ready = false, resumed = false,
         abandoned = false, holding = false;
    write_option opt = write_option::none;
    vtr::lease buf;
    result<std::size_t> res{std::size_t{0}};
    std::coroutine_handle<> h{};
    std::uint64_t seq = 0;
  };
  int allocate() noexcept {
    for (std::size_t i = 0; i < max_ops; ++i)
      if (!ops_[i].used) {
        ops_[i] = op{};
        ops_[i].used = true;
        return static_cast<int>(i);
      }
    vtr::panic("scripted_stream: too many operations in flight");
    return -1;
  }
  op* oldest_write() noexcept {
    op* best = nullptr;
    for (op& o : ops_)
      if (o.used && o.write && !o.ready && (!best || o.seq < best->seq))
        best = &o;
    return best;
  }
  const op* oldest_write() const noexcept {
    return const_cast<scripted_stream*>(this)->oldest_write();
  }
  void accept(op& o, std::size_t n) noexcept {
    VTR_ASSERT(out_size_ + n <= Capacity);
    if (n)
      std::memcpy(out_ + out_size_, o.buf.bytes().data(), n);
    out_size_ += n;
    o.res = n;
    o.ready = true;
    if (o.owned)
      o.holding = true; // until release_owned(), resumed or not
    else if (o.abandoned)
      o = op{};
  }
  void finish_read(op& o) noexcept {
    if (in_at_ < in_size_) {
      const std::size_t n = std::min<std::size_t>(o.buf.tailroom(), in_size_ - in_at_);
      std::memcpy(o.buf.spare().data(), in_ + in_at_, n);
      o.buf.commit(static_cast<std::uint32_t>(n));
      in_at_ += n;
      o.res = n;
    } else if (read_error_ != error{}) {
      o.res = std::unexpected(read_error_);
    } else {
      o.res = std::size_t{0};
    }
    o.ready = true;
    if (o.abandoned)
      o = op{};
  }

  op ops_[max_ops]{};
  std::uint64_t seq_ = 0;
  std::size_t writes_ = 0;
  std::byte in_[Capacity]{};
  std::size_t in_size_ = 0, in_at_ = 0;
  std::byte out_[Capacity]{};
  std::size_t out_size_ = 0;
  bool eof_ = false, shut_ = false, closed_ = false, aborted_ = false;
  error read_error_{};
};
static_assert(converted_stream<scripted_stream<true, 16>>);

} // namespace vtr::io::testing
