// The Hyper-V interface (hal/hyperv) in a booted guest, under QEMU/KVM's hv-* properties
// with its hyperv-testdev, which sends messages and events back to the SynIC. In order:
// - the TSC frequency setup took from the hypervisor's leaves, against the reference
//   counter;
// - the hypercall page, and a hypercall to a connection that does not exist;
// - the reference TSC page against the counter it stands for, and the clock contract with
//   the synthetic timer as the idle source;
// - messages: one received whole; one that finds its slot full and comes after the first is
//   taken, during which the host refuses a third; an event;
// - an executor on the synthetic timer: sleeps, a self-interrupt handed over between them,
//   and many short sleeps, any of which would hang the image if its wakeup were lost.
// Whatever the hypervisor lacks must end in "hyperv refused: ..." and a failure status.
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace {
using namespace vtr;
using platform::print;

hyperv::page hypercall_code, reference_page, message_page, event_page;

int failures = 0;
void check(bool ok, const char* what) noexcept {
  if (!ok) {
    print("hyperv demo FAILED: %s\n", what);
    ++failures;
  }
}

// --- hyperv-testdev (QEMU's hw/hyperv/hyperv_testdev.c): one 32-bit write to its port ------
enum class testdev : std::uint32_t {
  message_connection = 4,
  drop_message_connection = 5,
  event_connection = 6,
  drop_event_connection = 7,
};
void tell_testdev(testdev what, unsigned source, std::uint32_t vp, std::uint32_t connection) {
  x86_64::cpu::outl(0x3000,
                    connection << 24 | static_cast<std::uint32_t>(what) << 16 | vp << 8 | source);
}

// The sources (SINTs) the test device answers on, and the interrupt lines they raise. One
// each: KVM tells the end of a message to the last connection made on a source, so with
// both on one the device would never hear that a slot is free again.
constexpr unsigned source = 3, line = 9;
constexpr unsigned event_source = 4, event_line = 10;
constexpr std::uint32_t message_connection = 1, event_connection = 5, no_connection = 99;

constexpr std::uint64_t ticks_per_second = 10'000'000;

void tsc_frequency() noexcept {
  const std::uint64_t reported = x86_64::reported_tsc_hz();
  // Every CPUID leaves the guest: the search is two of them behind Hyper-V's leaves.
  const std::uint64_t searching = hyperv::msr_access::read(hyperv::reg::reference_count);
  const bool kvm = x86_64::kvm_features() != 0;
  const std::uint64_t searched = hyperv::msr_access::read(hyperv::reg::reference_count);
  print("hyperv: KVM leaves %s, TSC frequency %s\n", kvm ? "found" : "absent",
        reported ? "reported" : "not reported");
  print("hyperv: one search for KVM's leaves took %llu us\n",
        static_cast<unsigned long long>((searched - searching) / 10));
  if (!reported)
    return;
  const std::uint64_t start = hyperv::msr_access::read(hyperv::reg::reference_count);
  const std::uint64_t tsc = x86_64::cpu::rdtsc();
  std::uint64_t now = start;
  while (now - start < ticks_per_second / 50)
    now = hyperv::msr_access::read(hyperv::reg::reference_count);
  const std::uint64_t measured = (x86_64::cpu::rdtsc() - tsc) * ticks_per_second / (now - start);
  const std::uint64_t difference = measured > reported ? measured - reported : reported - measured;
  check(difference < reported / 50, "the reported TSC frequency is not the TSC's");
}

void hypercalls(hyperv::hypercall_page& calls) {
  bool refused = false;
  try {
    (void)hyperv::post_message(calls, no_connection, 1, {});
  } catch (const io_failure& e) {
    refused = e.is(hyperv::error::invalid_connection_id);
  }
  check(refused, "a message to no connection was not refused as such");
}

void reference_time(const hyperv::reference_clock& clock) noexcept {
  std::uint64_t worst = 0;
  for (int i = 0; i < 1000; ++i) {
    const std::uint64_t before = hyperv::msr_access::read(hyperv::reg::reference_count);
    const std::uint64_t ticks = clock.ticks();
    const std::uint64_t after = hyperv::msr_access::read(hyperv::reg::reference_count);
    if (ticks < before && before - ticks > worst)
      worst = before - ticks;
    if (ticks > after && ticks - after > worst)
      worst = ticks - after;
  }
  print("hyperv: reference page %s, at most %llu ticks from the counter\n",
        clock.page_valid() ? "valid" : "not valid", static_cast<unsigned long long>(worst));
  check(worst <= 10, "the reference page disagrees with the counter");
}

// The next message in the source's slot, waiting for its interrupt.
task<std::optional<hyperv::message>> next_message(exec::interrupt_source& irq,
                                                  hyperv::synic& synic) {
  for (;;) {
    if (auto got = synic.take(source))
      co_return got;
    if (!co_await irq.wait(line))
      co_return std::nullopt;
  }
}

bool same(const std::optional<hyperv::message>& got, std::uint32_t type,
          std::span<const std::byte> payload) noexcept {
  return got && got->type == type && got->payload().size() == payload.size() &&
         std::memcmp(got->payload().data(), payload.data(), payload.size()) == 0;
}

// Posts, pausing while the host has no buffer: the test device keeps one message.
task<void> post(exec::executor& ex, hyperv::hypercall_page& calls, std::uint32_t type,
                std::span<const std::byte> payload) {
  for (int i = 0; i < 1000; ++i) {
    if (hyperv::post_message(calls, message_connection, type, payload))
      co_return;
    co_await ex.sleep_for(time::milliseconds(1));
  }
  check(false, "the host never had a buffer");
}

// Posts `first`, which stays in its slot, and `second`, which finds it there; the host marks
// that in the slot's flags, and has no buffer for a third. (The third has the same bytes as
// the second: the device keeps the last it was given, and sends that when it tries again.)
// With interrupts off, as the end of the first's interrupt has the device try again: a post
// that comes between that and its trying ends QEMU (an assertion in hyperv_testdev.c).
void fill_the_slot(hyperv::hypercall_page& calls, std::span<const std::byte> first,
                   std::span<const std::byte> second) {
  const std::byte* const slot = message_page.bytes + source * hyperv::message_slot_bytes;
  const auto* const type = reinterpret_cast<const std::uint32_t*>(slot);
  // Over 10 us before each try, and over 100 ms in all. The device counts its references
  // without a lock, and a post just as it finishes the one before can end QEMU too.
  constexpr int tries = 10'000, pauses = 5'000;
  const auto until = [](auto done) {
    for (int i = 0; i < tries; ++i) {
      for (int waited = 0; waited < pauses; ++waited)
        x86_64::cpu::pause();
      if (done())
        return true;
    }
    return false;
  };
  platform::disable_interrupts();
  const bool two =
      until([&] { return hyperv::post_message(calls, message_connection, 2, first); }) &&
      until([&] { return __atomic_load_n(type, __ATOMIC_ACQUIRE) != 0; }) &&
      until([&] { return hyperv::post_message(calls, message_connection, 3, second); });
  const bool third = hyperv::post_message(calls, message_connection, 3, second);
  const auto flags =
      __atomic_load_n(reinterpret_cast<const std::uint8_t*>(slot + 5), __ATOMIC_RELAXED);
  x86_64::cpu::sti();
  check(two, "the host never had a buffer, or the first message never came");
  check(!third, "the host took a third message with two on the way");
  check(flags & 1, "the host did not mark the slot it found full");
}

task<void> messages(exec::executor& ex, exec::interrupt_source& irq, hyperv::synic& synic,
                    hyperv::hypercall_page& calls) {
  std::array<std::byte, 239> payload; // the most the test device takes
  for (std::size_t i = 0; i < payload.size(); ++i)
    payload[i] = static_cast<std::byte>(i * 7 + 1);
  co_await post(ex, calls, 1, payload);
  const auto whole = co_await next_message(irq, synic);
  check(same(whole, 1, payload), "a message did not come back whole");

  const auto first = std::span(payload).first(8), second = std::span(payload).subspan(8, 16);
  fill_the_slot(calls, first, second);
  const auto got_first = co_await next_message(irq, synic);
  check(same(got_first, 2, first), "the first of two messages is wrong");
  const auto got_second = co_await next_message(irq, synic);
  check(same(got_second, 3, second), "the second of two messages is wrong");
  print("hyperv: messages ok\n");
}

task<void> events(exec::interrupt_source& irq, hyperv::synic& synic,
                  hyperv::hypercall_page& calls) {
  for (int round = 0; round < 3; ++round) {
    hyperv::signal_event(calls, event_connection, 0);
    int seen = 0, other = 0;
    while (seen == 0) {
      synic.take_events(event_source, [&](unsigned flag) noexcept {
        ++(flag == event_connection ? seen : other);
      });
      if (seen == 0) {
        if (!co_await irq.wait(event_line))
          break;
      }
    }
    check(seen == 1 && other == 0, "an event did not come back as its flag alone");
  }
  print("hyperv: events ok\n");
}

constexpr unsigned handoff_line = 3;
constexpr int handoffs = 10, short_sleeps = 2000;

bool interrupts_enabled() noexcept {
  std::uint64_t flags = 0;
  asm volatile("pushfq; popq %0" : "=r"(flags)::"memory");
  return (flags & (1u << 9)) != 0;
}

task<void> raiser(exec::executor& ex) {
  for (int i = 0; i < handoffs; ++i) {
    co_await ex.sleep_for(time::milliseconds(10));
    platform::self_interrupt(handoff_line);
    check(interrupts_enabled(), "sending an interrupt left interrupts off");
  }
}
task<void> waiter(exec::interrupt_source& irq, int* got) {
  for (int i = 0; i < handoffs; ++i)
    if (co_await irq.wait(handoff_line))
      ++*got;
}

task<void> timers(exec::executor& ex, exec::interrupt_source& irq) {
  int got = 0;
  exec::task_scope both(ex);
  both.spawn(raiser(ex));
  both.spawn(waiter(irq, &got));
  co_await both.join();
  check(got == handoffs, "a self-interrupt was lost");
  const time::instant start = ex.now();
  for (int i = 0; i < short_sleeps; ++i) {
    const time::instant until = ex.now() + time::microseconds(50);
    co_await ex.sleep_for(time::microseconds(50));
    if (ex.now() < until) {
      check(false, "a sleep ended early");
      break;
    }
  }
  const auto took = ex.now() - start;
  print("hyperv: %d handoffs, %d sleeps of 50 us in %lld ms\n", got, short_sleeps,
        static_cast<long long>(took.ns / 1'000'000));
  check(took < time::seconds(10), "short sleeps took far longer than their time");
}

task<void> app(exec::executor& ex, exec::interrupt_source& irq, hyperv::synic& synic,
               hyperv::hypercall_page& calls) {
  // The guarantee run() gives is a panic for what escapes; name the failure instead.
  try {
    co_await messages(ex, irq, synic, calls);
    co_await events(irq, synic, calls);
    co_await timers(ex, irq);
  } catch (const failure& e) {
    check(false, e.what());
  }
}

void guest() {
  const hyperv::features offered = hyperv::require_hyperv();
  hyperv::hypercall_page calls(offered, hypercall_code);
  hyperv::reference_clock clock(offered, reference_page);
  const std::uint32_t vp = hyperv::vp_index(offered);
  hyperv::synic synic(offered, message_page, event_page);
  offered.require(hyperv::privilege::post_messages, hyperv::privilege::signal_events);
  hyperv::idle_source idle(offered, clock, synic);
  constexpr std::uint32_t ia32_apic_base = 0x1b, x2apic_enabled = 1u << 10;
  print("hyperv: timer by %s, local APIC by %s\n", idle.uses_messages() ? "message" : "vector",
        x86_64::cpu::rdmsr(ia32_apic_base) & x2apic_enabled ? "x2APIC" : "MMIO");

  tsc_frequency();
  hypercalls(calls);
  reference_time(clock);
  const char* const broken = io::testing::clock_contract(clock, [&](time::duration span) {
    const time::instant until = clock.now() + span;
    while (clock.now() < until)
      idle.wait(until);
  });
  check(broken == nullptr, broken ? broken : "");
  // Every expiry raises an interrupt. KVM wakes a halted core without one while a timer's
  // message cannot be delivered, so waking alone does not show it.
  constexpr std::uint64_t expiries = 10;
  const std::uint64_t taken = x86_64::interrupts_taken().timer;
  for (std::uint64_t i = 0; i < expiries; ++i) {
    const time::instant until = clock.now() + time::milliseconds(1);
    do // at least once, however late: a deadline in the past expires at once
      idle.wait(until);
    while (clock.now() < until);
  }
  // A wait that ends by the clock, just past its deadline, leaves its interrupt to come.
  const time::instant bound = clock.now() + time::milliseconds(100);
  while (x86_64::interrupts_taken().timer - taken < expiries && clock.now() < bound)
    x86_64::cpu::pause();
  check(x86_64::interrupts_taken().timer - taken >= expiries, "a timer expired without interrupt");
  // A deadline already past expires as the timer is armed, so its interrupt comes before the
  // wait could sleep. Nothing else would wake the core: a wait that misses it hangs here.
  for (std::uint64_t i = 0; i < expiries; ++i)
    idle.wait(clock.now() - time::milliseconds(1));

  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  synic.enable_source(source, x86_64::msi_vector_base + line);
  synic.enable_source(event_source, x86_64::msi_vector_base + event_line);
  tell_testdev(testdev::message_connection, source, vp, message_connection);
  tell_testdev(testdev::event_connection, event_source, vp, event_connection);
  exec::run(ex, app(ex, irq, synic, calls), idle, irq);
  tell_testdev(testdev::drop_message_connection, source, vp, message_connection);
  tell_testdev(testdev::drop_event_connection, event_source, vp, event_connection);
  check(synic.malformed() == 0, "a message was malformed");
  platform::set_interrupt_sink(nullptr);
}
} // namespace

int vtr::platform::app_main() noexcept {
  try {
    guest();
  } catch (const failure& e) {
    print("hyperv refused: %s\n", e.what());
    return 1;
  }
  if (failures == 0)
    print("hyperv demo ok\n");
  return failures == 0 ? 0 : 1;
}
