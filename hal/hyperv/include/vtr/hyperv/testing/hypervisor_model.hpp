// A scripted Hyper-V, as seen through partition_access and hypercall_port, for host tests.
//
// Models (TLFS sections in brackets): the guest OS id and hypercall registers with the lock
// bit [Hypercall Interface]; the reference counter and reference TSC registers [Timers]; the
// SynIC registers, posting into a message slot with the pending flag and redelivery at the
// end of a message, and event flags [Inter-Partition Communication]; one one-shot synthetic
// timer with auto-enable, direct or by message [Synthetic Timers]. A write the hypervisor
// would answer with #GP is counted in `faults`, as is a change of a bit it reserves.
// Does not model: interrupts beyond recording their vectors, periodic or lazy timers,
// auto-EOI, more than one virtual processor: a test with several has one of these for each
// (vmbus_host::processors).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <span>
#include <vector>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/synic.hpp>

namespace vtr::hyperv::testing {

using hyperv::reg; // a model is used by its registers' names

// The hypervisor: its registers, and what the guest did to them.
struct hypervisor {
  std::map<std::uint32_t, std::uint64_t> registers;
  std::vector<unsigned> interrupts;   // vectors asserted, in order
  std::function<void()> on_interrupt; // after each of the SynIC's: wakes a processor that sleeps
  std::vector<std::uint64_t> executable;
  std::vector<reg> writes; // every register written, in order
  int faults = 0;
  bool refuse_hypercall_page = false;
  std::uint64_t now = 0; // reference time

  // The last hypercall, and the status the next ones return.
  std::uint64_t control = 0, input = 0, output = 0;
  std::byte posted[256] = {};
  std::uint64_t status = 0;
  int calls = 0;

  // Messages that found their slot full, per source.
  std::map<unsigned, std::vector<std::vector<std::byte>>> waiting;

  hypervisor() {
    // Bits the hypervisor reserves, set so that a write that loses them shows.
    for (const reg r : {reg::message_page, reg::event_page, reg::reference_tsc, reg::hypercall})
      at(r) = 0xa00;
    for (unsigned s = 0; s < 16; ++s)
      source(s) = 1ull << 40 | 1u << 16;
  }

  std::uint64_t& at(reg which) { return registers[static_cast<std::uint32_t>(which)]; }
  std::uint64_t& source(unsigned number) {
    return registers[static_cast<std::uint32_t>(reg::interrupt_source0) + number];
  }

  // A loop says looks() where its pass begins to look at what interrupts bring, and asks woken()
  // before it sleeps: an interrupt that came since then ends the sleep at once.
  void looks() noexcept { seen_ = interrupts.size(); }
  [[nodiscard]] bool woken() const noexcept { return seen_ != interrupts.size(); }

  std::uint64_t read(reg which) { return which == reg::reference_count ? now : at(which); }

  void write(reg which, std::uint64_t value) {
    writes.push_back(which);
    const auto number = static_cast<std::uint32_t>(which);
    const auto sint0 = static_cast<std::uint32_t>(reg::interrupt_source0);
    if (number >= sint0 && number < sint0 + 16) {
      if (((value ^ registers[number]) & ~std::uint64_t{0x700ff}) != 0 ||
          (!(value & (1u << 16)) && (value & 0xff) < 16))
        ++faults;
      registers[number] = value;
      return;
    }
    switch (which) {
    case reg::vp_index:
    case reg::reference_count:
      ++faults; // read-only
      return;
    case reg::hypercall:
      if (at(which) & 2)
        return; // locked
      if ((value & 1) && (at(reg::guest_os_id) == 0 || refuse_hypercall_page))
        value &= ~1ull;
      reserved(which, value, 0xffc);
      break;
    case reg::message_page:
    case reg::event_page:
    case reg::reference_tsc:
      reserved(which, value, 0xffe);
      break;
    case reg::end_of_message:
      at(which) = value;
      redeliver();
      return;
    case reg::timer0_count:
      at(which) = value;
      if (value == 0)
        at(reg::timer0_config) &= ~1ull;
      else if (at(reg::timer0_config) & (1u << 3))
        at(reg::timer0_config) |= 1;
      expire();
      return;
    default:
      break;
    }
    at(which) = value;
  }

  // Lets reference time reach `time`.
  void advance_to(std::uint64_t time) {
    now = time;
    expire();
  }

  // Posts to a source's slot as the host does: into it if free, else marks it and keeps the
  // message for the guest's end-of-message.
  void post(unsigned number, std::uint32_t type, std::uint8_t size, std::byte fill) {
    std::vector<std::byte> m(256);
    std::memcpy(m.data(), &type, 4);
    m[4] = std::byte{size};
    m[5] = std::byte{0x8a}; // reserved flags, which KVM has been seen to leave set
    const std::uint64_t origin = 77;
    std::memcpy(m.data() + 8, &origin, 8);
    std::memset(m.data() + 16, std::to_integer<int>(fill), 240);
    deliver(number, std::move(m));
  }
  // The same with a payload, of at most 240 bytes.
  void post(unsigned number, std::uint32_t type, std::span<const std::byte> payload) {
    std::vector<std::byte> m(256);
    std::memcpy(m.data(), &type, 4);
    m[4] = static_cast<std::byte>(payload.size());
    if (!payload.empty())
      std::memcpy(m.data() + 16, payload.data(), payload.size());
    deliver(number, std::move(m));
  }
  // The guest may take events on another thread at this moment.
  void set_event(unsigned number, unsigned flag) {
    auto* const words =
        reinterpret_cast<std::uint64_t*>(page(reg::event_page) + number * std::size_t{256});
    __atomic_fetch_or(words + flag / 64, std::uint64_t{1} << (flag % 64), __ATOMIC_ACQ_REL);
    assert_source(number);
  }

private:
  std::size_t seen_ = 0; // how many of `interrupts` there were at looks()

  void reserved(reg r, std::uint64_t v, std::uint64_t bits) {
    if ((v ^ at(r)) & bits)
      ++faults;
  }
  std::byte* page(reg r) {
    const std::uint64_t v = at(r);
    return (v & 1) ? reinterpret_cast<std::byte*>(v & ~std::uint64_t{0xfff}) : nullptr;
  }
  void assert_source(unsigned s) {
    if (source(s) & (1u << 16))
      return;
    interrupts.push_back(static_cast<unsigned>(source(s) & 0xff));
    if (on_interrupt)
      on_interrupt();
  }
  void deliver(unsigned s, std::vector<std::byte> m) {
    std::byte* const pages = page(reg::message_page);
    if (pages == nullptr || !(at(reg::synic_control) & 1))
      return;
    std::byte* const slot = pages + s * std::size_t{256};
    std::uint32_t type = 0;
    std::memcpy(&type, slot, 4);
    if (type != 0) {
      slot[5] |= std::byte{1};
      waiting[s].push_back(std::move(m));
      return;
    }
    std::memcpy(slot, m.data(), 256);
    if (!waiting[s].empty())
      slot[5] |= std::byte{1};
    assert_source(s);
  }
  void redeliver() {
    for (auto& [s, queue] : waiting)
      if (!queue.empty()) {
        auto m = std::move(queue.front());
        queue.erase(queue.begin());
        deliver(s, std::move(m));
      }
  }
  void expire() {
    std::uint64_t& config = at(reg::timer0_config);
    if (!(config & 1) || now < at(reg::timer0_count))
      return;
    config &= ~1ull;
    if (config & (1u << 12))
      interrupts.push_back(static_cast<unsigned>((config >> 4) & 0xff));
    else if (const auto s = static_cast<unsigned>((config >> 16) & 15); s != 0)
      post(s, vtr::hyperv::timer_expired_message, 24, std::byte{0});
  }
};

// partition_access on a model.
struct access {
  hypervisor* host;
  std::uint64_t read(reg which) const noexcept { return host->read(which); }
  void write(reg which, std::uint64_t value) const noexcept { host->write(which, value); }
  void make_executable(std::uint64_t address) const noexcept {
    host->executable.push_back(address);
  }
};
static_assert(vtr::hyperv::partition_access<access>);

// hypercall_port on a model.
struct port {
  hypervisor* host;
  std::uint64_t call(std::uint64_t control, std::uint64_t input, std::uint64_t output) noexcept {
    ++host->calls;
    host->control = control;
    host->input = input;
    host->output = output;
    if (!(control & (1u << 16))) {
      if (input % 8 != 0 || input % 4096 > 4096 - sizeof host->posted)
        return 0x04; // as Hyper-V, whatever the payload's size
      std::memcpy(host->posted, reinterpret_cast<const void*>(input), sizeof host->posted);
    }
    return host->status;
  }
};
static_assert(vtr::hyperv::hypercall_port<port>);

} // namespace vtr::hyperv::testing
