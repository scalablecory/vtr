// Test-only executable model of candidate EQ contracts. Not a runtime library or ZO preset.
// Production primitives must ship independently; these experiments select/test their design.
#include "reference.hpp"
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
#include <vtr/testing/testing.hpp>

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

namespace test_model {
using section = std::array<double, 5>;
struct storage {
  std::size_t state, scratch;
  bool valid;
  std::size_t state_bytes() const noexcept { return state * sizeof(double); }
  std::size_t scratch_bytes() const noexcept { return scratch * sizeof(double); }
};
storage requirements(std::size_t channels, std::size_t sections) noexcept {
  constexpr auto max = std::numeric_limits<std::size_t>::max() / sizeof(double);
  if (channels == 0 || channels > max || sections > max / 2 / channels ||
      sections > std::numeric_limits<std::size_t>::max() / sizeof(section))
    return {0, 0, false};
  return {channels * sections * 2, channels, true};
}
bool overlaps(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  if (an == 0 || bn == 0)
    return false;
  const auto x = reinterpret_cast<std::uintptr_t>(a), y = reinterpret_cast<std::uintptr_t>(b);
  return x <= y ? y - x < an : x - y < bn;
}
bool valid(const section& s) noexcept {
  for (double x : s)
    if (!std::isfinite(x))
      return false;
  const long double a1 = s[3], a2 = s[4];
  return std::abs(a2) < 1 && 1 + a1 + a2 > 0 && 1 - a1 + a2 > 0;
}
enum class reason { need_input, need_output, yielded, done, failure };
struct report {
  std::size_t consumed, produced;
  reason why;
};
struct model {
  std::span<const section> coefficients;
  std::span<double> state, scratch;
  std::size_t channels = 0, tail_limit = 0, remaining = 0;
  std::uint64_t accepted = 0;
  double input_bound = 0;
  bool closed = false, failed = false;

  bool bind(std::span<const section> co, std::size_t c, std::span<double> s, std::span<double> work,
            double bound, std::size_t tail = 0) noexcept {
    const auto r = requirements(c, co.size());
    if (!r.valid || s.size() < r.state || work.size() < r.scratch || !(bound > 0) ||
        !std::isfinite(bound))
      return false;
    if ((r.state && !s.data()) || !work.data() || (!co.empty() && !co.data()) ||
        overlaps(s.data(), r.state_bytes(), work.data(), r.scratch_bytes()) ||
        overlaps(s.data(), r.state_bytes(), co.data(), co.size_bytes()) ||
        overlaps(work.data(), r.scratch_bytes(), co.data(), co.size_bytes()))
      return false;
    for (const auto& row : co)
      if (!valid(row))
        return false;
    coefficients = co;
    channels = c;
    state = s.first(r.state);
    scratch = work.first(c);
    input_bound = bound;
    tail_limit = tail;
    reset();
    return true;
  }
  void reset() noexcept {
    std::fill(state.begin(), state.end(), 0.);
    closed = failed = false;
    remaining = 0;
    accepted = 0;
  }
  void unbind() noexcept { *this = model{}; }
  bool update(std::span<const section> co) noexcept {
    if (failed || closed || co.size() != coefficients.size())
      return false;
    if (overlaps(co.data(), co.size_bytes(), state.data(), state.size_bytes()) ||
        overlaps(co.data(), co.size_bytes(), scratch.data(), scratch.size_bytes()))
      return false;
    for (const auto& row : co)
      if (!valid(row))
        return false;
    coefficients = co;
    return true;
  }
  report step(std::span<const float> input, std::span<float> output, bool final,
              std::size_t budget) noexcept {
    std::size_t consumed = 0, produced = 0;
    auto fail = [&]() {
      failed = true;
      return report{consumed, produced, reason::failure};
    };
    if (failed || channels == 0)
      return fail();
    if (input.size() > std::numeric_limits<std::size_t>::max() / sizeof(float) ||
        output.size() > std::numeric_limits<std::size_t>::max() / sizeof(float))
      return fail();
    if (input.size() % channels || output.size() % channels || (closed && !input.empty()))
      return fail();
    if ((!input.empty() && !input.data()) || (!output.empty() && !output.data()) ||
        (input.data() != output.data() &&
         overlaps(input.data(), input.size_bytes(), output.data(), output.size_bytes())) ||
        overlaps(input.data(), input.size_bytes(), state.data(), state.size_bytes()) ||
        overlaps(output.data(), output.size_bytes(), state.data(), state.size_bytes()) ||
        overlaps(input.data(), input.size_bytes(), scratch.data(), scratch.size_bytes()) ||
        overlaps(output.data(), output.size_bytes(), scratch.data(), scratch.size_bytes()) ||
        overlaps(output.data(), output.size_bytes(), coefficients.data(),
                 coefficients.size_bytes()))
      return fail();
    if (closed && remaining == 0)
      return {0, 0, reason::done};
    if (budget == 0)
      return {0, 0, reason::yielded};
    const auto in_frames = input.size() / channels, out_frames = output.size() / channels;
    while (true) {
      const bool real = consumed < in_frames;
      if (!real) {
        if (!closed && final) {
          closed = true;
          remaining = tail_limit;
        }
        if (closed && remaining == 0)
          return {consumed, produced, reason::done};
        if (!closed)
          return {consumed, produced, reason::need_input};
      }
      if (budget == 0)
        return {consumed, produced, reason::yielded};
      if (produced == out_frames)
        return {consumed, produced, reason::need_output};
      const auto offset = consumed * channels;
      if (real) {
        for (std::size_t c = 0; c < channels; ++c)
          if (!std::isfinite(input[offset + c]) ||
              std::abs(static_cast<double>(input[offset + c])) > input_bound)
            return fail();
        if (accepted == std::numeric_limits<std::uint64_t>::max())
          return fail();
        ++consumed;
        ++accepted;
      }
      for (std::size_t c = 0; c < channels; ++c) {
        double x = real ? input[offset + c] : 0.;
        for (std::size_t i = 0; i < coefficients.size(); ++i) {
          const auto& b = coefficients[i];
          const auto j = 2 * (c * coefficients.size() + i);
          const double y = b[0] * x + state[j];
          const double first = (b[1] * x - b[3] * y) + state[j + 1];
          const double second = b[2] * x - b[4] * y;
          if (!std::isfinite(y) || !std::isfinite(first) || !std::isfinite(second))
            return fail();
          state[j] = first;
          state[j + 1] = second;
          x = y;
        }
        if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
          return fail();
        scratch[c] = x;
      }
      for (std::size_t c = 0; c < channels; ++c)
        output[produced * channels + c] = static_cast<float>(scratch[c]);
      ++produced;
      --budget;
      if (!real)
        --remaining;
    }
  }
};
float input_at(std::size_t n) noexcept {
  return n == 0 ? 1.f : static_cast<float>(static_cast<int>((n * 73 + 19) % 257) - 128) / 256.f;
}
constexpr std::array<section, 1> identity{{{1, 0, 0, 0, 0}}};
} // namespace test_model

using namespace test_model;

TEST_CASE("zo model: allocation instrumentation catches C and C++ allocation") {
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
      std::array<double, 48> state{};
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
  std::array<double, 6> s1{}, s2{};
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
  std::array<double, 2> state{};
  std::array<double, 1> scratch{};
  model filter;
  REQUIRE(filter.bind(identity, 1, state, scratch, 2, 8));
  CHECK(filter.step({}, {}, false, 8).why == reason::need_input);
  CHECK(filter.step({}, {}, true, 0).why == reason::yielded);
  CHECK(!filter.closed);
  std::array<float, 3> output{7, 7, 7};
  auto r = filter.step({}, output, true, 3);
  CHECK(r.consumed == 0 && r.produced == 3);
  r = filter.step({}, output, true, 3);
  CHECK(r.produced == 3);
  r = filter.step({}, output, true, 3);
  CHECK(r.produced == 2 && r.why == reason::done);
  CHECK(filter.step({}, {}, true, 0).why == reason::done);
  filter.reset();
  CHECK(!filter.closed && !filter.failed && filter.accepted == 0);
}

TEST_CASE("zo model: invalid channel rejects local frame and preserves output suffix") {
  for (std::size_t bad = 0; bad < 3; ++bad) {
    std::array<double, 6> state{};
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
    std::array<double, 6> state{};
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
  CHECK(!requirements(0, 3).valid);
  CHECK(!requirements(2, std::numeric_limits<std::size_t>::max()).valid);
  CHECK(requirements(8, 3).state == 48);
  CHECK(requirements(8, 3).scratch == 8);
  CHECK(requirements(8, 3).state_bytes() == 384 && requirements(8, 3).scratch_bytes() == 64);
  std::array<double, 8> state;
  state.fill(123);
  std::array<double, 3> work;
  work.fill(456);
  model filter;
  const auto& sos = zo_test_data::fixtures[0].sos;
  CHECK(!filter.bind(sos, 1, std::span(state).subspan(1, 5), std::span(work).subspan(1, 1), 2));
  for (double x : state)
    CHECK(x == 123);
  REQUIRE(filter.bind(sos, 1, std::span(state).subspan(1, 6), std::span(work).subspan(1, 1), 2));
  auto bad = sos;
  bad[0][3] = 2;
  CHECK(!filter.update(bad));
  CHECK(filter.coefficients.data() == sos.data());
  std::array<float, 1> input{1}, output{};
  REQUIRE(filter.step(input, output, false, 1).produced == 1);
  CHECK(state[0] == 123 && state[7] == 123 && work[0] == 456 && work[2] == 456);
}

TEST_CASE("zo model: allocation free query bind update advance drain reset") {
  std::array<double, 6> state{};
  std::array<double, 1> scratch{};
  std::array<float, 64> input{}, output{};
  bool ok = true;
  report r{};
  {
    allocation_watch::scope watch;
    model filter;
    const auto size = requirements(1, 3);
    ok = size.valid;
    ok = ok && filter.bind(zo_test_data::fixtures[0].sos, 1, state, scratch, 2, 8);
    ok = ok && filter.update(zo_test_data::fixtures[1].sos);
    for (unsigned i = 0; i < 1000; ++i) {
      r = filter.step(input, output, false, 64);
      ok = ok && r.produced == 64;
    }
    r = filter.step({}, output, true, 64);
    ok = ok && r.why == reason::done && r.produced == 8;
    filter.reset();
    filter.unbind();
    ok = ok && filter.channels == 0;
  }
  CHECK(ok);
  CHECK(allocation_watch::calls == 0);
}

TEST_CASE("zo model: nonidentity inplace matches disjoint processing") {
  std::array<float, 128> input{}, inplace{}, expected{};
  for (std::size_t i = 0; i < 128; ++i)
    input[i] = input_at(i);
  inplace = input;
  std::array<double, 6> s1{}, s2{};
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
  std::array<double, 8> storage{};
  std::array<double, 2> work{};
  model filter;
  CHECK(!filter.bind(identity, 2, storage, std::span(storage).first(2), 2));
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
  std::array<double, 6> state{};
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
  std::array<double, 2> state{};
  std::array<double, 1> scratch{};
  model filter;
  auto bad = identity;
  bad[0][4] = 1;
  CHECK(!filter.bind(bad, 1, state, scratch, 2));
  bad = identity;
  bad[0][0] = std::numeric_limits<double>::infinity();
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
      if (eq.failed)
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
  std::array<double, 2> state{};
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
  std::array<double, 4> state{};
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
      std::array<double, 6> state{};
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
    REQUIRE(size.valid);
    std::array<double, 4114> state{};
    state.front() = 123;
    state[size.state + 1] = 456;
    std::array<double, 8> scratch{};
    model filter;
    bool bound = false;
    {
      allocation_watch::scope watch;
      bound = filter.bind(std::span(co).first(count), 8, std::span(state).subspan(1, size.state),
                          scratch, 2);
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
    CHECK(state.front() == 123 && state[size.state + 1] == 456);
  }
}
