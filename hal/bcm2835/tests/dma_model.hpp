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
// `dreq_word_ns` when a DREQ paces it), counting TXFR_LEN down, sets END, then loads
// NEXTCONBK, or at 0 clears ACTIVE (CONBLK_AD 0). CS written without ACTIVE pauses it
// (CONBLK_AD and TXFR_LEN hold, and no control block is fetched); RESET clears the channel.
// An address outside memory and the peripherals is READ_ERROR (DEBUG) and ERROR (CS), the
// channel stopped.
//
// Interrupts: CS.INT and INT_STATUS's bit are set with END for a block with TI.INTEN; the
// sources disagree about a block that is not its chain's last (the manual and QEMU say it
// interrupts, elinux.org's errata page that it does not), so `middle_inten` chooses. An
// error interrupts when the block loaded has INTEN. line() is the interrupt line: GPU 16
// to 26 for channels 0 to 10, 27 for 11 to 14 together, high while INT is set.
//
// Outstanding writes: with `writes_stuck` a word written to memory does not land. The
// channel waits for its response (every block here has WAIT_RESP), CS shows
// WAITING_FOR_OUTSTANDING_WRITES, and END and INT are deferred (the manual, CS bit 28,
// p. 48), also after the channel is paused, until land_writes() puts the word in memory.
// The same text says that ACTIVE is cleared during the wait when the next control block is
// 0. Whether WAIT_RESP ("wait for the write response to be received before proceeding",
// p. 52) holds that back too the manual does not say: `idle_before_landed` chooses, and by
// default it does.
// RESET keeps DEBUG's error bits: each remains set until 1 is written to it (4.4, p. 63),
// and nothing says that a reset clears it. CS.ERROR is their OR (the same place).
// Violations: CONBLK_AD written while active, a control block not 32-byte aligned, a
// channel started that ENABLE does not have, TDMODE or a TXFR_LEN past 16 bits on a lite
// channel (7 to 14), a length or address not whole words, a RESET with a write
// outstanding, and (with VTR_BARRIER_TRACE) a start with no store barrier before it.
// Faults: stall (nothing moves), read_error_next (the next control block's first word
// fails), writes_stuck, lose_interrupts (INT is never set).
#pragma once

#include "bsc_model.hpp" // vclock

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/barrier/dma.hpp>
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

// Register models behind the peripheral addresses, in fifo_peripheral's place while
// `context` is set: a paced word waits until `requested` says that DREQ `line` is up.
struct wired_peripherals {
  void* context = nullptr;
  bool (*requested)(void* context, std::uint32_t line) noexcept = nullptr;
  std::uint32_t (*read)(void* context, std::uint32_t address) noexcept = nullptr;
  void (*write)(void* context, std::uint32_t address, std::uint32_t value) noexcept = nullptr;
};

template <std::size_t Size>
struct dma_model {
  using space = regs::sim_space<15 * 9 + 2>;
  space s;
  vclock clock;
  coherence_model<Size>& mem;
  bool coherent = false;
  fifo_peripheral peripheral;
  wired_peripherals wired;
  std::int64_t word_ns = 10, dreq_word_ns = 1000;
  bool stall = false, read_error_next = false, writes_stuck = false, lose_interrupts = false,
       middle_inten = true;
  // ACTIVE is cleared, and NEXTCONBK (0) loaded, while a chain's last write is still out.
  bool idle_before_landed = false;
  unsigned violations = 0;
  std::uint64_t blocks_loaded = 0, words = 0, interrupts = 0;

  struct channel {
    std::uint32_t cs = 0, conblk = 0, ti = 0, src = 0, dst = 0, len = 0, stride = 0, next = 0,
                  debug = 0;
    time::instant due{};
    bool late = false; // a write launched and not landed: late_value for late_at
    std::uint32_t late_at = 0, late_value = 0;
  };
  std::array<channel, 15> ch{};
  std::uint32_t enable = 0;
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check start_check;
#endif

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
           (ch[c].cs & dma_regs::cs_error) == 0 && (ch[c].debug & dma_regs::debug_errors) == 0 &&
           !ch[c].late;
  }
  // The level of GPU interrupt `gpu` (16 to 27).
  [[nodiscard]] bool line(unsigned gpu) const noexcept {
    bool high = false;
    for (std::uint32_t c = 0; c < 15; ++c)
      high = high || (gpu == (c < 11 ? 16u + c : 27u) && (ch[c].cs & dma_regs::cs_int) != 0);
    return high;
  }
  // The stuck writes land, on every channel, and a channel still active goes on.
  void land_writes() noexcept {
    writes_stuck = false;
    for (std::uint32_t c = 0; c < 15; ++c) {
      channel& k = ch[c];
      if (!std::exchange(k.late, false))
        continue;
      land(k.late_at, k.late_value);
      if ((k.cs & dma_regs::cs_active) != 0 || (idle_before_landed && k.conblk == 0))
        after_word(c);
    }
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
      if (wired.context != nullptr)
        v = wired.read(wired.context, bus);
      else
        v = bus == peripheral.address ? peripheral.next++ : 0;
      return true;
    }
    std::byte* p = at(bus);
    if (p == nullptr)
      return false;
    std::memcpy(&v, p, 4);
    return true;
  }
  bool write_word(std::uint32_t c, std::uint32_t bus, std::uint32_t v) noexcept {
    std::byte* p = at(bus);
    if (is_peripheral(bus) && wired.context == nullptr) {
      if (bus == peripheral.address && peripheral.got_count < peripheral.got.size())
        peripheral.got[peripheral.got_count++] = v;
      return true;
    }
    if (p == nullptr && !is_peripheral(bus))
      return false;
    if (writes_stuck) {
      ch[c].late = true;
      ch[c].late_at = bus;
      ch[c].late_value = v;
      return true;
    }
    land(bus, v);
    return true;
  }
  void land(std::uint32_t bus, std::uint32_t v) noexcept {
    if (std::byte* p = at(bus); p != nullptr)
      std::memcpy(p, &v, 4);
    else if (wired.context != nullptr)
      wired.write(wired.context, bus, v);
  }

  void interrupt(std::uint32_t c) noexcept {
    if (lose_interrupts)
      return;
    ++interrupts;
    ch[c].cs |= dma_regs::cs_int;
  }
  void error(std::uint32_t c) noexcept {
    ch[c].debug |= dma_regs::debug_read_error;
    ch[c].cs = (ch[c].cs & ~dma_regs::cs_active) | dma_regs::cs_error;
    if ((ch[c].ti & dma_regs::ti_inten) != 0)
      interrupt(c);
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
    if (wired.context != nullptr && pace(c) == dreq_word_ns &&
        !wired.requested(wired.context, (k.ti >> dma_regs::ti_permap_shift) & 31u)) {
      k.due = clock.t + time::nanoseconds(dreq_word_ns); // DREQ is looked at this often
      return;
    }
    if (k.len >= 4) {
      std::uint32_t v = 0;
      const bool ok = (k.ti & dma_regs::ti_src_ignore) != 0 || read_word(k.src, v);
      const bool ok2 = ok && ((k.ti & dma_regs::ti_dest_ignore) != 0 || write_word(c, k.dst, v));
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
    if (!k.late) {
      after_word(c);
    } else if (idle_before_landed && k.len < 4 && k.next == 0) {
      k.conblk = 0;
      k.cs &= ~dma_regs::cs_active;
    }
  }
  // The word has landed: the block's next one, or the block's end.
  void after_word(std::uint32_t c) noexcept {
    channel& k = ch[c];
    if (k.len >= 4) {
      k.due = clock.t + time::nanoseconds(pace(c));
      return;
    }
    k.conblk = k.next;
    k.cs |= dma_regs::cs_end;
    if ((k.ti & dma_regs::ti_inten) != 0 && (k.conblk == 0 || middle_inten))
      interrupt(c);
    if (k.conblk != 0) {
      start(c);
      return;
    }
    k.cs &= ~dma_regs::cs_active;
  }

  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    auto& m = self(p);
    if (sl.offset == dma_regs::enable)
      return m.enable;
    if (sl.offset == dma_regs::int_status) {
      std::uint32_t v = 0;
      for (std::uint32_t c = 0; c < 15; ++c)
        v |= (m.ch[c].cs & dma_regs::cs_int) != 0 ? 1u << c : 0u;
      return v;
    }
    const std::uint32_t c = sl.offset / 0x100, r = sl.offset % 0x100;
    channel& k = m.ch[c];
    switch (r) {
    case dma_regs::cs: {
      std::uint32_t v = k.cs;
      if (k.late && (k.cs & dma_regs::cs_wait_writes) != 0) // else it keeps no tally
        v |= dma_regs::cs_waiting_writes;
      if ((k.debug & dma_regs::debug_errors) != 0)
        v |= dma_regs::cs_error;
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
        const std::uint32_t kept = k.debug;
        if (k.late)
          ++m.violations; // the flag that says when it lands is gone
        k = {};
        k.debug = kept;
        return;
      }
      const bool was = (k.cs & dma_regs::cs_active) != 0;
      k.cs &= ~(v & (dma_regs::cs_end | dma_regs::cs_int)); // write 1 to clear
      constexpr std::uint32_t rw =
          dma_regs::cs_active | (0xffu << 16) | dma_regs::cs_wait_writes | (1u << 29);
      k.cs = (k.cs & ~rw) | (v & rw);
      const bool now = (k.cs & dma_regs::cs_active) != 0;
      if (!was && now) {
#if defined(VTR_BARRIER_TRACE)
        if (!m.start_check.ordered())
          ++m.violations;
#endif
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
      if ((k.debug & dma_regs::debug_errors) == 0)
        k.cs &= ~dma_regs::cs_error;
      return;
    default:
      return; // TI .. NEXTCONBK are loaded from the control block
    }
  }
};

} // namespace vtr::bcm2835::model
