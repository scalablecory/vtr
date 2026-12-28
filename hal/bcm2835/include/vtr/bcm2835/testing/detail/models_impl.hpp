// The bodies of models.hpp's functions. Their declarations and contracts are in
// `../models.hpp`, which includes this file at its end; included first, it includes
// models.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/bcm2835/testing/models.hpp> // IWYU pragma: keep

namespace vtr::bcm2835::testing {

inline armctrl_model::armctrl_model() {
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
void armctrl_model::add_enable() {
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

inline local_model::local_model() {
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

inline timer_model::timer_model() {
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

inline void timer_model::tick(std::uint64_t us) {
  for (std::uint64_t i = 0; i < us; ++i) {
    ++counter;
    for (unsigned ch = 0; ch < 4; ++ch)
      if (static_cast<std::uint32_t>(counter) == compare[ch])
        matched |= 1u << ch;
  }
}

inline void aux_model::arrives(char byte) {
  if (received.size() == 8)
    overrun = true;
  else
    received.push_back(static_cast<std::uint8_t>(byte));
}

inline aux_model::aux_model() {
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
        if (m.fifo_room == 8 && !m.on_wire)
          v |= 1u << 6;
        return v;
      },
      nullptr, this);
  mu.add<r::cntl>();
  mu.add<r::baud>();
}

inline mailbox_model::mailbox_model() {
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
  s.add<r::config0>();
  s.add<r::status1>(
      0,
      [](void* c, space::slot&) noexcept -> std::uint64_t {
        auto& m = *static_cast<mailbox_model*>(c);
        if (m.busy_reads) {
          --m.busy_reads;
          return mailbox_regs::full;
        }
        return m.unread.size() == mailbox_model::places ? mailbox_regs::full : 0;
      },
      nullptr, this);
  s.add<r::write1>(
      0, nullptr,
      [](void* c, space::slot&, std::uint64_t w) noexcept {
        static_cast<mailbox_model*>(c)->message(static_cast<std::uint32_t>(w));
      },
      this);
}

inline std::span<std::uint32_t> mailbox_model::words_at(std::uint32_t bus_addr) {
  if (find_words)
    return find_words(bus_addr);
  if (bus_addr < ram_bus || bus_addr - ram_bus + 8 > ram_size)
    return {};
  return {reinterpret_cast<std::uint32_t*>(ram + (bus_addr - ram_bus)),
          static_cast<std::size_t>((ram_size - (bus_addr - ram_bus)) / 4)};
}

inline void mailbox_model::message(std::uint32_t msg) {
  ++calls;
  last = msg;
  for (auto f : foreign_before)
    to_arm.push_back(f);
  if (stopped) {
    if (unread.size() < places)
      unread.push_back(msg);
  } else if (late)
    held.push_back(msg);
  else if (answer)
    answer_to(msg);
}

inline void mailbox_model::answer_held(std::size_t most) {
  for (; most != 0 && !held.empty(); --most) {
    answer_to(held.front());
    held.pop_front();
  }
}

inline void mailbox_model::go_on() {
  stopped = false;
  for (; !unread.empty(); unread.pop_front())
    answer_to(unread.front());
}

inline bool mailbox_model::interrupts() const {
  return (s.peek(mailbox_regs::config0::offset) & mailbox_regs::interrupt_on_message) != 0 &&
         !to_arm.empty();
}

inline void mailbox_model::answer_to(std::uint32_t msg) {
  if ((msg & 0xf) == property_channel) {
    const std::span<std::uint32_t> words = words_at(msg & ~0xfu);
    if (!words.empty() && words[0] / 4 <= words.size()) {
      if (refuse)
        words[1] = 0x80000001u;
      else if (firmware)
        firmware(words.data(), words[0] / 4);
      else
        process(words.data(), words[0] / 4);
    }
  }
  if (lose_messages != 0)
    --lose_messages;
  else
    to_arm.push_back(msg);
}

inline void mailbox_model::process(std::uint32_t* out_words, std::uint32_t count) {
  std::uint32_t at = 2;
  while (at + 3 <= count && out_words[at] != 0) {
    const std::uint32_t id = out_words[at], room = out_words[at + 1] / 4;
    std::uint32_t* v = out_words + at + 3;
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
      out_words[at + 2] = 0x80000000u | len;
    at += 3 + room;
  }
  out_words[1] = 0x80000000u;
}

inline rng_model::rng_model() {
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

inline pm_model::pm_model() {
  add(pm_regs::rstc::offset, &pm_model::rstc);
  add(pm_regs::rsts::offset, &pm_model::rsts);
  add(pm_regs::wdog::offset, &pm_model::wdog);
}

inline void pm_model::add(std::uint32_t off, std::uint32_t pm_model::* field) {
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

inline void pm_model::run(std::uint32_t ticks) {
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

} // namespace vtr::bcm2835::testing
