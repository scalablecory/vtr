// The blocks of a device that a drive has chosen, in the form that a volume and a partition
// table want: every failure is a value (io/legacy.hpp, until 13j's E9 converts them). It notes
// the code of the last request that failed, which a volume reports as `io` whatever it was.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/drive/detail/medium.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/legacy.hpp>

namespace vtr::drive::detail {

// The codes with which a device says that its medium is not there, or is another one.
constexpr bool medium_is_gone(errc code) noexcept {
  return code == errc::not_connected || code == errc::not_found || code == errc::closed;
}

template <io::block_device D>
class window {
  // One request. The device's own is made in place, where it stays (legacy_op).
  template <class Request>
  struct noted {
    window* of;
    Request request;
    bool skipped = false; // skip_reads(): it says nothing about the medium
    bool reads = false;
    bool await_ready() noexcept { return request.await_ready(); }
    decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
      return request.await_suspend(waiter);
    }
    auto await_resume() {
      auto done = request.await_resume();
      if (skipped)
        return done;
      if constexpr (requires { done.status; }) {
        if (!done.status)
          of->failed(done.status.error(), reads);
        else if (!of->answered(reads))
          done.status = std::unexpected(io::error::io_failure);
      } else if (!done) {
        of->failed(done.error(), false);
      }
      return done;
    }
  };
  template <class Make>
  auto note(Make make, bool skipped = false, bool reads = false) {
    if constexpr (requires(const D& device) {
                    { device.ready() } -> std::same_as<bool>;
                  })
      refuses_ = !device_->ready();
    return noted<decltype(make())>{this, make(), skipped, reads};
  }

public:
  // `device` outlives it.
  explicit window(D& device) noexcept : device_(&device) {}
  window(const window&) = delete;
  window& operator=(const window&) = delete;

  // All of the device, as it is now.
  void take_all() noexcept {
    shape_ = device_->geometry();
    first_ = 0;
    all_ = true;
  }
  // Blocks that lie within the device that take_all() saw.
  void take(std::uint64_t first, std::uint64_t count) noexcept {
    first_ = first;
    shape_.block_count = count;
    all_ = false;
  }
  [[nodiscard]] bool has_all() const noexcept { return all_; }
  [[nodiscard]] std::uint64_t first() const noexcept { return first_; }
  [[nodiscard]] D& device() const noexcept { return *device_; }

  // The code of the last request that failed, since forget_failure().
  [[nodiscard]] std::optional<errc> failure() const noexcept { return failure_; }
  void forget_failure() noexcept {
    failure_.reset();
    may_read_ = is_another_ = false;
  }
  // While `on`, a request that failed is the last one until forget_failure(): the device refuses
  // those after it. A medium that was away can be there again at once, and what a volume has in
  // its memory must not get to it.
  void stop_at_failure(bool on) noexcept { stops_ = on; }
  // While a volume is mounted, from the medium that `from` says (null: none is), a read that failed
  // is not the last one: what cannot be read may have a copy. On a device that goes on by itself
  // with another medium (counts_medium) no write follows, whatever stop_at_failure() said, until a
  // read has succeeded on the same medium. One that another medium answered fails, and so does
  // everything after it.
  void mounted(const medium_seen<D>* from) noexcept {
    mounted_ = from;
    may_read_ = false;
  }
  // While `on`, no read gets to the medium, and each fails: for a format of one with blocks that
  // cannot be read, which would else be the last request.
  void skip_reads(bool on) noexcept { skips_ = on; }
  // A request ended with `closed`: the device shut down, perhaps without a sign that it lets go
  // of its last buffers (usb/host.hpp). So until new_memory().
  [[nodiscard]] bool may_hold_memory() const noexcept { return shut_down_; }
  // May hold memory, and has moved bytes there: a device that only goes on saying `closed` has
  // not, and does not cost new memory each time that it is asked.
  [[nodiscard]] bool used_memory() const noexcept { return shut_down_ && answered_; }
  // The next requests get memory that the device has not seen.
  void new_memory() noexcept { shut_down_ = answered_ = false; }

  // --- an io::block_device ---
  // The shape that take_all() saw: a medium that goes away can leave the device without one.
  [[nodiscard]] io::block_geometry geometry() const noexcept { return shape_; }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                   io::cancel_token stop = {}) {
    return note(
        [&] {
          return io::make_legacy_block_op(buffer, [&] {
            const std::uint64_t at = skips_ ? ~std::uint64_t{0} : on_device(lba, count, true);
            return device_->read_blocks(at, count, std::move(buffer), stop);
          });
        },
        skips_, true);
  }
  auto write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                    io::block_write how = io::block_write::none) {
    const std::uint64_t count = data.size() / shape_.block_size;
    return note([&] {
      return io::make_legacy_block_op(data, [&] {
        return device_->write_blocks(on_device(lba, count, false), std::move(data), stop, how);
      });
    });
  }
  auto flush(io::cancel_token stop = {}) {
    return note([&] { return io::make_legacy_op([&] { return device_->flush(stop); }); });
  }

private:
  // Whether the next request must not get to the device, for the one that failed before it.
  [[nodiscard]] bool stopped(bool read) const noexcept {
    if (!failure_)
      return false;
    if (is_another_)
      return true;
    if (may_read_)
      return counts_medium<D> && !read;
    return stops_;
  }
  void failed(errc code, bool read) noexcept {
    if (!stopped(read)) { // else this one was only refused
      failure_ = code;
      may_read_ = read && mounted_ != nullptr && !medium_is_gone(code);
    } else if (!read && stops_) {
      may_read_ = false; // the volume has lost a write, and nothing after it is to follow
    }
    shut_down_ = shut_down_ || (code == errc::closed && !refuses_);
  }
  // False when it was another medium that answered.
  bool answered(bool read) noexcept {
    answered_ = true;
    if (!read || !failure_ || !may_read_)
      return true;
    may_read_ = false;
    is_another_ = !mounted_->is_same(*device_);
    if (!is_another_)
      failure_.reset();
    return !is_another_;
  }
  // A block outside of the window becomes one that no device has, and is refused there.
  [[nodiscard]] std::uint64_t on_device(std::uint64_t lba, std::uint64_t count,
                                        bool read) const noexcept {
    const bool inside = lba < shape_.block_count && count <= shape_.block_count - lba;
    return inside && !stopped(read) ? first_ + lba : ~std::uint64_t{0};
  }

  D* device_;
  const medium_seen<D>* mounted_ = nullptr; // mounted()
  io::block_geometry shape_{};
  std::uint64_t first_ = 0;
  std::optional<errc> failure_;
  bool all_ = false;
  bool may_read_ = false;   // the last failure was a read's: mounted()
  bool is_another_ = false; // the read after it was answered, by another medium
  bool stops_ = false;      // stop_at_failure()
  bool skips_ = false;      // skip_reads()
  // The device was not ready() when it got the last request: it refused it, and its controller
  // never saw the memory. sd::card and msc::disk say `closed` then too.
  bool refuses_ = false;
  bool shut_down_ = false; // a request ended with `closed`, since new_memory()
  bool answered_ = false;  // a read or a write succeeded, since new_memory()
};

} // namespace vtr::drive::detail
