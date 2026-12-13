// Test-only executable model of candidate EQ contracts. Not a runtime library or ZO preset.
// Production primitives must ship independently; these experiments select/test their design.
#include "crossfade_filter.hpp"
#include "reference.hpp"
#include "stream_driver.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/contour/dynamics.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/wav/wav.hpp>

namespace allocation_watch {
bool active = false;
std::size_t calls = 0;
void hit() noexcept {
  if (active)
    ++calls;
}
struct scope {
  scope() noexcept {
    calls = 0;
    active = true;
  }
  ~scope() { active = false; }
};
} // namespace allocation_watch

// C allocation is counted through the linker's --wrap in every build. C++ allocation is
// counted by replacing operator new, except under ThreadSanitizer: its runtime defines
// operator new and delete itself, so a replacement does not link, and its operator new
// does not call malloc. There the sanitizer's malloc hooks count it instead (they do not
// see every C route under GCC 14's TSan, aligned_alloc and posix_memalign among them,
// which is why the C routes keep the wrappers). The instrumentation case below checks
// each route, aligned new included, in every build.
#if defined(__SANITIZE_THREAD__)
#define VTR_ALLOCATION_WATCH_HOOKS 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define VTR_ALLOCATION_WATCH_HOOKS 1
#endif
#endif

#if defined(VTR_ALLOCATION_WATCH_HOOKS)
#include <sanitizer/allocator_interface.h>
namespace allocation_watch {
void on_malloc(const volatile void*, std::size_t) { hit(); }
void on_free(const volatile void*) { hit(); }
const int installed = __sanitizer_install_malloc_and_free_hooks(&on_malloc, &on_free);
} // namespace allocation_watch
#endif

extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void* __real_aligned_alloc(std::size_t, std::size_t);
int __real_posix_memalign(void**, std::size_t, std::size_t);
void __real_free(void*);
void* __wrap_malloc(std::size_t n) {
  allocation_watch::hit();
  return __real_malloc(n);
}
void* __wrap_calloc(std::size_t n, std::size_t s) {
  allocation_watch::hit();
  return __real_calloc(n, s);
}
void* __wrap_realloc(void* p, std::size_t n) {
  allocation_watch::hit();
  return __real_realloc(p, n);
}
void* __wrap_aligned_alloc(std::size_t a, std::size_t n) {
  allocation_watch::hit();
  return __real_aligned_alloc(a, n);
}
int __wrap_posix_memalign(void** p, std::size_t a, std::size_t n) {
  allocation_watch::hit();
  return __real_posix_memalign(p, a, n);
}
void __wrap_free(void* p) {
  allocation_watch::hit();
  __real_free(p);
}
}
#if !defined(VTR_ALLOCATION_WATCH_HOOKS)
void* operator new(std::size_t n) {
  allocation_watch::hit();
  if (auto* p = std::malloc(n ? n : 1))
    return p;
  std::abort();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void* operator new(std::size_t n, std::align_val_t a) {
  allocation_watch::hit();
  void* p = nullptr;
  if (posix_memalign(&p, static_cast<std::size_t>(a), n ? n : 1) != 0)
    std::abort();
  return p;
}
void* operator new[](std::size_t n, std::align_val_t a) { return ::operator new(n, a); }
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { std::free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { std::free(p); }
#endif

namespace test_model {
float input_at(std::size_t n) noexcept {
  return n == 0 ? 1.f : static_cast<float>(static_cast<int>((n * 73 + 19) % 257) - 128) / 256.f;
}
constexpr std::array<section, 1> identity{{{1, 0, 0, 0, 0}}};
} // namespace test_model

using namespace test_model;

TEST_CASE("zo model: allocation instrumentation catches C and C++ allocation") {
#if defined(VTR_ALLOCATION_WATCH_HOOKS)
  REQUIRE(allocation_watch::installed != 0);
#endif
  using allocate_fn = void* (*)(std::size_t);
  using dispose_fn = void (*)(void*);
  struct route {
    allocate_fn allocate;
    dispose_fn dispose;
  };
  const std::array<route, 3> routes{
      {{static_cast<allocate_fn>(&::operator new), static_cast<dispose_fn>(&::operator delete)},
       {static_cast<allocate_fn>(&::operator new[]), static_cast<dispose_fn>(&::operator delete[])},
       {&std::malloc, &std::free}}};
  for (const auto& path : routes) {
    allocate_fn volatile allocate = path.allocate;
    dispose_fn volatile dispose = path.dispose;
    std::size_t observed = 0;
    {
      allocation_watch::scope watch;
      void* p = allocate(64);
      observed = allocation_watch::calls;
      dispose(p);
    }
    CHECK(observed > 0); // The allocation itself, not merely its free, was detected.
  }
  std::size_t observed = 0;
  {
    void* (*volatile allocate)(std::size_t, std::align_val_t) = &::operator new;
    void (*volatile dispose)(void*, std::align_val_t) noexcept = &::operator delete;
    allocation_watch::scope watch;
    void* p = allocate(64, std::align_val_t{64});
    observed = allocation_watch::calls;
    dispose(p, std::align_val_t{64});
  }
  CHECK(observed > 0); // Aligned new, which the hooks must also see under TSan.
  {
    allocation_watch::scope watch;
    void* (*volatile allocate)(std::size_t, std::size_t) = &std::calloc;
    void* p = allocate(1, 64);
    observed = allocation_watch::calls;
    std::free(p);
  }
  CHECK(observed > 0);
  {
    allocation_watch::scope watch;
    void* (*volatile allocate)(void*, std::size_t) = &std::realloc;
    void* p = allocate(nullptr, 64);
    observed = allocation_watch::calls;
    std::free(p);
  }
  CHECK(observed > 0);
  {
    allocation_watch::scope watch;
    void* (*volatile allocate)(std::size_t, std::size_t) = &std::aligned_alloc;
    void* p = allocate(64, 64);
    observed = allocation_watch::calls;
    std::free(p);
  }
  CHECK(observed > 0);
  {
    allocation_watch::scope watch;
    int (*volatile allocate)(void**, std::size_t, std::size_t) = &::posix_memalign;
    void* p = nullptr;
    const auto status = allocate(&p, 64, 64);
    observed = status == 0 ? allocation_watch::calls : 0;
    std::free(p);
  }
  CHECK(observed > 0);
}

TEST_CASE("zo model: six rate fixtures agree with 80 digit time reference") {
  for (const auto& fixture : zo_test_data::fixtures) {
    for (std::size_t channels : {1u, 2u, 8u}) {
      std::array<section_state, 24> state{};
      std::array<double, 8> scratch{};
      model filter;
      REQUIRE(filter.bind(fixture.sos, channels, state, scratch, 2));
      double squared = 0, reference_squared = 0;
      for (std::size_t i = 0; i < 128; ++i) {
        std::array<float, 8> input{}, output{};
        for (std::size_t c = 0; c < channels; ++c)
          input[c] = c % 2 ? -input_at(i) : input_at(i);
        const auto r = filter.step(std::span(input).first(channels),
                                   std::span(output).first(channels), false, 1);
        REQUIRE(r.consumed == 1 && r.produced == 1);
        for (std::size_t c = 0; c < channels; ++c) {
          const double expected = c % 2 ? -fixture.expected[i] : fixture.expected[i];
          squared += (output[c] - expected) * (output[c] - expected);
          reference_squared += expected * expected;
        }
      }
      CHECK(std::sqrt(squared / reference_squared) < 1e-7);
    }
  }
}

TEST_CASE("zo model: random backpressure budgets and final suffix preserve frames") {
  std::array<float, 4096> input{}, expected{}, output{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = input_at(i);
  std::array<section_state, 3> s1{}, s2{};
  std::array<double, 1> w1{}, w2{};
  model first, second;
  const auto& sos = zo_test_data::fixtures.back().sos;
  REQUIRE(first.bind(sos, 1, s1, w1, 2));
  REQUIRE(second.bind(sos, 1, s2, w2, 2));
  auto all = first.step(input, expected, true, input.size());
  REQUIRE(all.why == reason::done);
  std::size_t used = 0, made = 0;
  std::uint32_t random = 12345;
  for (unsigned turn = 0; turn < 10000 && made < output.size(); ++turn) {
    random = random * 1664525 + 1013904223;
    const auto offered = std::min<std::size_t>(1 + (random % 71), input.size() - used);
    const auto capacity = std::min<std::size_t>((random >> 8) % 53, output.size() - made);
    const auto budget = static_cast<std::size_t>((random >> 16) % 37);
    auto r = second.step(std::span(input).subspan(used, offered),
                         std::span(output).subspan(made, capacity), used + offered == input.size(),
                         budget);
    REQUIRE(r.why != reason::failure);
    REQUIRE(r.consumed <= offered && r.produced <= capacity);
    used += r.consumed;
    made += r.produced;
  }
  REQUIRE(used == input.size() && made == output.size());
  CHECK(output == expected);
  CHECK(second.step({}, {}, true, 1).why == reason::done);
}

TEST_CASE("zo model: empty windows budget zero tails and reset are explicit") {
  std::array<section_state, 1> state{};
  std::array<double, 1> scratch{};
  model filter;
  REQUIRE(filter.bind(identity, 1, state, scratch, 2, 8));
  CHECK(filter.step({}, {}, false, 8).why == reason::need_input);
  CHECK(filter.step({}, {}, true, 0).why == reason::yielded);
  CHECK(filter.phase == stream_phase::open);
  std::array<float, 3> output{7, 7, 7};
  auto r = filter.step({}, output, true, 3);
  CHECK(r.consumed == 0 && r.produced == 3);
  r = filter.step({}, output, true, 3);
  CHECK(r.produced == 3);
  r = filter.step({}, output, true, 3);
  CHECK(r.produced == 2 && r.why == reason::done);
  CHECK(filter.step({}, {}, true, 0).why == reason::done);
  filter.reset();
  CHECK(filter.phase == stream_phase::open && filter.accepted == 0);
}

TEST_CASE("zo model: invalid channel rejects local frame and preserves output suffix") {
  for (std::size_t bad = 0; bad < 3; ++bad) {
    std::array<section_state, 3> state{};
    std::array<double, 3> scratch{};
    model filter;
    REQUIRE(filter.bind(identity, 3, state, scratch, 2));
    std::array<float, 9> input{.1f, .2f, .3f, .4f, .5f, .6f, .7f, .8f, .9f};
    input[3 + bad] = std::numeric_limits<float>::quiet_NaN();
    std::array<float, 9> output;
    output.fill(77);
    auto r = filter.step(input, output, true, 9);
    CHECK(r.why == reason::failure && r.consumed == 1 && r.produced == 1);
    for (std::size_t i = 3; i < output.size(); ++i)
      CHECK(output[i] == 77);
    CHECK(filter.step({}, output, false, 9).why == reason::failure);
  }
}

TEST_CASE("zo model: checked output conversion commits no partial channel frame") {
  constexpr std::array<section, 1> gain{{{2, 0, 0, 0, 0}}};
  for (std::size_t bad = 0; bad < 3; ++bad) {
    std::array<section_state, 3> state{};
    std::array<double, 3> scratch{};
    model filter;
    REQUIRE(filter.bind(gain, 3, state, scratch, std::numeric_limits<float>::max()));
    std::array<float, 3> input{1, 1, 1}, output{77, 77, 77};
    input[bad] = std::numeric_limits<float>::max();
    auto r = filter.step(input, output, false, 3);
    CHECK(r.why == reason::failure && r.consumed == 1 && r.produced == 0);
    for (float x : output)
      CHECK(x == 77);
  }
}

TEST_CASE("zo model: caller state sizing exact short overflow canaries and failed update") {
  CHECK(!requirements(0, 3).has_value());
  CHECK(!requirements(2, std::numeric_limits<std::size_t>::max()).has_value());
  CHECK(requirements(8, 3)->state_count == 24);
  CHECK(requirements(8, 3)->scratch_count == 8);
  CHECK(requirements(8, 3)->state_bytes() == 384 && requirements(8, 3)->scratch_bytes() == 64);
  std::array<section_state, 5> state;
  state.fill({123, 123});
  std::array<double, 3> work;
  work.fill(456);
  model filter;
  const auto& sos = zo_test_data::fixtures[0].sos;
  CHECK(!filter.bind(sos, 1, std::span(state).subspan(1, 2), std::span(work).subspan(1, 1), 2));
  for (auto x : state)
    CHECK(x == section_state{123, 123});
  REQUIRE(filter.bind(sos, 1, std::span(state).subspan(1, 3), std::span(work).subspan(1, 1), 2));
  auto bad = sos;
  bad[0].a1 = 2;
  CHECK(!filter.replace_reset(bad));
  CHECK(filter.frames.coefficients.data() == sos.data());
  std::array<float, 1> input{1}, output{};
  REQUIRE(filter.step(input, output, false, 1).produced == 1);
  CHECK(state[0] == section_state{123, 123} && state[4] == section_state{123, 123} &&
        work[0] == 456 && work[2] == 456);
}

TEST_CASE("zo model: allocation free query bind update advance drain reset") {
  std::array<section_state, 3> state{};
  std::array<double, 1> scratch{};
  std::array<float, 64> input{}, output{};
  bool ok = true;
  report r{};
  {
    allocation_watch::scope watch;
    model filter;
    const auto size = requirements(1, 3);
    ok = size.has_value();
    ok = ok && filter.bind(zo_test_data::fixtures[0].sos, 1, state, scratch, 2, 8);
    ok = ok && filter.replace_reset(zo_test_data::fixtures[1].sos);
    for (unsigned i = 0; i < 1000; ++i) {
      r = filter.step(input, output, false, 64);
      ok = ok && r.produced == 64;
    }
    r = filter.step({}, output, true, 64);
    ok = ok && r.why == reason::done && r.produced == 8;
    filter.reset();
    filter.unbind();
    ok = ok && filter.frames.channels == 0;
  }
  CHECK(ok);
  CHECK(allocation_watch::calls == 0);
}

TEST_CASE("zo model: nonidentity inplace matches disjoint processing") {
  std::array<float, 128> input{}, inplace{}, expected{};
  for (std::size_t i = 0; i < 128; ++i)
    input[i] = input_at(i);
  inplace = input;
  std::array<section_state, 3> s1{}, s2{};
  std::array<double, 1> w1{}, w2{};
  model first, second;
  const auto& sos = zo_test_data::fixtures.back().sos;
  REQUIRE(first.bind(sos, 1, s1, w1, 2));
  REQUIRE(second.bind(sos, 1, s2, w2, 2));
  REQUIRE(first.step(input, expected, true, 128).why == reason::done);
  REQUIRE(second.step(inplace, inplace, true, 128).why == reason::done);
  CHECK(inplace == expected);
  CHECK(s1 == s2);
}

TEST_CASE("zo model: partial overlap aliased state and malformed frames reject") {
  std::array<section_state, 4> storage{};
  std::array<double, 2> work{};
  model filter;
  CHECK(!filter.bind(identity, 1, storage, std::span<double>(&storage[0].z1, 1), 2));
  REQUIRE(filter.bind(identity, 2, storage, work, 2));
  std::array<float, 8> samples{1, 0, 1, 0, 1, 0, 1, 0};
  const auto before = samples;
  auto r = filter.step(std::span(samples).first(6), std::span(samples).subspan(2, 6), false, 3);
  CHECK(r.why == reason::failure && r.consumed == 0 && r.produced == 0 && samples == before);
  filter.reset();
  r = filter.step(std::span(samples).first(3), samples, false, 3);
  CHECK(r.why == reason::failure && r.consumed == 0 && r.produced == 0);
}

TEST_CASE("zo model: unchanged output blockage does not evolve state") {
  std::array<section_state, 3> state{};
  std::array<double, 1> scratch{};
  model filter;
  REQUIRE(filter.bind(zo_test_data::fixtures[0].sos, 1, state, scratch, 2));
  std::array<float, 1> input{1}, output{};
  REQUIRE(filter.step(input, output, false, 1).produced == 1);
  const auto before = state;
  const auto accepted = filter.accepted;
  for (unsigned i = 0; i < 1000; ++i) {
    const auto r = filter.step(input, {}, false, 64);
    REQUIRE(r.why == reason::need_output && r.consumed == 0 && r.produced == 0);
  }
  CHECK(state == before && filter.accepted == accepted);
}

TEST_CASE("zo model: infinity input bound and unstable coefficients reject") {
  std::array<section_state, 1> state{};
  std::array<double, 1> scratch{};
  model filter;
  auto bad = identity;
  bad[0].a2 = 1;
  CHECK(!filter.bind(bad, 1, state, scratch, 2));
  bad = identity;
  bad[0].b0 = std::numeric_limits<double>::infinity();
  CHECK(!filter.bind(bad, 1, state, scratch, 2));
  REQUIRE(filter.bind(identity, 1, state, scratch, 2));
  for (float value : {std::numeric_limits<float>::infinity(), 3.f}) {
    std::array<float, 1> input{value}, output{77};
    const auto r = filter.step(input, output, false, 1);
    CHECK(r.why == reason::failure && r.consumed == 0 && r.produced == 0 && output[0] == 77);
    filter.reset();
  }
}

TEST_CASE("zo model: upstream buffering preserves actual external failure counts") {
  // A deliberately small two-stage driver, not the proposed general scheduler.
  struct chain {
    model eq;
    std::array<float, 64> fifo{};
    std::size_t read = 0, write = 0;
    bool final = false;
    report step(std::span<const float> input, std::span<float> output, bool end) {
      if (eq.phase == stream_phase::failed)
        return {0, 0, reason::failure};
      const auto copied = std::min(input.size(), fifo.size() - write);
      std::copy_n(input.begin(), copied, fifo.begin() + static_cast<std::ptrdiff_t>(write));
      write += copied;
      if (end && copied == input.size())
        final = true;
      const auto r = eq.step(std::span(fifo).subspan(read, write - read), output, final, 64);
      read += r.consumed;
      return {copied, r.produced, r.why};
    }
  } pipeline;
  std::array<section_state, 1> state{};
  std::array<double, 1> scratch{};
  REQUIRE(pipeline.eq.bind(identity, 1, state, scratch, 2));
  std::array<float, 64> input{}, output{};
  output.fill(77);
  input[8] = std::numeric_limits<float>::quiet_NaN();
  const auto r = pipeline.step(input, output, true);
  CHECK(r.why == reason::failure && r.consumed == 64 && r.produced == 8);
  CHECK(pipeline.read == 8 && pipeline.write == 64 && pipeline.final);
  for (std::size_t i = 8; i < 64; ++i)
    CHECK(output[i] == 77);
  CHECK(pipeline.step({}, output, true).consumed == 0);
}

TEST_CASE("zo model: inplace channel isolation and accepted counter overflow") {
  std::array<section_state, 2> state{};
  std::array<double, 2> scratch{};
  model filter;
  REQUIRE(filter.bind(identity, 2, state, scratch, 2));
  std::array<float, 8> samples{1, 0, 0, 0, .5f, 0, 0, 0};
  const auto copy = samples;
  auto r = filter.step(samples, samples, false, 4);
  CHECK(r.produced == 4 && samples == copy);
  filter.accepted = std::numeric_limits<std::uint64_t>::max();
  r = filter.step(std::span(samples).first(2), samples, false, 1);
  CHECK(r.why == reason::failure && r.consumed == 0 && r.produced == 0);
}

TEST_CASE("zo model: inplace multichannel failures preserve the entire uncommitted suffix") {
  constexpr std::array<section, 1> gain{{{2, 0, 0, 0, 0}}};
  for (std::size_t bad = 0; bad < 3; ++bad) {
    for (bool invalid_input : {false, true}) {
      std::array<section_state, 3> state{};
      std::array<double, 3> scratch{};
      model filter;
      REQUIRE(filter.bind(gain, 3, state, scratch, std::numeric_limits<float>::max()));
      std::array<float, 9> samples{.1f, .2f, .3f, .4f, .5f, .6f, .7f, .8f, .9f};
      samples[3 + bad] = invalid_input ? std::numeric_limits<float>::quiet_NaN()
                                       : std::numeric_limits<float>::max();
      const auto before = samples;
      const auto r = filter.step(samples, samples, true, 3);
      CHECK(r.why == reason::failure && r.produced == 1);
      CHECK(r.consumed == (invalid_input ? 1u : 2u));
      CHECK(std::memcmp(samples.data() + 3, before.data() + 3, 6 * sizeof(float)) == 0);
      CHECK(filter.step({}, samples, true, 1).why == reason::failure);
    }
  }
}

TEST_CASE("zo model: many sections use exactly caller sized state") {
  std::array<section, 257> co{};
  for (std::size_t count : {0u, 3u, 4u, 17u, 257u}) {
    for (auto& row : co)
      row = {1.0009765625, 0, 0, 0, 0};
    std::copy(zo_test_data::fixtures.back().sos.begin(), zo_test_data::fixtures.back().sos.end(),
              co.begin());
    long double expected_gain = 1;
    for (std::size_t i = 3; i < count; ++i)
      expected_gain *= 1.0009765625L;
    const auto size = requirements(8, count);
    REQUIRE(size.has_value());
    std::array<section_state, 2058> state{};
    state.front() = {123, 123};
    state[size->state_count + 1] = {456, 456};
    std::array<double, 8> scratch{};
    model filter;
    bool bound = false;
    {
      allocation_watch::scope watch;
      bound = filter
                  .bind(std::span(co).first(count), 8,
                        std::span(state).subspan(1, size->state_count), scratch, 2)
                  .has_value();
    }
    REQUIRE(bound);
    CHECK(allocation_watch::calls == 0);
    for (std::size_t i = 0; i < 128; ++i) {
      std::array<float, 8> input{}, output{};
      input.fill(input_at(i));
      report result{};
      {
        allocation_watch::scope watch;
        result = filter.step(input, output, false, 1);
      }
      REQUIRE(result.produced == 1);
      CHECK(allocation_watch::calls == 0);
      const double expected = count == 0 ? input_at(i)
                                         : zo_test_data::fixtures.back().expected[i] *
                                               static_cast<double>(expected_gain);
      for (float value : output)
        CHECK(std::abs(value - expected) < 1e-6);
    }
    CHECK(state.front() == section_state{123, 123} &&
          state[size->state_count + 1] == section_state{456, 456});
  }
}

TEST_CASE("zo model: named preparation errors identify the cause and section") {
  model filter;
  std::array<section_state, 3> state{};
  std::array<double, 1> scratch{};
  const auto& co = zo_test_data::fixtures[0].sos;
  CHECK(filter.bind(co, 0, state, scratch, 2).error().code == error_code::invalid_channels);
  CHECK(filter.bind(co, 1, std::span(state).first(2), scratch, 2).error().code ==
        error_code::short_state);
  CHECK(filter.bind(co, 1, state, {}, 2).error().code == error_code::short_scratch);
  CHECK(filter.bind(co, 1, state, scratch, 0).error().code == error_code::invalid_bound);
  REQUIRE(filter.bind(co, 1, state, scratch, 2));
  const auto before = state;
  auto bad = co;
  bad[1].a2 = 1;
  const auto rejected = filter.replace_reset(bad);
  REQUIRE(!rejected);
  CHECK(rejected.error() == error_detail{error_code::unstable_coefficients, no_index, 1});
  CHECK(filter.phase == stream_phase::open && state == before &&
        filter.frames.coefficients.data() == co.data());
}

TEST_CASE("zo model: failed lifecycle retains precise input and output errors") {
  model filter;
  CHECK(filter.step({}, {}, false, 1).fault.code == error_code::unbound);
  std::array<section_state, 2> state{};
  std::array<double, 2> scratch{};
  REQUIRE(filter.bind(identity, 2, state, scratch, 2));
  std::array<float, 2> input{0, std::numeric_limits<float>::infinity()}, output{7, 7};
  auto r = filter.step(input, output, false, 1);
  CHECK(r.fault == error_detail{error_code::input_nonfinite, 1, no_index});
  CHECK(filter.phase == stream_phase::failed);
  CHECK(filter.step({}, {}, false, 1).fault == r.fault);
  filter.reset();
  CHECK(filter.phase == stream_phase::open);
  REQUIRE(filter.step({}, {}, true, 1).why == reason::done);
  CHECK(filter.phase == stream_phase::drained);
  CHECK(filter.step(input, output, false, 1).fault.code == error_code::input_closed);
}

TEST_CASE("zo model: crossfade allocation query and rejection are explicit") {
  const auto base = requirements(2, 3), fade = crossfade_filter::requirements(2, 3);
  REQUIRE(base && fade);
  CHECK(fade->state_count == 2 * base->state_count &&
        fade->scratch_count == 2 * base->scratch_count);
  CHECK(sizeof(frame_filter) < sizeof(crossfade_filter));
  stream_driver<crossfade_filter> filter;
  std::array<section_state, 2> state{};
  std::array<double, 2> scratch{};
  CHECK(filter.bind(identity, 1, std::span(state).first(1), scratch, 2).error().code ==
        error_code::short_state);
  REQUIRE(filter.bind(identity, 1, state, scratch, 2));
  constexpr std::array<section, 1> gain{{{3, 0, 0, 0, 0}}};
  CHECK(filter.transition_to(gain, 1).error().code == error_code::invalid_duration);
  CHECK(filter.transition_to(gain, 0).error().code == error_code::invalid_duration);
  filter.accepted = std::numeric_limits<std::uint64_t>::max() - 2;
  CHECK(filter.transition_to(gain, 4).error().code == error_code::counter_overflow);
  CHECK(filter.frames.transition_remaining() == 0);
}

TEST_CASE("zo model: crossfade starts at old output and ends at new output once per frame") {
  stream_driver<crossfade_filter> filter;
  std::array<section_state, 4> state{};
  std::array<double, 4> scratch{};
  REQUIRE(filter.bind(identity, 2, state, scratch, 2));
  constexpr std::array<section, 1> gain{{{3, 0, 0, 0, 0}}};
  REQUIRE(filter.transition_to(gain, 9));
  std::array<float, 2> input{.25f, -.25f}, output{};
  for (std::size_t i = 0; i < 9; ++i) {
    REQUIRE(filter.step(input, output, false, 1).produced == 1);
    const float expected = static_cast<float>(.25 * (1 + 2 * static_cast<double>(i) / 8));
    CHECK(output[0] == expected && output[1] == -expected);
    CHECK(filter.frames.transition_remaining() == 8 - i);
  }
  REQUIRE(filter.step(input, output, false, 1).produced == 1);
  CHECK(output[0] == .75f);
}

TEST_CASE("zo model: crossfade busy invalid and no-op requests do not disturb audio") {
  constexpr std::array<section, 1> gain{{{3, 0, 0, 0, 0}}};
  stream_driver<crossfade_filter> first, second;
  std::array<section_state, 2> s1{}, s2{};
  std::array<double, 2> w1{}, w2{};
  REQUIRE(first.bind(identity, 1, s1, w1, 2));
  REQUIRE(second.bind(identity, 1, s2, w2, 2));
  REQUIRE(first.transition_to(identity, 9));
  CHECK(first.frames.transition_remaining() == 0);
  REQUIRE(first.transition_to(gain, 9));
  REQUIRE(second.transition_to(gain, 9));
  CHECK(first.transition_to(identity, 9).error().code == error_code::transition_busy);
  auto bad = gain;
  bad[0].a2 = 1;
  CHECK(first.transition_to(bad, 9).error().code == error_code::transition_busy);
  const auto before = s1;
  CHECK(first.step({}, {}, false, 1).why == reason::need_input);
  CHECK(s1 == before && first.frames.transition_remaining() == 9);
  for (unsigned i = 0; i < 12; ++i) {
    std::array<float, 1> input{.25f}, o1{}, o2{};
    REQUIRE(first.step(input, o1, false, 1).produced == 1);
    REQUIRE(second.step(input, o2, false, 1).produced == 1);
    CHECK(o1 == o2);
  }
  CHECK(first.transition_to(bad, 9).error().code == error_code::unstable_coefficients);
}

TEST_CASE("zo model: crossfade drain and final conversion preserve semantics") {
  constexpr std::array<section, 1> positive{{{2, 0, 0, 0, 0}}}, negative{{{-2, 0, 0, 0, 0}}};
  stream_driver<crossfade_filter> filter;
  std::array<section_state, 2> state{};
  std::array<double, 2> scratch{};
  REQUIRE(filter.bind(positive, 1, state, scratch, std::numeric_limits<float>::max(), 2));
  REQUIRE(filter.transition_to(negative, 3));
  std::array<float, 3> input{0, std::numeric_limits<float>::max(), 0}, output{7, 7, 7};
  // Both banks exceed float32 at the middle frame, but the mixed output is zero.
  auto r = filter.step(input, output, true, 3);
  REQUIRE(r.consumed == 3 && r.produced == 3 && r.why != reason::failure);
  CHECK(output == std::array<float, 3>{0, 0, 0});
  r = filter.step({}, output, true, 3);
  CHECK(r.produced == 2 && r.why == reason::done);
}

TEST_CASE("zo model: state projection and cold crossfade have measured different transients") {
  constexpr std::array<section, 1> old_co{{{.1, 0, 0, -.9, 0}}}, new_co{{{.01, 0, 0, -.99, 0}}};
  section_state old_state{};
  sf::section_history history{};
  for (unsigned i = 0; i < 1024; ++i) {
    const auto output = sf::advance(old_co[0], old_state, 1);
    REQUIRE(output);
    sf::record(history, 1, *output);
  }
  const double raw = sf::evaluate(new_co[0], old_state, 1).output;
  const auto mapped = sf::project_state(new_co[0], history);
  REQUIRE(mapped);
  const double projected = sf::evaluate(new_co[0], *mapped, 1).output;
  CHECK(std::abs(raw - 1) > .08);
  CHECK(std::abs(projected - 1) < 1e-12);
  stream_driver<crossfade_filter> filter;
  std::array<section_state, 2> state{};
  std::array<double, 2> scratch{};
  REQUIRE(filter.bind(old_co, 1, state, scratch, 2));
  std::array<float, 1> input{1}, output{};
  for (unsigned i = 0; i < 1024; ++i)
    REQUIRE(filter.step(input, output, false, 1).produced == 1);
  REQUIRE(filter.transition_to(new_co, 128));
  REQUIRE(filter.step(input, output, false, 1).produced == 1);
  CHECK(output[0] == 1);
  for (unsigned i = 1; i < 128; ++i)
    REQUIRE(filter.step(input, output, false, 1).produced == 1);
  // A cold new bank has not settled after this short fade. This is an explicit
  // policy tradeoff, not a claim that crossfades universally outperform mapping.
  CHECK(output[0] > .7f && output[0] < .8f);
}

TEST_CASE("zo model: crossfade lifecycle remains allocation free on excited input") {
  constexpr std::array<section, 1> first{{{.1, 0, 0, -.9, 0}}}, next{{{.01, 0, 0, -.99, 0}}};
  std::array<section_state, 4> state{};
  std::array<double, 4> scratch{};
  std::array<float, 2> input{.25f, -.5f}, output{};
  bool ok = true;
  {
    allocation_watch::scope watch;
    stream_driver<crossfade_filter> filter;
    ok = filter.bind(first, 2, state, scratch, 2, 8).has_value();
    for (unsigned i = 0; i < 128; ++i)
      ok = ok && filter.step(input, output, false, 1).produced == 1;
    ok = ok && filter.transition_to(next, 128).has_value();
    for (unsigned i = 0; i < 128; ++i)
      ok = ok && filter.step(input, output, false, 1).produced == 1;
    ok = ok && filter.step({}, {}, false, 1).why == reason::need_input;
    std::array<float, 16> tail{};
    ok = ok && filter.step({}, tail, true, 8).why == reason::done;
    filter.reset();
    filter.unbind();
  }
  CHECK(ok);
  CHECK(allocation_watch::calls == 0);
}

TEST_CASE("zo model: equal transition adopts new table without touching excited state") {
  const std::array<section, 1> original{{{.1, 0, 0, -.9, 0}}};
  const auto replacement = original;
  stream_driver<crossfade_filter> filter;
  std::array<section_state, 2> state{};
  std::array<double, 2> scratch{};
  REQUIRE(filter.bind(original, 1, state, scratch, 2));
  std::array<float, 1> input{1}, output{};
  REQUIRE(filter.step(input, output, false, 1).produced == 1);
  const auto before = state;
  REQUIRE(filter.transition_to(replacement, 64));
  CHECK(filter.frames.transition_remaining() == 0 && state == before);
  for (const auto& bank : filter.frames.banks)
    CHECK(bank.coefficients.data() == replacement.data());
}

TEST_CASE("zo model: EOF cancels unfinished fade and releases target table borrow") {
  constexpr std::array<section, 1> gain{{{3, 0, 0, 0, 0}}};
  for (std::size_t real_frames : {0u, 1u, 9u, 10u}) {
    stream_driver<crossfade_filter> filter;
    std::array<section_state, 2> state{};
    std::array<double, 2> scratch{};
    REQUIRE(filter.bind(identity, 1, state, scratch, 2));
    REQUIRE(filter.transition_to(gain, 9));
    std::array<float, 10> input{}, output{};
    input.fill(.25f);
    const auto result = filter.step(std::span(input).first(real_frames), output, true, 64);
    REQUIRE(result.why == reason::done);
    CHECK(filter.frames.transition_remaining() == 0);
    const auto* expected = real_frames < 9 ? identity.data() : gain.data();
    for (const auto& bank : filter.frames.banks)
      CHECK(bank.coefficients.data() == expected);
    filter.reset();
    CHECK(filter.phase == stream_phase::open);
    REQUIRE(filter.step(std::span(input).first(1), output, false, 1).produced == 1);
    CHECK(output[0] == (real_frames < 9 ? .25f : .75f));
  }
}

TEST_CASE("zo model: excited crossfade is invariant to windows budgets and backpressure") {
  using driver = stream_driver<crossfade_filter>;
  std::array<section_state, 12> a_state{}, b_state{};
  std::array<double, 4> a_work{}, b_work{};
  driver a, b;
  const auto& old_co = zo_test_data::fixtures.front().sos;
  const auto& new_co = zo_test_data::fixtures.back().sos;
  REQUIRE(a.bind(old_co, 2, a_state, a_work, 2, 17));
  REQUIRE(b.bind(old_co, 2, b_state, b_work, 2, 17));
  std::array<float, 256> warm{}, warm_a{}, warm_b{};
  for (std::size_t i = 0; i < warm.size(); ++i)
    warm[i] = input_at(i);
  REQUIRE(a.step(warm, warm_a, false, 128).produced == 128);
  REQUIRE(b.step(warm, warm_b, false, 128).produced == 128);
  REQUIRE(a.transition_to(new_co, 193));
  REQUIRE(b.transition_to(new_co, 193));
  std::array<float, 1024> input{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = input_at(i + warm.size());
  std::array<float, 1058> expected{}, actual{};
  REQUIRE(a.step(input, expected, true, 529).why == reason::done);
  std::size_t consumed = 0, produced = 0;
  for (std::size_t call = 0; call < 10000; ++call) {
    const auto offered = std::min<std::size_t>((call * 7 % 31) + 1, 512 - consumed);
    const auto capacity = std::min<std::size_t>(call * 11 % 29, 529 - produced);
    const auto r = b.step(std::span(input).subspan(2 * consumed, 2 * offered),
                          std::span(actual).subspan(2 * produced, 2 * capacity),
                          consumed + offered == 512, call * 13 % 23);
    REQUIRE(r.why != reason::failure);
    consumed += r.consumed;
    produced += r.produced;
    if (r.why == reason::done)
      break;
  }
  CHECK(consumed == 512 && produced == 529 && b.phase == stream_phase::drained);
  CHECK(actual == expected && a_state == b_state);
  CHECK(b.frames.transition_remaining() == 0);
}

TEST_CASE("audio libraries: optional dynamics moving windows preserve output and state") {
  using namespace vtr;
  auto co = contour::prepare(11111.25);
  audio_dynamics::config cfg;
  cfg.amount = .8;
  cfg.curve.threshold_db = -80;
  auto plan = audio_dynamics::prepare(11111.25, cfg);
  REQUIRE(co && plan);
  std::array<signal_filter::section_state, 8> states_a{}, states_b{};
  std::array<signal_filter::section_state, 2> band_a{}, band_b{};
  std::array<audio_dynamics::group_state, 1> group_a{}, group_b{};
  std::array<audio_dynamics::group_geometry, 1> links_a{}, links_b{};
  std::array<double, 2> scratch_a{}, scratch_b{}, bands_a{}, bands_b{};
  std::array<double, 1> energy_a{}, energy_b{};
  audio_dynamics::processor node_a, node_b;
  REQUIRE(node_a.bind(*plan, {2}, {band_a, group_a, links_a, bands_a, energy_a}));
  REQUIRE(node_b.bind(*plan, {2}, {band_b, group_b, links_b, bands_b, energy_b}));
  contour::dynamic_cascade a, b;
  REQUIRE(a.bind(*co, 2, {states_a, scratch_a}, .73, .8, {&node_a}));
  REQUIRE(b.bind(*co, 2, {states_b, scratch_b}, .73, .8, {&node_b}));
  std::array<float, 400> input{}, whole{}, partitioned{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = input_at(i) * .25f;
  REQUIRE(a.process(input, whole).produced == 200);
  std::size_t position = 0;
  for (std::size_t step = 0; position < 200 && step < 1000; ++step) {
    const auto in_count = std::min(200 - position, 1 + step % 17);
    const auto out_count = std::min(200 - position, step % 13);
    const auto budget = step % 11;
    const auto before_states = states_b;
    const auto before_band = band_b;
    const auto before_group = group_b;
    const auto result =
        b.process(std::span(input).subspan(position * 2, in_count * 2),
                  std::span(partitioned).subspan(position * 2, out_count * 2), budget);
    REQUIRE(result.why != audio_process::reason::failed);
    CHECK(result.consumed == result.produced);
    CHECK(result.produced == std::min({in_count, out_count, budget}));
    if (!result.produced) {
      CHECK(states_b == before_states);
      CHECK(band_b == before_band);
      CHECK(group_b == before_group);
    }
    position += result.produced;
  }
  REQUIRE(position == 200);
  CHECK(whole == partitioned);
  CHECK(states_a == states_b);
  CHECK(band_a == band_b);
  CHECK(group_a == group_b);
}
TEST_CASE("audio libraries: optional dynamics preparation and streaming allocate nothing") {
  std::array<vtr::signal_filter::section_state, 8> states{};
  std::array<vtr::signal_filter::section_state, 2> band{};
  std::array<vtr::audio_dynamics::group_state, 1> groups{};
  std::array<vtr::audio_dynamics::group_geometry, 1> links{};
  std::array<double, 2> scratch{}, bands{};
  std::array<double, 1> energy{};
  std::array<float, 128> input{}, output{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = input_at(i) * .25f;
  bool ok = true;
  {
    allocation_watch::scope watch;
    auto co = vtr::contour::prepare(11111.25);
    vtr::audio_dynamics::config cfg;
    cfg.amount = 1;
    cfg.curve.threshold_db = -80;
    auto p = vtr::audio_dynamics::prepare(11111.25, cfg);
    auto size = vtr::audio_dynamics::requirements(2);
    vtr::audio_dynamics::processor dynamics;
    ok = co.has_value() && p.has_value() && size.has_value();
    ok = ok && dynamics.bind(*p, {2}, {band, groups, links, bands, energy}).has_value();
    vtr::contour::dynamic_cascade filter;
    ok = ok && filter.bind(*co, 2, {states, scratch}, .73, 1, {&dynamics}).has_value();
    for (unsigned i = 0; i < 100; ++i)
      ok = ok && filter.process(input, output).produced == 64;
    filter.reset();
    filter.unbind();
    dynamics.unbind();
  }
  CHECK(ok);
  CHECK(allocation_watch::calls == 0);
}
TEST_CASE("audio libraries: public prepare conversion and processing allocate nothing") {
  std::array<vtr::signal_filter::section_state, 8> states{};
  std::array<double, 2> scratch{};
  std::array<float, 128> input{}, output{};
  std::array<std::byte, 512> bytes{};
  std::array<std::byte, 80> header{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = input_at(i) * .125f;
  REQUIRE(vtr::audio_sample::encode(vtr::audio_sample::format::pcm_s16, input,
                                    std::span(bytes).first(256)));
  bool ok = true;
  {
    allocation_watch::scope watch;
    auto coefficients = vtr::contour::prepare(11111.25);
    auto band = vtr::filter_design::peaking(11111.25, 80, .7, 3);
    auto size = vtr::audio_process::requirements(2, 4);
    ok = coefficients.has_value() && band.has_value() && size.has_value();
    vtr::audio_process::cascade filter;
    ok = ok && filter.bind(*coefficients, 2, {states, scratch}, .73).has_value();
    auto n = vtr::wav::write_header({vtr::wav::format::pcm_s16, 2, 48000}, 64, header);
    vtr::wav::reader reader;
    ok = ok && n.has_value() && reader.feed(std::span(header).first(*n)).has_value() &&
         reader.ready();
    ok = ok && vtr::audio_sample::decode(vtr::audio_sample::format::pcm_s16,
                                         std::span(bytes).first(256), input)
                   .has_value();
    for (unsigned i = 0; i < 100; ++i)
      ok = ok && filter.process(input, output).produced == 64;
    ok = ok &&
         vtr::audio_sample::encode(vtr::audio_sample::format::float32, output, bytes).has_value();
    filter.reset();
    filter.unbind();
  }
  CHECK(ok);
  CHECK(allocation_watch::calls == 0);
}
TEST_CASE("audio libraries: transition cancellation metering faults and reset allocate nothing") {
  using bank = vtr::audio_process::basic_cascade<vtr::audio_process::no_stage, double>;
  const std::array<vtr::signal_filter::section_coefficients, 1> ca{{{2, 0, 0, 0, 0}}},
      cb{{{.5, 0, 0, 0, 0}}};
  std::array<vtr::signal_filter::section_state, 2> sa{}, sb{};
  std::array<double, 2> wa{}, wb{}, source{}, target{};
  const std::array<float, 2> input{.25f, -.5f};
  std::array<float, 2> output{};
  std::array<vtr::audio_meter::channel_state, 2> meter_states{};
  bank a, b;
  vtr::audio_transition::processor<bank> stream;
  vtr::audio_meter::processor meter;
  bool ok = true;
  {
    allocation_watch::scope watch;
    ok = vtr::audio_transition::requirements(2).has_value() &&
         vtr::audio_meter::requirements(2).has_value();
    ok = ok && a.bind(ca, 2, {sa, wa}).has_value() && b.bind(cb, 2, {sb, wb}).has_value();
    ok = ok && stream.bind(a, 2, {source, target}).has_value() &&
         meter.bind(2, meter_states).has_value();
    ok = ok && stream.transition_to(b, {9, 3}).has_value();
    for (unsigned n = 0; n < 8; ++n)
      ok = ok && stream.process(input, output).produced == 1 && meter.process(output).has_value();
    ok = ok && stream.cancel(5).has_value();
    for (unsigned n = 0; n < 5; ++n)
      ok = ok && stream.process(input, output).produced == 1 && meter.process(output).has_value();
    ok = ok && stream.transition_to(b, {2, 0}).has_value();
    for (unsigned n = 0; n < 2; ++n)
      ok = ok && stream.process(input, output).produced == 1 && meter.process(output).has_value();
    ok = ok && meter.read(0).has_value() && meter.read(0)->count == 15;
    ok = ok && stream.process(std::span(input).first(1), output).why ==
                   vtr::audio_process::reason::failed;
    stream.reset();
    stream.unbind();
    meter.reset();
    meter.unbind();
    a.unbind();
    b.unbind();
  }
  CHECK(ok);
  CHECK(allocation_watch::calls == 0);
}
