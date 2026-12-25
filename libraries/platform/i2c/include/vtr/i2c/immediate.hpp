// An I²C controller out of a driver that waits for its bus (decision 0243, item 13):
//
//   vtr::fixed_buffer_pool<16, 2> buffers;                   // before the bus
//   i2c::immediate bus(driver);                              // done when it is polled once
//   auto sensor = i2c::chip_at(bus, buffers, 0x48, 400'000);
//   const auto bytes = co_await i2c::read_register<2>(*sensor, 0x00);
//
// **Each transaction holds the core until it is done**: 0.12 ms for a register of two bytes at
// 400 kHz, 0.5 ms at 100 kHz, and as long as the driver's own bound where a chip holds the
// clock. Nothing else of the program runs meanwhile. Between two transactions everything else
// does: poll() makes one, in the order in which they were asked for.
//
// The driver is any object with a call of this shape, as `serial_bus` has it:
//
//   write_read(address, bytes to write, bytes to read)
//
// It returns a std::expected<void, E> where E has nak_address, nak_data, arbitration and
// timeout. The driver has opened its bus, and outlives this object. Its simulated form with
// the chip models that belong to it serves as well, to try a task on a PC.
//
// What it can do is what the driver can: a write, a read, or a write and then a read, for
// 7-bit addresses. Any other message is `unsupported`, a probe too. The driver's rate is the
// bus's rate, so a chip that is slower is refused (`unsupported`).
//
// Failures (error, i2c.hpp): nack_address, nack_data, arbitration_lost and timeout are the
// driver's; anything else that it says is `fault`. It does not say how many bytes went before,
// so `transferred` is 0 after each of them. A cancel counts until the transaction's turn.
//
// Nothing is allocated, and there is no queue that could be full: who waits is linked through
// its own frame. The tasks that wait end before this object does.
#pragma once

#include <array>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::i2c {

namespace detail {
template <class E>
concept names_bus_failures = requires {
  { E::nak_address } -> std::convertible_to<E>;
  { E::nak_data } -> std::convertible_to<E>;
  { E::arbitration } -> std::convertible_to<E>;
  { E::timeout } -> std::convertible_to<E>;
};
template <names_bus_failures E>
constexpr error error_of(E why) noexcept {
  if (why == E::nak_address)
    return error::nack_address;
  if (why == E::nak_data)
    return error::nack_data;
  if (why == E::arbitration)
    return error::arbitration_lost;
  return why == E::timeout ? error::timeout : error::fault;
}
} // namespace detail

// A driver that returns when its transaction has ended.
template <class B>
concept waiting_controller = requires(B& bus, std::uint8_t address, std::span<const std::uint8_t> w,
                                      std::span<std::uint8_t> r) {
  { bus.write_read(address, w, r).has_value() } -> std::same_as<bool>;
  requires detail::names_bus_failures<typename decltype(bus.write_read(address, w, r))::error_type>;
};
// One that knows its rate: 0 while it is not open.
template <class B>
concept tells_rate = requires(const B& bus) {
  { bus.clock_hz() } noexcept -> std::same_as<std::uint32_t>;
};

// Mirrored in `libraries/platform/spi/include/vtr/spi/immediate.hpp`: change both.
template <waiting_controller Bus>
class immediate {
public:
  // One transaction, awaited where it is made. Destroyed while it waits, it is not made.
  class [[nodiscard]] operation : queue_hook {
  public:
    operation(immediate& on, const device_config& to, vtr::lease buffer, const message& wire,
              io::cancel_token stop) noexcept
        : on_(&on), to_(to.address), wire_(wire), stop_(stop),
          done_{.status = {}, .transferred = 0, .buffer = std::move(buffer)} {}
    operation(const operation&) = delete;
    operation& operator=(const operation&) = delete;
    ~operation() {
      if (this->queued())
        (void)on_->waiting_.remove(*this);
    }

    bool await_ready() noexcept {
      if (stop_.requested())
        return refuse(error::canceled);
      if (!check(done_.buffer.size(), wire_))
        return refuse(error::invalid_argument);
      return can_do(wire_) ? false : refuse(error::unsupported);
    }
    void await_suspend(std::coroutine_handle<> waiter) noexcept {
      waiter_ = waiter;
      on_->waiting_.push(*this);
    }
    completion await_resume() noexcept { return std::move(done_); }

  private:
    friend class immediate;
    friend class intrusive_queue<operation>;
    bool refuse(error why) noexcept {
      done_.status = std::unexpected(why);
      return true;
    }
    static bool can_do(const message& wire) noexcept {
      const bool reads_last = wire.segments[wire.count - 1].kind == segment_kind::read;
      return wire.bytes() != 0 &&
             (wire.count == 1 ||
              (wire.count == 2 && wire.segments[0].kind == segment_kind::write && reads_last));
    }
    void run(Bus& bus) noexcept {
      if (stop_.requested()) {
        (void)refuse(error::canceled);
        return;
      }
      const std::span<std::byte> bytes = done_.buffer.bytes();
      const std::span<std::uint8_t> wire(reinterpret_cast<std::uint8_t*>(bytes.data()),
                                         bytes.size());
      const std::size_t out =
          wire_.segments[0].kind == segment_kind::write ? wire_.segments[0].bytes : 0;
      const auto ended =
          bus.write_read(static_cast<std::uint8_t>(to_.value), wire.first(out), wire.subspan(out));
      if (ended.has_value())
        done_.transferred = static_cast<std::uint32_t>(bytes.size());
      else
        (void)refuse(detail::error_of(ended.error()));
    }

    immediate* on_;
    address to_;
    message wire_;
    io::cancel_token stop_;
    std::coroutine_handle<> waiter_{};
    completion done_;
  };

  // One address on this bus. This object outlives it.
  class device {
  public:
    device() noexcept = default;
    device(device&& other) noexcept
        : on_(std::exchange(other.on_, nullptr)), config_(other.config_), hz_(other.hz_) {}
    device& operator=(device&& other) noexcept {
      if (this != &other) {
        reset();
        on_ = std::exchange(other.on_, nullptr);
        config_ = other.config_;
        hz_ = other.hz_;
      }
      return *this;
    }
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    operation transfer(vtr::lease buffer, const message& wire,
                       io::cancel_token stop = {}) noexcept {
      return operation(*on_, config_, std::move(buffer), wire, stop);
    }
    [[nodiscard]] const device_config& config() const noexcept { return config_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept { return hz_; }

  private:
    friend class immediate;
    device(immediate* on, const device_config& config, std::uint32_t hz) noexcept
        : on_(on), config_(config), hz_(hz) {}
    void reset() noexcept {
      if (on_ != nullptr)
        on_->bound_[config_.address.value / 32] &= ~(1u << (config_.address.value % 32));
      on_ = nullptr;
    }
    immediate* on_ = nullptr;
    device_config config_{};
    std::uint32_t hz_ = 0;
  };
  using device_type = device;

  // The driver tells the rate at which its bus runs, or the program does.
  explicit immediate(Bus& bus) noexcept
    requires tells_rate<Bus>
      : bus_(&bus) {}
  immediate(Bus& bus, std::uint32_t hz) noexcept
    requires(!tells_rate<Bus>)
      : bus_(&bus), hz_(hz) {}
  immediate(const immediate&) = delete;
  immediate& operator=(const immediate&) = delete;
  ~immediate() { VTR_ASSERT(waiting_.empty()); }

  // Binds an address: invalid_argument for a malformed one; unsupported for one of 10 bits, or
  // a chip that is slower than the bus; in_use when it is bound; fault while the driver is not
  // open.
  [[nodiscard]] result<device> attach(const device_config& config) noexcept {
    if (const auto well_formed = check_config(config); !well_formed)
      return std::unexpected(well_formed.error());
    const std::uint32_t hz = rate();
    if (hz == 0)
      return std::unexpected(error::fault);
    if (config.address.ten_bit || config.max_hz < hz)
      return std::unexpected(error::unsupported);
    std::uint32_t& word = bound_[config.address.value / 32];
    const std::uint32_t bit = 1u << (config.address.value % 32);
    if ((word & bit) != 0)
      return std::unexpected(error::in_use);
    word |= bit;
    return device(this, config, hz);
  }

  // Makes the transaction that has waited longest, and resumes its task. One for each call,
  // so that a task that asks without a pause does not keep the others from their turn.
  bool poll() noexcept {
    operation* const next = waiting_.pop();
    if (next == nullptr)
      return false;
    next->run(*bus_);
    next->waiter_.resume();
    return true;
  }
  // Nothing comes from this bus by itself. So `exec::run` can say that a task waits for what
  // cannot come, where every other source is simulated too.
  [[nodiscard]] time::instant next_due() const noexcept {
    return waiting_.empty() ? time::instant::max() : time::instant::min();
  }
  void advance_to(time::instant) noexcept {}

private:
  std::uint32_t rate() const noexcept {
    if constexpr (tells_rate<Bus>)
      return bus_->clock_hz();
    else
      return hz_;
  }

  Bus* bus_;
  std::uint32_t hz_ = 0;
  std::array<std::uint32_t, 4> bound_{}; // a bit for each 7-bit address
  intrusive_queue<operation> waiting_;
};

} // namespace vtr::i2c
