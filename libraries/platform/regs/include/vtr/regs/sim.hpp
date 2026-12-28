// A simulated register space for driver tests: declared registers with their access
// semantics (a W1C write clears, an RC read clears, a W1S or SC write sets), device-side
// hooks for side effects (a FIFO popped by a read, a doorbell rung by a write), and a
// fault recorded for every access the hardware would not accept: an offset nothing is
// declared at, a width other than the register's, a read of a write-only register, a
// write of a read-only one. Fixed capacity, no allocation: usable in freestanding tests.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::regs {

enum class fault_kind : unsigned char { none, unmapped, width, read_write_only, write_read_only };

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(fault_kind why) noexcept {
  switch (why) {
  case fault_kind::none:
    return "no error";
  case fault_kind::unmapped:
    return "there is no register at this offset";
  case fault_kind::width:
    return "the register has another width than the access";
  case fault_kind::read_write_only:
    return "a read of a register that can only be written";
  case fault_kind::write_read_only:
    return "a write to a register that can only be read";
  }
  return "unknown error";
}

struct sim_fault {
  fault_kind kind = fault_kind::none;
  std::uint32_t offset = 0;
  unsigned size = 0;
  bool write = false;
};

// What the device does when a register is read or written, as a function object: see
// sim_space::add. It is copied into the register's slot, so it is small: a lambda with one or
// two captures, by reference or a pointer.
template <class F>
concept hook_function = std::is_trivially_copyable_v<F> && std::is_trivially_destructible_v<F> &&
                        sizeof(F) <= 2 * sizeof(void*) && alignof(F) <= alignof(void*);

// `f()` gives what a read of the register sees: a number, or a field of it as
// `flags::fifo_full(true)`, the other bits 0.
template <hook_function F>
struct on_read {
  explicit on_read(F call) noexcept : function(call) {}
  F function;
};
// `f(written)` runs after a write, whose access semantics have been applied.
template <hook_function F>
struct on_write {
  explicit on_write(F call) noexcept : function(call) {}
  F function;
};

namespace detail {
constexpr std::uint64_t bits_of(std::uint64_t bits) noexcept { return bits; }
template <class F>
constexpr std::uint64_t bits_of(field_value<F> v) noexcept {
  return v.bits;
}
template <class R>
constexpr std::uint64_t bits_of(value<R> v) noexcept {
  return v.raw();
}
} // namespace detail

template <std::size_t Slots>
class sim_space {
public:
  struct slot;
  // Device-side behaviour of one register. on_read returns the value the read sees (a
  // FIFO's head, say); on_write sees the value written after the access semantics applied.
  using read_hook = std::uint64_t (*)(void* ctx, slot& s) noexcept;
  using write_hook = void (*)(void* ctx, slot& s, std::uint64_t written) noexcept;
  struct slot {
    std::uint32_t offset = 0;
    unsigned size = 0;
    access mode = access::rw;
    std::uint64_t value = 0;
    read_hook on_read = nullptr;
    write_hook on_write = nullptr;
    void* ctx = nullptr;
    // Bits of a read-write register that behave otherwise (those that it names or lists): a
    // write leaves `keep` bits (ro, rc fields), clears `w1c` bits written as 1 and sets
    // `set` bits (w1s, sc) written as 1; a read clears `rc` bits.
    std::uint64_t keep = 0, w1c = 0, set = 0, rc = 0;
    // The function objects of the add() that takes them, which on_read and on_write call.
    alignas(void*) std::array<std::byte, 2 * sizeof(void*)> reader{}, writer{};
  };

  // Declares register R, and what the device does when it is accessed:
  //
  //   chip.add(flags{}, on_read([&] { return flags::fifo_full(fifo.size() == 32); }));
  //   chip.add(data{}, on_write([&](std::uint32_t c) { fifo.push_back(c); }));
  //
  // At most one of each. What the functions capture by reference outlives the space. They do
  // not throw. False if the offset is taken. Panics when every slot is used: a register that is
  // missing would make the model answer wrongly.
  template <register_type R, class... Hooks>
  bool add(R, Hooks... hooks) noexcept {
    if (!add<R>())
      return false;
    (hang<R>(slots_[used_ - 1], hooks), ...);
    return true;
  }

  // Declares register R, with the semantics of the bits that it names or lists (R::fields)
  // when it is read-write; false if the offset is taken. Panics when every slot is used.
  template <register_type R>
  bool add(std::uint64_t initial = 0, read_hook r = nullptr, write_hook w = nullptr,
           void* ctx = nullptr) noexcept {
    if (!add(R::offset, sizeof(typename R::type), R::mode, initial, r, w, ctx))
      return false;
    if constexpr (R::mode == access::rw) {
      slot& s = slots_[used_ - 1];
      s.keep = detail::special_of<R, access::ro, access::rc>();
      s.w1c = detail::special_of<R, access::w1c>();
      s.set = detail::special_of<R, access::w1s, access::sc>();
      s.rc = detail::special_of<R, access::rc>();
    }
    return true;
  }
  bool add(std::uint32_t offset, unsigned size, access mode, std::uint64_t initial = 0,
           read_hook r = nullptr, write_hook w = nullptr, void* ctx = nullptr) noexcept {
    if (find(offset) != nullptr)
      return false;
    if (used_ == Slots)
      panic("sim_space: no slot is left for this register: give it more Slots");
    slot& s = slots_[used_++];
    s.offset = offset;
    s.size = size;
    s.mode = mode;
    s.value = initial;
    s.on_read = r;
    s.on_write = w;
    s.ctx = ctx;
    return true;
  }

  // The driver's side (through bus()).
  template <word T>
  T read(std::uint32_t off) noexcept {
    ++reads_;
    slot* s = find(off);
    if (s == nullptr)
      return static_cast<T>(fail(fault_kind::unmapped, off, sizeof(T), false));
    if (s->size != sizeof(T))
      return static_cast<T>(fail(fault_kind::width, off, sizeof(T), false));
    if (s->mode == access::wo)
      return static_cast<T>(fail(fault_kind::read_write_only, off, sizeof(T), false));
    const std::uint64_t v = s->on_read ? s->on_read(s->ctx, *s) : s->value;
    if (s->mode == access::rc)
      s->value = 0;
    else
      s->value &= ~s->rc;
    return static_cast<T>(v);
  }
  template <word T>
  void write(std::uint32_t off, T v) noexcept {
    ++writes_;
    slot* s = find(off);
    if (s == nullptr) {
      (void)fail(fault_kind::unmapped, off, sizeof(T), true);
      return;
    }
    if (s->size != sizeof(T)) {
      (void)fail(fault_kind::width, off, sizeof(T), true);
      return;
    }
    switch (s->mode) {
    case access::ro:
    case access::rc:
      (void)fail(fault_kind::write_read_only, off, sizeof(T), true);
      return;
    case access::w1c:
      s->value &= ~static_cast<std::uint64_t>(v);
      break;
    case access::w1s:
    case access::sc:
      s->value |= v;
      break;
    case access::wo:
    case access::rw: {
      const std::uint64_t w = v, old = s->value;
      const std::uint64_t plain = ~(s->keep | s->w1c | s->set);
      s->value = (w & plain) | (old & s->keep) | (old & s->w1c & ~w) | ((old | w) & s->set);
      break;
    }
    }
    if (s->on_write)
      s->on_write(s->ctx, *s, v);
  }

  // The device's side: values the driver will see, without access semantics or faults.
  [[nodiscard]] std::uint64_t peek(std::uint32_t off) const noexcept {
    const slot* s = find(off);
    return s ? s->value : 0;
  }
  void poke(std::uint32_t off, std::uint64_t v) noexcept {
    if (slot* s = find(off))
      s->value = v;
  }
  void raise(std::uint32_t off, std::uint64_t bits) noexcept { // a status bit set by an event
    if (slot* s = find(off))
      s->value |= bits;
  }

  [[nodiscard]] unsigned faults() const noexcept { return faults_; }
  [[nodiscard]] const sim_fault& first_fault() const noexcept { return first_; }
  [[nodiscard]] std::uint64_t reads() const noexcept { return reads_; }
  [[nodiscard]] std::uint64_t writes() const noexcept { return writes_; }

  // A bus for block<>: a pointer to this space.
  class bus_type {
  public:
    constexpr bus_type() noexcept = default;
    explicit bus_type(sim_space* s) noexcept : s_(s) {}
    template <word T>
    T read(std::uint32_t off) noexcept {
      return s_->template read<T>(off);
    }
    template <word T>
    void write(std::uint32_t off, T v) noexcept {
      s_->template write<T>(off, v);
    }

  private:
    sim_space* s_ = nullptr;
  };
  bus_type bus() noexcept { return bus_type(this); }

private:
  // The objects lie in the slot, not behind `ctx`, so a copy of the space has its own.
  template <class R, class F>
  static void hang(slot& s, const on_read<F>& hook) noexcept {
    static_assert(readable(R::mode), "nothing reads this register");
    ::new (static_cast<void*>(s.reader.data())) F(hook.function);
    s.on_read = [](void*, slot& at) noexcept -> std::uint64_t {
      return detail::bits_of((*std::launder(reinterpret_cast<F*>(at.reader.data())))());
    };
  }
  template <class R, class F>
  static void hang(slot& s, const on_write<F>& hook) noexcept {
    static_assert(writable(R::mode), "nothing writes this register");
    ::new (static_cast<void*>(s.writer.data())) F(hook.function);
    s.on_write = [](void*, slot& at, std::uint64_t written) noexcept {
      (*std::launder(reinterpret_cast<F*>(at.writer.data())))(
          static_cast<typename R::type>(written));
    };
  }
  slot* find(std::uint32_t off) noexcept {
    for (std::size_t i = 0; i < used_; ++i)
      if (slots_[i].offset == off)
        return &slots_[i];
    return nullptr;
  }
  const slot* find(std::uint32_t off) const noexcept {
    for (std::size_t i = 0; i < used_; ++i)
      if (slots_[i].offset == off)
        return &slots_[i];
    return nullptr;
  }
  // A failed read returns all ones, as a bus error or a PCIe master abort does.
  std::uint64_t fail(fault_kind k, std::uint32_t off, unsigned size, bool write) noexcept {
    if (faults_++ == 0)
      first_ = {k, off, size, write};
    return ~std::uint64_t{0};
  }

  std::array<slot, Slots> slots_{};
  std::size_t used_ = 0;
  unsigned faults_ = 0;
  sim_fault first_{};
  std::uint64_t reads_ = 0, writes_ = 0;
};

} // namespace vtr::regs
