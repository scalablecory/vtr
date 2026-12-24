// A PIO block that executes, written from datasheet chapter 11, for the PIO driver's and
// programs' tests: the instruction set of 11.4 (JMP, WAIT, IN, OUT, PUSH, PULL, MOV, IRQ,
// SET), delay and side-set (11.4.1, 11.5.1), program wrapping (11.5.2), FIFOs and their
// joining (11.5.3), autopush and autopull (11.5.4), the fractional clock divider
// (11.5.5), the pin mapping and the state machines' output priority (11.5.6), the
// two-cycle input synchronisers and their bypass (11.5.6.3), and forced and EXEC'd
// instructions (11.5.7), behind the block's registers (11.7).
//
// Pins are the block's 32 (GPIO minus GPIOBASE). The outside world drives the pins in
// `stimulus` (cycle, pin, level: the level holds from that cycle); what the block drives
// is logged in `edges` with the first cycle the pin has the new level. A pin's level is
// the block's output where it drives the pin, else the outside's. Cycle t's instructions
// see the levels of cycle t - 2 through the synchronisers (of t with the bypass), and
// their pin writes hold from cycle t + 1; a forced instruction's take effect at once.
// The synchronisers start low: run the clock for a few cycles with the state machines
// stopped to let them see levels set before the start.
//
// Not modelled, and counted in `unsupported` when a program uses them: MOV to and from
// the RX FIFO (PUT/GET and FJOIN_RX_PUT/GET), the PREV/NEXT IRQ modes, OUT_STICKY and
// inline OUT enables, the PIO's interrupt request lines' masking of IRQ flags by INTE.
#pragma once

#include "model_bus.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>
#include <vtr/rp2350/pio.hpp>

namespace vtr::rp2350::model {

class pio_model {
public:
  using sp = space<96>;
  sp s;
  std::uint64_t cycle = 0;
  struct event {
    std::uint64_t cycle;
    unsigned pin;
    bool level;
  };
  std::deque<event> stimulus; // in cycle order
  std::vector<event> edges;
  std::uint32_t outside = 0; // what the outside drives (after stimulus)
  std::uint32_t pad_out = 0, pad_oe = 0;
  unsigned unsupported = 0;

  pio_model() {
    namespace r = pio::regs_;
    s.add(r::ctrl, 4, regs::access::rw, 0, nullptr, &w_ctrl, this);
    s.add(r::fstat, 4, regs::access::ro, 0, &r_fstat, nullptr, this);
    s.add(r::fdebug, 4, regs::access::w1c, 0);
    s.add(r::flevel, 4, regs::access::ro, 0, &r_flevel, nullptr, this);
    for (unsigned i = 0; i < 4; ++i) {
      s.add(r::txf0 + 4 * i, 4, regs::access::wo, 0, nullptr, &w_txf, this);
      s.add(r::rxf0 + 4 * i, 4, regs::access::ro, 0, &r_rxf, nullptr, this);
    }
    s.add(r::irq, 4, regs::access::rw, 0, &r_irq, &w_irq, this);
    s.add(r::irq_force, 4, regs::access::wo, 0, nullptr, &w_irq_force, this);
    s.add(r::input_sync_bypass, 4, regs::access::rw, 0);
    s.add(r::dbg_padout, 4, regs::access::ro, 0, &r_padout, nullptr, this);
    s.add(r::dbg_padoe, 4, regs::access::ro, 0, &r_padoe, nullptr, this);
    s.add(r::dbg_cfginfo, 4, regs::access::ro, 0x10200404); // v1, 32 instructions, 4 SMs, depth 4
    for (unsigned i = 0; i < 32; ++i)
      s.add(r::instr_mem0 + 4 * i, 4, regs::access::wo, 0, nullptr, &w_imem, this);
    for (unsigned i = 0; i < 4; ++i) {
      const std::uint32_t g = r::sm0 + r::sm_stride * i;
      s.add(g + r::clkdiv, 4, regs::access::rw, 0x10000);
      s.add(g + r::execctrl, 4, regs::access::rw, 0x1f << 12, &r_execctrl, nullptr, this);
      s.add(g + r::shiftctrl, 4, regs::access::rw, 0xc0000, nullptr, &w_shiftctrl, this);
      s.add(g + r::addr, 4, regs::access::ro, 0, &r_addr, nullptr, this);
      s.add(g + r::instr, 4, regs::access::rw, 0, &r_instr, &w_instr, this);
      s.add(g + r::pinctrl, 4, regs::access::rw, 5u << 26);
    }
    s.add(r::gpiobase, 4, regs::access::rw, 0);
    s.add(r::intr, 4, regs::access::ro, 0, &r_intr, nullptr, this);
    for (std::uint32_t off : {r::irq0_inte, r::irq0_inte + 4, r::irq1_inte, r::irq1_inte + 4})
      s.add(off, 4, regs::access::rw, 0);
    s.add(r::irq0_inte + 8, 4, regs::access::ro, 0, &r_ints, nullptr, this);
    s.add(r::irq1_inte + 8, 4, regs::access::ro, 0, &r_ints, nullptr, this);
  }
  pio_model(const pio_model&) = delete;

  // `n` system clock cycles.
  void run(std::uint64_t n) {
    for (std::uint64_t i = 0; i < n; ++i)
      tick();
  }
  // The pin's level now (the block's drive, or the outside's).
  [[nodiscard]] bool level(unsigned pin) const noexcept { return (levels() >> pin) & 1u; }
  [[nodiscard]] std::uint32_t levels() const noexcept {
    return (pad_out & pad_oe) | (outside & ~pad_oe);
  }
  [[nodiscard]] std::uint32_t x(unsigned sm) const noexcept { return sm_[sm].x; }
  [[nodiscard]] std::uint32_t y(unsigned sm) const noexcept { return sm_[sm].y; }
  [[nodiscard]] std::uint32_t isr(unsigned sm) const noexcept { return sm_[sm].isr; }
  [[nodiscard]] std::uint32_t osr(unsigned sm) const noexcept { return sm_[sm].osr; }
  [[nodiscard]] unsigned pc(unsigned sm) const noexcept { return sm_[sm].pc; }
  [[nodiscard]] std::size_t rx_size(unsigned sm) const noexcept { return sm_[sm].rx.size(); }
  [[nodiscard]] std::size_t tx_size(unsigned sm) const noexcept { return sm_[sm].tx.size(); }
  [[nodiscard]] std::uint8_t flags() const noexcept { return irq_; }
  [[nodiscard]] std::uint16_t imem(unsigned i) const noexcept { return imem_[i]; }
  // Rising edges the block drove on `pin`, by cycle.
  [[nodiscard]] std::vector<std::uint64_t> rises(unsigned pin) const {
    std::vector<std::uint64_t> v;
    for (const event& e : edges)
      if (e.pin == pin && e.level)
        v.push_back(e.cycle);
    return v;
  }
  [[nodiscard]] std::vector<std::uint64_t> falls(unsigned pin) const {
    std::vector<std::uint64_t> v;
    for (const event& e : edges)
      if (e.pin == pin && !e.level)
        v.push_back(e.cycle);
    return v;
  }

private:
  struct sm_state {
    std::uint32_t x = 0, y = 0, isr = 0, osr = 0;
    unsigned isr_count = 0, osr_count = 32; // the OSR starts exhausted (11.5.4)
    unsigned pc = 0, delay = 0;
    std::optional<std::uint16_t> latch; // an EXEC'd or stalled forced instruction
    bool forced_stalled = false, irq_waiting = false;
    std::uint32_t div_acc = 0;
    std::uint32_t joins = 0;
    std::deque<std::uint32_t> tx, rx;
  };
  struct writes {
    std::uint32_t lvl_mask = 0, lvl = 0, dir_mask = 0, dir = 0;
  };
  std::array<sm_state, 4> sm_{};
  std::array<std::uint16_t, 32> imem_{};
  std::uint8_t irq_ = 0;
  std::array<std::uint32_t, 3> hist_{}; // pin levels of cycles t - 1, t - 2
  std::uint32_t seen_ = 0;

  [[nodiscard]] std::uint32_t reg(std::uint32_t off) const noexcept {
    return static_cast<std::uint32_t>(s.peek(off));
  }
  [[nodiscard]] std::uint32_t smreg(unsigned i, std::uint32_t r) const noexcept {
    return reg(pio::regs_::sm0 + pio::regs_::sm_stride * i + r);
  }
  [[nodiscard]] bool enabled(unsigned i) const noexcept {
    return (reg(pio::regs_::ctrl) >> i) & 1u;
  }
  [[nodiscard]] unsigned tx_depth(unsigned i) const noexcept {
    const std::uint32_t sc = smreg(i, pio::regs_::shiftctrl);
    return (sc >> 31) & 1u ? 0 : (sc >> 30) & 1u ? 8 : 4;
  }
  [[nodiscard]] unsigned rx_depth(unsigned i) const noexcept {
    const std::uint32_t sc = smreg(i, pio::regs_::shiftctrl);
    return (sc >> 30) & 1u ? 0 : (sc >> 31) & 1u ? 8 : 4;
  }
  [[nodiscard]] static unsigned thresh(std::uint32_t v) noexcept { return v ? v : 32; }

  void tick() {
    while (!stimulus.empty() && stimulus.front().cycle <= cycle) {
      const event e = stimulus.front();
      stimulus.pop_front();
      outside = e.level ? outside | (1u << e.pin) : outside & ~(1u << e.pin);
    }
    const std::uint32_t now = levels();
    const std::uint32_t bypass = reg(pio::regs_::input_sync_bypass);
    seen_ = (now & bypass) | (hist_[1] & ~bypass);
    hist_[1] = hist_[0];
    hist_[0] = now;
    std::array<writes, 4> w{};
    for (unsigned i = 0; i < 4; ++i)
      if (enabled(i) && clock_enable(i))
        step(i, w[i]);
    ++cycle; // what cycle t writes is on the pins from cycle t + 1
    apply(w);
  }
  bool clock_enable(unsigned i) noexcept {
    const std::uint32_t cd = smreg(i, pio::regs_::clkdiv);
    std::uint32_t div = (cd >> 8) & 0xffffff; // INT.FRAC in 1/256
    if ((cd >> 16) == 0)
      div = 65536u * 256u;
    sm_state& m = sm_[i];
    m.div_acc += 256;
    if (m.div_acc >= div) {
      m.div_acc -= div;
      return true;
    }
    return false;
  }
  void apply(const std::array<writes, 4>& w) {
    const std::uint32_t before = levels();
    for (const writes& x : w) { // higher-numbered state machines win (11.5.6.1)
      pad_out = (pad_out & ~x.lvl_mask) | (x.lvl & x.lvl_mask);
      pad_oe = (pad_oe & ~x.dir_mask) | (x.dir & x.dir_mask);
    }
    const std::uint32_t after = levels();
    for (unsigned p = 0; p < 32; ++p)
      if (((before ^ after) >> p) & 1u)
        edges.push_back({cycle, p, ((after >> p) & 1u) != 0});
  }

  void step(unsigned i, writes& w) {
    sm_state& m = sm_[i];
    if (m.delay) {
      --m.delay;
      return;
    }
    const bool from_latch = m.latch.has_value();
    const std::uint16_t ins = from_latch ? *m.latch : imem_[m.pc];
    std::optional<std::uint16_t> next_latch;
    unsigned delay = 0;
    const auto r = execute(i, ins, w, next_latch, delay);
    if (r == result::stalled)
      return;
    m.latch.reset();
    m.forced_stalled = false;
    if (r == result::jumped) {
      // pc already set
    } else if (!from_latch) {
      const std::uint32_t ec = smreg(i, pio::regs_::execctrl);
      const unsigned top = (ec >> 12) & 31, bottom = (ec >> 7) & 31;
      m.pc = m.pc == top ? bottom : (m.pc + 1) % 32;
    }
    if (next_latch) {
      m.latch = next_latch; // OUT/MOV EXEC: the instruction runs next cycle; delay ignored
    } else {
      m.delay = delay;
    }
  }

  enum class result { done, stalled, jumped };

  void pin_write(writes& w, bool dirs, unsigned base, unsigned count,
                 std::uint32_t data) const noexcept {
    for (unsigned b = 0; b < count && b < 32; ++b) {
      const unsigned p = (base + b) % 32;
      const std::uint32_t bit = 1u << p;
      const bool v = (data >> b) & 1u;
      if (dirs) {
        w.dir_mask |= bit;
        w.dir = v ? w.dir | bit : w.dir & ~bit;
      } else {
        w.lvl_mask |= bit;
        w.lvl = v ? w.lvl | bit : w.lvl & ~bit;
      }
    }
  }
  [[nodiscard]] std::uint32_t in_pins(unsigned i) const noexcept {
    const std::uint32_t pc = smreg(i, pio::regs_::pinctrl);
    const unsigned base = (pc >> 15) & 31;
    const std::uint32_t rot = base ? (seen_ >> base) | (seen_ << (32 - base)) : seen_;
    const unsigned n = thresh(smreg(i, pio::regs_::shiftctrl) & 31);
    return n == 32 ? rot : rot & ((1u << n) - 1);
  }
  static std::uint32_t reverse(std::uint32_t v) noexcept {
    std::uint32_t r = 0;
    for (unsigned b = 0; b < 32; ++b)
      r |= ((v >> b) & 1u) << (31 - b);
    return r;
  }
  [[nodiscard]] unsigned irq_index(unsigned i, unsigned field) noexcept {
    const unsigned mode = (field >> 3) & 3, idx = field & 7;
    if (mode == 2)
      return (idx & 4) | ((idx + i) & 3);
    if (mode != 0)
      ++unsupported;
    return idx;
  }
  bool push_rx(unsigned i, std::uint32_t v) {
    sm_state& m = sm_[i];
    if (m.rx.size() >= rx_depth(i))
      return false;
    m.rx.push_back(v);
    return true;
  }

  result execute(unsigned i, std::uint16_t ins, writes& w, std::optional<std::uint16_t>& latch,
                 unsigned& delay) {
    sm_state& m = sm_[i];
    const std::uint32_t ec = smreg(i, pio::regs_::execctrl), sc = smreg(i, pio::regs_::shiftctrl),
                        pctl = smreg(i, pio::regs_::pinctrl);
    // Delay and side-set (11.4.1): side-set first, so a SET or OUT of the same pin loses.
    const unsigned ss_count = (pctl >> 29) & 7, field = (ins >> 8) & 31;
    const unsigned delay_bits = ss_count > 5 ? 0 : 5 - ss_count;
    delay = field & ((1u << delay_bits) - 1);
    writes side{};
    if (ss_count > 0) {
      unsigned bits = field >> delay_bits, n = ss_count;
      bool en = true;
      if ((ec >> 30) & 1u) {
        en = (bits >> (n - 1)) & 1u;
        --n;
        bits &= (1u << n) - 1;
      }
      if (en && n > 0)
        pin_write(side, (ec >> 29) & 1u, (pctl >> 10) & 31, n, bits);
    }
    if ((ec >> 17) & 1u || (ec >> 18) & 1u)
      ++unsupported; // OUT_STICKY, INLINE_OUT_EN
    const unsigned op = ins >> 13, a = (ins >> 5) & 7, low5 = ins & 31;
    result r = result::done;
    const unsigned push_th = thresh((sc >> 20) & 31), pull_th = thresh((sc >> 25) & 31);
    const bool in_right = (sc >> 18) & 1u, out_right = (sc >> 19) & 1u;
    const bool autopush = (sc >> 16) & 1u, autopull = (sc >> 17) & 1u;
    bool did_out = false;
    switch (op) {
    case 0: { // JMP
      bool take = false;
      switch (a) {
      case 0:
        take = true;
        break;
      case 1:
        take = m.x == 0;
        break;
      case 2:
        take = m.x != 0;
        --m.x;
        break;
      case 3:
        take = m.y == 0;
        break;
      case 4:
        take = m.y != 0;
        --m.y;
        break;
      case 5:
        take = m.x != m.y;
        break;
      case 6:
        take = (seen_ >> ((ec >> 24) & 31)) & 1u;
        break;
      case 7:
        take = m.osr_count < pull_th;
        break;
      }
      if (take) {
        m.pc = low5;
        r = result::jumped;
      }
      break;
    }
    case 1: { // WAIT
      const bool pol = (ins >> 7) & 1u;
      const unsigned src = (ins >> 5) & 3;
      bool level = false;
      if (src == 0)
        level = (seen_ >> low5) & 1u;
      else if (src == 1)
        level = (in_pins_all(i) >> low5) & 1u;
      else if (src == 2)
        level = (irq_ >> irq_index(i, low5)) & 1u;
      else
        level = (seen_ >> ((((ec >> 24) & 31) + (low5 & 3)) % 32)) & 1u;
      if (level != pol)
        return result::stalled;
      if (src == 2 && pol)
        irq_ &= static_cast<std::uint8_t>(~(1u << irq_index(i, low5)));
      break;
    }
    case 2: { // IN
      const unsigned bits = low5 ? low5 : 32;
      if (autopush && m.isr_count + bits >= push_th && m.rx.size() >= rx_depth(i)) {
        s.raise(pio::regs_::fdebug, 1u << (pio::regs_::fdebug_rxstall + i));
        return result::stalled;
      }
      std::uint32_t data = 0;
      switch (a) {
      case 0:
        data = in_pins(i);
        break;
      case 1:
        data = m.x;
        break;
      case 2:
        data = m.y;
        break;
      case 3:
        data = 0;
        break;
      case 6:
        data = m.isr;
        break;
      case 7:
        data = m.osr;
        break;
      default:
        ++unsupported;
      }
      if (bits < 32)
        data &= (1u << bits) - 1;
      if (bits == 32)
        m.isr = data;
      else if (in_right)
        m.isr = (m.isr >> bits) | (data << (32 - bits));
      else
        m.isr = (m.isr << bits) | data;
      m.isr_count = m.isr_count + bits > 32 ? 32 : m.isr_count + bits;
      if (autopush && m.isr_count >= push_th) {
        push_rx(i, m.isr);
        m.isr = 0;
        m.isr_count = 0;
      }
      break;
    }
    case 3: { // OUT
      did_out = true;
      if (autopull && m.osr_count >= pull_th) {
        if (!m.tx.empty()) {
          m.osr = m.tx.front();
          m.tx.pop_front();
          m.osr_count = 0;
        } else {
          s.raise(pio::regs_::fdebug, 1u << (pio::regs_::fdebug_txstall + i));
        }
        return result::stalled;
      }
      const unsigned bits = low5 ? low5 : 32;
      std::uint32_t data;
      if (bits == 32) {
        data = m.osr;
        m.osr = 0;
      } else if (out_right) {
        data = m.osr & ((1u << bits) - 1);
        m.osr >>= bits;
      } else {
        data = m.osr >> (32 - bits);
        m.osr <<= bits;
      }
      m.osr_count = m.osr_count + bits > 32 ? 32 : m.osr_count + bits;
      switch (a) {
      case 0:
        pin_write(w, false, pctl & 31, (pctl >> 20) & 63, data);
        break;
      case 1:
        m.x = data;
        break;
      case 2:
        m.y = data;
        break;
      case 3:
        break;
      case 4:
        pin_write(w, true, pctl & 31, (pctl >> 20) & 63, data);
        break;
      case 5:
        m.pc = data & 31;
        r = result::jumped;
        break;
      case 6:
        m.isr = data;
        m.isr_count = bits;
        break;
      case 7:
        latch = static_cast<std::uint16_t>(data);
        break;
      }
      if (autopull && m.osr_count >= pull_th && !m.tx.empty()) {
        m.osr = m.tx.front();
        m.tx.pop_front();
        m.osr_count = 0;
      }
      break;
    }
    case 4: { // PUSH, PULL (MOV to/from RX: bit 4)
      if ((ins >> 4) & 1u) {
        ++unsupported;
        break;
      }
      const bool pull = (ins >> 7) & 1u, iff = (ins >> 6) & 1u, block = (ins >> 5) & 1u;
      if (!pull) {
        if (iff && m.isr_count < push_th)
          break;
        if (m.rx.size() >= rx_depth(i)) {
          s.raise(pio::regs_::fdebug, 1u << (pio::regs_::fdebug_rxstall + i));
          if (block)
            return result::stalled;
          m.isr = 0; // dropped (11.4.6.2)
          m.isr_count = 0;
          break;
        }
        m.rx.push_back(m.isr);
        m.isr = 0;
        m.isr_count = 0;
      } else {
        if ((iff || autopull) && m.osr_count < pull_th)
          break; // IFEMPTY with the OSR not empty, or autopull with it full: no-op
        if (m.tx.empty()) {
          if (block) {
            s.raise(pio::regs_::fdebug, 1u << (pio::regs_::fdebug_txstall + i));
            return result::stalled;
          }
          m.osr = m.x;
        } else {
          m.osr = m.tx.front();
          m.tx.pop_front();
        }
        m.osr_count = 0;
      }
      break;
    }
    case 5: { // MOV
      const unsigned src = ins & 7, mop = (ins >> 3) & 3;
      std::uint32_t v = 0;
      switch (src) {
      case 0:
        v = in_pins(i);
        break;
      case 1:
        v = m.x;
        break;
      case 2:
        v = m.y;
        break;
      case 3:
        v = 0;
        break;
      case 5:
        v = status(i) ? 0xffffffffu : 0;
        break;
      case 6:
        v = m.isr;
        break;
      case 7:
        v = m.osr;
        break;
      default:
        ++unsupported;
      }
      if (mop == 1)
        v = ~v;
      else if (mop == 2)
        v = reverse(v);
      else if (mop == 3)
        ++unsupported;
      switch (a) {
      case 0:
        pin_write(w, false, pctl & 31, (pctl >> 20) & 63, v);
        break;
      case 1:
        m.x = v;
        break;
      case 2:
        m.y = v;
        break;
      case 3:
        pin_write(w, true, pctl & 31, (pctl >> 20) & 63, v);
        break;
      case 4:
        latch = static_cast<std::uint16_t>(v);
        break;
      case 5:
        m.pc = v & 31;
        r = result::jumped;
        break;
      case 6:
        m.isr = v;
        m.isr_count = 0;
        break;
      case 7:
        m.osr = v;
        m.osr_count = 0;
        break;
      }
      break;
    }
    case 6: { // IRQ
      if ((ins >> 7) & 1u) {
        ++unsupported;
        break;
      }
      const bool clr = (ins >> 6) & 1u, wait = (ins >> 5) & 1u;
      const unsigned idx = irq_index(i, low5);
      if (clr) {
        irq_ &= static_cast<std::uint8_t>(~(1u << idx));
        break;
      }
      if (m.irq_waiting) {
        if ((irq_ >> idx) & 1u)
          return result::stalled;
        m.irq_waiting = false;
        break;
      }
      irq_ |= static_cast<std::uint8_t>(1u << idx);
      if (wait) {
        m.irq_waiting = true;
        return result::stalled;
      }
      break;
    }
    case 7: { // SET
      const std::uint32_t data = low5;
      switch (a) {
      case 0:
        pin_write(w, false, (pctl >> 5) & 31, (pctl >> 26) & 7, data);
        break;
      case 1:
        m.x = data;
        break;
      case 2:
        m.y = data;
        break;
      case 4:
        pin_write(w, true, (pctl >> 5) & 31, (pctl >> 26) & 7, data);
        break;
      default:
        ++unsupported;
      }
      break;
    }
    }
    // Autopull on cycles without an OUT (11.5.4.2).
    if (!did_out && autopull) {
      if (op == 5 && (a == 7))
        m.osr_count = 0;
      if (m.osr_count >= pull_th && !m.tx.empty()) {
        m.osr = m.tx.front();
        m.tx.pop_front();
        m.osr_count = 0;
      }
    }
    // Side-set wins over this state machine's own OUT/SET on the same pins.
    w.lvl = (w.lvl & ~side.lvl_mask) | side.lvl;
    w.lvl_mask |= side.lvl_mask;
    w.dir = (w.dir & ~side.dir_mask) | side.dir;
    w.dir_mask |= side.dir_mask;
    return r;
  }
  // WAIT PIN: the IN mapping without the IN_COUNT mask.
  [[nodiscard]] std::uint32_t in_pins_all(unsigned i) const noexcept {
    const unsigned base = (smreg(i, pio::regs_::pinctrl) >> 15) & 31;
    return base ? (seen_ >> base) | (seen_ << (32 - base)) : seen_;
  }
  [[nodiscard]] bool status(unsigned i) const noexcept {
    const std::uint32_t ec = smreg(i, pio::regs_::execctrl);
    const unsigned sel = (ec >> 5) & 3, n = ec & 31;
    if (sel == 0)
      return sm_[i].tx.size() < n;
    if (sel == 1)
      return sm_[i].rx.size() < n;
    return (irq_ >> (n & 7)) & 1u;
  }

  void restart(unsigned i) {
    sm_state& m = sm_[i];
    m.isr = 0;
    m.isr_count = 0;
    m.osr_count = 32;
    m.delay = 0;
    m.latch.reset();
    m.forced_stalled = false;
    m.irq_waiting = false;
  }

  static pio_model& self(void* c) noexcept { return *static_cast<pio_model*>(c); }
  static void w_ctrl(void* c, sp::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    const auto v = static_cast<std::uint32_t>(sl.value);
    for (unsigned i = 0; i < 4; ++i) {
      if ((v >> (4 + i)) & 1u)
        m.restart(i);
      if ((v >> (8 + i)) & 1u)
        m.sm_[i].div_acc = 0;
    }
    if (v & 0x1ff0000u)
      ++m.unsupported;   // the neighbouring blocks' controls
    sl.value = v & 0xfu; // the rest is self-clearing
  }
  static std::uint64_t r_fstat(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i) {
      const auto& sm = m.sm_[i];
      if (sm.rx.size() >= m.rx_depth(i))
        v |= 1u << i;
      if (sm.rx.empty())
        v |= 1u << (8 + i);
      if (sm.tx.size() >= m.tx_depth(i))
        v |= 1u << (16 + i);
      if (sm.tx.empty())
        v |= 1u << (24 + i);
    }
    return v;
  }
  static std::uint64_t r_flevel(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    std::uint32_t v = 0;
    for (unsigned i = 0; i < 4; ++i)
      v |= static_cast<std::uint32_t>((m.sm_[i].tx.size() & 0xf) | (m.sm_[i].rx.size() & 0xf) << 4)
           << (8 * i);
    return v;
  }
  static void w_txf(void* c, sp::slot& sl, std::uint64_t v) noexcept {
    auto& m = self(c);
    const unsigned i = (sl.offset - pio::regs_::txf0) / 4;
    if (m.sm_[i].tx.size() >= m.tx_depth(i))
      m.s.raise(pio::regs_::fdebug, 1u << (pio::regs_::fdebug_txover + i));
    else
      m.sm_[i].tx.push_back(static_cast<std::uint32_t>(v));
  }
  static std::uint64_t r_rxf(void* c, sp::slot& sl) noexcept {
    auto& m = self(c);
    const unsigned i = (sl.offset - pio::regs_::rxf0) / 4;
    if (m.sm_[i].rx.empty()) {
      m.s.raise(pio::regs_::fdebug, 1u << (pio::regs_::fdebug_rxunder + i));
      return 0xdeadbeef;
    }
    const std::uint32_t v = m.sm_[i].rx.front();
    m.sm_[i].rx.pop_front();
    return v;
  }
  static std::uint64_t r_irq(void* c, sp::slot&) noexcept { return self(c).irq_; }
  static void w_irq(void* c, sp::slot& sl, std::uint64_t v) noexcept {
    self(c).irq_ &= static_cast<std::uint8_t>(~v);
    sl.value = 0;
  }
  static void w_irq_force(void* c, sp::slot&, std::uint64_t v) noexcept {
    self(c).irq_ |= static_cast<std::uint8_t>(v);
  }
  static std::uint64_t r_padout(void* c, sp::slot&) noexcept { return self(c).pad_out; }
  static std::uint64_t r_padoe(void* c, sp::slot&) noexcept { return self(c).pad_oe; }
  static void w_imem(void* c, sp::slot& sl, std::uint64_t v) noexcept {
    self(c).imem_[(sl.offset - pio::regs_::instr_mem0) / 4] = static_cast<std::uint16_t>(v);
  }
  static unsigned sm_of(std::uint32_t off) noexcept {
    return (off - pio::regs_::sm0) / pio::regs_::sm_stride;
  }
  static std::uint64_t r_execctrl(void* c, sp::slot& sl) noexcept {
    auto& m = self(c);
    return (sl.value & 0x7fffffffu) | (m.sm_[sm_of(sl.offset)].forced_stalled ? 1u << 31 : 0);
  }
  static void w_shiftctrl(void* c, sp::slot& sl, std::uint64_t) noexcept {
    auto& m = self(c);
    auto& sm = m.sm_[sm_of(sl.offset)];
    const std::uint32_t joins = static_cast<std::uint32_t>(sl.value) & 0xc000c000u;
    if (joins != sm.joins) { // FIFOs are flushed when a join changes (Table 1053)
      sm.tx.clear();
      sm.rx.clear();
      sm.joins = joins;
    }
    if (joins & 0xc000u)
      ++m.unsupported;
  }
  static std::uint64_t r_addr(void* c, sp::slot& sl) noexcept {
    return self(c).sm_[sm_of(sl.offset)].pc;
  }
  static std::uint64_t r_instr(void* c, sp::slot& sl) noexcept {
    auto& m = self(c);
    return m.imem_[m.sm_[sm_of(sl.offset)].pc];
  }
  static void w_instr(void* c, sp::slot& sl, std::uint64_t v) noexcept {
    auto& m = self(c);
    const unsigned i = sm_of(sl.offset);
    // Forced: runs now, delays ignored, the PC not advanced (11.5.7).
    writes w{};
    std::optional<std::uint16_t> latch;
    unsigned delay = 0;
    const auto r = m.execute(i, static_cast<std::uint16_t>(v), w, latch, delay);
    auto& sm = m.sm_[i];
    if (r == result::stalled) {
      sm.latch = static_cast<std::uint16_t>(v);
      sm.forced_stalled = true;
    } else {
      sm.latch.reset();
      sm.forced_stalled = false;
      if (latch)
        sm.latch = latch;
    }
    std::array<writes, 4> all{};
    all[i] = w;
    m.apply(all);
  }
  static std::uint64_t r_intr(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    std::uint32_t v = std::uint32_t{m.irq_} << 8;
    for (unsigned i = 0; i < 4; ++i) {
      if (!m.sm_[i].rx.empty())
        v |= 1u << i;
      if (m.sm_[i].tx.size() < m.tx_depth(i))
        v |= 1u << (4 + i);
    }
    return v;
  }
  static std::uint64_t r_ints(void* c, sp::slot& sl) noexcept {
    auto& m = self(c);
    sp::slot dummy{};
    const std::uint64_t raw = r_intr(c, dummy);
    const std::uint32_t inte = m.reg(sl.offset - 8), intf = m.reg(sl.offset - 4);
    return (raw | intf) & inte;
  }
};

} // namespace vtr::rp2350::model
