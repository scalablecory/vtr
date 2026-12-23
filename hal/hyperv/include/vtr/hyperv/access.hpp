// How the parts of this component reach the hypervisor: its synthetic registers (MSRs on
// x86-64; TLFS, "Virtual Processor Register" names in brackets below) and the pages shared
// with it. A template parameter everywhere, so that host tests drive the same code with a
// scripted hypervisor (decision 0200 item 2).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/x86_64/cpu.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

// The synthetic registers used here, by MSR number.
enum class reg : std::uint32_t {
  guest_os_id = 0x40000000,
  hypercall = 0x40000001,
  vp_index = 0x40000002,
  reference_count = 0x40000020, // [HV_X64_MSR_TIME_REF_COUNT]
  reference_tsc = 0x40000021,
  synic_control = 0x40000080,     // [SCONTROL]
  event_page = 0x40000082,        // [SIEFP]
  message_page = 0x40000083,      // [SIMP]
  end_of_message = 0x40000084,    // [EOM]
  interrupt_source0 = 0x40000090, // [SINT0], and fifteen more after it
  timer0_config = 0x400000b0,
  timer0_count = 0x400000b1,
};

// A page shared with the hypervisor: the caller supplies it, and it must be identity mapped
// and outlive the object given it. While that object lives the hypervisor may lay a page of
// its own over it, so nothing else touches it.
struct alignas(4096) page {
  std::byte bytes[4096];
};

// `make_executable` lets a page of RAM at this physical address execute.
template <class A>
concept partition_access = requires(A a, reg r, std::uint64_t v) {
  { a.read(r) } noexcept -> std::same_as<std::uint64_t>;
  { a.write(r, v) } noexcept;
  { a.make_executable(v) } noexcept;
};

// This virtual processor's own registers.
struct msr_access {
  static std::uint64_t read(reg which) noexcept {
    return x86_64::cpu::rdmsr(static_cast<std::uint32_t>(which));
  }
  static void write(reg which, std::uint64_t value) noexcept {
    x86_64::cpu::wrmsr(static_cast<std::uint32_t>(which), value);
  }
  static void make_executable(std::uint64_t address) noexcept { x86_64::allow_execute(address, 1); }
};
static_assert(partition_access<msr_access>);

// The physical address of what the hypervisor is to read or write (memory is identity mapped),
// for a check of its alignment. An over-aligned object in a coroutine's frame has the frame's
// alignment, at most 64, and the compiler, which goes by the type, would drop such a check.
inline std::uint64_t checked_address(const void* shared) noexcept {
  auto address = reinterpret_cast<std::uintptr_t>(shared);
  asm("" : "+r"(address)); // from here on it may be any number
  return address;
}

// The physical address of a shared page. Panics if it is not at the start of one.
inline std::uint64_t address_of(const page& shared) noexcept {
  const std::uint64_t address = checked_address(&shared);
  VTR_ASSERT(address % sizeof(page) == 0);
  return address;
}

// The registers that name a shared page hold its page number above bit 12 and an enable bit
// at 0; the bits between are to be written back as they were read.
inline constexpr std::uint64_t page_enable = 1;
inline constexpr std::uint64_t page_reserved_bits = 0xffe;

} // namespace vtr::hyperv
