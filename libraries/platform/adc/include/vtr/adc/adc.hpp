// Analogue-to-digital converters as drivers see them (decision 0099, in decision 0088's
// style): a controller binds input channels; a channel converts once on request, or
// captures a buffer of samples paced at a rate, with gaps reported rather than hidden.
//
//   error        how a request or a conversion failed
//   to_microvolts(code, bits, reference_uv)   a code's input voltage, rounded
//   code_for(microvolts, bits, reference_uv)  the code an ideal converter gives an input
//   completion   a capture's result, the bytes moved, whether samples were lost, the buffer
//   channel      read(token): one conversion; capture(lease, samples, rate_hz, token): the
//                next `samples` conversions at rate_hz; bits(), reference_uv()
//   controller   attach(n) -> its channel
//
// Codes are unsigned, right-aligned, 0 to 2^bits - 1 (an ideal converter's code for V is
// floor(V x 2^bits / reference), clamped). A capture stores each as 2 little-endian bytes
// (bits up to 16) after what the lease holds.
//
// Operations follow the async-io rules (vtr/io/concepts.hpp): a capture owns its lease
// until its terminal completion; a malformed request (no samples, no room for them, a rate
// of 0) is invalid_argument before anything changes, a rate the converter cannot pace
// unsupported; a full queue no_buffer_space. A controller converts for one request at a
// time, in submission order. A cancel of a queued operation completes it canceled; of a
// running capture, it stops at a sample (canceled, with the samples that came). A
// conversion the converter flags as failed is error::conversion: a read completes with it;
// a capture stops there, with the samples before it. Samples a capture could not take in
// time (the converter's FIFO overflowed) are lost: the capture goes on and its completion
// has `discontinuity` set. Completions come from the controller's poll().
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::adc {

// Why an ADC request or conversion failed.
enum class error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a malformed request, or a channel past the controller's
  unsupported,      // a rate the converter cannot pace
  in_use,           // the channel is already bound
  no_buffer_space,  // the controller's queue is full
  timeout,          // no conversion came within the controller's bound
  fault,            // any other controller failure (a register reading all ones)
  conversion,       // the converter flagged the conversion as failed
  samples_lost,     // a gap, for who asked for every sample (volts.hpp's measure)
  timed_out,        // the limit of io::within ended the wait
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::canceled:
    return "canceled";
  case error::invalid_argument:
    return "there is no such input, or the request is not a valid one";
  case error::unsupported:
    return "the converter cannot measure at this rate";
  case error::in_use:
    return "another part of the program has this input";
  case error::no_buffer_space:
    return "too many requests wait for this converter";
  case error::timeout:
    return "the converter does not answer";
  case error::fault:
    return "the converter's controller failed";
  case error::conversion:
    return "the converter says that a measurement failed";
  case error::samples_lost:
    return "samples were lost: the program did not take them in time";
  case error::timed_out:
    return "the time that the program gave it was over";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

inline constexpr std::uint32_t sample_bytes = 2; // a captured code

// The input voltage of `code` on a converter of `bits` against `reference_uv`: the middle of
// the code's step, code + 1/2 steps, in microvolts (rounded down).
[[nodiscard]] constexpr std::uint64_t to_microvolts(std::uint32_t code, std::uint8_t bits,
                                                    std::uint32_t reference_uv) noexcept {
  return ((2 * std::uint64_t{code} + 1) * reference_uv) >> (bits + 1);
}
// The code an ideal converter gives `microvolts`: floor(V x 2^bits / reference), clamped to
// the top code. 0 for a reference of 0.
[[nodiscard]] constexpr std::uint32_t code_for(std::uint64_t microvolts, std::uint8_t bits,
                                               std::uint32_t reference_uv) noexcept {
  if (reference_uv == 0)
    return 0;
  const std::uint64_t top = (std::uint64_t{1} << bits) - 1;
  const std::uint64_t code = (microvolts << bits) / reference_uv;
  return static_cast<std::uint32_t>(code > top ? top : code);
}

// A capture's terminal result.
struct completion {
  result<void> status;
  std::uint32_t transferred = 0; // bytes of samples appended (all of them on success)
  bool discontinuity = false;    // samples were lost between two of these
  vtr::lease buffer;
};

// The request check every controller makes: at least one sample, room for them, a rate.
constexpr result<void> check_capture(std::uint32_t samples, std::uint32_t rate_hz,
                                     std::uint32_t tailroom) noexcept {
  if (samples == 0 || rate_hz == 0 || std::uint64_t{samples} * sample_bytes > tailroom)
    return std::unexpected(error::invalid_argument);
  return {};
}

// One input. Move-only; destroying it frees the channel (operations in flight still
// complete).
template <class C>
concept channel =
    std::movable<C> && requires(C& c, const C& cc, vtr::lease l, std::uint32_t samples,
                                std::uint32_t rate_hz, io::cancel_token t) {
      { c.read(t) } -> io::awaiter_of<result<std::uint32_t>>;
      { c.capture(std::move(l), samples, rate_hz, t) } -> io::awaiter_of<completion>;
      { cc.bits() } noexcept -> std::same_as<std::uint8_t>;
      { cc.reference_uv() } noexcept -> std::same_as<std::uint32_t>;
    };

// A controller: attach(n) binds input n (invalid_argument past its inputs, in_use when
// bound). Completions come from poll().
template <class C>
concept controller = io::event_source<C> && requires(C& c, std::uint32_t n) {
  typename C::channel_type;
  requires channel<typename C::channel_type>;
  { c.attach(n) } noexcept -> std::same_as<result<typename C::channel_type>>;
};

} // namespace vtr::adc
