// Optional byte-stream adapter whose reads acquire from a waitable source. The base
// adapter supplies ordered borrowed writes unchanged. Source and queue outlive the
// stream, pending operations and delivered leases. All access occurs on their owner
// core. Close cancels this stream's acquisition, never the shared source.
#pragma once

#include <exception>
#include <vtr/io/stream_adapters.hpp>

namespace vtr::io {

// Selected B-to-stream receive adapter; B receives into a newly acquired source lease.
// Native receive copying remains B's behavior. Read drivers use default coroutine
// frame storage; allocation failure follows its established panic policy.
template <byte_stream B, buffer_source P>
class source_bound_stream : public byte_stream_as_stream<B, P> {
  using base = byte_stream_as_stream<B, P>;
  // Selected parent registration, detached when the terminal result is observed.
  class read_cancellation : cancel_registration {
  public:
    explicit read_cancellation(cancel_token parent) noexcept {
      if (parent.requested())
        source_.request_cancel();
      else
        parent.register_callback(*this, &requested);
    }
    cancel_source& source() noexcept { return source_; }
    cancel_token token() noexcept { return source_.token(); }
    void detach() noexcept { unregister(); }

  private:
    static void requested(cancel_registration* registration) noexcept {
      static_cast<read_cancellation*>(registration)->source_.request_cancel();
    }
    cancel_source source_; // local request shared by acquisition and native read
  };

public:
  class read_awaiter;
  source_bound_stream(B inner, P& source) noexcept(std::is_nothrow_move_constructible_v<B>)
      : base(std::move(inner), source) {}
  source_bound_stream(source_bound_stream&& other) noexcept(std::is_nothrow_move_constructible_v<B>)
      : base(std::move(other)), closed_(other.closed_) {
    VTR_ASSERT(other.reader_ == nullptr);
  }
  ~source_bound_stream() {
    if (reader_ != nullptr)
      vtr::panic("io::source_bound_stream: destroyed with read outstanding");
  }
  // Issues acquisition immediately; a successful result owns its lease until observed
  // or dropped. Pending and completed-but-unresumed operations retain abandonment guards.
  read_awaiter read(cancel_token token = {}) { return {*this, token}; }
  void close() noexcept {
    closed_ = true;
    if (reader_ != nullptr)
      reader_->cancel_.source().request_cancel();
    base::close();
  }
  void abort() noexcept
    requires abortable_stream<B>
  {
    closed_ = true;
    if (reader_ != nullptr)
      reader_->cancel_.source().request_cancel();
    base::abort();
  }

private:
  static vtr::task<void> run_read(source_bound_stream* stream, read_awaiter* operation) {
    error code{};
    vtr::lease result;
    try {
      auto acquired = co_await stream->buffers().acquire(0, operation->cancel_.token());
      if (!acquired) {
        code = stream->closed_ ? error::closed : acquired.error();
      } else if (stream->closed_) {
        code = error::closed;
      } else {
        auto completed =
            co_await stream->inner().read(std::move(*acquired), operation->cancel_.token());
        if (!completed.status) {
          code = completed.status.error();
          if (stream->closed_ && code == error::canceled)
            code = error::closed;
        } else if (*completed.status != 0) {
          VTR_ASSERT(completed.buffer.size() == *completed.status);
          result = std::move(completed.buffer);
        }
      }
    } catch (...) {
      operation->failure_ = std::current_exception();
    }
    std::coroutine_handle<> waiter;
    if (code != error{})
      waiter = operation->end(code);
    else
      waiter = operation->deliver(std::move(result));
    // No access after resumption: observing the result may destroy stream and operation.
    if (waiter)
      waiter.resume();
  }

public:
  // One issued selected read; driver and native awaiter finish before terminal delivery.
  class read_awaiter final : public lease_read {
    friend class source_bound_stream;

  public:
    read_awaiter(source_bound_stream& stream, cancel_token token)
        : lease_read(token), stream_(&stream), cancel_(token) {
      if (stream.reader_ != nullptr)
        vtr::panic("io::source_bound_stream: second read outstanding");
      stream.reader_ = this;
      if (stream.closed_) {
        (void)end(error::closed);
      } else {
        vtr::start_detached(run_read(&stream, this));
      }
    }
    read_awaiter(const read_awaiter&) = delete;
    ~read_awaiter() {
      check_not_abandoned();
      if (stream_ != nullptr && stream_->reader_ == this)
        stream_->reader_ = nullptr;
    }
    bool await_ready() const noexcept { return !pending(); }
    void await_suspend(std::coroutine_handle<> handle) noexcept { waiter_ = handle; }
    // Throws B's failure unchanged; cancellation remains a value. A delivered lease is
    // retained until terminal observation or completed-unawaited destruction.
    outcome<vtr::lease> await_resume() {
      const auto code = resumed();
      cancel_.detach();
      std::exchange(stream_, nullptr)->reader_ = nullptr;
      if (failure_)
        std::rethrow_exception(std::exchange(failure_, nullptr));
      detail::raise_stream_failure(code);
      if (code != error{})
        return std::unexpected(code);
      return std::move(buffer_);
    }

  private:
    source_bound_stream* stream_; // presentation outlives issued read
    read_cancellation cancel_;    // caller token plus stream close cancellation
    std::exception_ptr failure_;  // native/acquire exception, observed once
  };

private:
  read_awaiter* reader_ = nullptr; // issued read until observation or completed drop
  bool closed_ = false;            // closes this view, not the shared source
};

} // namespace vtr::io
