// An SPI controller out of a driver that waits for its bus (decision 0243, item 13):
//
//   vtr::fixed_buffer_pool<16, 2> buffers;                    // before the bus
//   spi::immediate bus(driver);                               // done when it is polled once
//   auto flash = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});
//   const auto id = co_await spi::command<3>(*flash, 0x9f);
//
// **Each transaction holds the core until it is done**: 32 us for four bytes at 1 MHz, and as
// long as the driver's own bound when it fails. Nothing else of the program runs meanwhile.
// Between two transactions everything else does: poll() makes one, in the order in which they
// were asked for.
//
// The driver is any object with a call of this shape, as `serial_bus` has it:
//
//   transfer({.chip_select, .mode, .max_hz}, bytes to write, bytes to read)
//
// under one chip select, with zeros going out during the read. It returns a
// std::expected<void, E> where E has timeout. The driver has opened its bus, and outlives this
// object. Its simulated form with the chip models that belong to it serves as well, to try a
// task on a PC.
//
// What it can do is what the driver can: a write, a read, or a write and then a read, in words
// of 8 bits with the highest first, on two data lines, with a chip select that is low while it
// is on and no pauses around it. attach() refuses another configuration, and transfer() another
// message, an exchange too (`unsupported`).
//
// Failures (error, spi.hpp): timeout is the driver's; anything else that it says is `fault`. It
// does not say how many bytes went before, so `transferred` is 0 after both. A cancel counts
// until the transaction's turn.
//
// Nothing is allocated, and there is no queue that could be full: who waits is linked through
// its own frame. The tasks that wait end before this object does.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/time/time.hpp>

namespace vtr::spi {

namespace detail {
// A mode for a driver whose own enumeration has Motorola's numbers too.
struct any_mode {
  mode value;
  template <class E>
    requires std::is_enum_v<E>
  constexpr operator E() const noexcept {
    return static_cast<E>(value);
  }
};
} // namespace detail

// A driver that returns when its transaction has ended.
template <class B>
concept waiting_controller = requires(B& bus, std::uint32_t number, std::span<const std::uint8_t> w,
                                      std::span<std::uint8_t> r) {
  {
    bus.transfer({.chip_select = number, .mode = detail::any_mode{}, .max_hz = number}, w, r)
        .has_value()
  } -> std::same_as<bool>;
  bus.transfer({.chip_select = number, .mode = detail::any_mode{}, .max_hz = number}, w, r)
          .error() ==
      decltype(bus.transfer({.chip_select = number, .mode = detail::any_mode{}, .max_hz = number},
                            w, r))::error_type::timeout;
};
// One that knows at which clock it runs a chip that bears `max_hz`: 0 for none.
template <class B>
concept tells_rate = requires(const B& bus, std::uint32_t max_hz) {
  { bus.clock_hz(max_hz) } noexcept -> std::same_as<std::uint32_t>;
};
// One that knows how many chip selects it has.
template <class B>
concept counts_selects = requires(const B& bus) {
  { bus.chip_selects() } noexcept -> std::convertible_to<std::uint32_t>;
};

// Mirrored in `libraries/platform/i2c/include/vtr/i2c/immediate.hpp`: change both.
template <waiting_controller Bus>
class immediate {
public:
  static constexpr std::uint32_t max_chip_selects = 32;

  // One transaction, awaited where it is made. Destroyed while it waits, it is not made.
  class [[nodiscard]] operation : queue_hook {
  public:
    operation(immediate& on, const device_config& to, vtr::lease buffer, const message& wire,
              io::cancel_token stop) noexcept
        : on_(&on), to_(to), wire_(wire), stop_(stop),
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
      if (!check(to_, done_.buffer.size(), wire_))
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
      const segment_kind first = wire.segments[0].kind;
      if (wire.count == 1)
        return first != segment_kind::exchange;
      return wire.count == 2 && first == segment_kind::write &&
             wire.segments[1].kind == segment_kind::read;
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
      const auto ended = bus.transfer({.chip_select = to_.chip_select,
                                       .mode = detail::any_mode{to_.mode},
                                       .max_hz = to_.max_hz},
                                      wire.first(out), wire.subspan(out));
      if (ended.has_value()) {
        done_.transferred = static_cast<std::uint32_t>(bytes.size());
        return;
      }
      using failure = std::remove_cvref_t<decltype(ended.error())>;
      (void)refuse(ended.error() == failure::timeout ? error::timeout : error::fault);
    }

    immediate* on_;
    device_config to_;
    message wire_;
    io::cancel_token stop_;
    std::coroutine_handle<> waiter_{};
    completion done_;
  };

  // One chip select on this bus. This object outlives it.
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
    // The clock at which the driver runs this chip; the chip's limit when it does not tell.
    [[nodiscard]] std::uint32_t clock_hz() const noexcept { return hz_; }
    // From the next transfer() on the chip bears `max_hz`, for one that starts slowly. As
    // attach() has it: invalid_argument for 0, and here for a device that was moved from;
    // unsupported for a clock that the driver cannot run so slowly. Then nothing changes.
    [[nodiscard]] result<void> rate(std::uint32_t max_hz) noexcept {
      if (max_hz == 0 || on_ == nullptr)
        return std::unexpected(error::invalid_argument);
      const std::uint32_t hz = on_->rate_for(max_hz);
      if (hz == 0)
        return std::unexpected(error::unsupported);
      config_.max_hz = max_hz;
      hz_ = hz;
      return {};
    }

  private:
    friend class immediate;
    device(immediate* on, const device_config& config, std::uint32_t hz) noexcept
        : on_(on), config_(config), hz_(hz) {}
    void reset() noexcept {
      if (on_ != nullptr)
        on_->bound_ &= ~(1u << config_.chip_select);
      on_ = nullptr;
    }
    immediate* on_ = nullptr;
    device_config config_{};
    std::uint32_t hz_ = 0;
  };
  using device_type = device;

  explicit immediate(Bus& bus) noexcept : bus_(&bus) {}
  immediate(const immediate&) = delete;
  immediate& operator=(const immediate&) = delete;
  ~immediate() { VTR_ASSERT(waiting_.empty()); }

  // Binds a chip select: invalid_argument for a malformed configuration or a chip select past
  // the last; unsupported for one that the driver's call cannot express (see the top of this
  // file), or a clock that it cannot run so slowly; in_use when it is bound.
  [[nodiscard]] result<device> attach(const device_config& config) noexcept {
    if (const auto well_formed = check_config(config); !well_formed)
      return std::unexpected(well_formed.error());
    if (config.chip_select >= selects())
      return std::unexpected(error::invalid_argument);
    const std::uint32_t hz = rate_for(config.max_hz);
    if (hz == 0 || !can_do(config))
      return std::unexpected(error::unsupported);
    const std::uint32_t bit = 1u << config.chip_select;
    if ((bound_ & bit) != 0)
      return std::unexpected(error::in_use);
    bound_ |= bit;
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
  static constexpr bool can_do(const device_config& c) noexcept {
    return c.word_bits == 8 && c.order == bit_order::msb_first && c.duplex == duplex::full &&
           c.cs == cs_polarity::active_low && c.fill == 0 && c.cs_setup_ns == 0 &&
           c.cs_hold_ns == 0 && c.cs_idle_ns == 0;
  }
  std::uint32_t selects() const noexcept {
    if constexpr (counts_selects<Bus>)
      if (const std::uint32_t has = bus_->chip_selects(); has < max_chip_selects)
        return has;
    return max_chip_selects;
  }
  std::uint32_t rate_for(std::uint32_t max_hz) const noexcept {
    if constexpr (tells_rate<Bus>)
      return bus_->clock_hz(max_hz);
    else
      return max_hz;
  }

  Bus* bus_;
  std::uint32_t bound_ = 0; // a bit for each chip select
  intrusive_queue<operation> waiting_;
};

} // namespace vtr::spi
