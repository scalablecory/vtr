// Typed device registers: a register is an offset, a width and an access policy; a field is
// bits of a register with its own access. A `block` over a bus (native MMIO, simulated,
// traced) performs only the operations each policy allows, checked at compile time:
//
//   ro   read only              read                          (a write does not compile)
//   wo   write only             write                         (a read does not compile)
//   rw   read-write             read, write, modify
//   w1c  write one to clear     read, write; clear<F>()       (modify does not compile: it
//                                                              would clear every set bit)
//   w1s  write one to set       read, write; trigger<F>()
//   rc   read to clear          read                          (a read has a side effect:
//                                                              no modify, no get on a field)
//   sc   self-clearing          read, write; trigger<F>()     (set by a write, cleared by
//                                                              the device)
//
// A read-write register may hold fields of other kinds (a status bit beside control bits).
// Listing them (`using fields = field_list<...>`) lets modify() write them back as 0, so a
// read-modify-write of the control bits neither clears a W1C status bit nor re-triggers a
// self-clearing one; a register with an rc field cannot be modified at all.
//
// Statically selected, a write is the volatile store and nothing else (tests/asm_check.py
// checks the code generated for mmio_bus): no barrier. A driver that shares memory with
// the device orders it against register accesses with hal/barrier's dma_wmb, dma_rmb and
// dma_mb (decision 0095); portable code names none.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace vtr::regs {

enum class access : unsigned char { ro, wo, rw, w1c, w1s, rc, sc };

constexpr bool readable(access a) noexcept { return a != access::wo; }
constexpr bool writable(access a) noexcept { return a != access::ro && a != access::rc; }

template <class T>
concept word = std::same_as<T, std::uint8_t> || std::same_as<T, std::uint16_t> ||
               std::same_as<T, std::uint32_t> || std::same_as<T, std::uint64_t>;

// A register: derive from it to name one (`struct ctrl : reg<0x10, std::uint32_t,
// access::rw> {};`), so each register is its own type.
template <std::uint32_t Offset, word T, access A>
struct reg {
  using type = T;
  static constexpr std::uint32_t offset = Offset;
  static constexpr access mode = A;
  static_assert(Offset % sizeof(T) == 0, "a register is aligned to its width");
};

template <class R>
concept register_type = requires {
  typename R::type;
  { R::offset } -> std::convertible_to<std::uint32_t>;
  { R::mode } -> std::convertible_to<access>;
};

// Bits [Lsb, Lsb + Width) of register R. V is the value type (an enum, bool or integer);
// the field's access defaults to the register's.
template <class R, unsigned Lsb, unsigned Width, access A = R::mode, class V = typename R::type>
struct field {
  using reg_type = R;
  using value_type = V;
  using raw = typename R::type;
  static constexpr unsigned lsb = Lsb, width = Width;
  static constexpr access mode = A;
  static_assert(Width >= 1 && Lsb + Width <= sizeof(raw) * 8, "a field lies inside its register");
  static constexpr raw mask = static_cast<raw>(
      (Width == sizeof(raw) * 8 ? ~raw{0} : static_cast<raw>((raw{1} << Width) - 1)) << Lsb);
  static constexpr raw encode(V v) noexcept {
    return static_cast<raw>((static_cast<raw>(v) << Lsb) & mask);
  }
  static constexpr V decode(raw r) noexcept { return static_cast<V>((r & mask) >> Lsb); }
};

template <class... F>
struct field_list {
  // Bits of the listed fields whose access is one of `which`.
  template <class Raw, access... which>
  static constexpr Raw bits() noexcept {
    Raw m = 0;
    ((m |= one_of<which...>(F::mode) ? static_cast<Raw>(F::mask) : Raw{0}), ...);
    return m;
  }

private:
  template <access... which>
  static constexpr bool one_of(access a) noexcept {
    return ((a == which) || ...);
  }
};

namespace detail {
template <class R>
constexpr typename R::type write_zero_bits() noexcept {
  if constexpr (requires { typename R::fields; })
    return R::fields::template bits<typename R::type, access::w1c, access::w1s, access::sc>();
  else
    return 0;
}
template <class R>
constexpr bool has_read_clear() noexcept {
  if constexpr (requires { typename R::fields; })
    return R::fields::template bits<typename R::type, access::rc>() != 0;
  else
    return false;
}
} // namespace detail

// A register's contents, typed: fields are read and changed by name.
template <register_type R>
class value {
public:
  using raw_type = typename R::type;
  constexpr value() noexcept = default;
  constexpr explicit value(raw_type r) noexcept : raw_(r) {}
  [[nodiscard]] constexpr raw_type raw() const noexcept { return raw_; }

  template <class F>
    requires std::same_as<typename F::reg_type, R>
  [[nodiscard]] constexpr typename F::value_type get() const noexcept {
    return F::decode(raw_);
  }
  template <class F>
    requires std::same_as<typename F::reg_type, R>
  constexpr value& set(typename F::value_type v) noexcept {
    raw_ = static_cast<raw_type>((raw_ & ~F::mask) | F::encode(v));
    return *this;
  }
  template <class F>
    requires std::same_as<typename F::reg_type, R>
  [[nodiscard]] constexpr value with(typename F::value_type v) const noexcept {
    value c = *this;
    return c.template set<F>(v);
  }
  friend constexpr bool operator==(value, value) = default;

private:
  raw_type raw_ = 0;
};

// What a block reads and writes through: offsets are bytes from the block's base.
template <class B>
concept bus = requires(B& b, std::uint32_t off, std::uint8_t v8, std::uint16_t v16,
                       std::uint32_t v32, std::uint64_t v64) {
  { b.template read<std::uint32_t>(off) } -> std::same_as<std::uint32_t>;
  b.template write<std::uint8_t>(off, v8);
  b.template write<std::uint16_t>(off, v16);
  b.template write<std::uint32_t>(off, v32);
  b.template write<std::uint64_t>(off, v64);
};

// The barrier policy of mmio_bus: hooks around each access. none() adds nothing (x86-64
// uncached MMIO is ordered; a coherent strongly ordered device); hal/ supplies others.
struct no_barriers {
  static void before_write() noexcept {}
  static void after_write() noexcept {}
  static void before_read() noexcept {}
  static void after_read() noexcept {}
};

// Native MMIO: volatile loads and stores at base + offset, in the register's width.
template <class Barriers = no_barriers>
class mmio_bus {
public:
  constexpr mmio_bus() noexcept = default;
  explicit mmio_bus(volatile void* base) noexcept : base_(static_cast<volatile std::byte*>(base)) {}
  explicit mmio_bus(std::uintptr_t base) noexcept
      : base_(reinterpret_cast<volatile std::byte*>(base)) {}

  template <word T>
  T read(std::uint32_t off) const noexcept {
    Barriers::before_read();
    const T v = *reinterpret_cast<volatile const T*>(base_ + off);
    Barriers::after_read();
    return v;
  }
  template <word T>
  void write(std::uint32_t off, T v) const noexcept {
    Barriers::before_write();
    *reinterpret_cast<volatile T*>(base_ + off) = v;
    Barriers::after_write();
  }

private:
  volatile std::byte* base_ = nullptr;
};

// A bus whose base is a compile-time constant: the statically selected device, whose
// accesses compile to a store or load at a fixed address.
template <std::uintptr_t Base, class Barriers = no_barriers>
struct fixed_mmio_bus {
  template <word T>
  static T read(std::uint32_t off) noexcept {
    Barriers::before_read();
    const T v = *reinterpret_cast<volatile const T*>(Base + off);
    Barriers::after_read();
    return v;
  }
  template <word T>
  static void write(std::uint32_t off, T v) noexcept {
    Barriers::before_write();
    *reinterpret_cast<volatile T*>(Base + off) = v;
    Barriers::after_write();
  }
};

// A bus that reports each access to `Sink` (`sink(bool write, offset, size, value)`)
// and passes it on: for logs and for tests that check the sequence a driver performs.
template <bus Inner, class Sink>
class traced_bus {
public:
  traced_bus(Inner inner, Sink sink) noexcept : inner_(inner), sink_(sink) {}
  template <word T>
  T read(std::uint32_t off) noexcept {
    const T v = inner_.template read<T>(off);
    sink_(false, off, static_cast<unsigned>(sizeof(T)), static_cast<std::uint64_t>(v));
    return v;
  }
  template <word T>
  void write(std::uint32_t off, T v) noexcept {
    sink_(true, off, static_cast<unsigned>(sizeof(T)), static_cast<std::uint64_t>(v));
    inner_.template write<T>(off, v);
  }
  Inner& inner() noexcept { return inner_; }

private:
  Inner inner_;
  Sink sink_;
};

// A register block: the operations each register's access allows, over bus B.
template <bus B>
class block {
public:
  constexpr block() noexcept = default;
  constexpr explicit block(B b) noexcept : bus_(b) {}
  B& bus() noexcept { return bus_; }

  template <register_type R>
    requires(readable(R::mode))
  value<R> read() noexcept {
    return value<R>(bus_.template read<typename R::type>(R::offset));
  }
  template <register_type R>
    requires(writable(R::mode))
  void write(value<R> v) noexcept {
    bus_.template write<typename R::type>(R::offset, v.raw());
  }
  template <register_type R>
    requires(writable(R::mode))
  void write(typename R::type raw) noexcept {
    bus_.template write<typename R::type>(R::offset, raw);
  }
  // Read, change, write back, for read-write registers only. Listed W1C, W1S and
  // self-clearing fields are written back as 0 (no effect); a register with an rc field
  // is refused (its read would consume an event).
  template <register_type R, class F>
    requires(R::mode == access::rw && !detail::has_read_clear<R>() &&
             std::is_invocable_v<F&, value<R>&>)
  void modify(F&& f) noexcept {
    value<R> v(static_cast<typename R::type>(bus_.template read<typename R::type>(R::offset) &
                                             ~detail::write_zero_bits<R>()));
    f(v);
    bus_.template write<typename R::type>(R::offset, v.raw());
  }

  // One field. get needs a readable field in a register whose read has no side effect
  // (neither the register nor any field it lists is read-to-clear: the read would consume
  // the other field's event, M3 review M3A-11); set needs a read-write field (it modifies
  // the register, or writes it whole when the field fills it).
  template <class Fd>
    requires(readable(Fd::reg_type::mode) && Fd::reg_type::mode != access::rc &&
             !detail::has_read_clear<typename Fd::reg_type>() && readable(Fd::mode) &&
             Fd::mode != access::rc)
  typename Fd::value_type get() noexcept {
    return Fd::decode(bus_.template read<typename Fd::raw>(Fd::reg_type::offset));
  }
  template <class Fd>
    requires(Fd::mode == access::rw &&
             (Fd::reg_type::mode == access::rw || Fd::reg_type::mode == access::wo))
  void set(typename Fd::value_type v) noexcept {
    using R = typename Fd::reg_type;
    if constexpr (R::mode == access::wo || Fd::mask == static_cast<typename Fd::raw>(~0ull))
      bus_.template write<typename Fd::raw>(R::offset, Fd::encode(v));
    else
      modify<R>([&](value<R>& r) { r.template set<Fd>(v); });
  }
  // Writes 1 to a write-one-to-clear field: only its bits, other W1C bits untouched.
  template <class Fd>
    requires(Fd::mode == access::w1c)
  void clear() noexcept {
    pulse<Fd>();
  }
  // Writes 1 to a write-one-to-set or self-clearing field.
  template <class Fd>
    requires(Fd::mode == access::w1s || Fd::mode == access::sc)
  void trigger() noexcept {
    pulse<Fd>();
  }

private:
  template <class Fd>
  void pulse() noexcept {
    using R = typename Fd::reg_type;
    using raw = typename Fd::raw;
    if constexpr (R::mode == access::rw && !detail::has_read_clear<R>()) {
      // Read-write register: keep the other control bits, write the special ones as 0.
      const raw keep = static_cast<raw>(bus_.template read<raw>(R::offset) &
                                        ~detail::write_zero_bits<R>() & ~Fd::mask);
      bus_.template write<raw>(R::offset, static_cast<raw>(keep | Fd::mask));
    } else {
      static_assert(R::mode != access::ro && R::mode != access::rc,
                    "the register of a field to pulse is writable");
      static_assert(R::mode != access::rw,
                    "a read-write register with a read-to-clear field cannot keep its other "
                    "bits while one is pulsed");
      bus_.template write<raw>(R::offset, Fd::mask); // a W1C/W1S/SC/WO register: only it
    }
  }

  B bus_{};
};

} // namespace vtr::regs
