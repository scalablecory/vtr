// I²S (and its PCM/TDM relatives) as drivers see it (decision 0088): a controller opens
// one stream port with a frame format; the port plays buffers of frames and captures
// frames into buffers, continuously, with gaps in the stream reported rather than hidden.
//
//   error          how a request or the stream failed
//   format         where the data sits against the frame clock (I²S, left-justified,
//                  right-justified, DSP A and B)
//   role           who drives the bit and frame clocks
//   stream_config  frame rate, channels, sample and slot bits, format, role
//   completion     the result, the bytes moved, whether the stream had a gap before this
//                  buffer, and the buffer
//   transmitter    write(lease, token): queue frames to play
//   receiver       read(lease, frames, token): capture the next frames
//   output, input  a transmitter or a receiver with config(), frame_rate() and stop()
//   port           both
//   controller     open(config) -> its port
//
// Buffers hold whole frames: `channels` samples a frame, each sample_bytes() bytes
// (2 for up to 16 bits, 4 for up to 32), little-endian, right-aligned and sign-extended.
// On the wire each sample takes slot_bits bit clocks (its most significant bit first, as
// the formats define).
//
// The stream. Writes queued on a port are played back to back, each starting at the
// frame after the previous one's last. When the queue runs dry the controller keeps the
// clocks running and plays silence (zero samples), and the next write's completion has
// `discontinuity` set: the listener heard a gap before it. Capture starts with the first
// read and runs on; frames that arrive while no read is queued are dropped, and the next
// read's completion has `discontinuity` set. Both are also counted by the port. The first
// write or read after open() or stop() starts the stream and has no discontinuity.
// stop() ends the stream at once: every queued or playing write and read completes with
// error::stopped (with what moved), and the clocks stop.
//
// Operations follow the async-io rules (vtr/io/concepts.hpp): an operation owns its lease
// until its terminal completion, which returns it; a malformed request (not whole frames,
// a read with no room for its frames) is refused with invalid_argument before anything
// changes, the lease returned unchanged; a full queue is no_buffer_space at once. A
// write completes when its last frame has been played, a read when its last frame has
// arrived. A cancel of a queued operation completes it canceled; of a playing or filling
// one, the controller stops it at a frame boundary (canceled, with the frames that moved)
// and the stream goes on with the next. Completions come from the controller's poll().
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::i2s {

enum class error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a malformed configuration or request; nothing changed
  unsupported,      // a configuration the controller cannot do (a format, a rate, a role)
  in_use,           // the controller's port is already open
  no_buffer_space,  // the port's queue is full
  stopped,          // stop() ended the stream while the operation was pending
  timeout,          // the controller's bound expired (in the target role: no clock came)
  fault,            // any other controller failure (a DMA error)
  timed_out,        // the limit of io::within ended it
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::canceled:
    return "canceled";
  case error::invalid_argument:
    return "the request is not a valid one: nothing changed";
  case error::unsupported:
    return "this controller cannot do that: check the format, the rate and which end gives the "
           "clock";
  case error::in_use:
    return "another part of the program has this port";
  case error::no_buffer_space:
    return "too many blocks of sound wait for this port";
  case error::stopped:
    return "the sound was stopped";
  case error::timeout:
    return "the sound does not move on in time: does the other end give a clock?";
  case error::fault:
    return "the sound controller failed";
  case error::timed_out:
    return "the time that the program gave it was over";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

// Where a frame's data sits against the frame clock (LRCLK, FS):
//   i2s              left channel while LRCLK is low, data one bit clock after its edge
//   left_justified   left while LRCLK is high, data at its edge
//   right_justified  left while high, data ending at the next edge
//   dsp_a            a one-bit FS pulse, data one bit clock after it (PCM short frame)
//   dsp_b            a one-bit FS pulse, data at it
enum class format : std::uint8_t { i2s, left_justified, right_justified, dsp_a, dsp_b };
enum class role : std::uint8_t {
  controller, // this end drives the bit and frame clocks
  target,     // the other end does; the frame rate is what it runs at
};

struct stream_config {
  std::uint32_t frame_rate = 48'000;
  std::uint8_t channels = 2;     // samples a frame (slots); the two-channel formats need 2
  std::uint8_t sample_bits = 16; // 8 to 32
  std::uint8_t slot_bits = 0;    // bit clocks a sample takes on the wire; 0: sample_bits
  i2s::format format = format::i2s;
  i2s::role role = role::controller;
  friend constexpr bool operator==(const stream_config&, const stream_config&) = default;
};

constexpr std::uint32_t sample_bytes(std::uint8_t bits) noexcept { return bits <= 16 ? 2u : 4u; }
constexpr std::uint32_t frame_bytes(const stream_config& c) noexcept {
  return c.channels * sample_bytes(c.sample_bits);
}
constexpr std::uint8_t slot_bits(const stream_config& c) noexcept {
  return c.slot_bits == 0 ? c.sample_bits : c.slot_bits;
}

// The configuration check every controller makes in open() before its own limits.
constexpr result<void> check_config(const stream_config& c) noexcept {
  const bool two_channel = c.format == format::i2s || c.format == format::left_justified ||
                           c.format == format::right_justified;
  if (c.frame_rate == 0 || c.channels == 0 || c.channels > 16 || (two_channel && c.channels != 2) ||
      c.sample_bits < 8 || c.sample_bits > 32 ||
      (c.slot_bits != 0 && (c.slot_bits < c.sample_bits || c.slot_bits > 32)))
    return std::unexpected(error::invalid_argument);
  return {};
}

// Sample i of a buffer, sign-extended from sample_bits, and its store (masked).
constexpr std::int32_t load_sample(std::span<const std::byte> b, std::uint32_t i,
                                   std::uint8_t bits) noexcept {
  const std::uint32_t n = sample_bytes(bits);
  std::uint32_t v = 0;
  for (std::uint32_t k = 0; k < n; ++k)
    v |= static_cast<std::uint32_t>(b[i * n + k]) << (8 * k);
  const std::uint32_t sign = 1u << (bits - 1);
  const std::uint32_t mask = bits >= 32 ? ~0u : (1u << bits) - 1u;
  v &= mask;
  return static_cast<std::int32_t>((v ^ sign) - sign);
}
constexpr void store_sample(std::span<std::byte> b, std::uint32_t i, std::uint8_t bits,
                            std::int32_t s) noexcept {
  const std::uint32_t n = sample_bytes(bits);
  std::uint32_t v = static_cast<std::uint32_t>(s);
  const std::uint32_t sign = 1u << (bits - 1);
  const std::uint32_t mask = bits >= 32 ? ~0u : (1u << bits) - 1u;
  v = (((v & mask) ^ sign) - sign); // sign-extended to the storage width
  for (std::uint32_t k = 0; k < n; ++k)
    b[i * n + k] = static_cast<std::byte>(v >> (8 * k));
}

struct completion {
  result<void> status;
  std::uint32_t transferred = 0; // bytes played or captured (all of them on success)
  bool discontinuity = false;    // the stream had a gap (silence, dropped frames) before it
  vtr::lease buffer;
};

// The request checks every controller makes: a write is a non-empty whole number of
// frames; a read asks for at least one frame and its lease has room for them.
constexpr result<void> check_write(const stream_config& c, std::uint32_t active_bytes) noexcept {
  if (active_bytes == 0 || active_bytes % frame_bytes(c) != 0)
    return std::unexpected(error::invalid_argument);
  return {};
}
constexpr result<void> check_read(const stream_config& c, std::uint32_t frames,
                                  std::uint32_t tailroom) noexcept {
  if (frames == 0 || std::uint64_t{frames} * frame_bytes(c) > tailroom)
    return std::unexpected(error::invalid_argument);
  return {};
}

// Plays buffers: write(lease, token) completes when the lease's frames have been played.
template <class P>
concept transmitter = requires(P& p, vtr::lease l, io::cancel_token t) {
  { p.write(std::move(l), t) } -> io::awaiter_of<completion>;
};

// Captures: read(lease, frames, token) appends the next `frames` frames to the lease (into
// its spare region) and completes when the last has arrived.
template <class P>
concept receiver = requires(P& p, vtr::lease l, std::uint32_t frames, io::cancel_token t) {
  { p.read(std::move(l), frames, t) } -> io::awaiter_of<completion>;
};

namespace detail {
template <class P>
concept stream = requires(P& p, const P& cp) {
  { cp.config() } noexcept -> std::same_as<const stream_config&>;
  { cp.frame_rate() } noexcept -> std::same_as<std::uint32_t>;
  { p.stop() } noexcept;
};
} // namespace detail

// What a program plays on. frame_rate() is the rate the clocks really run at (the controller's
// dividers may not reach the configured one exactly).
template <class P>
concept output = transmitter<P> && detail::stream<P>;
// What it captures from, with the same frame_rate().
template <class P>
concept input = receiver<P> && detail::stream<P>;

// An open stream of both directions. Move-only; destroying it stops the stream and closes the
// port (operations in flight still complete).
template <class P>
concept port = std::movable<P> && output<P> && input<P>;

// A controller: open(config) checks the configuration (invalid_argument), its own limits
// (unsupported) and that its port is free (in_use), and opens the port. One that has the wires
// of one direction only has a port that is an output or an input.
template <class C>
concept controller = io::event_source<C> && requires(C& c, const stream_config& cfg) {
  typename C::port_type;
  requires std::movable<typename C::port_type>;
  requires output<typename C::port_type> || input<typename C::port_type>;
  { c.open(cfg) } noexcept -> std::same_as<result<typename C::port_type>>;
};

} // namespace vtr::i2s
