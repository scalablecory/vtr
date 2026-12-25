// SPI as drivers see it (decision 0088): a controller serializes the transactions of the
// devices on its bus; a device binding owns one chip select and its configuration and is
// what a device driver holds. Transactions are asynchronous and own their buffer.
//
//   error           how a request or a transaction failed
//   mode            CPOL and CPHA (Motorola's numbering)
//   bit_order       which bit of a word goes first on the wire
//   duplex          full (MOSI and MISO) or half (one data line: no exchange segments)
//   device_config   chip select and polarity, mode, bit order, word size, duplex, the
//                   device's highest clock, the fill word, chip-select setup, hold, idle
//   segment         write, read or exchange over a run of the buffer
//   message         up to four segments: one transaction, one chip-select assertion
//   completion      the result, the bytes moved and the buffer
//   device          what a driver takes: transfer(lease, message, token)
//   controller      attach(config) -> a device bound to one chip select
//
// The buffer. A message's segments cover the lease's active region in order, each its
// own run of bytes: a write segment's bytes are clocked out (what arrives meanwhile is
// discarded and the bytes are left alone), a read segment's bytes are overwritten with
// the words clocked in while the fill word goes out, an exchange segment's bytes go out
// and are overwritten, word by word, with what came in (full duplex). A word of up to 8
// bits takes one byte, up to 16 two, up to 32 four, little-endian, right-aligned: bits
// above the word size are not sent and read back as zero. A driver lays out [command]
// [space for the reply] in one lease, so a transaction is one buffer, one slot and one
// DMA mapping.
//
// A transaction asserts the chip select, waits cs_setup_ns, moves every segment's words
// with the chip select held between segments, waits cs_hold_ns after the last clock edge
// and releases the chip select, which stays released at least cs_idle_ns before this
// device's next transaction. The controller runs the clock at the fastest rate it can at
// or below max_hz (device::clock_hz() says which) and switches mode, bit order and word
// size between devices.
//
// Operations follow the async-io rules (vtr/io/concepts.hpp): the transaction owns the
// lease until its terminal completion, which returns it (also on error and cancellation);
// destroying a suspended awaiter abandons the transaction and the controller keeps the
// lease until it is done with it; completions come from the controller's poll(). A
// malformed request (check() below) is refused with invalid_argument before anything
// reaches the bus, the lease returned unchanged. A full queue is no_buffer_space, at once.
// A cancel of a queued transaction completes it canceled with nothing on the bus; of one
// in progress, the controller may stop at a word boundary (canceled; `transferred` bytes
// moved, the chip select released) or finish it. Every wait of a controller on its
// registers is bounded: one that does not finish is timeout.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::spi {

enum class error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a malformed configuration or message; nothing was sent
  unsupported,      // a configuration the controller cannot do (mode, word size, rate)
  in_use,           // the chip select is already bound to a device
  no_buffer_space,  // the controller's queue is full
  timeout,          // the controller did not finish within its own bound
  fault,            // any other controller failure (an overrun, a DMA error)
  timed_out,        // a limit of the program's own passed (io::within); no controller's
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::canceled:
    return "canceled";
  case error::invalid_argument:
    return "the request is not a valid one: nothing was sent";
  case error::unsupported:
    return "this controller cannot do that: check the mode, the word size and the clock rate";
  case error::in_use:
    return "another part of the program has this chip select";
  case error::no_buffer_space:
    return "too many requests wait for this controller";
  case error::timeout:
    return "the controller did not finish in time";
  case error::fault:
    return "the bus controller failed";
  case error::timed_out:
    return "the time that the program gave it was over";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

enum class mode : std::uint8_t { mode0 = 0, mode1 = 1, mode2 = 2, mode3 = 3 };
constexpr bool cpol(mode m) noexcept { return (static_cast<unsigned>(m) & 2u) != 0; }
constexpr bool cpha(mode m) noexcept { return (static_cast<unsigned>(m) & 1u) != 0; }

enum class bit_order : std::uint8_t { msb_first, lsb_first };
enum class duplex : std::uint8_t { full, half };
enum class cs_polarity : std::uint8_t { active_low, active_high };

struct device_config {
  std::uint32_t chip_select = 0; // the controller's numbering
  spi::mode mode = mode::mode0;
  bit_order order = bit_order::msb_first;
  std::uint8_t word_bits = 8; // 1 to 32
  spi::duplex duplex = duplex::full;
  cs_polarity cs = cs_polarity::active_low;
  std::uint32_t max_hz = 0;      // required: the device's highest clock
  std::uint32_t fill = 0;        // the word clocked out during read segments
  std::uint32_t cs_setup_ns = 0; // chip select asserted to the first clock edge
  std::uint32_t cs_hold_ns = 0;  // last clock edge to chip select released
  std::uint32_t cs_idle_ns = 0;  // released at least this long between transactions
  friend constexpr bool operator==(const device_config&, const device_config&) = default;
};

// Bytes a word of `bits` takes in the buffer: 1, 2 or 4.
constexpr std::uint32_t word_bytes(std::uint8_t bits) noexcept {
  return bits <= 8 ? 1u : bits <= 16 ? 2u : 4u;
}
constexpr std::uint32_t word_mask(std::uint8_t bits) noexcept {
  return bits >= 32 ? ~0u : (1u << bits) - 1u;
}

enum class segment_kind : std::uint8_t { write, read, exchange };
struct segment {
  segment_kind kind = segment_kind::write;
  std::uint32_t bytes = 0;
  friend constexpr bool operator==(const segment&, const segment&) = default;
};

inline constexpr std::size_t max_segments = 4;

struct message {
  std::array<segment, max_segments> segments{};
  std::uint8_t count = 0;

  [[nodiscard]] constexpr std::uint64_t bytes() const noexcept {
    std::uint64_t n = 0;
    for (std::size_t i = 0; i < count && i < max_segments; ++i)
      n += segments[i].bytes;
    return n;
  }
  // Appends a segment; a fifth is dropped and makes the message malformed (count 5).
  constexpr message& then(segment_kind k, std::uint32_t n) noexcept {
    if (count < max_segments)
      segments[count] = {k, n};
    ++count;
    return *this;
  }
  static constexpr message write(std::uint32_t n) noexcept {
    return message{}.then(segment_kind::write, n);
  }
  static constexpr message read(std::uint32_t n) noexcept {
    return message{}.then(segment_kind::read, n);
  }
  static constexpr message exchange(std::uint32_t n) noexcept {
    return message{}.then(segment_kind::exchange, n);
  }
  // A command of `w` bytes, then `r` bytes of reply, the chip select held between.
  static constexpr message write_read(std::uint32_t w, std::uint32_t r) noexcept {
    return message{}.then(segment_kind::write, w).then(segment_kind::read, r);
  }
};

struct completion {
  result<void> status;
  std::uint32_t transferred = 0; // bytes of the message moved (all of them on success)
  vtr::lease buffer;
};

// The configuration check every controller makes in attach() before its own limits.
constexpr result<void> check_config(const device_config& c) noexcept {
  if (c.max_hz == 0 || c.word_bits == 0 || c.word_bits > 32)
    return std::unexpected(error::invalid_argument);
  return {};
}

// The request check every controller makes before it queues a transaction: one to four
// segments, none empty, each a whole number of words, together exactly the lease's active
// region; no exchange on a half-duplex device.
constexpr result<void> check(const device_config& c, std::uint32_t active_bytes,
                             const message& m) noexcept {
  if (m.count == 0 || m.count > max_segments || m.bytes() != active_bytes)
    return std::unexpected(error::invalid_argument);
  const std::uint32_t wb = word_bytes(c.word_bits);
  for (std::size_t i = 0; i < m.count; ++i) {
    const segment& s = m.segments[i];
    if (s.bytes == 0 || s.bytes % wb != 0)
      return std::unexpected(error::invalid_argument);
    if (s.kind == segment_kind::exchange && c.duplex == duplex::half)
      return std::unexpected(error::invalid_argument);
  }
  return {};
}

// Word i of a buffer of `bits`-bit words, and its store (little-endian, masked).
constexpr std::uint32_t load_word(std::span<const std::byte> b, std::uint32_t i,
                                  std::uint8_t bits) noexcept {
  const std::uint32_t n = word_bytes(bits);
  std::uint32_t v = 0;
  for (std::uint32_t k = 0; k < n; ++k)
    v |= static_cast<std::uint32_t>(b[i * n + k]) << (8 * k);
  return v & word_mask(bits);
}
constexpr void store_word(std::span<std::byte> b, std::uint32_t i, std::uint8_t bits,
                          std::uint32_t v) noexcept {
  const std::uint32_t n = word_bytes(bits);
  v &= word_mask(bits);
  for (std::uint32_t k = 0; k < n; ++k)
    b[i * n + k] = static_cast<std::byte>(v >> (8 * k));
}

// A device binding: one chip select on one controller.
//  transfer(lease, message, token): one transaction (see the top of this file).
//  config(): what it was attached with; clock_hz(): the clock the controller runs it at.
// Move-only; destroying it frees the chip select (transactions in flight still finish).
template <class D>
concept device = std::movable<D> &&
                 requires(D& d, const D& cd, vtr::lease l, const message& m, io::cancel_token t) {
                   { d.transfer(std::move(l), m, t) } -> io::awaiter_of<completion>;
                   { cd.config() } noexcept -> std::same_as<const device_config&>;
                   { cd.clock_hz() } noexcept -> std::same_as<std::uint32_t>;
                 };

// A controller: attach(config) checks the configuration (invalid_argument), its own
// limits (unsupported: a mode, word size, bit order, duplex, polarity or a clock below its
// slowest) and the chip select (invalid_argument past its count, in_use when bound) and
// binds a device. It serializes transactions in submission order and delivers their
// completions from poll().
template <class C>
concept controller = io::event_source<C> && requires(C& c, const device_config& cfg) {
  typename C::device_type;
  requires device<typename C::device_type>;
  { c.attach(cfg) } noexcept -> std::same_as<result<typename C::device_type>>;
};

} // namespace vtr::spi
