// I²C as drivers see it (decision 0088): a controller serializes the transactions of the
// devices on its bus; a device binding owns one address and its clock limit and is what a
// device driver holds. Transactions are asynchronous and own their buffer.
//
//   error           how a request or a transaction failed, the bus conditions named
//   address         7-bit (0x08 to 0x77) or 10-bit (0x000 to 0x3ff)
//   device_config   the address and the device's highest clock
//   segment         a write or a read over a run of the buffer
//   message         up to four segments: one transaction, segments joined by repeated
//                   STARTs, one STOP at the end
//   completion      the result, the data bytes moved and the buffer
//   device          what a driver takes: transfer(lease, message, token)
//   controller      attach(config) -> a device bound to one address
//
// A transaction on the wire: START; for each segment, the address with the segment's
// direction (a repeated START before every segment after the first), then its bytes (a
// write segment's bytes go out and each must be acknowledged; a read segment's bytes are
// overwritten with what the target sends, the controller acknowledging all but the last);
// then STOP. A message of one empty write segment is an address probe: START, the
// address, STOP. The buffer is the lease's active region, the segments covering it in
// order, so a register read is [register][space for its value] as
// message::write_read(1, n).
//
// Failures (each ends the transaction; `transferred` counts the data bytes moved before
// it, acknowledged writes and received reads):
//   nack_address            nothing acknowledged the address (absent, or busy and silent);
//                           the controller sent STOP
//   nack_data               the target refused a written byte (the one at `transferred`);
//                           the controller sent STOP
//   arbitration_lost        another controller won the bus; this one stopped driving and
//                           sent no STOP. The caller may retry the transaction.
//   clock_stretch_timeout   a target held SCL low longer than the controller's bound; the
//                           controller sent STOP if the bus let it
//   bus_stuck               SDA or SCL was low before START, and the controller's
//                           recovery (nine clocks, then STOP), where it has one, did not
//                           free it: nothing was sent. Or it was low after the STOP, on a
//                           controller that looks: what was read is not to be trusted
//   timeout, fault          the controller's own bound expired, or it failed
//   late                    the program polled the bus too late to go on, so a repeated START
//                           would have been a STOP and a START, and what followed another
//                           transaction. Whether it ran is not known. With a write segment
//                           that did more than name a register, read back first; else the
//                           caller may retry
//   timed_out               no controller's: io::within gives it, when the program's limit
//                           ended the transaction
//
// Operations follow the async-io rules (vtr/io/concepts.hpp) as SPI's do: the
// transaction owns the lease until its terminal completion, which returns it; a
// malformed request is refused with invalid_argument before the bus moves, the lease
// unchanged; a full queue is no_buffer_space at once; a cancel of a queued transaction
// completes it canceled with nothing on the bus, of one in progress the controller may
// stop at a byte boundary (with STOP) or finish it; completions come from poll().
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::i2c {

enum class error : std::uint8_t {
  canceled = 1,          // the cancel token was requested
  invalid_argument,      // a malformed configuration or message; nothing was sent
  unsupported,           // a configuration the controller cannot do (10-bit, a rate)
  in_use,                // the address is already bound to a device
  no_buffer_space,       // the controller's queue is full
  timeout,               // the controller did not finish within its own bound
  fault,                 // any other controller failure
  nack_address,          // the address was not acknowledged
  nack_data,             // a written byte was not acknowledged
  arbitration_lost,      // another controller won the bus
  clock_stretch_timeout, // a target held SCL low past the controller's bound
  bus_stuck,             // a line that stays low, before START or after STOP
  late,                  // poll() came too late for a repeated START
  timed_out,             // the program's own limit passed (io::within)
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::canceled:
    return "canceled";
  case error::invalid_argument:
    return "the request is not a valid one: nothing was sent";
  case error::unsupported:
    return "this controller cannot do that: check the clock rate and the kind of address";
  case error::in_use:
    return "another part of the program has this address";
  case error::no_buffer_space:
    return "too many requests wait for this controller";
  case error::timeout:
    return "the controller did not finish in time";
  case error::fault:
    return "the bus controller failed";
  case error::nack_address:
    return "nobody answers at this address: check the wiring and the address pins";
  case error::nack_data:
    return "the device refused a byte that was written to it";
  case error::arbitration_lost:
    return "another controller took the bus, or a line is held low: look for a short or a "
           "missing pull-up";
  case error::clock_stretch_timeout:
    return "a device held the clock line low for too long";
  case error::bus_stuck:
    return "a line of the bus stays low: look for a short, a missing pull-up or a stuck device";
  case error::late:
    return "the program came too late to go on with this transfer: poll the bus more often";
  case error::timed_out:
    return "it did not answer in time";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

struct address {
  std::uint16_t value = 0;
  bool ten_bit = false;
  static constexpr address seven(std::uint8_t a) noexcept { return {a, false}; }
  static constexpr address ten(std::uint16_t a) noexcept { return {a, true}; }
  // 7-bit addresses 0x00 to 0x07 and 0x78 to 0x7f are reserved (general call, CBUS,
  // high-speed controller codes, 10-bit prefixes, device ID); 10-bit ones go to 0x3ff.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return ten_bit ? value <= 0x3ff : value >= 0x08 && value <= 0x77;
  }
  friend constexpr bool operator==(const address&, const address&) = default;
};

struct device_config {
  i2c::address address{};
  std::uint32_t max_hz = 100'000; // the device's highest SCL rate
  friend constexpr bool operator==(const device_config&, const device_config&) = default;
};

enum class segment_kind : std::uint8_t { write, read };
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
  // `w` bytes written, a repeated START, `r` bytes read: a register read.
  static constexpr message write_read(std::uint32_t w, std::uint32_t r) noexcept {
    return message{}.then(segment_kind::write, w).then(segment_kind::read, r);
  }
  // START, the address, STOP: is anything there?
  static constexpr message probe() noexcept { return write(0); }
};

struct completion {
  result<void> status;
  std::uint32_t transferred = 0; // data bytes moved (all of them on success)
  vtr::lease buffer;
};

// The configuration check every controller makes in attach() before its own limits.
constexpr result<void> check_config(const device_config& c) noexcept {
  if (!c.address.valid() || c.max_hz == 0)
    return std::unexpected(error::invalid_argument);
  return {};
}

// The request check every controller makes before it queues a transaction: one to four
// segments covering exactly the lease's active region, none empty except the single
// write segment of a probe.
constexpr result<void> check(std::uint32_t active_bytes, const message& m) noexcept {
  if (m.count == 0 || m.count > max_segments || m.bytes() != active_bytes)
    return std::unexpected(error::invalid_argument);
  for (std::size_t i = 0; i < m.count; ++i)
    if (m.segments[i].bytes == 0 && !(m.count == 1 && m.segments[i].kind == segment_kind::write))
      return std::unexpected(error::invalid_argument);
  return {};
}

// A device binding: one address on one controller.
//  transfer(lease, message, token): one transaction (see the top of this file).
//  config(): what it was attached with; clock_hz(): the SCL rate the controller uses.
// Move-only; destroying it frees the address (transactions in flight still finish).
template <class D>
concept device = std::movable<D> &&
                 requires(D& d, const D& cd, vtr::lease l, const message& m, io::cancel_token t) {
                   { d.transfer(std::move(l), m, t) } -> io::awaiter_of<completion>;
                   { cd.config() } noexcept -> std::same_as<const device_config&>;
                   { cd.clock_hz() } noexcept -> std::same_as<std::uint32_t>;
                 };

// A controller: attach(config) checks the configuration (invalid_argument), its own
// limits (unsupported: 10-bit addressing it lacks, a clock below its slowest) and the
// address (in_use when bound), and binds a device. It runs the bus at the lower of its
// own rate and the device's limit, serializes transactions in submission order and
// delivers their completions from poll().
template <class C>
concept controller = io::event_source<C> && requires(C& c, const device_config& cfg) {
  typename C::device_type;
  requires device<typename C::device_type>;
  { c.attach(cfg) } noexcept -> std::same_as<result<typename C::device_type>>;
};

} // namespace vtr::i2c
