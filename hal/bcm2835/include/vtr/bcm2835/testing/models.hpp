// Register models of the BCM2835-family blocks for the driver tests, written from the
// BCM2835 ARM Peripherals manual (interrupt controller, system timer, AUX), the BCM2836
// QA7 note (local controller) and the firmware's mailbox property interface; the RNG and
// PM blocks, which no public manual covers, from the device tree bindings (as QEMU's
// models are). Each is a regs::sim_space with side effects in hooks, so an access the
// block would not accept (an undeclared offset, a wrong width, a write to a read-only
// register) is a recorded fault.
#pragma once

#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>
#include <vtr/bcm2835/bcm2835.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::model {

using space = regs::sim_space<64>;
using bus = space::bus_type;

// --- BCM2835 interrupt controller ----------------------------------------------------------
struct armctrl_model {
  space s;
  std::uint32_t raw[3] = {}; // raised: basic (bits 0-7), GPU 0-31, GPU 32-63
  std::uint32_t enabled[3] = {};
  // The silicon's reading Linux's irq-bcm2835 is consistent with: the GPU interrupts
  // basic_pending has shortcuts for (7, 9, 10, 18, 19, 53-57, 62) show only in bits 10
  // to 20, not in bits 8 and 9. False: QEMU's model (bits 8 and 9 for any of a bank's).
  bool shortcuts = false;
  armctrl_model() {
    namespace r = armctrl_regs;
    s.add<r::basic_pending>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<armctrl_model*>(c);
          static constexpr unsigned gpu[11] = {7, 9, 10, 18, 19, 53, 54, 55, 56, 57, 62};
          std::uint32_t v = m.raw[0] & m.enabled[0] & 0xff;
          std::uint32_t bank[2] = {m.raw[1] & m.enabled[1], m.raw[2] & m.enabled[2]};
          if (m.shortcuts)
            for (unsigned i = 0; i < 11; ++i) {
              const std::uint32_t bit = 1u << (gpu[i] % 32);
              if (bank[gpu[i] / 32] & bit) {
                v |= 1u << (10 + i);
                bank[gpu[i] / 32] &= ~bit;
              }
            }
          if (bank[0])
            v |= 1u << 8;
          if (bank[1])
            v |= 1u << 9;
          return v;
        },
        nullptr, this);
    s.add<r::pending1>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<armctrl_model*>(c);
          return m.raw[1] & m.enabled[1];
        },
        nullptr, this);
    s.add<r::pending2>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<armctrl_model*>(c);
          return m.raw[2] & m.enabled[2];
        },
        nullptr, this);
    s.add<r::fiq_control>();
    add_enable<r::enable_basic, 0, true>();
    add_enable<r::enable1, 1, true>();
    add_enable<r::enable2, 2, true>();
    add_enable<r::disable_basic, 0, false>();
    add_enable<r::disable1, 1, false>();
    add_enable<r::disable2, 2, false>();
  }
  template <class R, int Bank, bool On>
  void add_enable() {
    // The enable and disable registers read back the bank's enables; writes of 1 bits
    // change them, 0 bits nothing.
    s.add(
        R::offset, 4, regs::access::rw, 0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          return static_cast<armctrl_model*>(c)->enabled[Bank];
        },
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          auto& e = static_cast<armctrl_model*>(c)->enabled[Bank];
          e = On ? (e | static_cast<std::uint32_t>(w)) : (e & ~static_cast<std::uint32_t>(w));
        },
        this);
  }
};

// --- BCM2836 local controller --------------------------------------------------------------
struct local_model {
  space s;
  std::uint32_t timer_ctl[4] = {}, mbox_ctl[4] = {}, mbox[4][4] = {};
  std::uint32_t timers_raised[4] = {}; // bit n: timer n's line is raised on that core
  bool gpu_raised = false;
  std::uint32_t gpu_core = 0;
  local_model() {
    namespace r = local_regs;
    s.add<r::control>();
    s.add<r::prescaler>();
    s.add(
        r::gpu_routing::offset, 4, regs::access::rw, 0,
        [](void* c, space::slot& sl) noexcept -> std::uint64_t {
          static_cast<local_model*>(c)->gpu_core = static_cast<std::uint32_t>(sl.value & 3);
          return sl.value;
        },
        [](void* c, space::slot& sl, std::uint64_t) noexcept {
          static_cast<local_model*>(c)->gpu_core = static_cast<std::uint32_t>(sl.value & 3);
        },
        this);
    for (unsigned core = 0; core < 4; ++core) {
      s.add(
          r::timer_control + 4 * core, 4, regs::access::rw, 0, nullptr,
          [](void* c, space::slot& sl, std::uint64_t) noexcept {
            auto& m = *static_cast<local_model*>(c);
            m.timer_ctl[(sl.offset - local_regs::timer_control) / 4] =
                static_cast<std::uint32_t>(sl.value);
          },
          this);
      s.add(
          r::mailbox_control + 4 * core, 4, regs::access::rw, 0, nullptr,
          [](void* c, space::slot& sl, std::uint64_t) noexcept {
            auto& m = *static_cast<local_model*>(c);
            m.mbox_ctl[(sl.offset - local_regs::mailbox_control) / 4] =
                static_cast<std::uint32_t>(sl.value);
          },
          this);
      s.add(
          r::irq_source + 4 * core, 4, regs::access::ro, 0,
          [](void* c, space::slot& sl) noexcept -> std::uint64_t {
            auto& m = *static_cast<local_model*>(c);
            const unsigned k = (sl.offset - local_regs::irq_source) / 4;
            std::uint32_t v = m.timers_raised[k] & m.timer_ctl[k] & 0xf;
            for (unsigned b = 0; b < 4; ++b)
              if (m.mbox[k][b] && (m.mbox_ctl[k] & (1u << b)))
                v |= 1u << (4 + b);
            if (m.gpu_raised && m.gpu_core == k)
              v |= 1u << 8;
            return v;
          },
          nullptr, this);
      for (unsigned b = 0; b < 4; ++b) {
        s.add(
            r::mailbox_set + 16 * core + 4 * b, 4, regs::access::wo, 0, nullptr,
            [](void* c, space::slot& sl, std::uint64_t w) noexcept {
              auto& m = *static_cast<local_model*>(c);
              const unsigned i = (sl.offset - local_regs::mailbox_set) / 4;
              m.mbox[i / 4][i % 4] |= static_cast<std::uint32_t>(w);
            },
            this);
        s.add(
            r::mailbox_clear + 16 * core + 4 * b, 4, regs::access::rw, 0,
            [](void* c, space::slot& sl) noexcept -> std::uint64_t {
              auto& m = *static_cast<local_model*>(c);
              const unsigned i = (sl.offset - local_regs::mailbox_clear) / 4;
              return m.mbox[i / 4][i % 4];
            },
            [](void* c, space::slot& sl, std::uint64_t w) noexcept {
              auto& m = *static_cast<local_model*>(c);
              const unsigned i = (sl.offset - local_regs::mailbox_clear) / 4;
              m.mbox[i / 4][i % 4] &= ~static_cast<std::uint32_t>(w);
            },
            this);
      }
    }
  }
};

// --- system timer ----------------------------------------------------------------------------
struct timer_model {
  space s;
  std::uint64_t counter = 0;
  // Counts added after each read of CLO (a carry can land between the halves).
  std::uint64_t advance_per_read = 0;
  std::uint32_t compare[4] = {};
  std::uint32_t matched = 0;
  timer_model() {
    namespace r = system_timer_regs;
    s.add(
        r::cs::offset, 4, regs::access::rw, 0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          return static_cast<timer_model*>(c)->matched;
        },
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          static_cast<timer_model*>(c)->matched &= ~static_cast<std::uint32_t>(w);
        },
        this);
    s.add<r::clo>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<timer_model*>(c);
          const auto v = static_cast<std::uint32_t>(m.counter);
          m.counter += m.advance_per_read;
          return v;
        },
        nullptr, this);
    s.add<r::chi>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          return static_cast<timer_model*>(c)->counter >> 32;
        },
        nullptr, this);
    for (unsigned ch = 0; ch < 4; ++ch)
      s.add(
          r::compare + 4 * ch, 4, regs::access::rw, 0, nullptr,
          [](void* c, space::slot& sl, std::uint64_t w) noexcept {
            static_cast<timer_model*>(c)->compare[(sl.offset - system_timer_regs::compare) / 4] =
                static_cast<std::uint32_t>(w);
          },
          this);
  }
  // The counter moves on by `us`; channels whose compare value it passes match.
  void tick(std::uint64_t us) {
    for (std::uint64_t i = 0; i < us; ++i) {
      ++counter;
      for (unsigned ch = 0; ch < 4; ++ch)
        if (static_cast<std::uint32_t>(counter) == compare[ch])
          matched |= 1u << ch;
    }
  }
};

// --- AUX and the mini UART -------------------------------------------------------------------
struct aux_model {
  space aux, mu;
  std::string sent;
  std::deque<std::uint8_t> received;
  unsigned fifo_room = 8; // bytes the transmit FIFO takes before it reports full
  bool drains = true;     // the FIFO empties as fast as it is written
  bool overrun = false;   // a character was lost: LSR bit 1, until LSR is read
  // A character from the line: lost when eight are waiting.
  void arrives(char byte) {
    if (received.size() == 8)
      overrun = true;
    else
      received.push_back(static_cast<std::uint8_t>(byte));
  }
  aux_model() {
    aux.add<aux_regs::irq>();
    aux.add<aux_regs::enables>();
    namespace r = mu_regs;
    mu.add(
        r::io::offset, 4, regs::access::rw, 0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<aux_model*>(c);
          if (m.received.empty())
            return 0;
          const std::uint8_t b = m.received.front();
          m.received.pop_front();
          return b;
        },
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          auto& m = *static_cast<aux_model*>(c);
          if (!m.enabled() || !m.tx_on())
            return; // a disabled UART drops writes
          m.sent.push_back(static_cast<char>(w & 0xff));
          if (!m.drains && m.fifo_room)
            --m.fifo_room;
        },
        this);
    mu.add<r::ier>();
    // IIR on write: bit 1 clears the receive FIFO, bit 2 the transmit FIFO.
    mu.add(
        r::iir::offset, 4, regs::access::rw, 0, nullptr,
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          auto& m = *static_cast<aux_model*>(c);
          if (w & 2)
            m.received.clear();
          if (w & 4)
            m.fifo_room = 8;
        },
        this);
    mu.add<r::lcr>();
    mu.add<r::mcr>();
    mu.add<r::lsr>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<aux_model*>(c);
          std::uint64_t v = 0;
          if (!m.received.empty())
            v |= 1;
          if (std::exchange(m.overrun, false))
            v |= 1u << 1;
          if (m.fifo_room)
            v |= 1u << 5;
          if (m.fifo_room == 8)
            v |= 1u << 6;
          return v;
        },
        nullptr, this);
    mu.add<r::cntl>();
    mu.add<r::baud>();
  }
  bool enabled() const { return (aux.peek(aux_regs::enables::offset) & 1) != 0; }
  bool tx_on() const { return (mu.peek(mu_regs::cntl::offset) & 2) != 0; }
};

// --- mailbox and a property-channel firmware ----------------------------------------------
// Bus addresses of the test's buffers: offsets into `ram` from `ram_bus`.
struct mailbox_model {
  space s;
  std::uint8_t* ram = nullptr; // the test's memory as the VideoCore sees it
  std::uint64_t ram_bus = 0, ram_size = 0;
  std::deque<std::uint32_t> to_arm;          // mailbox 0
  unsigned busy_reads = 0;                   // status1 reads that report full before the write
  bool never_empty = false;                  // status0 never says that mailbox 0 is empty
  bool answer = true;                        // the firmware answers at all
  bool answer_tags = true;                   // it knows the tags
  std::vector<std::uint32_t> foreign_before; // messages on other channels queued first
  std::uint32_t revision = 0xa02082, arm_mem = 0x3c000000, clock = 48'000'000;
  std::uint32_t calls = 0;
  // A fuller firmware (firmware_model.hpp) answering the property channel instead.
  std::function<void(std::uint32_t*, std::uint32_t)> firmware;

  mailbox_model() {
    namespace r = mailbox_regs;
    s.add<r::read0>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<mailbox_model*>(c);
          if (m.to_arm.empty())
            return 0xffffffffu;
          const auto v = m.to_arm.front();
          m.to_arm.pop_front();
          return v;
        },
        nullptr, this);
    s.add<r::status0>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          const auto& m = *static_cast<mailbox_model*>(c);
          return m.to_arm.empty() && !m.never_empty ? mailbox_regs::empty : 0;
        },
        nullptr, this);
    s.add<r::status1>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<mailbox_model*>(c);
          if (m.busy_reads) {
            --m.busy_reads;
            return mailbox_regs::full;
          }
          return 0;
        },
        nullptr, this);
    s.add<r::write1>(
        0, nullptr,
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          static_cast<mailbox_model*>(c)->message(static_cast<std::uint32_t>(w));
        },
        this);
  }

  std::uint32_t* words_at(std::uint32_t bus_addr, std::uint32_t& count) {
    if (bus_addr < ram_bus || bus_addr - ram_bus + 8 > ram_size)
      return nullptr;
    auto* p = reinterpret_cast<std::uint32_t*>(ram + (bus_addr - ram_bus));
    count = static_cast<std::uint32_t>((ram_size - (bus_addr - ram_bus)) / 4);
    return p;
  }

  std::uint32_t last = 0;
  void message(std::uint32_t msg) {
    ++calls;
    last = msg;
    for (auto f : foreign_before)
      to_arm.push_back(f);
    if (!answer)
      return;
    if ((msg & 0xf) == property_channel) {
      std::uint32_t n = 0;
      std::uint32_t* w = words_at(msg & ~0xfu, n);
      if (w && w[0] / 4 <= n) {
        if (firmware)
          firmware(w, w[0] / 4);
        else
          process(w, w[0] / 4);
      }
    }
    to_arm.push_back(msg);
  }

  // The firmware's side, for the tags the tests use.
  void process(std::uint32_t* w, std::uint32_t n) {
    std::uint32_t at = 2;
    while (at + 3 <= n && w[at] != 0) {
      const std::uint32_t id = w[at], room = w[at + 1] / 4;
      std::uint32_t* v = w + at + 3;
      std::uint32_t len = 0;
      if (answer_tags) {
        switch (id) {
        case tag::board_revision:
          v[0] = revision;
          len = 4;
          break;
        case tag::firmware_revision:
          v[0] = 0x5f0c2d29;
          len = 4;
          break;
        case tag::arm_memory:
          v[0] = 0;
          v[1] = arm_mem;
          len = 8;
          break;
        case tag::mac_address:
          v[0] = 0x12eb27b8; // b8:27:eb:12:34:56
          v[1] = 0x5634;
          len = 6;
          break;
        case tag::clock_rate:
          v[1] = v[0] == clock_id::uart ? clock : 0;
          len = 8;
          break;
        case tag::set_power_state:
          v[1] = v[1] & 1;
          len = 8;
          break;
        default:
          break;
        }
      }
      if (len)
        w[at + 2] = 0x80000000u | len;
      at += 3 + room;
    }
    w[1] = 0x80000000u;
  }
};

// Memory as the mailbox model sees it: a test buffer is "physical" at its offset in the
// model's RAM from ram_phys, and cleaning and invalidating are counted.
struct test_memory {
  static constexpr bool coherent = false;
  static inline std::uint8_t* base = nullptr;
  static inline std::uint64_t phys_base = 0x1000;
  static inline unsigned cleans = 0, invalidates = 0;
  struct phys {
    std::uint64_t value;
  };
  static phys phys_of(const void* p) noexcept {
    return {phys_base + static_cast<std::uint64_t>(static_cast<const std::uint8_t*>(p) - base)};
  }
  static void clean(std::span<const std::byte>) noexcept { ++cleans; }
  static void invalidate(std::span<const std::byte>) noexcept { ++invalidates; }
};
// The same memory, snooped by the device.
struct snooped_memory : test_memory {
  static constexpr bool coherent = true;
};

// --- RNG -------------------------------------------------------------------------------------
struct rng_model {
  space s;
  std::deque<std::uint32_t> fifo;
  bool refill = true; // a word is always ready (QEMU's model); false: the FIFO drains
  std::uint32_t next = 0x12345678;
  rng_model() {
    namespace r = rng_regs;
    s.add<r::ctrl>();
    s.add(
        r::status::offset, 4, regs::access::rw, 0,
        [](void* c, space::slot& sl) noexcept -> std::uint64_t {
          auto& m = *static_cast<rng_model*>(c);
          const bool on = (m.s.peek(rng_regs::ctrl::offset) & 1) != 0;
          const std::uint64_t ready = on ? (m.refill ? 1 : m.fifo.size()) : 0;
          return (sl.value & 0xfffff) | (ready << 24);
        },
        nullptr, this);
    s.add<r::data>(
        0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<rng_model*>(c);
          if (!m.fifo.empty()) {
            const auto v = m.fifo.front();
            m.fifo.pop_front();
            return v;
          }
          m.next = m.next * 1664525u + 1013904223u;
          return m.refill ? m.next : 0;
        },
        nullptr, this);
    s.add<r::int_mask>();
  }
};

// --- PM --------------------------------------------------------------------------------------
struct pm_model {
  space s;
  unsigned resets = 0, power_offs = 0, bad_passwords = 0;
  std::uint32_t rstc = 0, rsts = 0x1000, wdog = 0;
  pm_model() {
    add(pm_regs::rstc::offset, &pm_model::rstc);
    add(pm_regs::rsts::offset, &pm_model::rsts);
    add(pm_regs::wdog::offset, &pm_model::wdog);
  }
  void add(std::uint32_t off, std::uint32_t pm_model::* field) {
    (void)field;
    s.add(
        off, 4, regs::access::rw, 0,
        [](void* c, space::slot& sl) noexcept -> std::uint64_t {
          auto& m = *static_cast<pm_model*>(c);
          return sl.offset == pm_regs::rstc::offset   ? m.rstc
                 : sl.offset == pm_regs::rsts::offset ? m.rsts
                                                      : m.wdog;
        },
        [](void* c, space::slot& sl, std::uint64_t w) noexcept {
          auto& m = *static_cast<pm_model*>(c);
          if ((w & 0xff000000u) != pm_regs::password) {
            ++m.bad_passwords; // the block ignores it
            return;
          }
          const auto v = static_cast<std::uint32_t>(w & 0x00ffffffu);
          if (sl.offset == pm_regs::rstc::offset) {
            m.rstc = v;
          } else if (sl.offset == pm_regs::rsts::offset) {
            m.rsts = v;
          } else {
            m.wdog = v;
          }
        },
        this);
  }
  // The watchdog counts down `ticks`; at zero with WRCFG full reset, the SoC resets (or
  // powers off, with the halt partition in RSTS).
  void run(std::uint32_t ticks) {
    if ((rstc & pm_regs::wrcfg_mask) != pm_regs::wrcfg_full_reset || wdog == 0)
      return;
    if (ticks < (wdog & pm_regs::wdog_mask)) {
      wdog -= ticks;
      return;
    }
    wdog = 0;
    if ((rsts & pm_regs::partition_mask) == pm_regs::halt_partition)
      ++power_offs;
    else
      ++resets;
  }
};

} // namespace vtr::bcm2835::model
