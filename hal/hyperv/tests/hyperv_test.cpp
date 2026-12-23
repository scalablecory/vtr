// Discovery, hypercalls and reference time against scripted CPUID leaves and the model of
// hypervisor_model.hpp.
#include <array>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/testing/hypervisor_model.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using hyperv::privilege;
namespace model = hyperv::testing;

namespace {

// The leaves a Hyper-V guest sees, each settable.
struct leaves {
  std::uint32_t hypervisor_bit = 1u << 31;
  std::uint32_t highest = 0x4000000b;
  std::uint32_t interface = 0x31237648;
  std::uint32_t low = 0xffffffff, high = 0xffffffff, misc = 0xffffffff;
  x86_64::cpu::cpuid_result operator()(std::uint32_t leaf) const noexcept {
    switch (leaf) {
    case 1:
      return {0, 0, hypervisor_bit, 0};
    case 0x40000000:
      return {highest, 0, 0, 0};
    case 0x40000001:
      return {interface, 0, 0, 0};
    case 0x40000003:
      return {low, high, 0, misc};
    default:
      return {};
    }
  }
};

constexpr hyperv::features everything{~std::uint64_t{0}, true};

constexpr hyperv::features without(privilege p) {
  return {~std::uint64_t{0} & ~static_cast<std::uint64_t>(p), true};
}

// The error a call throws as `Kind`, or none.
template <class Kind, class Call>
std::optional<error> thrown(Call call) {
  try {
    call();
  } catch (const Kind& e) {
    if (e.domain() == &hyperv::hyperv_errors)
      return static_cast<error>(e.detail());
  }
  return std::nullopt;
}

// Gives a coroutine its frame `at` bytes into a page.
struct placed_frames {
  alignas(4096) std::byte memory[3 * 4096];
  std::size_t at = 0;
  void* allocate(std::size_t bytes, std::size_t) noexcept {
    return bytes <= sizeof memory - at ? memory + at : nullptr;
  }
  void deallocate(void*, std::size_t, std::size_t) noexcept {}
};

// Waits after a post, as one that finds no buffer does. Flattened, so that the post is in this
// frame unless it refuses to be inlined; left alone, the compiler might not inline it here.
[[gnu::flatten]] task<void> post_twice(std::allocator_arg_t, placed_frames&, model::port& port,
                                       std::span<const std::byte> payload, int& out_posted) {
  for (int i = 0; i < 2; ++i) {
    out_posted += hyperv::detail::post_message_status(port, 1, 7, payload) == 0 ? 1 : 0;
    co_await std::suspend_always{};
  }
}

// The address of a page that is not on a page, which UBSan would stop at before we do.
__attribute__((no_sanitize("alignment"))) std::uint64_t address_at(const std::byte* bytes) {
  return hyperv::address_of(*reinterpret_cast<const hyperv::page*>(bytes));
}

} // namespace

TEST_CASE("Hyper-V is found by its interface signature") {
  const auto found = hyperv::discover(leaves{});
  REQUIRE(found.has_value());
  CHECK(found->direct_timers);
  CHECK(found->has(privilege::hypercalls));
}

TEST_CASE("no hypervisor, another interface or too few leaves is not Hyper-V") {
  CHECK(!hyperv::discover(leaves{.hypervisor_bit = 0}));
  CHECK(!hyperv::discover(leaves{.interface = 0x4b4d564b}));
  CHECK(!hyperv::discover(leaves{.highest = 0x40000004}));
  CHECK(hyperv::discover(leaves{.highest = 0x40000005}).has_value());
}

TEST_CASE("each privilege is its own bit of the mask") {
  const auto one = [](std::uint32_t low, std::uint32_t high) {
    return *hyperv::discover(leaves{.low = low, .high = high, .misc = 0});
  };
  CHECK(one(1u << 1, 0).has(privilege::reference_counter));
  CHECK(one(1u << 2, 0).has(privilege::synic));
  CHECK(one(1u << 3, 0).has(privilege::synthetic_timers));
  CHECK(one(1u << 5, 0).has(privilege::hypercalls));
  CHECK(one(1u << 6, 0).has(privilege::vp_index));
  CHECK(one(1u << 9, 0).has(privilege::reference_tsc));
  CHECK(one(0, 1u << 4).has(privilege::post_messages));
  CHECK(one(0, 1u << 5).has(privilege::signal_events));
  CHECK(!one(0, 1u << 5).has(privilege::hypercalls));
  CHECK(!one(0, 0).direct_timers);
  CHECK(hyperv::discover(leaves{.misc = 1u << 19})->direct_timers);
}

TEST_CASE("a missing privilege is refused by name") {
  using p = privilege;
  const std::pair<p, error> all[] = {
      {p::reference_counter, error::no_reference_counter},
      {p::synic, error::no_synic},
      {p::synthetic_timers, error::no_synthetic_timers},
      {p::hypercalls, error::no_hypercalls},
      {p::vp_index, error::no_vp_index},
      {p::reference_tsc, error::no_reference_tsc},
      {p::post_messages, error::no_post_messages},
      {p::signal_events, error::no_signal_events},
  };
  for (const auto& [needed, expected] : all) {
    CHECK(thrown<invalid_argument>([&] { without(needed).require(p::synic, needed, p::synic); }) ==
          expected);
    CHECK(!thrown<invalid_argument>([&] { everything.require(needed); }));
    CHECK_EQ(to_errc(expected), errc::unsupported);
  }
}

TEST_CASE("every error has a description of its own") {
  int described = 0, in_vmbus = 0;
  for (std::uint16_t a = 0; a <= static_cast<std::uint16_t>(error::packet_too_long) + 1; ++a) {
    const char* const x = describe(static_cast<error>(a));
    if (std::strcmp(x, "Hyper-V: unknown error") == 0)
      continue;
    ++described;
    in_vmbus += a >= static_cast<std::uint16_t>(error::no_vmbus) ? 1 : 0;
    for (std::uint16_t b = 0; b < a; ++b)
      CHECK(std::strcmp(x, describe(static_cast<error>(b))) != 0);
  }
  CHECK_EQ(in_vmbus, 17);
  CHECK(described > in_vmbus);
  CHECK_EQ(to_errc(error::no_vmbus), errc::not_found);
  CHECK_EQ(to_errc(error::no_common_version), errc::unsupported);
  CHECK_EQ(to_errc(error::contact_refused), errc::io_failure);
  CHECK_EQ(to_errc(error::bad_version_reply), errc::protocol_violation);
  CHECK_EQ(to_errc(error::ring_corrupt), errc::protocol_violation);
  CHECK_EQ(to_errc(error::bus_connected), errc::already_connected);
  CHECK_EQ(to_errc(error::bus_not_connected), errc::not_connected);
  CHECK_EQ(to_errc(error::offer_gone), errc::not_found);
  CHECK_EQ(to_errc(error::channel_in_use), errc::exists);
  CHECK_EQ(to_errc(error::channel_ended), errc::closed);
  CHECK_EQ(to_errc(error::too_many_shares), errc::no_space);
  CHECK_EQ(to_errc(error::bad_shared_memory), errc::invalid_argument);
  CHECK_EQ(to_errc(error::packet_too_long), errc::message_too_long);
  CHECK_EQ(to_errc(error::host_timeout), errc::timed_out);
  CHECK_EQ(to_errc(error::invalid_connection_id), errc::not_found);
  CHECK_EQ(to_errc(error::bad_message), errc::invalid_argument);
  CHECK_EQ(to_errc(error::access_denied), errc::io_failure);
}

TEST_CASE("the hypercall page is enabled where the guest put it, and disabled at the end") {
  model::hypervisor host;
  const auto code = std::make_unique<hyperv::page>();
  {
    const hyperv::basic_hypercall_page page(everything, *code, model::access{&host});
    CHECK_EQ(page.address(), hyperv::address_of(*code));
    CHECK_EQ(host.at(model::reg::hypercall), hyperv::address_of(*code) | 0xa00 | 1);
    CHECK_EQ(host.at(model::reg::guest_os_id) >> 63, 1u);
    REQUIRE(host.executable.size() == 1);
    CHECK_EQ(host.executable[0], hyperv::address_of(*code));
  }
  CHECK_EQ(host.at(model::reg::hypercall) & 1, 0u);
  CHECK_EQ(host.faults, 0);
}

TEST_CASE("a hypercall page the firmware locked is used where it is, and left enabled") {
  model::hypervisor host;
  host.at(model::reg::hypercall) = 0x7000 | 2 | 1;
  const auto code = std::make_unique<hyperv::page>();
  {
    const hyperv::basic_hypercall_page page(everything, *code, model::access{&host});
    CHECK_EQ(page.address(), 0x7000u);
    REQUIRE(host.executable.size() == 1);
    CHECK_EQ(host.executable[0], 0x7000u);
  }
  CHECK_EQ(host.at(model::reg::hypercall), 0x7003u);
  CHECK_EQ(host.writes.size(), 1u); // the identity only
}

TEST_CASE("a hypercall page the hypervisor refuses, or locked disabled, throws") {
  const auto code = std::make_unique<hyperv::page>();
  model::hypervisor refusing;
  refusing.refuse_hypercall_page = true;
  CHECK(thrown<io_failure>([&] {
          const hyperv::basic_hypercall_page page(everything, *code, model::access{&refusing});
        }) == error::hypercall_page_refused);
  CHECK(refusing.executable.empty());
  model::hypervisor locked;
  locked.at(model::reg::hypercall) = 0x7002;
  CHECK(thrown<io_failure>([&] {
          const hyperv::basic_hypercall_page page(everything, *code, model::access{&locked});
        }) == error::hypercall_page_refused);
}

TEST_CASE("without the hypercall privilege no register is touched") {
  model::hypervisor host;
  const auto code = std::make_unique<hyperv::page>();
  CHECK(thrown<invalid_argument>([&] {
          const hyperv::basic_hypercall_page page(without(privilege::hypercalls), *code,
                                                  model::access{&host});
        }) == error::no_hypercalls);
  CHECK(host.writes.empty());
}

TEST_CASE("a posted message is laid out as the hypervisor reads it") {
  model::hypervisor host;
  model::port port{&host};
  std::array<std::byte, 240> payload{};
  payload.fill(std::byte{0x5a});
  CHECK(hyperv::post_message(port, 0x11223344, 7, std::span(payload).first(3)));
  CHECK_EQ(host.control, 0x5cu);
  CHECK_EQ(host.input % 256, 0u); // so it crosses no page
  const std::uint32_t expected[4] = {0x11223344, 0, 7, 3};
  CHECK(std::memcmp(host.posted, expected, sizeof expected) == 0);
  CHECK(host.posted[18] == std::byte{0x5a});
  CHECK(host.posted[19] == std::byte{0});
  CHECK(hyperv::post_message(port, 1, 7, payload));
  CHECK(host.posted[255] == std::byte{0x5a});
}

TEST_CASE("the hypervisor reads an input that is aligned to 8 and in one page") {
  // What Hyper-V (Windows build 26300) took and refused of an input of 256 bytes.
  for (const std::uint64_t at : {0, 8, 16, 24, 128, 3840})
    CHECK(hyperv::detail::input_readable(0x7000 + at, 256));
  for (const std::uint64_t at : {1, 4, 3848, 3856, 4072, 4080, 4088, 4092})
    CHECK(!hyperv::detail::input_readable(0x7000 + at, 256));
}

TEST_CASE("a message posted by a coroutine is in one page, wherever its frame is") {
  model::hypervisor host;
  model::port port{&host};
  const auto frames = std::make_unique<placed_frames>();
  for (frames->at = 0; frames->at < 4096; frames->at += 64) {
    const std::array<std::byte, 8> payload{std::byte{0x5a}};
    int posted = 0;
    const auto poster = post_twice(std::allocator_arg, *frames, port, payload, posted);
    while (!poster.done())
      poster.handle().resume();
    CHECK_EQ(posted, 2);
    CHECK_EQ(host.input % 256, 0u);
  }
  CHECK_EQ(host.calls, 2 * 64);
}

TEST_CASE("a page that is not at the start of one is not given to the hypervisor") {
  const auto memory = std::make_unique<std::array<hyperv::page, 2>>();
  CHECK(testing::panics([&] { (void)address_at((*memory)[0].bytes + 64); }));
  CHECK(!testing::panics([&] { (void)address_at((*memory)[1].bytes); }));
}

TEST_CASE("a host without buffers is a value, and other statuses throw") {
  model::hypervisor host;
  model::port port{&host};
  host.status = 0x13;
  CHECK(!hyperv::post_message(port, 1, 7, {}));
  host.status = 0x12;
  CHECK(thrown<io_failure>([&] { (void)hyperv::post_message(port, 1, 7, {}); }) ==
        error::invalid_connection_id);
  CHECK(thrown<io_failure>([&] { hyperv::signal_event(port, 1, 0); }) ==
        error::invalid_connection_id);
  host.status = 0x79;
  CHECK(thrown<io_failure>([&] { (void)hyperv::post_message(port, 1, 7, {}); }) ==
        error::other_status);
  // The status is the result's low half; the rest counts repetitions.
  host.status = 1ull << 32;
  CHECK(hyperv::post_message(port, 1, 7, {}));
}

TEST_CASE("a message the hypervisor would refuse is not posted") {
  model::hypervisor host;
  model::port port{&host};
  const std::array<std::byte, 241> large{};
  CHECK(thrown<invalid_argument>([&] { (void)hyperv::post_message(port, 1, 7, large); }) ==
        error::bad_message);
  CHECK(thrown<invalid_argument>([&] { (void)hyperv::post_message(port, 1, 0, {}); }) ==
        error::bad_message);
  CHECK(thrown<invalid_argument>([&] { (void)hyperv::post_message(port, 1, 0x80000001, {}); }) ==
        error::bad_message);
  CHECK_EQ(host.calls, 0);
}

TEST_CASE("an event is signaled with its connection and flag in one register") {
  model::hypervisor host;
  model::port port{&host};
  hyperv::signal_event(port, 0x11223344, 0x7ff);
  CHECK_EQ(host.control, 0x1005du);
  CHECK_EQ(host.input, 0x7ff11223344u);
  CHECK_EQ(host.output, 0u);
}

TEST_CASE("reference ticks are the high half of the product plus the offset") {
  // 10 MHz from a 2 GHz TSC: a scale of 2^64 / 200.
  constexpr std::uint64_t scale = ~std::uint64_t{0} / 200 + 1;
  CHECK_EQ(hyperv::reference_ticks(2'000'000'000, scale, 0), 10'000'000u);
  CHECK_EQ(hyperv::reference_ticks(2'000'000'000, scale, -10'000'000), 0u);
  // A product past 64 bits, checked against 128-bit arithmetic by hand: (2^63 * 2^63) >> 64.
  CHECK_EQ(hyperv::reference_ticks(1ull << 63, 1ull << 63, 5), (1ull << 62) + 5);
  CHECK_EQ(hyperv::reference_ticks(~0ull, ~0ull, 0), ~0ull - 1);
}

TEST_CASE("a reference page with sequence 0 is not used") {
  const hyperv::reference_tsc_page page{0, 0, 1ull << 63, 1000};
  int tsc_reads = 0;
  CHECK_EQ(
      hyperv::reference_ticks_now(
          page, [&] { return ++tsc_reads, std::uint64_t{8}; }, [] { return std::uint64_t{42}; }),
      42u);
  CHECK_EQ(tsc_reads, 0);
}

TEST_CASE("a reference page that changes during the read is read again") {
  hyperv::reference_tsc_page page{1, 0, 1ull << 63, 1000};
  int reads = 0;
  const auto tsc = [&] {
    if (++reads == 1) { // the guest moved: other values, another sequence
      page.scale = 1ull << 62;
      page.offset = 5000;
      page.sequence = 2;
    }
    return std::uint64_t{8};
  };
  CHECK_EQ(hyperv::reference_ticks_now(page, tsc, [] { return std::uint64_t{42}; }), 5002u);
  CHECK_EQ(reads, 2);
}

TEST_CASE("a reference page that never settles gives way to the counter") {
  hyperv::reference_tsc_page page{1, 0, 1ull << 63, 1000};
  int reads = 0;
  const auto tsc = [&] {
    REQUIRE(++reads < 1000);
    page.sequence = page.sequence + 1;
    return std::uint64_t{8};
  };
  CHECK_EQ(hyperv::reference_ticks_now(page, tsc, [] { return std::uint64_t{42}; }), 42u);
}

TEST_CASE("the reference clock reads nanoseconds, and turns its page off at the end") {
  model::hypervisor host;
  const auto shared = std::make_unique<hyperv::page>();
  std::memset(shared.get(), 0xff, sizeof *shared); // not a valid sequence until filled in
  {
    const hyperv::basic_reference_clock clock(everything, *shared, model::access{&host});
    CHECK_EQ(host.at(model::reg::reference_tsc), hyperv::address_of(*shared) | 0xa00 | 1);
    CHECK(!clock.page_valid());
    host.now = 1234;
    CHECK_EQ(clock.now().ns, 123'400);
    const hyperv::reference_tsc_page filled{3, 0, 0, 99};
    std::memcpy(shared->bytes, &filled, sizeof filled);
    CHECK(clock.page_valid());
    CHECK_EQ(clock.now().ns, 9'900);
  }
  CHECK_EQ(host.at(model::reg::reference_tsc), 0xa00u);
  CHECK_EQ(host.faults, 0);
}

TEST_CASE("the reference clock needs the counter and the page") {
  model::hypervisor host;
  const auto shared = std::make_unique<hyperv::page>();
  const auto make = [&](privilege p) {
    return thrown<invalid_argument>([&] {
      const hyperv::basic_reference_clock clock(without(p), *shared, model::access{&host});
    });
  };
  CHECK(make(privilege::reference_counter) == error::no_reference_counter);
  CHECK(make(privilege::reference_tsc) == error::no_reference_tsc);
  CHECK(host.writes.empty());
}
