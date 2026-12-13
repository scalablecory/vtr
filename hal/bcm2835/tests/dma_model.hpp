// A register model of the BCM2835 DMA engine's legacy channels, written from the BCM2835
// ARM Peripherals manual, chapter 4, and a model of memory that is not coherent with the
// CPU's cache, for the DMA domains' cache maintenance (decision 0039).
//
// Memory (coherence_model): the CPU's view (`cpu`, standing for its data cache, by
// 64-byte line), memory itself (`ram`) and each line as it was when it last agreed with
// memory (`snap`). A line whose CPU view differs from its snapshot is dirty. clean()
// writes dirty lines back; invalidate() (DC CIVAC: clean and invalidate) writes dirty
// lines back, then reloads the CPU's view from memory. The engine reads and writes `ram`
// only, so a buffer the CPU wrote and nobody cleaned reaches the engine stale, and one the
// engine wrote reads stale to a CPU that did not invalidate (or is overwritten by a dirty
// line written back over it). With `coherent` the engine uses the CPU's view directly.
// Bus addresses: physical address p (an offset into the arena) is bus 0xc0000000 + p (the
// Pi 3's dma-ranges); 0x7e000000..0x7effffff are peripherals, served by `peripheral`.
//
// The engine (dma_model): a channel runs while its CS.ACTIVE is set and ENABLE has its
// bit: it loads the control block at CONBLK_AD (TI, SOURCE_AD, DEST_AD, TXFR_LEN,
// STRIDE, NEXTCONBK into the registers), moves a 32-bit word every `word_ns` (every
// `dreq_word_ns` when a DREQ paces it), counting TXFR_LEN down, then loads NEXTCONBK, or
// at 0 sets END and clears ACTIVE (CONBLK_AD 0). CS written without ACTIVE pauses it
// (CONBLK_AD and TXFR_LEN hold); RESET clears the channel. An address outside memory and
// the peripherals is READ_ERROR (DEBUG) and ERROR (CS), the channel stopped.
// Violations: CONBLK_AD written while active, a control block not 32-byte aligned, a
// channel started that ENABLE does not have, TDMODE or a TXFR_LEN past 16 bits on a lite
// channel (7 to 14), a length or address not whole words.
// Faults: stall (nothing moves), read_error_next (the next control block's first word
// fails), writes_stuck (WAITING_FOR_OUTSTANDING_WRITES never clears).
#pragma once

#include "bsc_model.hpp" // vclock

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/bcm2835/dma.hpp>
#include <vtr/core/address.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::model {

inline constexpr std::uint32_t pi3_bus_base = 0xc0000000u;

template <std::size_t Size>
struct coherence_model {
  static constexpr std::size_t line = 64;
  alignas(64) std::array<std::byte, Size> cpu{};
  std::array<std::byte, Size> ram{}, snap{};
  std::uint64_t cleans = 0, invalidates = 0, written_back = 0;

  [[nodiscard]] std::uint64_t offset_of(const void* p) const noexcept {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p) -
                                      reinterpret_cast<std::uintptr_t>(cpu.data()));
  }
  void clean(std::span<const std::byte> s) noexcept {
    ++cleans;
    each_line(s, [&](std::size_t at) { write_back(at); });
  }
  void invalidate(std::span<const std::byte> s) noexcept {
    ++invalidates;
    each_line(s, [&](std::size_t at) {
      write_back(at);
      std::memcpy(&cpu[at], &ram[at], line);
      std::memcpy(&snap[at], &ram[at], line);
    });
  }
  // Everything in agreement (as after a full clean and invalidate).
  void sync() noexcept {
    ram = cpu;
    snap = cpu;
  }

private:
  template <class F>
  void each_line(std::span<const std::byte> s, F f) noexcept {
    const std::uint64_t first = offset_of(s.data());
    if (first >= Size || s.empty())
      return;
    std::uint64_t end = first + s.size();
    end = end > Size ? Size : end;
    for (std::uint64_t at = first & ~std::uint64_t{line - 1}; at < end; at += line)
      f(static_cast<std::size_t>(at));
  }
  void write_back(std::size_t at) noexcept {
    if (std::memcmp(&cpu[at], &snap[at], line) != 0) {
      std::memcpy(&ram[at], &cpu[at], line);
      std::memcpy(&snap[at], &cpu[at], line);
      ++written_back;
    }
  }
};

// A FIFO register at a peripheral address: words written are kept, words read count up.
struct fifo_peripheral {
  std::uint32_t address = 0x7e204004u;
  std::array<std::uint32_t, 64> got{};
  std::size_t got_count = 0;
  std::uint32_t next = 0x1000;
};

template <std::size_t Size>
struct dma_model {
  using space = regs::sim_space<15 * 9 + 2>;
  space s;
  vclock clock;
  coherence_model<Size>& mem;
  bool coherent = false;
  fifo_peripheral peripheral;
  std::int64_t word_ns = 10, dreq_word_ns = 1000;
  bool stall = false, read_error_next = false, writes_stuck = false;
  unsigned violations = 0;
  std::uint64_t blocks_loaded = 0, words = 0;

  struct channel {
    std::uint32_t cs = 0, conblk = 0, ti = 0, src = 0, dst = 0, len = 0, stride = 0, next = 0,
                  debug = 0;
    time::instant due{};
  };
  std::array<channel, 15> ch{};
  std::uint32_t enable = 0;

  explicit dma_model(coherence_model<Size>& m) : mem(m) {
    for (std::uint32_t c = 0; c < 15; ++c)
      for (std::uint32_t r = 0; r <= 0x20; r += 4)
        s.add(c * 0x100 + r, 4, regs::access::rw, 0, &on_read, &on_write, this);
    s.add(dma_regs::int_status, 4, regs::access::rw, 0, &on_read, &on_write, this);
    s.add(dma_regs::enable, 4, regs::access::rw, 0, &on_read, &on_write, this);
    for (std::uint32_t c = 7; c < 15; ++c)
      ch[c].debug = dma_regs::debug_lite;
  }

  [[nodiscard]] time::instant next_due() const noexcept {
    time::instant t = time::instant::max();
    for (std::uint32_t c = 0; c < 15; ++c)
      if (running(c) && ch[c].due < t)
        t = ch[c].due;
    return t;
  }
  void advance_to(time::instant t) noexcept {
    for (;;) {
      const time::instant n = next_due();
      if (n > t)
        break;
      clock.t = n;
      for (std::uint32_t c = 0; c < 15; ++c)
        if (running(c) && ch[c].due <= n)
          move_word(c);
    }
    if (t > clock.t)
      clock.t = t;
  }
  [[nodiscard]] bool running(std::uint32_t c) const noexcept {
    return !stall && (ch[c].cs & dma_regs::cs_active) != 0 && (enable & (1u << c)) != 0 &&
           (ch[c].cs & dma_regs::cs_error) == 0;
  }

private:
  static dma_model& self(void* p) { return *static_cast<dma_model*>(p); }
  [[nodiscard]] bool lite(std::uint32_t c) const noexcept { return c >= 7; }

  // The memory behind a bus address: the engine's view of RAM, or nothing.
  std::byte* at(std::uint32_t bus) noexcept {
    if (bus < pi3_bus_base || bus - pi3_bus_base + 4 > Size)
      return nullptr;
    return (coherent ? mem.cpu.data() : mem.ram.data()) + (bus - pi3_bus_base);
  }
  static bool is_peripheral(std::uint32_t bus) noexcept { return (bus >> 24) == 0x7eu; }
  bool read_word(std::uint32_t bus, std::uint32_t& v) noexcept {
    if (is_peripheral(bus)) {
      v = bus == peripheral.address ? peripheral.next++ : 0;
      return true;
    }
    std::byte* p = at(bus);
    if (p == nullptr)
      return false;
    std::memcpy(&v, p, 4);
    return true;
  }
  bool write_word(std::uint32_t bus, std::uint32_t v) noexcept {
    if (is_peripheral(bus)) {
      if (bus == peripheral.address && peripheral.got_count < peripheral.got.size())
        peripheral.got[peripheral.got_count++] = v;
      return true;
    }
    std::byte* p = at(bus);
    if (p == nullptr)
      return false;
    std::memcpy(p, &v, 4);
    return true;
  }

  void error(std::uint32_t c) noexcept {
    ch[c].debug |= dma_regs::debug_read_error;
    ch[c].cs |= dma_regs::cs_error;
  }

  bool load_block(std::uint32_t c) noexcept {
    channel& k = ch[c];
    if ((k.conblk & 31u) != 0)
      ++violations;
    std::uint32_t w[6]{};
    for (std::uint32_t i = 0; i < 6; ++i)
      if (!read_word(k.conblk + 4 * i, w[i])) {
        error(c);
        return false;
      }
    if (read_error_next) {
      read_error_next = false;
      error(c);
      return false;
    }
    ++blocks_loaded;
    k.ti = w[0];
    k.src = w[1];
    k.dst = w[2];
    k.len = w[3];
    k.stride = w[4];
    k.next = w[5];
    if (lite(c) && ((k.ti & dma_regs::ti_tdmode) != 0 || k.len > 0xffffu))
      ++violations;
    if ((k.len & 3u) != 0 || (k.src & 3u) != 0 || (k.dst & 3u) != 0)
      ++violations;
    return true;
  }
  std::int64_t pace(std::uint32_t c) const noexcept {
    const std::uint32_t ti = ch[c].ti;
    const bool dreq = (ti & (dma_regs::ti_src_dreq | dma_regs::ti_dest_dreq)) != 0 &&
                      ((ti >> dma_regs::ti_permap_shift) & 31u) != 0;
    return dreq ? dreq_word_ns : word_ns;
  }
  void start(std::uint32_t c) noexcept {
    if ((enable & (1u << c)) == 0)
      ++violations;
    if (!load_block(c))
      return;
    ch[c].due = clock.t + time::nanoseconds(pace(c));
  }
  void move_word(std::uint32_t c) noexcept {
    channel& k = ch[c];
    if (k.len >= 4) {
      std::uint32_t v = 0;
      const bool ok = (k.ti & dma_regs::ti_src_ignore) != 0 || read_word(k.src, v);
      const bool ok2 = ok && ((k.ti & dma_regs::ti_dest_ignore) != 0 || write_word(k.dst, v));
      if (!ok2) {
        error(c);
        return;
      }
      ++words;
      if ((k.ti & dma_regs::ti_src_inc) != 0)
        k.src += 4;
      if ((k.ti & dma_regs::ti_dest_inc) != 0)
        k.dst += 4;
      k.len -= 4;
    }
    if (k.len >= 4) {
      k.due = clock.t + time::nanoseconds(pace(c));
      return;
    }
    // The block is done.
    k.conblk = k.next;
    if (k.conblk != 0) {
      start(c);
      return;
    }
    k.cs = (k.cs & ~dma_regs::cs_active) | dma_regs::cs_end;
  }

  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    auto& m = self(p);
    if (sl.offset == dma_regs::enable)
      return m.enable;
    if (sl.offset == dma_regs::int_status)
      return 0;
    const std::uint32_t c = sl.offset / 0x100, r = sl.offset % 0x100;
    channel& k = m.ch[c];
    switch (r) {
    case dma_regs::cs: {
      std::uint32_t v = k.cs;
      if (m.writes_stuck)
        v |= dma_regs::cs_waiting_writes;
      if ((k.cs & dma_regs::cs_active) == 0)
        v |= dma_regs::cs_paused;
      return v;
    }
    case dma_regs::conblk_ad:
      return k.conblk;
    case dma_regs::ti:
      return k.ti;
    case dma_regs::source_ad:
      return k.src;
    case dma_regs::dest_ad:
      return k.dst;
    case dma_regs::txfr_len:
      return k.len;
    case dma_regs::stride:
      return k.stride;
    case dma_regs::nextconbk:
      return k.next;
    default:
      return k.debug;
    }
  }
  static void on_write(void* p, space::slot& sl, std::uint64_t v64) noexcept {
    auto& m = self(p);
    const auto v = static_cast<std::uint32_t>(v64);
    if (sl.offset == dma_regs::enable) {
      m.enable = v & 0x7fffu;
      return;
    }
    if (sl.offset == dma_regs::int_status)
      return;
    const std::uint32_t c = sl.offset / 0x100, r = sl.offset % 0x100;
    channel& k = m.ch[c];
    switch (r) {
    case dma_regs::cs: {
      if ((v & dma_regs::cs_reset) != 0) {
        const std::uint32_t lite = k.debug & dma_regs::debug_lite;
        k = {};
        k.debug = lite;
        return;
      }
      const bool was = (k.cs & dma_regs::cs_active) != 0;
      k.cs &= ~(v & (dma_regs::cs_end | dma_regs::cs_int)); // write 1 to clear
      constexpr std::uint32_t rw = dma_regs::cs_active | (0xffu << 16) | dma_regs::cs_wait_writes |
                                   (1u << 29);
      k.cs = (k.cs & ~rw) | (v & rw);
      const bool now = (k.cs & dma_regs::cs_active) != 0;
      if (!was && now) {
        if (k.len >= 4 && k.ti != 0)
          k.due = m.clock.t + time::nanoseconds(m.pace(c)); // resumed
        else if (k.conblk != 0)
          m.start(c);
        else
          k.cs &= ~dma_regs::cs_active;
      }
      return;
    }
    case dma_regs::conblk_ad:
      if ((k.cs & dma_regs::cs_active) != 0)
        ++m.violations;
      k.conblk = v;
      k.ti = 0;
      k.len = 0;
      return;
    case dma_regs::debug:
      k.debug &= ~(v & dma_regs::debug_errors);
      return;
    default:
      return; // TI .. NEXTCONBK are loaded from the control block
    }
  }
};

} // namespace vtr::bcm2835::model
