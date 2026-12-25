// Readings in volts, without a code or a byte in sight (decision 0243, item 10):
//
//   const auto battery = co_await adc::read_volts(input);
//
//   adc::samples<100> memory; // before the converter, which writes to it
//   const auto got = co_await adc::measure(input, memory, 1000); // 100 at 1000 a second
//   if (got)
//     for (const float volts : *got) ...
//
// The voltage is the one at the pin: the middle of the step that the code names, against
// the reference that the channel tells. The highest code stands for "this or more":
// `volts >= most_volts(input)` asks for it.
//
// `measure` succeeds with every sample or not at all: when some were lost, it is
// `samples_lost`. A program that can use a series with a gap takes `capture`.
//
// Nothing is allocated, and there is no coroutine frame: each call returns an awaiter, which
// is awaited where it is made.
#pragma once

#include <array>
#include <compare>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <span>
#include <utility>
#include <vtr/adc/adc.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::adc {

namespace detail {

// What turns a channel's codes into volts.
struct volt_scale {
  // The middle of the code's step, which is an odd number of half steps.
  [[nodiscard]] float volts(std::uint32_t code) const noexcept {
    return static_cast<float>(2 * code + 1) * half_step;
  }
  float half_step;
};
[[nodiscard]] volt_scale scale_of(const channel auto& input) noexcept {
  return {static_cast<float>(input.reference_uv()) /
          (1e6f * static_cast<float>(std::uint32_t{2} << input.bits()))};
}

} // namespace detail

// What the converter gives for its highest code: this voltage, or any above it.
[[nodiscard]] float most_volts(const channel auto& input) noexcept {
  return detail::scale_of(input).volts((std::uint32_t{1} << input.bits()) - 1);
}

// The memory of N samples, which `measure` fills. It outlives the converter, which writes to
// it, and serves one `measure` at a time.
template <std::size_t N>
  requires(N >= 1 && N <= UINT32_MAX / sample_bytes)
class samples {
public:
  [[nodiscard]] std::span<std::byte> bytes() noexcept { return bytes_; }

private:
  std::array<std::byte, N * sample_bytes> bytes_{};
};

// What `measure` gives: the samples in volts, in the order in which they were taken. A view
// into the `samples`, for as long as they hold these.
class measured {
public:
  // Goes through the samples, and works out each one's volts when it is asked for.
  class iterator {
  public:
    using value_type = float;
    using difference_type = std::ptrdiff_t;
    iterator() noexcept = default;
    float operator*() const noexcept { return (*of_)[at_]; }
    iterator& operator++() noexcept {
      ++at_;
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator was = *this;
      ++at_;
      return was;
    }
    bool operator==(const iterator&) const noexcept = default;

  private:
    friend class measured;
    iterator(const measured& of, std::size_t at) noexcept : of_(&of), at_(at) {}
    const measured* of_ = nullptr;
    std::size_t at_ = 0;
  };

  measured(std::span<const std::byte> codes, detail::volt_scale scale) noexcept
      : codes_(codes), scale_(scale) {}
  [[nodiscard]] std::size_t size() const noexcept { return codes_.size() / sample_bytes; }
  // `at` is less than size().
  [[nodiscard]] float operator[](std::size_t at) const noexcept {
    return scale_.volts(std::to_integer<std::uint32_t>(codes_[2 * at]) |
                        std::to_integer<std::uint32_t>(codes_[2 * at + 1]) << 8);
  }
  [[nodiscard]] iterator begin() const noexcept { return {*this, 0}; }
  [[nodiscard]] iterator end() const noexcept { return {*this, size()}; }

private:
  std::span<const std::byte> codes_; // two bytes each, the low one first
  detail::volt_scale scale_;
};
static_assert(std::forward_iterator<measured::iterator>);

namespace detail {

// An operation of the channel, and what makes its result one in volts.
template <class Op, class Finish>
class [[nodiscard]] volts_awaiter {
public:
  template <class Start>
  volts_awaiter(Start&& start, Finish finish) : op_(start()), finish_(finish) {}
  volts_awaiter(const volts_awaiter&) = delete;
  volts_awaiter& operator=(const volts_awaiter&) = delete;

  bool await_ready() noexcept(noexcept(op_.await_ready())) { return op_.await_ready(); }
  template <class Promise>
  decltype(auto) await_suspend(std::coroutine_handle<Promise> waiter) noexcept(
      noexcept(op_.await_suspend(waiter))) {
    return op_.await_suspend(waiter);
  }
  auto await_resume() noexcept(noexcept(op_.await_resume())) { return finish_(op_.await_resume()); }

private:
  Op op_;
  Finish finish_;
};

struct one_in_volts {
  volt_scale scale;
  result<float> operator()(const result<std::uint32_t>& code) const noexcept {
    if (!code)
      return std::unexpected(code.error());
    return scale.volts(*code);
  }
};
struct all_in_volts {
  std::span<const std::byte> memory;
  volt_scale scale;
  result<measured> operator()(const completion& done) const noexcept {
    if (!done.status)
      return std::unexpected(done.status.error());
    if (done.discontinuity)
      return std::unexpected(error::samples_lost);
    return measured(memory, scale);
  }
};

} // namespace detail

// One reading, in volts. Errors: as `read` has them.
template <channel Channel>
auto read_volts(Channel& input, io::cancel_token stop = {}) {
  auto start = [&] { return input.read(stop); };
  return detail::volts_awaiter<decltype(start()), detail::one_in_volts>(
      start, detail::one_in_volts{detail::scale_of(input)});
}

// N readings at `rate_hz` a second, in volts. Errors: as `capture` has them, among them
// `unsupported` for a rate that the converter cannot pace; and `samples_lost`, when the
// program did not take them in time.
template <channel Channel, std::size_t N>
auto measure(Channel& input, samples<N>& memory, std::uint32_t rate_hz,
             io::cancel_token stop = {}) {
  auto start = [&] {
    return input.capture(vtr::lease::borrow(memory.bytes()), static_cast<std::uint32_t>(N), rate_hz,
                         stop);
  };
  return detail::volts_awaiter<decltype(start()), detail::all_in_volts>(
      start, detail::all_in_volts{memory.bytes(), detail::scale_of(input)});
}

} // namespace vtr::adc
