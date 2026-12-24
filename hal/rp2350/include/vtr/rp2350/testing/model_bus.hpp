// The bus the RP2350 register models answer on: a regs::sim_space with the atomic
// aliases of datasheet 2.1.3 in front of it. A write at offset + 0x1000, + 0x2000 or
// + 0x3000 becomes a read of the register's held value (no read side effect, as the
// hardware's native aliases and its bus interposer have none) and a write of the value
// XORed, set or cleared, through the register's write hook. A read of an alias address
// is recorded as a fault: the drivers never read one. Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/regs/sim.hpp>

namespace vtr::rp2350::testing {

// A block's registers, `Slots` of them at most, with the atomic aliases.
template <std::size_t Slots>
class space : public regs::sim_space<Slots> {
public:
  using base = regs::sim_space<Slots>;
  // What a driver takes as its bus: bus() makes one, and the space must outlive it.
  class bus_type {
  public:
    constexpr bus_type() noexcept = default;
    explicit bus_type(space* block) noexcept : s_(block) {}
    template <regs::word T>
    T read(std::uint32_t off) noexcept {
      if (off >= 0x1000)
        ++s_->alias_reads;
      return s_->base::template read<T>(off);
    }
    template <regs::word T>
    void write(std::uint32_t off, T value) noexcept {
      const std::uint32_t reg = off & 0xfff;
      const auto held = static_cast<T>(s_->peek(reg));
      switch (s_->aliases ? off & 0x3000 : 0) {
      case 0x1000:
        s_->base::template write<T>(reg, static_cast<T>(held ^ value));
        break;
      case 0x2000:
        s_->base::template write<T>(reg, static_cast<T>(held | value));
        break;
      case 0x3000:
        s_->base::template write<T>(reg, static_cast<T>(held & ~value));
        break;
      default:
        s_->base::template write<T>(off, value);
      }
    }

  private:
    space* s_ = nullptr;
  };
  bus_type bus() noexcept { return bus_type(this); }
  unsigned alias_reads = 0;
  bool aliases = true; // false for SIO, which has none (2.1.3): an alias write is unmapped
};

} // namespace vtr::rp2350::testing
