// GPIO as drivers and applications see it (decision 0088): pins named by a compile-time
// or run-time index, digital input, output and toggle as separate concepts, pin mux and
// pads as their own, claims that hand each pin out once, and the register arithmetic a
// driver needs so that a static pin's access is a constant-offset store.
//
//   error              how a GPIO request failed
//   static_index<N>    a pin known at compile time: empty, its offsets are constants
//   dynamic_index      a pin chosen at run time: one uint32_t, offsets computed from it
//   bank_bit<I, P, B>  word offset, shift and mask of pin I in a bank of P pins a word, B
//                      bits a pin (GPSET: 32 pins of 1 bit; GPFSEL: 10 pins of 3 bits)
//   claims<Count>      each pin of a bank handed out once (decision 0036's resources)
//   digital_input      read()
//   digital_output     write(bool)
//   toggle_output      an output that toggles without a read-modify-write: toggle()
//   pin_mux            select(pin, function)
//   pad_control        configure_pad(pin, pad_config)
//   mmio_pin<B, L, I>  the pin of a set/clear/level register layout (BCM2835 GPSET, GPCLR,
//                      GPLEV; the RP2350's SIO with its XOR register) over a regs bus
//
// Edge interrupts (edge_input, edge_latch, wait_edge) are in edge.hpp, waits for a level in
// level.hpp, a push button in button.hpp.
#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <expected>
#include <type_traits>
#include <vtr/regs/regs.hpp>

namespace vtr::gpio {

enum class error : std::uint8_t {
  canceled = 1,     // the cancel token was requested
  invalid_argument, // a pin past the bank, a malformed request
  unsupported,      // the pin or controller cannot do it (a pad option, an edge mode)
  in_use,           // the pin is already claimed
  busy,             // another task already waits on this pin's edges
  disarmed,         // the pin's edges were disarmed while a task waited
  not_armed,        // wait_edge on a pin whose edges are not armed
  fault,            // a controller failure
  timed_out,        // the limit of io::within ended the wait
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::canceled:
    return "canceled";
  case error::invalid_argument:
    return "there is no such pin, or the request is not a valid one";
  case error::unsupported:
    return "this pin cannot do that";
  case error::in_use:
    return "another part of the program has this pin";
  case error::busy:
    return "another task waits for this pin already";
  case error::disarmed:
    return "the pin was switched off for waiting while a task waited";
  case error::not_armed:
    return "the pin is not switched on for waiting";
  case error::fault:
    return "the pin's controller failed";
  case error::timed_out:
    return "the time that the program gave it was over";
  }
  return "unknown error";
}

template <class T>
using result = std::expected<T, error>;

// --- pin indexes ------------------------------------------------------------------------

template <std::uint32_t N>
struct static_index {
  static constexpr std::uint32_t value() noexcept { return N; }
  static constexpr bool is_static = true;
};

struct dynamic_index {
  std::uint32_t v = 0;
  [[nodiscard]] constexpr std::uint32_t value() const noexcept { return v; }
  static constexpr bool is_static = false;
};

template <class I>
concept pin_index = requires(const I& i) {
  { i.value() } noexcept -> std::same_as<std::uint32_t>;
  { I::is_static } -> std::convertible_to<bool>;
};

static_assert(sizeof(dynamic_index) == 4);
static_assert(std::is_empty_v<static_index<17>>);

// Pin i's place in a bank whose registers hold PinsPerWord pins of BitsPerPin bits each:
// the word (to multiply by the register stride), the shift and the mask. For a static
// index every value is a constant expression.
template <pin_index I, std::uint32_t PinsPerWord, std::uint32_t BitsPerPin = 1>
struct bank_bit {
  static_assert(PinsPerWord >= 1 && BitsPerPin >= 1 && PinsPerWord * BitsPerPin <= 32);
  static constexpr std::uint32_t word(I i) noexcept { return i.value() / PinsPerWord; }
  static constexpr std::uint32_t shift(I i) noexcept {
    return (i.value() % PinsPerWord) * BitsPerPin;
  }
  static constexpr std::uint32_t field_mask = BitsPerPin == 32 ? ~0u : (1u << BitsPerPin) - 1;
  static constexpr std::uint32_t mask(I i) noexcept { return field_mask << shift(i); }
};

// --- claims -----------------------------------------------------------------------------

// The pins of one bank, each handed out once. A claim is one bit store when it is made;
// accesses never consult it.
template <std::uint32_t Count>
class claims {
  static_assert(Count >= 1);

public:
  static constexpr std::uint32_t count = Count;

  // Pin n, or invalid_argument past the bank, or in_use when it is taken.
  result<void> claim(std::uint32_t n) noexcept {
    if (n >= Count)
      return std::unexpected(error::invalid_argument);
    if (taken(n))
      return std::unexpected(error::in_use);
    words_[n / 32] |= 1u << (n % 32);
    return {};
  }
  // Every pin of N..., or none of them. Out-of-range and repeated pins do not compile.
  template <std::uint32_t... N>
  result<void> claim_static() noexcept {
    static_assert(sizeof...(N) >= 1);
    static_assert(((N < Count) && ...), "a static pin lies inside its bank");
    static_assert(distinct<N...>(), "a static pin is claimed once");
    if ((taken(N) || ...))
      return std::unexpected(error::in_use);
    ((words_[N / 32] |= 1u << (N % 32)), ...);
    return {};
  }
  void release(std::uint32_t n) noexcept {
    if (n < Count)
      words_[n / 32] &= ~(1u << (n % 32));
  }
  [[nodiscard]] bool taken(std::uint32_t n) const noexcept {
    return n < Count && ((words_[n / 32] >> (n % 32)) & 1u) != 0;
  }

private:
  template <std::uint32_t... N>
  static constexpr bool distinct() noexcept {
    constexpr std::array<std::uint32_t, sizeof...(N)> v{N...};
    for (std::size_t i = 0; i < v.size(); ++i)
      for (std::size_t j = i + 1; j < v.size(); ++j)
        if (v[i] == v[j])
          return false;
    return true;
  }
  std::array<std::uint32_t, (Count + 31) / 32> words_{};
};

// --- digital I/O ------------------------------------------------------------------------

// The level at the pin, as its input buffer sees it.
template <class P>
concept digital_input = requires(P& p) {
  { p.read() } noexcept -> std::same_as<bool>;
};

// Drives the pin high (true) or low. The pin is already an output (its driver made it one
// when it was taken).
template <class P>
concept digital_output = requires(P& p, bool v) {
  { p.write(v) } noexcept;
};

// An output that inverts its level in one access (a toggle or XOR register): no read of
// the level and no window in which an interrupt's write to the same bank is lost. A
// controller without one (the BCM2835) does not offer it; a caller that must toggle
// such a pin keeps the level itself.
template <class P>
concept toggle_output = digital_output<P> && requires(P& p) {
  { p.toggle() } noexcept;
};

// --- pin mux and pads -------------------------------------------------------------------

// A pin's function: GPIO or one of the controller's peripherals (BCM2835 ALT0 to ALT5,
// RP1 and RP2350 FUNCSEL values). Its type is the controller's.
template <class M>
concept pin_mux = requires(M& m, dynamic_index i, typename M::function_type f) {
  { m.select(i, f) } noexcept -> std::same_as<result<void>>;
};

enum class pull : std::uint8_t { leave, none, up, down };
enum class slew : std::uint8_t { leave, slow, fast };
enum class schmitt : std::uint8_t { leave, off, on };

// The electrical settings of a pin. Each field is "leave as it is" or a value; a value
// the pin cannot take (a drive strength it lacks, a per-pin setting a controller has only
// per bank) refuses the whole request with unsupported and changes nothing.
struct pad_config {
  gpio::pull pull = pull::leave;
  std::uint8_t drive_ma = 0; // 0: leave
  gpio::slew slew = slew::leave;
  gpio::schmitt schmitt = schmitt::leave;
  friend constexpr bool operator==(const pad_config&, const pad_config&) = default;
};

template <class P>
concept pad_control = requires(P& p, dynamic_index i, const pad_config& c) {
  { p.configure_pad(i, c) } noexcept -> std::same_as<result<void>>;
};

// --- set/clear/level register layouts ---------------------------------------------------

// A layout names the byte offsets of the first word of each register array and the stride
// between words (32 pins a word):
//   struct bcm_layout { static constexpr std::uint32_t level = 0x34, set = 0x1c,
//                       clear = 0x28, stride = 4; };
// A layout with `toggle` (an XOR register) makes its pins toggle_outputs.
template <class L>
concept set_clear_layout = requires {
  { L::level } -> std::convertible_to<std::uint32_t>;
  { L::set } -> std::convertible_to<std::uint32_t>;
  { L::clear } -> std::convertible_to<std::uint32_t>;
  { L::stride } -> std::convertible_to<std::uint32_t>;
};

// One pin of such a layout. With regs::fixed_mmio_bus and a static_index, write() is one
// store of a constant mask to a constant address and read() one load and a bit test
// (tests/asm_check.py). With a run-time bus or index it computes the address and mask.
// Holds no claim: a driver makes it from a pin it claimed and keeps the claim.
template <regs::bus B, set_clear_layout L, pin_index I>
class mmio_pin {
  using bit = bank_bit<I, 32>;

public:
  constexpr mmio_pin(B bus, I index) noexcept : bus_(bus), index_(index) {}
  [[nodiscard]] bool read() noexcept {
    return ((bus_.template read<std::uint32_t>(L::level + bit::word(index_) * L::stride) >>
             bit::shift(index_)) &
            1u) != 0;
  }
  void write(bool v) noexcept {
    bus_.template write<std::uint32_t>((v ? L::set : L::clear) + bit::word(index_) * L::stride,
                                       bit::mask(index_));
  }
  void toggle() noexcept
    requires requires { L::toggle; }
  {
    bus_.template write<std::uint32_t>(L::toggle + bit::word(index_) * L::stride,
                                       bit::mask(index_));
  }
  [[nodiscard]] constexpr I index() const noexcept { return index_; }

private:
  [[no_unique_address]] B bus_;
  [[no_unique_address]] I index_;
};

} // namespace vtr::gpio
